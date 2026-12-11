#pragma once
#include "esp_err.h"
#include <cstddef>
#include <cstdint>
using nvs_handle_t=int;
constexpr int NVS_READONLY=0,NVS_READWRITE=1;
struct nvs_stats_t { size_t used_entries=0,free_entries=10000,total_entries=10000,namespace_count=0; };
esp_err_t nvs_open(const char*,int,nvs_handle_t*);
esp_err_t nvs_open_from_partition(const char*,const char*,int,nvs_handle_t*);
esp_err_t nvs_get_str(nvs_handle_t,const char*,char*,size_t*);
esp_err_t nvs_get_u8(nvs_handle_t,const char*,uint8_t*);
esp_err_t nvs_get_u32(nvs_handle_t,const char*,uint32_t*);
esp_err_t nvs_get_i32(nvs_handle_t,const char*,int32_t*);
esp_err_t nvs_set_str(nvs_handle_t,const char*,const char*);
esp_err_t nvs_set_u8(nvs_handle_t,const char*,uint8_t);
esp_err_t nvs_set_u32(nvs_handle_t,const char*,uint32_t);
esp_err_t nvs_set_i32(nvs_handle_t,const char*,int32_t);
esp_err_t nvs_get_stats(const char*,nvs_stats_t*);
esp_err_t nvs_erase_all(nvs_handle_t);
esp_err_t nvs_commit(nvs_handle_t);
void nvs_close(nvs_handle_t);
// 收发件箱完整组件的 blob/枚举边界；配置测试不使用这些接口。
struct HostNvsIterator;
using nvs_iterator_t=HostNvsIterator*;
constexpr int NVS_TYPE_BLOB=66;
struct nvs_entry_info_t {char key[16]{};};
esp_err_t nvs_set_blob(nvs_handle_t,const char*,const void*,size_t);
esp_err_t nvs_get_blob(nvs_handle_t,const char*,void*,size_t*);
esp_err_t nvs_erase_key(nvs_handle_t,const char*);
esp_err_t nvs_entry_find(const char*,const char*,int,nvs_iterator_t*);
esp_err_t nvs_entry_next(nvs_iterator_t*);
void nvs_entry_info(nvs_iterator_t,nvs_entry_info_t*);
void nvs_release_iterator(nvs_iterator_t);
