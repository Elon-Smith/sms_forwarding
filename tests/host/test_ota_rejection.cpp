#include <algorithm>
#include <cassert>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include "esp_err.h"
#include "idf_firmware_identity.h"
constexpr int HTTPD_400_BAD_REQUEST=400,HTTPD_413_CONTENT_TOO_LARGE=413,HTTPD_500_INTERNAL_SERVER_ERROR=500,
    HTTPD_SOCK_ERR_TIMEOUT=-100,ESP_ERR_INVALID_CRC=20,ESP_ERR_INVALID_VERSION=21,OTA_WITH_SEQUENTIAL_WRITES=-1,MBEDTLS_MD_SHA256=1;
using TickType_t=uint32_t;using esp_ota_handle_t=int;
struct httpd_req_t{size_t content_len=0,offset=0;int status=200;std::string body,content_type="multipart/form-data; boundary=xyz",sha,response;};
struct esp_partition_t{size_t size=8192;};esp_partition_t partition;
struct esp_app_desc_t{char project_name[32]="sms_forwarding_dual",version[32]="1.1.7-dual.3";};esp_app_desc_t candidate;
bool auth=true,csrf=true,no_partition=false;int begins=0,aborts=0,ends=0,boots=0,restarts=0,begin_error=0,write_error=0,end_error=0,description_error=0,boot_error=0;
size_t chunk=13;int recv_timeouts=0;bool disconnected=false;TickType_t ticks=0,tick_step=1;std::string written,hashed;
TickType_t pdMS_TO_TICKS(int x){return x;}TickType_t xTaskGetTickCount(){ticks+=tick_step;return ticks;}
bool check_auth(httpd_req_t*){return auth;}bool check_csrf(httpd_req_t*){return csrf;}
bool get_query_param(httpd_req_t* r,const char*,std::string& value,size_t){value=r->sha;return !value.empty();}
int httpd_req_get_hdr_value_str(httpd_req_t* r,const char*,char* out,size_t cap){if(r->content_type.size()>=cap)return ESP_FAIL;strcpy(out,r->content_type.c_str());return ESP_OK;}
int httpd_req_recv(httpd_req_t* r,char* out,size_t cap){if(recv_timeouts-->0)return HTTPD_SOCK_ERR_TIMEOUT;if(disconnected)return 0;size_t n=std::min({cap,chunk,r->body.size()-r->offset});memcpy(out,r->body.data()+r->offset,n);r->offset+=n;return n;}
int httpd_resp_send_err(httpd_req_t* r,int status,const char* text){r->status=status;r->response=text;return ESP_OK;}
int httpd_resp_send(httpd_req_t* r,const char* text,size_t size){r->response.assign(text,size);return ESP_OK;}
int httpd_resp_sendstr(httpd_req_t* r,const char* text){r->response=text;return ESP_OK;}
void set_json_no_cache(httpd_req_t*){}void idf_logf(const char*,...){}void idf_log_line(const char*){}
void schedule_restart_or_now(const char*){++restarts;}
const esp_partition_t* esp_ota_get_next_update_partition(void*){return no_partition?nullptr:&partition;}
int esp_ota_begin(const esp_partition_t*,int,int* handle){++begins;*handle=1;return begin_error;}
int esp_ota_write(int,const void* data,size_t size){if(!write_error)written.append(static_cast<const char*>(data),size);return write_error;}
int esp_ota_end(int){++ends;return end_error;}void esp_ota_abort(int){++aborts;}
int esp_ota_get_partition_description(const esp_partition_t*,esp_app_desc_t* out){*out=candidate;return description_error;}
int esp_ota_set_boot_partition(const esp_partition_t*){++boots;return boot_error;}
// 注入 digest，只验证生产流式喂入与比较路径；真实 SHA 实现由 SDK 专项执行。
struct mbedtls_md_context_t{};struct mbedtls_md_info_t{};
void mbedtls_md_init(mbedtls_md_context_t*){}const mbedtls_md_info_t* mbedtls_md_info_from_type(int){static mbedtls_md_info_t info;return &info;}
int mbedtls_md_setup(mbedtls_md_context_t*,const mbedtls_md_info_t*,int){return 0;}int mbedtls_md_starts(mbedtls_md_context_t*){hashed.clear();return 0;}
int mbedtls_md_update(mbedtls_md_context_t*,const unsigned char* data,size_t size){hashed.append(reinterpret_cast<const char*>(data),size);return 0;}
int mbedtls_md_finish(mbedtls_md_context_t*,unsigned char* digest){memset(digest,0x12,32);return 0;}void mbedtls_md_free(mbedtls_md_context_t*){}
// @functions@
httpd_req_t request(const std::string& payload="firmware"){
    httpd_req_t r;r.body="--xyz\r\nContent-Disposition: form-data; name=\"file\"; filename=\"app.bin\"\r\n\r\n"+payload+"\r\n--xyz--\r\n";r.content_len=r.body.size();return r;
}
void reset(){auth=csrf=true;no_partition=disconnected=false;begins=aborts=ends=boots=restarts=0;begin_error=write_error=end_error=description_error=boot_error=0;recv_timeouts=0;ticks=0;tick_step=1;written.clear();candidate={};partition.size=8192;chunk=13;}
int main(){
    std::string marker;assert(parse_multipart_boundary("multipart/form-data; boundary=\"xyz\"; q=1",marker)&&marker=="\r\n--xyz");
    assert(!parse_multipart_boundary("multipart/form-data; boundary=",marker));assert(!is_hex_sha256(std::string(64,'g')));
    for(size_t fragment:{size_t(1),size_t(13),size_t(1024)}){reset();chunk=fragment;auto r=request(std::string(3000,'x'));r.sha=std::string();handle_ota_update(&r);assert(written==std::string(3000,'x')&&ends==1&&boots==1&&restarts==1&&aborts==0);}
    reset();auto r=request();auth=false;handle_ota_update(&r);assert(begins==0);auth=true;csrf=false;handle_ota_update(&r);assert(begins==0);
    reset();r=request();r.sha="invalid";handle_ota_update(&r);assert(r.status==400&&begins==0);
    reset();r=request();r.content_type="application/octet-stream";handle_ota_update(&r);assert(r.status==400&&begins==0);
    reset();r=request();no_partition=true;handle_ota_update(&r);assert(r.status==500&&begins==0);
    for(size_t size:{size_t(0),size_t(12289)}){reset();r=request();r.content_len=size;handle_ota_update(&r);assert(r.status==413&&begins==0);}
    reset();r=request();begin_error=ESP_FAIL;handle_ota_update(&r);assert(begins==1&&boots==0&&restarts==0);
    for(int failure=0;failure<8;++failure){reset();r=request();
        if(failure==0)recv_timeouts=4;
        if(failure==1)disconnected=true;
        if(failure==2)tick_step=300001;
        if(failure==3){r.body="no multipart headers";r.content_len=r.body.size();}
        if(failure==4){r.body.resize(r.body.find("\r\n--xyz"));r.content_len=r.body.size();}
        if(failure==5)partition.size=3;
        if(failure==6)write_error=ESP_FAIL;
        if(failure==7)r.sha=std::string(64,'0');
        handle_ota_update(&r);assert(aborts==1&&ends==0&&boots==0&&restarts==0);
    }
    reset();r=request();for(int i=0;i<32;++i)r.sha+="12";recv_timeouts=3;handle_ota_update(&r);assert(boots==1&&hashed=="firmware");
    for(int failure=0;failure<4;++failure){reset();r=request();
        if(failure==0)end_error=ESP_FAIL;
        if(failure==1)description_error=ESP_FAIL;
        if(failure==2)strcpy(candidate.project_name,"sms_forwarding_idf");
        if(failure==3)strcpy(candidate.version,"1.1.7");
        handle_ota_update(&r);assert(boots==0&&restarts==0);
    }
    reset();r=request();boot_error=ESP_FAIL;handle_ota_update(&r);assert(boots==1&&restarts==0);
    puts("OTA full handler: streamed fragments, auth/CSRF, size/header/timeouts, SHA mismatch, wrong image, flash API failures and success with fake partition passed");
}
