#include <array>
#include <atomic>
#include <cassert>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <functional>
#include <new>
#include <string>
#include <vector>
#include "idf_config.h"
#include "idf_util.h"
#include "pdulib.h"
constexpr int pdTRUE=1,pdPASS=1,portMAX_DELAY=0;int pdMS_TO_TICKS(int n){return n;}
int64_t clock_us=1000;int64_t esp_timer_get_time(){return clock_us;}
int xSemaphoreTake(int,int){return 1;}void xSemaphoreGive(int){}void vTaskDelay(int n){clock_us+=n*1000;}void vTaskDelete(void*){}
void idf_logf(const char*,...){}void idf_log_line(const char*){}
int restarts=0;void esp_restart(){++restarts;}
struct Identity{uint32_t generation=1;bool modemReady=true;std::string iccid="test-card";};Identity modems[3];
using IdfModemStatus=Identity;
Identity idf_modem_get_status(IdfModemId sim){return modems[sim];}
std::vector<int> reset_cards;void idf_modem_request_reset(IdfModemId sim,bool){reset_cards.push_back(sim);}
void idf_modem_power_off_for_restart(IdfModemId){}
int at_error=ESP_OK,pdu_error=ESP_OK,pdu_calls=0,at_calls=0;std::vector<int> submitted_cards;
int idf_modem_send_at(IdfModemId sim,const char*,int,std::string& response,uint32_t generation){assert(generation==modems[sim].generation);++at_calls;response="OK";return at_error;}
int idf_modem_send_pdu(IdfModemId sim,const char*,const char* pdu,int,std::string& response,const std::function<void()>& callback,uint32_t generation){assert(generation==modems[sim].generation&&strchr(pdu,0x1a));++pdu_calls;submitted_cards.push_back(sim);if(callback)callback();response=pdu_error==ESP_OK?"+CMGS: 1\r\nOK":">";return pdu_error;}
std::vector<int> saved_cards,forward_cards;bool queue_ok=true;
uint32_t idf_inbox_add(IdfModemId sim,const std::string&,const char*,const char*,const char*){saved_cards.push_back(sim);return saved_cards.size();}
bool idf_push_enqueue_forward(IdfModemId sim,const char*,const char*,const char*,uint32_t){forward_cards.push_back(sim);return queue_ok;}
void idf_sent_add(IdfModemId,const char*,const char*,bool){}
bool idf_push_enqueue_email(const char*,const char*){return true;}int idf_push_email_queue_depth(){return 0;}bool idf_push_busy(){return false;}
IdfSmsProcessView config;IdfSmsProcessView idf_config_get_sms_process_view(){return config;}
std::vector<std::pair<std::function<void(void*)>,void*>> tasks;bool task_ok=true;
int xTaskCreate(void(*fn)(void*),const char*,int,void* arg,int,void*){if(!task_ok)return 0;tasks.push_back({fn,arg});return pdPASS;}
void run_tasks(){auto pending=tasks;tasks.clear();for(auto& t:pending)t.first(t.second);}
// @utilities@
class SmsInstance{public:
    const IdfModemId sim_;explicit SmsInstance(IdfModemId sim):sim_(sim){}
    uint32_t s_card_generation=1;int s_status_mutex=0,s_pdu_mutex=1;
    static constexpr int SMS_SUBMIT_TIMEOUT_MS=60000;PDU s_pdu{4096};
    static constexpr size_t SEEN_RING_MAX=32;std::array<uint32_t,SEEN_RING_MAX>s_seen{};size_t s_seen_next=0,s_seen_filled=0;
    std::atomic<bool>s_admin_sms_busy{false},s_admin_reset_pending{false};
    struct Reply{void observe(const char*,const char*,int64_t,int64_t,uint32_t,uint32_t,bool){}}s_reply_check;
    void update_status(bool,bool){}void reply_check_submitted(){}
    struct AdminSmsTaskArg{SmsInstance* owner=nullptr;std::string target,content,command;};
// @functions@
};
int main(){
    SmsInstance one(1),two(2);std::string message;
    config.adminPhone="+8613812345678";config.numberBlackList="10000\n+86 13800000000";
    assert(one.number_blacklisted(config.numberBlackList,"13800000000"));assert(!one.number_blacklisted(config.numberBlackList,"100001"));
    one.process_sms_content("10000","blocked","t",0,0);assert(saved_cards.empty());
    one.process_sms_content("10086","same","t",0,0);two.process_sms_content("10086","same","t",0,0);one.process_sms_content("10086","same","t",0,0);
    assert((saved_cards==std::vector<int>{1,2})&&(forward_cards==std::vector<int>{1,2}));
    queue_ok=false;two.process_sms_content("10086","queue full","t",0,0);assert(saved_cards.back()==2);queue_ok=true;
    modems[2].generation=2;two.process_sms_content("10086","stale","t",0,0);assert(saved_cards.size()==3);modems[2].generation=1;
    one.process_sms_content("untrusted","SMS:12345:text","t",0,0);assert(tasks.empty());
    two.process_sms_content("13812345678","SMS:12345:text","t",0,0);assert(tasks.size()==1);run_tasks();assert(submitted_cards.back()==2&&!two.s_admin_sms_busy);
    size_t before=tasks.size();assert(two.process_admin_command("admin","SMS:bad:text"));assert(two.process_admin_command("admin","SMS:12345:"));assert(tasks.size()==before);
    task_ok=false;assert(two.process_admin_command("admin","SMS:12345:text"));assert(!two.s_admin_sms_busy);task_ok=true;
    clock_us=1000;one.process_admin_command("admin","RESET");assert(tasks.empty()&&restarts==0);
    clock_us=61000000;one.process_admin_command("admin","RESET");one.process_admin_command("admin","RESET");assert(tasks.size()==1);run_tasks();assert(restarts==1);
    submitted_cards.clear();pdu_calls=0;std::string long_ascii(300,'A');assert(two.idf_sms_send_text("12345",long_ascii,message)==ESP_OK);assert(pdu_calls==2);for(int sim:submitted_cards)assert(sim==2);
    pdu_calls=0;pdu_error=ESP_ERR_TIMEOUT;assert(two.idf_sms_send_text("12345",long_ascii,message)==ESP_ERR_TIMEOUT);assert(pdu_calls==1&&reset_cards.back()==2);pdu_error=ESP_OK;
    pdu_calls=0;at_error=ESP_FAIL;assert(one.idf_sms_send_text("12345","x",message)==ESP_FAIL&&pdu_calls==0);at_error=ESP_OK;
    assert(one.idf_sms_send_text("12","x",message)==ESP_ERR_INVALID_ARG);assert(one.idf_sms_send_text("12345",std::string(301,'a'),message)==ESP_ERR_INVALID_ARG);
    modems[1].modemReady=false;assert(one.idf_sms_send_text("12345","x",message)==ESP_ERR_INVALID_STATE);
#ifdef TEST_ADMIN_GENERATION
    // RG-005：用户要求保留阻断项，必须真实失败，不能改成 expected-failure 掩盖。
    int charged_before=pdu_calls;
    two.process_sms_content("13812345678","SMS:12345:queued-before-swap","t",0,0);assert(tasks.size()==1);
    ++modems[2].generation;run_tasks();assert(pdu_calls==charged_before && "RG-005: queued admin SMS must not charge a replacement SIM");
    two.process_sms_content("13812345678","SMS:12345:stale-event","t",0,0);assert(tasks.empty());
#endif
    puts("SMS production pipeline: blacklist/dedupe/admin origin and tasks, inbox/queue, generation, real send encoding/segmentation, timeout no retry passed");
}
