#include <cassert>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <string>
#include <vector>
#include "idf_config.h"
int64_t now_us=1000000;int64_t esp_timer_get_time(){return now_us;}
void idf_logf(const char*,...){}void idf_log_line(const char*){}
bool enabled[3]={false,true,true},queue_ok=true;IdfSmsProcessView config;
bool idf_config_call_notify_enabled(IdfModemId sim){return enabled[sim];}
IdfSmsProcessView idf_config_get_sms_process_view(){return config;}
int idf_config_get_tz_offset(){return 480;}
struct Notice{int sim;std::string number,body;};std::vector<Notice> notices;
bool idf_push_enqueue_forward(IdfModemId sim,const char* number,const char* body,const char*,uint32_t id){assert(id==0);notices.push_back({sim,number,body});return queue_ok;}
std::string at_response;int at_error=ESP_OK,queries=0,query_sim=0;
int idf_modem_send_at(IdfModemId sim,const char* command,int timeout,std::string& response,uint32_t gen){
    assert(std::string(command)=="AT+CLCC"&&timeout==1500&&gen==1);++queries;query_sim=sim;response=at_response;return at_error;
}
// @utilities@
class Calls{public:IdfModemId sim_;uint32_t s_card_generation=1;explicit Calls(IdfModemId sim):sim_(sim){}
// @state@
// @functions@
};
int main(){
    Calls one(1),two(2);
    assert(one.parse_clip_number("RING").empty());assert(one.parse_clip_number("+CLIP: \"bad").empty());
    one.handle_call_urc_line("RING");one.handle_call_urc_line("+CLIP: \"12345\",129");one.handle_call_urc_line("+CLIP: \"12345\",129");
    assert(notices.size()==1&&notices[0].sim==1&&notices[0].number=="12345"&&queries==0);
    two.handle_call_urc_line("RING");now_us+=2999999;two.flush_pending_call_notify();assert(queries==0);
    at_response="+CLCC: 1,0,4,0,0,\"outgoing\",129\r\n+CLCC: 2,1,4,0,0,\"54321\",129\r\nOK";
    ++now_us;two.flush_pending_call_notify();two.flush_pending_call_notify();assert(queries==1&&query_sim==2&&notices.back().number=="54321"&&notices.back().sim==2);
    now_us+=31000000;at_error=ESP_FAIL;two.handle_call_urc_line("RING");now_us+=3000000;two.flush_pending_call_notify();assert(notices.size()==3&&notices.back().number=="未知号码");
    now_us+=31000000;config.numberBlackList="12345";one.handle_call_urc_line("+CLIP: \"12345\",129");assert(notices.size()==3);
    now_us+=31000000;enabled[1]=false;one.handle_call_urc_line("+CLIP: \"67890\",129");assert(notices.size()==3);
    now_us+=31000000;queue_ok=false;two.handle_call_urc_line("+CLIP: \"67890\",129");two.flush_pending_call_notify();assert(notices.size()==4);
    puts("incoming CLIP/RING/CLCC, per-SIM state, one notification per call, delay/unknown/blacklist/disabled/queue-full passed");
}
