#include <cassert>
#include <cstring>
#include <map>
#include <vector>
#include <string>
#include "nvs.h"
using Store=std::map<std::string,std::string>;
std::map<std::string,Store> flash;
std::map<int,std::string> handles;
bool write_failure=false;
struct HostNvsIterator {std::vector<std::string> keys;size_t pos=0;};
int nvs_open_from_partition(const char* part,const char* ns,int,nvs_handle_t* handle){assert(std::string(part)=="smsdata");*handle=static_cast<int>(handles.size()+1);handles[*handle]=ns;return ESP_OK;}
int nvs_set_blob(int h,const char* k,const void* v,size_t n){if(write_failure)return ESP_ERR_NVS_NOT_ENOUGH_SPACE;flash[handles[h]][k]=std::string(static_cast<const char*>(v),n);return ESP_OK;}
int nvs_get_blob(int h,const char* k,void* dst,size_t* n){auto& bucket=flash[handles[h]];auto it=bucket.find(k);if(it==bucket.end())return ESP_ERR_NVS_NOT_FOUND;if(!dst){*n=it->second.size();return ESP_OK;}if(*n<it->second.size())return ESP_ERR_NVS_INVALID_LENGTH;*n=it->second.size();memcpy(dst,it->second.data(),*n);return ESP_OK;}
int nvs_erase_key(int h,const char* k){flash[handles[h]].erase(k);return ESP_OK;}
int nvs_commit(int){return write_failure?ESP_FAIL:ESP_OK;}void nvs_close(int h){handles.erase(h);}
int nvs_entry_find(const char* part,const char* ns,int,nvs_iterator_t* it){assert(std::string(part)=="smsdata");if(flash[ns].empty()){*it=nullptr;return ESP_ERR_NVS_NOT_FOUND;}*it=new HostNvsIterator;for(auto& kv:flash[ns])(*it)->keys.push_back(kv.first);return ESP_OK;}
int nvs_entry_next(nvs_iterator_t* it){if(++(*it)->pos<(*it)->keys.size())return ESP_OK;delete *it;*it=nullptr;return ESP_ERR_NVS_NOT_FOUND;}
void nvs_entry_info(nvs_iterator_t it,nvs_entry_info_t* out){std::strcpy(out->key,it->keys[it->pos].c_str());}
void nvs_release_iterator(nvs_iterator_t it){delete it;}
#include "idf_inbox.cpp"
void restart_ram(){s_inbox={};s_sent={};s_inbox_head=s_inbox_filled=s_inbox_seq=0;s_sent_head=s_sent_filled=s_sent_seq=0;s_nvs_ready=false;handles.clear();idf_inbox_init();}
int main(){
    flash["cfg0"]["private"]="must survive";idf_inbox_init();
    uint32_t first=idf_inbox_add(1,"card1","sender","first","date");
    uint32_t second=idf_inbox_add(2,"card2","sender","中文\"\n","date");
    idf_inbox_mark_forwarded(second);IdfInboxEntry e;
    assert(idf_inbox_get_by_id(second,e)&&e.sim==2&&e.iccid=="card2"&&e.forwarded);
    std::string before=idf_inbox_json(false,0,0);restart_ram();assert(idf_inbox_json(false,0,0)==before);
    assert(idf_inbox_delete(first)&&!idf_inbox_get_by_id(first,e));assert(!idf_inbox_delete(first));restart_ram();assert(idf_inbox_count()==1);
    for(int i=0;i<65;++i){idf_inbox_add(i%2+1,"iccid","sender",std::to_string(i).c_str(),"date");idf_sent_add(i%2+1,"target","body",i%2==0);}
    assert(idf_inbox_count()==50&&flash["inbox"].size()==50&&flash["sent"].size()==10);
    before=idf_inbox_json(false,0,0);std::string sent_before=idf_inbox_json(true,0,0);restart_ram();assert(idf_inbox_json(false,0,0)==before&&idf_inbox_json(true,0,0)==sent_before);
    assert(idf_inbox_json(false,1,1).find("\"sim\":2")==std::string::npos);
    assert(idf_inbox_json(false,1,2).find("\"sim\":1")==std::string::npos);
    // 上游 1.1.8 (#41)：正文上限 512B，旧 320B 边界内容完整保留；超限按 UTF-8 边界截断
    std::string midtext(319,'x');midtext+="中文";auto id=idf_inbox_add(2,"card2","sender",midtext.c_str(),"date");assert(idf_inbox_get_by_id(id,e));assert(e.text==midtext);
    std::string longtext(511,'x');longtext+="中文";id=idf_inbox_add(2,"card2","sender",longtext.c_str(),"date");assert(idf_inbox_get_by_id(id,e));assert(e.text==std::string(511,'x')+"...");
    flash["inbox"]["bad1"]="x";flash["inbox"]["bad2"]=std::string(2048,'x');restart_ram();assert(flash["inbox"].count("bad1")==0&&flash["inbox"].count("bad2")==0);
    assert(flash["cfg0"]["private"]=="must survive");
    write_failure=true;id=idf_inbox_add(1,"card1","sender","memory only","date");assert(idf_inbox_get_by_id(id,e)&&e.text=="memory only");write_failure=false;
    // 降级为 RAM 不等于持久化成功；重启后该条不存在，记录为已知边界。
    restart_ram();assert(!idf_inbox_get_by_id(id,e));
    puts("full inbox component: persistence/reload, SIM identity, delete/filter, 50/10 capacity, UTF-8, bad blobs, NVS failure boundary passed");
}
