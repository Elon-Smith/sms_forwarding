#include <atomic>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <string>
using esp_err_t=int;using esp_event_base_t=int;
constexpr int ESP_OK=0,ESP_ERR_WIFI_CONN=1,WIFI_EVENT=1,IP_EVENT=2,WIFI_EVENT_STA_START=1,
    WIFI_EVENT_STA_DISCONNECTED=2,IP_EVENT_STA_GOT_IP=1,IP_EVENT_STA_LOST_IP=3,WIFI_CONNECTED_BIT=1,WIFI_MODE_STA=1,pdPASS=1;
constexpr uint32_t AP_PROVISION_HOLD_MS=20000;
#define ESP_LOGI(...) ((void)0)
#define ESP_LOGW(...) ((void)0)
#define IPSTR "ip"
#define IP2STR(x) (x)
struct wifi_event_sta_disconnected_t{int reason=1,rssi=-90;};
struct ip_event_got_ip_t{struct{int ip=1;}ip_info;};
struct ApState{bool mode=false,manual=false;};ApState ap;
std::atomic<bool>s_started{false},s_has_sta_credentials{false},s_sta_configured{false},
    s_sta_connected{false},s_suppress_next_connect_log{false},s_provisioning{false};
std::atomic<int>s_disconnect_streak{0};int s_wifi_event_group=1;
int connects=0,connected_bits=0,sntp=0,remembers=0,close_delay=0,selects=0,networks=1,
    connect_result=0,mode_result=0,disconnect_logs=0;
int esp_wifi_connect(){++connects;return connect_result;}
int disconnects=0;int esp_wifi_disconnect(){++disconnects;return ESP_OK;}
int esp_wifi_set_mode(int mode){assert(mode==WIFI_MODE_STA);return mode_result;}
void xEventGroupClearBits(int,int bits){connected_bits&=~bits;}
void xEventGroupSetBits(int,int bits){connected_bits|=bits;}
void idf_logf(const char*,...){}void idf_log_line(const char*){}
void log_wifi_disconnect_once(int,int){++disconnect_logs;}
void start_sntp_once(){++sntp;}void wifi_remember_task(void*){}
int xTaskCreate(void(*)(void*),const char*,int size,void*,int,void*){assert(size==8192);++remembers;return pdPASS;}
ApState ap_state_snapshot(){return ap;}
void set_ap_state(bool mode,bool manual,const std::string&){ap={mode,manual};}
void schedule_ap_close(uint32_t delay){close_delay=delay;}
int idf_config_wifi_network_count(){return networks;}
void start_wifi_select_once(){++selects;}
const char* esp_err_to_name(int){return "error";}
// @functions@
int main(){
    wifi_event_handler(nullptr,WIFI_EVENT,WIFI_EVENT_STA_START,nullptr);assert(connects==0);
    s_has_sta_credentials=true;wifi_event_handler(nullptr,WIFI_EVENT,WIFI_EVENT_STA_START,nullptr);assert(connects==0);
    s_sta_configured=true;wifi_event_handler(nullptr,WIFI_EVENT,WIFI_EVENT_STA_START,nullptr);assert(connects==1);
    wifi_event_sta_disconnected_t disconnected;
    for(int i=0;i<8;++i)wifi_event_handler(nullptr,WIFI_EVENT,WIFI_EVENT_STA_DISCONNECTED,&disconnected);
    assert(connects==4&&disconnect_logs==1&&!s_sta_connected&&s_disconnect_streak==8);
    reconnect_watchdog_cb(nullptr);assert(connects==4);
    s_started=true;reconnect_watchdog_cb(nullptr);assert(connects==5&&!ap.mode);
    networks=2;reconnect_watchdog_cb(nullptr);assert(selects==1&&connects==5);
    ap={true,true};int before=selects;for(int i=0;i<4;++i)reconnect_watchdog_cb(nullptr);assert(selects==before+1);
    ip_event_got_ip_t ip;s_provisioning=true;
    wifi_event_handler(nullptr,IP_EVENT,IP_EVENT_STA_GOT_IP,&ip);
    assert(s_sta_connected&&s_disconnect_streak==0&&sntp==1&&remembers==1&&connected_bits==1);
    assert(ap.mode&&close_delay==20000&&!s_provisioning);
    before=selects;reconnect_watchdog_cb(nullptr);assert(selects==before);
    wifi_event_handler(nullptr,IP_EVENT,IP_EVENT_STA_GOT_IP,&ip);assert(ap.mode); // 手动 AP 保留
    ap.manual=false;mode_result=-1;wifi_event_handler(nullptr,IP_EVENT,IP_EVENT_STA_GOT_IP,&ip);assert(ap.mode);
    mode_result=0;wifi_event_handler(nullptr,IP_EVENT,IP_EVENT_STA_GOT_IP,&ip);assert(!ap.mode);
    s_sta_connected=false;s_has_sta_credentials=false;before=connects;
    wifi_event_handler(nullptr,WIFI_EVENT,WIFI_EVENT_STA_DISCONNECTED,&disconnected);reconnect_watchdog_cb(nullptr);assert(connects==before);
    // 上游 1.1.8 (#45)：丢失 IP 视为断开；连续 4 次“正在连接”时主动断开并重连
    s_has_sta_credentials=true;s_sta_connected=true;connected_bits=1;
    wifi_event_handler(nullptr,IP_EVENT,IP_EVENT_STA_LOST_IP,nullptr);assert(!s_sta_connected&&connected_bits==0);
    networks=1;ap={false,false};connect_result=ESP_ERR_WIFI_CONN;before=connects;
    for(int i=0;i<3;++i){reconnect_watchdog_cb(nullptr);}
    assert(disconnects==0&&connects==before+3);
    reconnect_watchdog_cb(nullptr);assert(disconnects==1&&connects==before+5);connect_result=ESP_OK;
    puts("WiFi credentials/start/IP/lost-IP/disconnect, bounded retries, stuck-connect reset, watchdog, multi-network selection and AP lifetime passed");
}
