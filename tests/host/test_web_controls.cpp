#include <cassert>
#include <cerrno>
#include <climits>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <string>
#include <map>
#include <vector>
#include "idf_config.h"
constexpr int HTTP_GET=1,HTTP_POST=3,HTTPD_400_BAD_REQUEST=400;
struct httpd_req_t{int method=HTTP_POST,status=200;std::map<std::string,std::string> query;std::string response;};
bool auth=true,available=true;bool check_auth(httpd_req_t*){return auth;}
bool ensure_get_or_post(httpd_req_t* r){return r->method==HTTP_GET||r->method==HTTP_POST;}
void set_json_no_cache(httpd_req_t*){}void set_no_cache_headers(httpd_req_t*){}
void idf_logf(const char*,...){}
int httpd_resp_send(httpd_req_t* r,const char* s,size_t n){r->response.assign(s,n);return ESP_OK;}
int httpd_resp_sendstr(httpd_req_t* r,const char* s){r->response=s;return ESP_OK;}
int httpd_resp_send_err(httpd_req_t* r,int code,const char* s){r->status=code;r->response=s;return ESP_OK;}
bool get_query_param(httpd_req_t* r,const char* key,std::string& out){out=r->query[key];return !out.empty();}
int httpd_req_get_url_query_str(httpd_req_t* r,char* out,size_t cap){std::string value="cmd="+r->query["cmd"];if(value.size()>=cap)return ESP_FAIL;strcpy(out,value.c_str());return ESP_OK;}
int httpd_query_key_value(const char* query,const char*,char* out,size_t cap){std::string value=query+4;if(value.empty()||value.size()>=cap)return ESP_FAIL;strcpy(out,value.c_str());return ESP_OK;}
std::vector<std::pair<int,std::string>>commands;std::string query_response="+CFUN: 1\r\nOK",ussd_response="+CUSD: 0,\"balance\",15";int at_result=ESP_OK;
int idf_modem_send_at(IdfModemId sim,const std::string& cmd,int,std::string& out){commands.push_back({sim,cmd});out=cmd=="AT+CFUN?"?query_response:"OK";return at_result;}
int idf_modem_send_at_until(IdfModemId sim,const std::string& cmd,const char* until,int timeout,std::string& out){assert(std::string(until)=="+CUSD:"&&timeout==20000);commands.push_back({sim,cmd});out=ussd_response;return at_result;}
// @utilities@
class Web{public:IdfModemId sim_;explicit Web(IdfModemId sim):sim_(sim){}
    struct WebModemActionGuard{explicit WebModemActionGuard(Web&){}bool begin(httpd_req_t*){return available;}};
// @handlers@
};
int main(){
    Web one(1),two(2);httpd_req_t r;
    for(auto* web:{&one,&two}){
        r.query={{"cmd","AT%2BCSQ"}};web->handle_at(&r);assert(commands.back()==std::make_pair(int(web->sim_),std::string("AT+CSQ")));
        size_t before=commands.size();r.method=HTTP_GET;web->handle_at(&r);assert(commands.size()==before);r.method=HTTP_POST;
        for(const auto& cmd:{std::string("AT%0D%0ACFUN%3D4"),std::string(81,'A'),std::string()}){r.query["cmd"]=cmd;web->handle_at(&r);assert(r.status==400&&commands.size()==before);}
        r.query={{"action","toggle"}};query_response="+CFUN: 1\r\nOK";web->handle_flight(&r);assert(commands.back().second=="AT+CFUN=4");
        query_response="+CFUN: 4";web->handle_flight(&r);assert(commands.back().second=="AT+CFUN=1");
        before=commands.size();query_response="+CFUN: invalid";web->handle_flight(&r);assert(commands.size()==before+1&&commands.back().second=="AT+CFUN?");
        before=commands.size();r.method=HTTP_GET;web->handle_flight(&r);assert(commands.size()==before);r.method=HTTP_POST;
        r.query={{"code","*100#"}};web->handle_ussd(&r);assert(commands.back()==std::make_pair(int(web->sim_),std::string("AT+CUSD=1,\"*100#\",15")));
        before=commands.size();for(const auto& code:{std::string("*1\"\r"),std::string(25,'1'),std::string()}){r.query["code"]=code;web->handle_ussd(&r);assert(commands.size()==before);}
        r.query={{"code","*100#"}};ussd_response="OK";web->handle_ussd(&r);assert(r.response.find("\"success\":false")!=std::string::npos);ussd_response="+CUSD: 0";
        at_result=ESP_FAIL;r.query={{"cmd","AT"}};web->handle_at(&r);assert(r.response.find("\"success\":false")!=std::string::npos);at_result=ESP_OK;
    }
    size_t before=commands.size();auth=false;one.handle_at(&r);two.handle_flight(&r);two.handle_ussd(&r);assert(commands.size()==before);
    auth=true;available=false;r.query={{"cmd","AT"},{"code","*100#"}};one.handle_at(&r);two.handle_flight(&r);two.handle_ussd(&r);assert(commands.size()==before);
    puts("AT/flight/USSD production handlers: both SIMs, method/length/injection, busy/auth/error and query-before-change passed");
}
