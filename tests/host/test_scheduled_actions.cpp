#include <cassert>
#include <cstdio>
#include <ctime>
#include <string>
#include "idf_config.h"
bool valid=true,healthy=true,email_ok=true,reply_begin=true,reply_armed=false;int pushes=1,action_error=ESP_OK,last_sim=0,reply_result=1,cancelled=0;
std::string sent_target,sent_body;
bool idf_config_validate_sched_task(const IdfSchedTask&,std::string*){return valid;}
bool idf_modem_sms_health_check(IdfModemId sim,std::string&){last_sim=sim;return healthy;}
void idf_logf(const char*,...){}void idf_log_line(const char*){}
std::string format_epoch_local(uint32_t,int){return "time";}
int idf_push_enqueue_notify(const char*,const char*,const char*){return pushes;}
bool idf_push_enqueue_email(const char*,const char*){return email_ok;}
struct IdfCellularHttpResult{bool ok=true;};
int cellular_http_config(bool,const std::string&){return 0;}std::string cellular_http_message(const IdfCellularHttpResult&){return "http";}
int idf_modem_cellular_http_get(IdfModemId sim,const std::string& url,int,IdfCellularHttpResult&){last_sim=sim;sent_target=url;return action_error;}
bool idf_sms_reply_check_begin(IdfModemId sim,const std::string&,const std::string&){last_sim=sim;return reply_begin;}
int idf_sms_send_text(IdfModemId sim,const std::string& target,const std::string& body,std::string&,bool){last_sim=sim;sent_target=target;sent_body=body;return action_error;}
void idf_sms_reply_check_cancel(IdfModemId){++cancelled;}void idf_sms_reply_check_arm(IdfModemId,int){reply_armed=true;}
int idf_sms_reply_check_poll(IdfModemId){return reply_result;}
int pdMS_TO_TICKS(int x){return x;}void vTaskDelay(int){}
class Web{public:IdfModemId sim_;explicit Web(IdfModemId sim):sim_(sim){}
void sched_set_job_message(const std::string&){}
bool valid_ussd_code(const std::string& code){return code=="*100#";}
bool run_ussd(const std::string&,std::string&){last_sim=sim_;return action_error==ESP_OK;}
// @functions@
};
int main(){
    for(int sim:{1,2}){Web web(sim);IdfSchedRunView cfg;cfg.emailConfigured=cfg.emailEnabled=true;cfg.kaUrl="https://fallback.invalid";std::string message;
        for(int slot=0;slot<IDF_MAX_SCHED_TASKS;++slot)for(int action=0;action<4;++action){
            IdfSchedTask t;t.sim=sim;t.action=action;t.checkSystem=true;t.target=action==3?"*100#":"12345";t.payload="payload";
            assert(web.sched_run_action(cfg,t,"slot"+std::to_string(slot),message)&&last_sim==sim);
            healthy=false;assert(!web.sched_run_action(cfg,t,"test",message));healthy=true;
            valid=false;assert(!web.sched_run_action(cfg,t,"test",message));valid=true;
            if(action>0){action_error=ESP_FAIL;assert(!web.sched_run_action(cfg,t,"test",message));action_error=ESP_OK;}
        }
        IdfSchedTask t;t.action=2;t.target="12345";t.checkReply=true;
        assert(web.sched_run_action(cfg,t,"test",message)&&reply_armed);reply_result=-1;assert(!web.sched_run_action(cfg,t,"test",message));reply_result=1;
        reply_begin=false;assert(!web.sched_run_action(cfg,t,"test",message));reply_begin=true;
        action_error=ESP_FAIL;int before=cancelled;assert(!web.sched_run_action(cfg,t,"test",message)&&cancelled==before+1);action_error=ESP_OK;
        t.action=1;t.target="";assert(web.sched_run_action(cfg,t,"test",message)&&sent_target==cfg.kaUrl);
        t.action=0;pushes=0;email_ok=false;
        assert(!web.sched_run_action(cfg,t,"test",message) && "RG-007: a full email queue must not report reminder queued");
        email_ok=true;assert(web.sched_run_action(cfg,t,"test",message));pushes=1;
    }
    puts("scheduled actions: six slots/four actions/both SIMs, health/validation, failures, reply success/timeout and queue-full feedback passed");
}
