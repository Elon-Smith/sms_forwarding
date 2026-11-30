#include <cassert>
#include <cctype>
#include <cerrno>
#include <climits>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include "idf_config.h"
#include "idf_inbox.h"
constexpr int HTTP_GET=1,HTTP_POST=3,ESP_ERR_HTTPD_RESULT_TRUNC=-101,ESP_ERR_HTTPD_INVALID_REQ=-102;
struct httpd_req_t {int method=HTTP_POST;const char* uri="/save";std::map<std::string,std::string> headers;std::string status,response,error_header;};
size_t httpd_req_get_hdr_value_len(httpd_req_t* req,const char* name){auto it=req->headers.find(name);return it==req->headers.end()?0:it->second.size();}
int httpd_req_get_hdr_value_str(httpd_req_t* req,const char* name,char* out,size_t len){
    if(req->error_header==name)return ESP_ERR_HTTPD_INVALID_REQ;
    auto it=req->headers.find(name);if(it==req->headers.end())return ESP_ERR_NOT_FOUND;
    if(it->second.size()>=len)return ESP_ERR_HTTPD_RESULT_TRUNC;
    std::strcpy(out,it->second.c_str());return ESP_OK;
}
void httpd_resp_set_status(httpd_req_t* r,const char* s){r->status=s;}
void httpd_resp_set_type(httpd_req_t*,const char*){}
void httpd_resp_set_hdr(httpd_req_t*,const char*,const char*){}
int httpd_resp_sendstr(httpd_req_t* r,const char* s){r->response=s;return ESP_OK;}
void set_json_no_cache(httpd_req_t*){}
void idf_log_line(const char*){} void idf_logf(const char*,...){}
bool ap=false;bool idf_wifi_is_ap_mode(){return ap;}
bool idf_config_check_web_auth(const char* user,const char* pass){return std::string(user)=="user"&&std::string(pass)=="pass:with:colon";}
// base64 库边界注入解码结果，生产认证格式与账号比较仍执行。
int mbedtls_base64_decode(unsigned char* dst,size_t max,size_t* len,const unsigned char* src,size_t size){
    std::string token(reinterpret_cast<const char*>(src),size);
    std::string raw=token=="valid"?"user:pass:with:colon":token=="wrong"?"user:wrong":token=="nocolon"?"user":"";
    if(raw.empty()||raw.size()>max)return -1;
    *len=raw.size();memcpy(dst,raw.data(),raw.size());return 0;
}
IdfInboxEntry stored;int deleted=0,forwarded=0;bool queue_ok=true;
bool query_u32(httpd_req_t*,const char*,uint32_t& id){id=stored.id;return id!=0;}
bool idf_inbox_get_by_id(uint32_t id,IdfInboxEntry& out){out=stored;return id==stored.id;}
bool idf_inbox_delete(uint32_t){++deleted;return true;}
bool idf_push_enqueue_forward(IdfModemId sim,const char*,const char* text,const char*,uint32_t id){assert(sim==stored.sim&&id==stored.id&&text==stored.text);++forwarded;return queue_ok;}
// @security@
struct WebFixture {IdfModemId sim_=1;
// @handlers@
};
int main(){
    httpd_req_t r;r.headers={{"Host","device"},{"Authorization","Basic valid"}};
    assert(auth_matches_config("Basic valid"));assert(!auth_matches_config("Bearer valid"));assert(!auth_matches_config("Basic wrong"));assert(!auth_matches_config("Basic nocolon"));assert(!auth_matches_config("Basic @@@"));
    assert(check_auth(&r));r.headers["Authorization"]="Basic wrong";assert(!check_auth(&r)&&r.status=="401 Unauthorized");
    ap=true;for(const char* path:{"/","/wifiscan?sim=2","/wificonfig","/apstatus"}){r.uri=path;assert(check_auth(&r));}
    for(const char* path:{"/status","/config.json","/export","/sendsms","/update","/ui","/wificonfig/extra"}){r.uri=path;assert(!check_auth(&r));}
    ap=false;r.uri="/save";r.headers["Authorization"]="Basic valid";
    r.headers["Origin"]="http://evil.invalid";assert(!check_auth(&r)&&r.status=="403 Forbidden");
    r.headers["Origin"]="null";assert(!check_csrf(&r));r.headers["Origin"]="http://device";assert(check_csrf(&r));
    r.headers["Sec-Fetch-Site"]="cross-site";assert(!check_csrf(&r));r.headers["X-SMS-CSRF"]="1";assert(check_csrf(&r));
    r.headers.erase("Sec-Fetch-Site");r.headers.erase("Origin");
    uint32_t u=0;int n=0;assert(parse_u32_strict("4294967295",u,false)&&u==UINT32_MAX);
    for(const char* s:{"-1","+1","4294967296","1x","","0"})assert(!parse_u32_strict(s,u,false));
    assert(parse_int_strict("-2147483648",n)&&n==INT_MIN);assert(!parse_int_strict("2147483648",n));assert(!parse_int_strict("3x",n));
    stored.id=1;stored.sim=2;stored.text="content";WebFixture one{1},two{2};
    one.handle_delete_message(&r);one.handle_resend_message(&r);assert(deleted==0&&forwarded==0);
    two.handle_delete_message(&r);two.handle_resend_message(&r);assert(deleted==1&&forwarded==1);
    queue_ok=false;two.handle_resend_message(&r);assert(r.response.find("false")!=std::string::npos);
    r.headers["Authorization"]="Basic wrong";two.handle_delete_message(&r);two.handle_resend_message(&r);assert(deleted==1&&forwarded==2);
    r.headers["Authorization"]="Basic valid";r.headers.erase("X-SMS-CSRF");
    r.headers["Origin"]="http://"+std::string(170,'a')+".invalid";
    assert(!origin_allowed(&r) && "oversized Origin must not be treated as absent");
    r.headers.erase("Origin");assert(origin_allowed(&r));
    for(const char* header:{"X-SMS-CSRF","Sec-Fetch-Site","Origin"}){
        r.headers[header]=std::string(512,'x');assert(!origin_allowed(&r));r.headers.erase(header);
        r.error_header=header;assert(!origin_allowed(&r));r.error_header.clear();
    }
    puts("authentication/AP scope/CSRF, integer bounds, cross-card delete/resend and queue errors passed");
}
