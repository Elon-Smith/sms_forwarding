#include <algorithm>
#include <cassert>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <deque>
#include <string>
#include <vector>
#include "idf_config.h"
#include "idf_util.h"
constexpr int SMTP_TIMEOUT_MS=15000;constexpr int64_t SMTP_SESSION_MAX_US=120000000;
int64_t clock_us=1000,s_smtp_session_deadline=0;
int64_t esp_timer_get_time(){return clock_us;}
void vTaskDelay(int ms){clock_us+=ms*1000;}int pdMS_TO_TICKS(int ms){return ms;}
void idf_logf(const char*,...){}void idf_log_line(const char*){}
struct SmtpConn{void* implicitTls=nullptr;};
std::deque<std::string> reads;std::vector<std::string> writes;
bool network_ok=true,wifi_ok=true,connect_ok=true,tls_ok=true,write_ok=true,closed=false;
struct IdfNetworkGuard{bool acquired(){return network_ok;}};
struct Wifi {bool staConnected;};Wifi idf_wifi_get_status(){return {wifi_ok};}
int esp_crt_bundle_attach(void*){return 0;}
struct esp_tls_cfg_t {int (*crt_bundle_attach)(void*)=nullptr;int timeout_ms=0;};
void* esp_tls_init(){return reinterpret_cast<void*>(1);}
int esp_tls_conn_new_sync(const char*,int,int,esp_tls_cfg_t*,void*){return connect_ok?1:0;}
bool smtp_tcp_connect(const std::string&,int,SmtpConn&){return connect_ok;}
bool smtp_starttls_upgrade(SmtpConn&,const std::string&){return tls_ok;}
void smtp_conn_close(SmtpConn&){closed=true;}
int smtp_conn_read(SmtpConn&,char* dst,size_t len){
    if(reads.empty())return 0;
    auto& row=reads.front();size_t n=std::min(len,row.size());memcpy(dst,row.data(),n);row.erase(0,n);if(row.empty())reads.pop_front();return static_cast<int>(n);
}
bool smtp_conn_write_all(SmtpConn&,const std::string& wire){writes.push_back(wire);return write_ok;}
// base64 编码替身仅供协议串联；编码后的 MIME 结构另外以 Python 解码验证。
std::string base64_encode_string(const std::string& input){
    static const char* alphabet="ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";std::string out;
    for(size_t i=0;i<input.size();i+=3){unsigned n=static_cast<unsigned char>(input[i])<<16;
        if(i+1<input.size())n|=static_cast<unsigned char>(input[i+1])<<8;
        if(i+2<input.size())n|=static_cast<unsigned char>(input[i+2]);
        out+=alphabet[(n>>18)&63];out+=alphabet[(n>>12)&63];out+=i+1<input.size()?alphabet[(n>>6)&63]:'=';out+=i+2<input.size()?alphabet[n&63]:'=';
    }return out;
}
// @functions@
void prepare(int port){
    reads={"220 ready\r\n","250-server\r\n250 AUTH LOGIN\r\n"};
    if(port!=465){reads.push_back("220 upgrade\r\n");reads.push_back("250 AUTH LOGIN\r\n");}
    for(const char* row:{"334 user\r\n","334 pass\r\n","235 ok\r\n","250 ok\r\n","251 forward\r\n","354 body\r\n","250 queued\r\n","221 bye\r\n"})reads.push_back(row);
    writes.clear();closed=false;clock_us=1000;s_smtp_session_deadline=0;
}
int main(){
    SmtpConn conn;std::string response;int code=-1;
    assert(smtp_final_line_code("250",code)&&code==250);assert(!smtp_final_line_code("250-next",code));assert(!smtp_final_line_code("garbage",code));
    reads={"250-fi","rst\r\n250 sec","ond\r\n"};assert(smtp_read_response(conn,response)==250);
    reads.clear();for(int i=0;i<200;++i)reads.push_back("250-extensions\r\n");reads.push_back("250 done\r\n");assert(smtp_read_response(conn,response)==250);
    reads={std::string(2200,'x')};assert(smtp_read_response(conn,response)==-1);reads.clear();
    clock_us=1000;s_smtp_session_deadline=31000;assert(smtp_read_response(conn,response)==-1&&clock_us<=61000);s_smtp_session_deadline=0;
    IdfEmailSettingsView cfg;cfg.emailConfigured=true;cfg.smtpServer="smtp.invalid";cfg.smtpUser="from@example.invalid";cfg.smtpSendTo="to@example.invalid";cfg.smtpPass="fake";
    for(int port:{465,587}){
        cfg.smtpPort=port;prepare(port);assert(send_smtp_email(cfg,"中文 subject\r\nBcc: bad","中文正文\n.line\r\n"));assert(closed);
        bool starttls=false;std::string mime;
        for(const auto& wire:writes){if(wire=="STARTTLS\r\n")starttls=true;if(wire.rfind("From:",0)==0)mime=wire;}
        assert(starttls==(port!=465));assert(!mime.empty());std::string row="{";json_prop(row,"mime",mime);row+="}";puts(row.c_str());
    }
    cfg.smtpPort=587;prepare(587);tls_ok=false;assert(!send_smtp_email(cfg,"s","b"));assert(closed);for(auto& wire:writes)assert(wire!="AUTH LOGIN\r\n");tls_ok=true;
    for(int fail=0;fail<9;++fail){cfg.smtpPort=465;prepare(465);reads[fail]="550 rejected\r\n";assert(!send_smtp_email(cfg,"s","b"));assert(closed);}
    prepare(465);wifi_ok=false;assert(!send_smtp_email(cfg,"s","b")&&writes.empty());wifi_ok=true;
    prepare(465);network_ok=false;assert(!send_smtp_email(cfg,"s","b")&&writes.empty());network_ok=true;
    prepare(465);connect_ok=false;assert(!send_smtp_email(cfg,"s","b")&&closed);connect_ok=true;
    prepare(465);write_ok=false;assert(!send_smtp_email(cfg,"s","b")&&closed);
}
