#include <algorithm>
#include <array>
#include <cassert>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <string>
#include <vector>
#include "idf_config.h"
#include "idf_push.h"
#include "idf_util.h"
#include "regex.h"
// 网络和签名是捕获边界；请求构造、参数转义、规则和退避均取自生产源码。
// @declarations@
std::string signature_data, signature_key;
std::string hmac_sha256_base64(const std::string& data,const std::string& key){signature_data=data;signature_key=key;return "signed/+=";}
int64_t utc_millis(){return 1700000000123LL;}
void idf_logf(const char*,...){}
int response_code=200, transport_error=0, calls=0;
int last_sim=0;std::string last_url,last_method,last_type,last_body;
esp_err_t http_request(IdfModemId sim,const std::string& url,const char* method,const char* type,const std::string& body,int& code){
    ++calls;last_sim=sim;last_url=url;last_method=method;last_type=type;last_body=body;code=response_code;return transport_error;
}
// @functions@
int main(){
    const std::string sender="A\"&<", body="[SIM2] 中文\n<&\" {sender}", stamp="2026-10-18 12:00:00", receiver="+12345";
    for(int sim:{1,2})for(int type=1;type<=10;++type){
        IdfPushChannel ch;ch.enabled=true;ch.type=type;ch.url="https://push.invalid/base";ch.key1="secret";ch.key2="bot";
        ch.customBody="{\"s\":\"{sender}\",\"m\":\"{message}\",\"r\":\"{receiver}\",\"t\":\"{timestamp}\"}";
        if(type==2)ch.key2="badge=3&group=hello%20world&body=overwrite&device_key=bad";
        if(type==5)ch.key2="app";
        for(bool notify:{false,true}){
            assert(send_to_channel(sim,ch,sender.c_str(),body.c_str(),stamp.c_str(),notify,receiver));
            assert(last_sim==sim);
            if(type==4){assert(signature_data=="1700000000123\nsecret");assert(signature_key=="secret");}
            if(type==8){assert(signature_data.empty());assert(signature_key.find("\nsecret")!=std::string::npos);}
            std::string row="{\"type\":"+std::to_string(type)+",\"sim\":"+std::to_string(sim)+",\"notify\":"+(notify?"true":"false")+",";
            json_prop(row,"url",last_url);row+=",";json_prop(row,"method",last_method);row+=",";json_prop(row,"content_type",last_type);row+=",";json_prop(row,"body",last_body);row+="}";puts(row.c_str());
        }
    }
    IdfPushChannel ch;ch.enabled=true;ch.type=1;ch.url="https://push.invalid";
    for(int status:{199,200,204,299,300,400,503}){response_code=status;assert(send_to_channel(1,ch,"s","m","t")== (status>=200&&status<300));}
    transport_error=-1;response_code=200;assert(!send_to_channel(1,ch,"s","m","t"));transport_error=0;
    ch.enabled=false;int before=calls;assert(!send_to_channel(1,ch,"s","m","t"));assert(calls==before);
    ch.enabled=true;ch.type=2;ch.key1="";ch.url="https://push.invalid";assert(!channel_valid(ch));
    ch.url="https://push.invalid/key";assert(channel_valid(ch));assert(bark_target_from_channel(ch).url==ch.url);
    ch.key1="k";ch.url="https://push.invalid/proxy/";assert(bark_target_from_channel(ch).url=="https://push.invalid/proxy/push");
    assert(apply_push_placeholders("{sender}|{message}","{message}","{receiver}","t","r")=="{message}|{receiver}");
    // JSON 不允许 +1、01 等数字写法；必须按字符串保留这些自定义参数。
    for(const char* number:{"+1","01","-01","00"}){
        std::string json="{\"body\":\"x\"";append_bark_params(json,std::string("badge=")+url_encode(number),"s","m","t","r");json+="}";
        printf("{\"bark_numeric\":%s}\n",json.c_str());
    }
    auto d=idf_push_eval_forward_rules(2,"SIM1:kw\tcode\tdrop\nSIM2:kw\tcode\t1,5,email","AUTH","code 123");
    assert(d.matched&&!d.drop&&d.email&&d.chMask==17&&d.ruleIndex==2);
    assert(idf_push_eval_forward_rules(1,"kw\tx\tdrop\t0","s","x").matched==false);
    assert(idf_push_eval_forward_rules(1,"from\t^auth$\temail","AUTH","x").email);
    assert(idf_push_eval_forward_rules(2,"re\t\\d{4}\tdrop","s","code 1234").drop);
    assert(!idf_push_eval_forward_rules(2,"re\t[\tdrop","s","x").matched);
    assert(!idf_push_eval_forward_rules(1,"kw\tx\t0,6,1x","s","x").chMask);
    for(int attempt=1;attempt<20;++attempt){auto wait=backoff_seconds(attempt,17);assert(wait>=20&&wait<=750);}
}
