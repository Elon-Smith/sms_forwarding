#include "idf_config.h"
#include "idf_iccid.h"

#include <algorithm>
#include <memory>
#include <new>
#include <cstring>
#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <regex.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "idf_log.h"
#include "idf_util.h"
#include "nvs.h"
#include "nvs_flash.h"

#if IDF_HAS_WIFI_CONFIG_H
#include "wifi_config.h"
#else
#define WIFI_SSID ""
#define WIFI_PASS ""
#endif

static const char* TAG = "idf_config";
static IdfConfig s_config;
static uint8_t s_config_bank = 0;
static SemaphoreHandle_t s_config_mutex = nullptr;
static SemaphoreHandle_t s_persist_mutex = nullptr;

static esp_err_t save_config_to_nvs(const IdfConfig& c);
static esp_err_t commit_config_update(IdfConfig& next, const IdfConfig& base);

static esp_err_t ensure_config_mutex()
{
    if (!s_config_mutex) {
        s_config_mutex = xSemaphoreCreateMutex();
        if (!s_config_mutex) return ESP_ERR_NO_MEM;
    }
    if (!s_persist_mutex) {
        s_persist_mutex = xSemaphoreCreateMutex();
        if (!s_persist_mutex) return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

static IdfConfig config_snapshot()
{
    if (ensure_config_mutex() != ESP_OK) return IdfConfig();
    xSemaphoreTake(s_config_mutex, portMAX_DELAY);
    IdfConfig copy = s_config;
    xSemaphoreGive(s_config_mutex);
    return copy;
}

static esp_err_t replace_config(const IdfConfig& next)
{
    esp_err_t err = ensure_config_mutex();
    if (err != ESP_OK) return err;
    xSemaphoreTake(s_config_mutex, portMAX_DELAY);
    s_config = next;
    xSemaphoreGive(s_config_mutex);
    return ESP_OK;
}

static std::string channel_default_name(int idx)
{
    char buf[20];
    snprintf(buf, sizeof(buf), "通道%d", idx + 1);
    return std::string(buf);
}

static bool is_blank(const std::string& value)
{
    return value.find_first_not_of(" \t\r\n") == std::string::npos;
}

static void limit_utf8_bytes(std::string& value, size_t max_len)
{
    if (value.size() <= max_len) return;
    size_t end = max_len;
    while (end > 0 && (static_cast<unsigned char>(value[end]) & 0xC0) == 0x80) --end;
    value.resize(end);
}

static std::string read_str(nvs_handle_t nvs, const char* key, const char* fallback, size_t max_len = 1024)
{
    size_t len = 0;
    esp_err_t err = nvs_get_str(nvs, key, nullptr, &len);
    if (err == ESP_ERR_NVS_NOT_FOUND) return fallback ? std::string(fallback) : std::string();
    if (err != ESP_OK || len == 0) {
        if (err != ESP_OK) ESP_LOGW(TAG, "读取 NVS 字符串 %s 失败: %s", key, esp_err_to_name(err));
        return fallback ? std::string(fallback) : std::string();
    }
    std::string value(len, '\0');
    err = nvs_get_str(nvs, key, value.data(), &len);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "读取 NVS 字符串 %s 内容失败: %s", key, esp_err_to_name(err));
        return fallback ? std::string(fallback) : std::string();
    }
    if (!value.empty() && value.back() == '\0') value.pop_back();
    if (value.size() > max_len) {
        // 截断保留历史超长文本配置，避免整项被静默清空
        limit_utf8_bytes(value, max_len);
        ESP_LOGE(TAG, "NVS 字符串 %s 超长，已截断保留前 %u 字节", key, static_cast<unsigned>(value.size()));
        idf_logf("配置项 %s 超长，已截断保留(建议在网页里检查该项)", key);
    }
    return value;
}

static int32_t read_i32(nvs_handle_t nvs, const char* key, int32_t fallback)
{
    int32_t value = fallback;
    esp_err_t err = nvs_get_i32(nvs, key, &value);
    return err == ESP_OK ? value : fallback;
}

static uint32_t read_u32(nvs_handle_t nvs, const char* key, uint32_t fallback)
{
    uint32_t value = fallback;
    esp_err_t err = nvs_get_u32(nvs, key, &value);
    return err == ESP_OK ? value : fallback;
}

static uint8_t read_u8(nvs_handle_t nvs, const char* key, uint8_t fallback)
{
    uint8_t value = fallback;
    esp_err_t err = nvs_get_u8(nvs, key, &value);
    return err == ESP_OK ? value : fallback;
}

static bool read_bool(nvs_handle_t nvs, const char* key, bool fallback)
{
    return read_u8(nvs, key, fallback ? 1 : 0) != 0;
}

static esp_err_t write_str(nvs_handle_t nvs, const char* key, const std::string& value)
{
    return nvs_set_str(nvs, key, value.c_str());
}

static int clamp_int(int value, int lo, int hi)
{
    return value < lo ? lo : (value > hi ? hi : value);
}

// 凭据主键必须完整读取；通用字符串读取的截断策略不能用于 ICCID。
static std::string read_iccid(nvs_handle_t nvs, const char* key)
{
    size_t len = 0;
    if (nvs_get_str(nvs, key, nullptr, &len) != ESP_OK || len < 19 || len > 23) return {};
    std::string value(len, '\0');
    if (nvs_get_str(nvs, key, value.data(), &len) != ESP_OK ||
        len != value.size() || value.back() != '\0') return {};
    value.pop_back();
    return idf_normalize_iccid(value);
}

static bool digits_only(const std::string& value, size_t min_len, size_t max_len)
{
    if (value.size() < min_len || value.size() > max_len) return false;
    return std::all_of(value.begin(), value.end(), [](unsigned char ch) { return isdigit(ch); });
}

// SIM PIN/PUK 严格完整读取：绝不截断异常超长值，防止误把截断后的前缀送去解锁消耗次数
static std::string read_sim_secret(nvs_handle_t nvs, const char* key, size_t min_len, size_t max_len)
{
    size_t len = 0;
    if (nvs_get_str(nvs, key, nullptr, &len) != ESP_OK) return {};
    if (len <= min_len || len > max_len + 1) return {};
    std::string value(len, '\0');
    if (nvs_get_str(nvs, key, value.data(), &len) != ESP_OK ||
        len != value.size() || value.back() != '\0') return {};
    value.pop_back();
    return digits_only(value, min_len, max_len) ? value : std::string();
}

static void sanitize_sim_credentials(IdfModemConfig& c)
{
    int w = 0;
    for (int i = 0; i < IDF_MAX_SIM_CREDENTIALS; ++i) {
        IdfSimCredential item = c.simCredentials[i];
        item.iccid = idf_normalize_iccid(item.iccid);
        if (item.iccid.empty()) continue;
        if (!item.pin.empty() && !digits_only(item.pin, 4, 8)) item.pin.clear();
        if (!item.puk.empty() && !digits_only(item.puk, 8, 8)) item.puk.clear();
        item.pinMaxAttempts = static_cast<uint8_t>(clamp_int(item.pinMaxAttempts, 1, 2));
        item.pukMaxAttempts = static_cast<uint8_t>(clamp_int(item.pukMaxAttempts, 1, 5));
        item.pinFailedAttempts = std::min(item.pinFailedAttempts, item.pinMaxAttempts);
        item.pukFailedAttempts = std::min(item.pukFailedAttempts, item.pukMaxAttempts);
        bool duplicate = false;
        for (int j = 0; j < w; ++j) duplicate = duplicate || c.simCredentials[j].iccid == item.iccid;
        if (!duplicate) c.simCredentials[w++] = std::move(item);
    }
    for (; w < IDF_MAX_SIM_CREDENTIALS; ++w) c.simCredentials[w] = IdfSimCredential();
}

static constexpr bool wifi_tx_power_valid(uint8_t power)
{
    return power == 8 || power == 20 || power == 28 || power == 34 || power == 44 ||
           power == 52 || power == 56 || power == 60 || power == 66 || power == 72 || power == 80;
}
static_assert(wifi_tx_power_valid(34) && wifi_tx_power_valid(80) && !wifi_tx_power_valid(40),
              "WiFi 功率档位必须与 ESP-IDF 映射表一致");

// mDNS 主机名规范化：只保留 DNS 标签合法字符(小写字母/数字/连字符)，大写转小写；
// 容忍用户误填 http:// 前缀或 .local 后缀，自动剥离；结果为空回退默认 "sms"
static void sanitize_mdns_host(std::string& host)
{
    std::string src = idf_util_trim_copy(host);
    if (src.rfind("http://", 0) == 0) src = src.substr(7);
    else if (src.rfind("https://", 0) == 0) src = src.substr(8);
    size_t dot = src.find('.');
    if (dot != std::string::npos) src = src.substr(0, dot);
    std::string out;
    for (char ch : src) {
        if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
        bool ok = (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') || ch == '-';
        if (ok) out += ch;
        if (out.size() >= 32) break;  // DNS 标签上限 63，收紧到 32 足够且省应答缓冲
    }
    while (!out.empty() && out.front() == '-') out.erase(out.begin());
    while (!out.empty() && out.back() == '-') out.pop_back();
    host = out.empty() ? "sms" : out;
}

static void normalize_config(IdfConfig& c)
{
    // 历史 WiFi 列表：按 802.11 上限截断、去掉空槽/同名重复并前移，保持槽位连续
    {
        int w = 0;
        for (int i = 0; i < IDF_MAX_WIFI_NETWORKS; ++i) {
            limit_utf8_bytes(c.wifiNetworks[i].ssid, 32);
            limit_utf8_bytes(c.wifiNetworks[i].pass, 64);
            if (is_blank(c.wifiNetworks[i].ssid)) continue;
            bool dup = false;
            for (int j = 0; j < w; ++j) {
                if (c.wifiNetworks[j].ssid == c.wifiNetworks[i].ssid) { dup = true; break; }
            }
            if (dup) continue;
            if (w != i) c.wifiNetworks[w] = c.wifiNetworks[i];
            ++w;
        }
        for (; w < IDF_MAX_WIFI_NETWORKS; ++w) c.wifiNetworks[w] = IdfWifiNetwork();
    }
    if (!wifi_tx_power_valid(c.wifiTxPowerQuarterDbm)) c.wifiTxPowerQuarterDbm = 34;
    limit_utf8_bytes(c.smtpServer, 128);
    c.smtpPort = (c.smtpPort > 0 && c.smtpPort <= 65535) ? c.smtpPort : 465;
    limit_utf8_bytes(c.smtpUser, 128);
    limit_utf8_bytes(c.smtpPass, 256);
    limit_utf8_bytes(c.smtpSendTo, 256);
    limit_utf8_bytes(c.adminPhone, 64);
    limit_utf8_bytes(c.webUser, 64);
    limit_utf8_bytes(c.webPass, 128);
    if (is_blank(c.webUser)) c.webUser = IDF_DEFAULT_WEB_USER;
    if (is_blank(c.webPass)) c.webPass = IDF_DEFAULT_WEB_PASS;
    limit_utf8_bytes(c.numberBlackList, 1024);
    limit_utf8_bytes(c.forwardRules, 2048);

    for (IdfModemId sim = 1; sim <= IDF_MODEM_COUNT; ++sim) {
        auto& modem = idf_config_modem(c, sim);
    modem.kaIntervalDays = clamp_int(modem.kaIntervalDays, 1, 3650);
    if (modem.kaAction > 3) modem.kaAction = 1;
    limit_utf8_bytes(modem.kaTarget, 64);
    limit_utf8_bytes(modem.kaUrl, 256);
    if (modem.kaUrl.empty()) modem.kaUrl = IDF_KEEPALIVE_DEFAULT_URL;
    limit_utf8_bytes(modem.kaProfile, 64);

        limit_utf8_bytes(modem.apn, 96);
        limit_utf8_bytes(modem.operatorPlmn, 16);
        limit_utf8_bytes(modem.phoneNumber, 64);
        sanitize_sim_credentials(modem);
    }

    c.tzOffsetMin = clamp_int(c.tzOffsetMin, -720, 840);
    limit_utf8_bytes(c.ntpServer, 128);
    sanitize_mdns_host(c.mdnsHost);
    c.rebootHour = clamp_int(c.rebootHour, 0, 23);
    c.hbHour = clamp_int(c.hbHour, 0, 23);
    c.smsHealthHour = clamp_int(c.smsHealthHour, 0, 23);

    limit_utf8_bytes(c.apn, 96);
    limit_utf8_bytes(c.operatorPlmn, 16);
    limit_utf8_bytes(c.phoneNumber, 64);

    sanitize_sim_credentials(c);

    for (int i = 0; i < IDF_MAX_PUSH_CHANNELS; ++i) {
        IdfPushChannel& ch = c.pushChannels[i];
        ch.type = (ch.type >= 1 && ch.type <= 10) ? ch.type : 1;
        limit_utf8_bytes(ch.name, 64);
        if (ch.name.empty()) ch.name = channel_default_name(i);
        limit_utf8_bytes(ch.url, 512);
        limit_utf8_bytes(ch.key1, 256);
        limit_utf8_bytes(ch.key2, 512);
        limit_utf8_bytes(ch.customBody, 1024);
    }

    for (int i = 0; i < IDF_MAX_SCHED_TASKS; ++i) {
        IdfSchedTask& t = c.schedTasks[i];
        limit_utf8_bytes(t.name, 32);
        limit_utf8_bytes(t.profile, 64);
        t.intervalDays = clamp_int(t.intervalDays, 1, 3650);
        if (t.action > 3) t.action = 0;
        limit_utf8_bytes(t.target, 128);
        limit_utf8_bytes(t.payload, 128);
        t.startMinute = clamp_int(t.startMinute, -1, 1439);
        t.replyTimeoutSec = clamp_int(t.replyTimeoutSec, 5, 3600);
        limit_utf8_bytes(t.replySender, 128);
        limit_utf8_bytes(t.replyBody, 128);
    }
}

static bool looks_like_url(const std::string& value)
{
    return value.rfind("http://", 0) == 0 || value.rfind("https://", 0) == 0;
}

static std::string cfg_escape(const std::string& value)
{
    std::string out;
    out.reserve(value.size() + 8);
    for (char ch : value) {
        if (ch == '\\') out += "\\\\";
        else if (ch == '\n') out += "\\n";
        else if (ch == '\r') out += "\\r";
        else out += ch;
    }
    return out;
}

static std::string cfg_unescape(const std::string& value)
{
    std::string out;
    out.reserve(value.size());
    for (size_t i = 0; i < value.size(); ++i) {
        char ch = value[i];
        if (ch == '\\' && i + 1 < value.size()) {
            char next = value[i + 1];
            if (next == 'n') { out += '\n'; ++i; }
            else if (next == 'r') { out += '\r'; ++i; }
            else if (next == '\\') { out += '\\'; ++i; }
            else out += ch;
        } else {
            out += ch;
        }
    }
    return out;
}

static bool bool_from_text(const std::string& value)
{
    return value == "1" || value == "true" || value == "on" || value == "yes";
}

static bool parse_int_strict(const std::string& value, int& out)
{
    const char* start = value.c_str();
    while (isspace(static_cast<unsigned char>(*start))) ++start;
    if (*start == '\0') return false;
    errno = 0;
    char* end = nullptr;
    long parsed = strtol(start, &end, 10);
    if (end == start || errno == ERANGE || parsed < INT_MIN || parsed > INT_MAX) return false;
    while (isspace(static_cast<unsigned char>(*end))) ++end;
    if (*end != '\0') return false;
    out = static_cast<int>(parsed);
    return true;
}

static bool parse_u32_strict(const std::string& value, uint32_t& out)
{
    const char* p = value.c_str();
    while (isspace(static_cast<unsigned char>(*p))) ++p;
    if (!isdigit(static_cast<unsigned char>(*p))) return false;
    uint64_t parsed = 0;
    while (isdigit(static_cast<unsigned char>(*p))) {
        parsed = parsed * 10ULL + static_cast<unsigned>(*p - '0');
        if (parsed > 0xffffffffULL) return false;
        ++p;
    }
    while (isspace(static_cast<unsigned char>(*p))) ++p;
    if (*p != '\0') return false;
    out = static_cast<uint32_t>(parsed);
    return true;
}

static bool import_int_field(int& target, const std::string& value)
{
    int parsed = 0;
    if (!parse_int_strict(value, parsed)) return false;
    target = parsed;
    return true;
}

static bool import_u8_field(uint8_t& target, const std::string& value)
{
    int parsed = 0;
    if (!parse_int_strict(value, parsed) || parsed < 0 || parsed > 255) return false;
    target = static_cast<uint8_t>(parsed);
    return true;
}

static bool import_u32_field(uint32_t& target, const std::string& value)
{
    uint32_t parsed = 0;
    if (!parse_u32_strict(value, parsed)) return false;
    target = parsed;
    return true;
}

static void append_kv(std::string& out, const char* key, const std::string& value)
{
    out += key;
    out += "=";
    out += cfg_escape(value);
    out += "\n";
}

static void append_kv_i(std::string& out, const char* key, int value)
{
    char buf[32];
    snprintf(buf, sizeof(buf), "%d", value);
    append_kv(out, key, buf);
}

static void append_kv_u32(std::string& out, const char* key, uint32_t value)
{
    char buf[32];
    snprintf(buf, sizeof(buf), "%lu", static_cast<unsigned long>(value));
    append_kv(out, key, buf);
}

static const char* redact_secret(const std::string& value)
{
    return value.empty() ? "" : "__REDACTED__";
}

static bool is_redacted_secret(const std::string& value)
{
    return value == "__REDACTED__";
}

// POSIX ERE 不认识 Perl 风格 \d \w \s；翻译成 POSIX 字符类后再编译。
// 保存时校验(本文件)与运行时匹配(idf_push)共用，保证两边语义一致。
std::string idf_config_translate_perl_classes(const std::string& pattern)
{
    std::string out;
    out.reserve(pattern.size() + 16);
    bool in_bracket = false;
    size_t bracket_start = 0;
    for (size_t i = 0; i < pattern.size(); ++i) {
        char ch = pattern[i];
        if (ch == '[' && !in_bracket) {
            in_bracket = true;
            bracket_start = i;
            out += ch;
            continue;
        }
        if (in_bracket) {
            // 嵌套 POSIX 字符类 [:...:] / [=...=] / [....] 整体透传，避免其末尾 ']' 提前结束外层 '['
            if (ch == '[' && i + 1 < pattern.size() &&
                (pattern[i + 1] == ':' || pattern[i + 1] == '=' || pattern[i + 1] == '.')) {
                char delim = pattern[i + 1];
                size_t close = pattern.find(std::string(1, delim) + "]", i + 2);
                if (close != std::string::npos) {
                    out.append(pattern, i, close + 2 - i);
                    i = close + 1;
                    continue;
                }
            }
            // '[' 后的首字符(或 '[^' 后的首字符)为 ']' 时表示字面量 ']'，不结束字符类
            bool literal_close = (i == bracket_start + 1) ||
                                 (i == bracket_start + 2 && pattern[bracket_start + 1] == '^');
            if (ch == ']' && !literal_close) {
                in_bracket = false;
                out += ch;
                continue;
            }
        }
        if (ch != '\\' || i + 1 >= pattern.size()) { out += ch; continue; }
        char next = pattern[i + 1];
        const char* body = nullptr;
        const char* neg = nullptr;
        switch (next) {
            case 'd': body = "0-9"; break;
            case 'D': neg = "0-9"; break;
            case 'w': body = "A-Za-z0-9_"; break;
            case 'W': neg = "A-Za-z0-9_"; break;
            case 's': body = " \t\r\n\f\v"; break;
            case 'S': neg = " \t\r\n\f\v"; break;
            default: out += ch; out += next; ++i; continue;
        }
        if (in_bracket) {
            if (body) { out += body; ++i; }
            else { out += ch; out += next; ++i; }
        } else {
            out += '[';
            if (neg) { out += '^'; out += neg; }
            else out += body;
            out += ']';
            ++i;
        }
    }
    return out;
}

esp_err_t idf_config_validate_forward_rules(const std::string& rules, std::string* message)
{
    size_t pos = 0;
    int line_no = 0;
    while (pos < rules.size()) {
        size_t end = rules.find('\n', pos);
        if (end == std::string::npos) end = rules.size();
        std::string line = idf_util_trim_copy(rules.substr(pos, end - pos));
        pos = end + (end < rules.size() ? 1 : 0);
        ++line_no;
        if (line.empty()) continue;
        if (line.rfind("SIM1:", 0) == 0 || line.rfind("SIM2:", 0) == 0) line.erase(0, 5);

        size_t t1 = line.find('\t');
        size_t t2 = t1 == std::string::npos ? std::string::npos : line.find('\t', t1 + 1);
        if (t1 == std::string::npos || t2 == std::string::npos) continue;
        size_t t3 = line.find('\t', t2 + 1);
        std::string type = line.substr(0, t1);
        std::string pat = line.substr(t1 + 1, t2 - t1 - 1);
        std::string enabled = t3 == std::string::npos ? "1" : idf_util_trim_copy(line.substr(t3 + 1));
        if (enabled == "0" || pat.empty() || type == "kw") continue;
        if (type != "from" && type != "re") continue;

        std::string posix = idf_config_translate_perl_classes(pat);
        regex_t re = {};
        int rc = regcomp(&re, posix.c_str(), REG_EXTENDED | REG_ICASE | REG_NOSUB);
        if (rc != 0) {
            if (message) {
                char errbuf[96] = {};
                regerror(rc, &re, errbuf, sizeof(errbuf));
                *message = "第 " + std::to_string(line_no) + " 行正则无效: " + errbuf;
            }
            return ESP_ERR_INVALID_ARG;
        }
        regfree(&re);
    }
    if (message) message->clear();
    return ESP_OK;
}

esp_err_t idf_config_load(void)
{
    esp_err_t mutex_err = ensure_config_mutex();
    if (mutex_err != ESP_OK) return mutex_err;

    esp_err_t init = nvs_flash_init_partition("smsdata");
    if (init != ESP_OK) return init;
    nvs_handle_t meta = 0;
    bool committed = false;
    if (nvs_open_from_partition("smsdata", "dual_cfg", NVS_READONLY, &meta) == ESP_OK) {
        committed = nvs_get_u8(meta, "active", &s_config_bank) == ESP_OK && s_config_bank <= 1;
        nvs_close(meta);
    }
    if (!committed) return replace_config(IdfConfig());
    IdfConfig next;

    nvs_handle_t nvs = 0;
    esp_err_t err = nvs_open_from_partition("smsdata", s_config_bank ? "cfg1" : "cfg0", NVS_READONLY, &nvs);
    if (err != ESP_OK) return err;
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        ESP_LOGW(TAG, "NVS 配置不存在，使用默认值");
        idf_log_line("NVS 配置不存在，使用默认值");
    } else if (err != ESP_OK) {
        // 不提前返回：继续走默认值+编译期 WiFi 回退，至少保证设备能上网可救
        ESP_LOGE(TAG, "打开 NVS 配置失败: %s，使用默认值", esp_err_to_name(err));
        idf_logf("打开 NVS 配置失败: %s，使用默认值", esp_err_to_name(err));
    }

    if (err == ESP_OK) {
        // 槽位 0 沿用旧键，其余槽位用 wifiNSsid/wifiNPass(N=1..4)，旧固件配置无缝升级
        next.wifiNetworks[0].ssid = read_str(nvs, "wifiSsid", "", 32);
        next.wifiNetworks[0].pass = read_str(nvs, "wifiPass", "", 64);
        for (int i = 1; i < IDF_MAX_WIFI_NETWORKS; ++i) {
            char key[16];
            snprintf(key, sizeof(key), "wifi%dSsid", i);
            next.wifiNetworks[i].ssid = read_str(nvs, key, "", 32);
            snprintf(key, sizeof(key), "wifi%dPass", i);
            next.wifiNetworks[i].pass = read_str(nvs, key, "", 64);
        }
        next.wifiTxPowerQuarterDbm = read_u8(nvs, "wifiTxPwr", 34);
        next.smtpServer = read_str(nvs, "smtpServer", "", 128);
        next.smtpPort = read_i32(nvs, "smtpPort", 465);
        next.smtpUser = read_str(nvs, "smtpUser", "", 128);
        next.smtpPass = read_str(nvs, "smtpPass", "", 256);
        next.smtpSendTo = read_str(nvs, "smtpSendTo", "", 256);
        next.adminPhone = read_str(nvs, "adminPhone", "", 64);
        next.webUser = read_str(nvs, "webUser", IDF_DEFAULT_WEB_USER, 64);
        next.webPass = read_str(nvs, "webPass", IDF_DEFAULT_WEB_PASS, 128);
        next.numberBlackList = read_str(nvs, "numBlkList", "", 1024);
        next.forwardRules = read_str(nvs, "fwdRules", "", 2048);
        next.emailEnabled = read_bool(nvs, "emailEn", true);
        next.pushEnabled = read_bool(nvs, "pushEn", true);

        next.kaEnabled = read_bool(nvs, "kaEn", false);
        next.kaIntervalDays = read_i32(nvs, "kaDays", 175);
        next.kaAction = read_u8(nvs, "kaAct", 1);
        next.kaTarget = read_str(nvs, "kaTarget", "", 64);
        next.kaUrl = read_str(nvs, "kaUrl", IDF_KEEPALIVE_DEFAULT_URL, 256);
        next.kaProfile = read_str(nvs, "kaProfile", "", 64);
        next.kaLastTime = read_u32(nvs, "kaLast", 0);

        next.tzOffsetMin = read_i32(nvs, "tzMin", 480);
        next.ntpServer = read_str(nvs, "ntpSrv", "ntp.aliyun.com", 128);
        next.mdnsHost = read_str(nvs, "mdnsHost", "sms", 32);
        next.rebootEnabled = read_bool(nvs, "rbEn", false);
        next.rebootHour = read_i32(nvs, "rbHour", 4);
        next.hbEnabled = read_bool(nvs, "hbEn", false);
        next.hbHour = read_i32(nvs, "hbHour", 9);
        next.smsHealthEnabled = read_bool(nvs, "smsHlthEn", false);
        next.smsHealthHour = read_i32(nvs, "smsHlthHr", 10);
        next.smsHealthNotify = read_bool(nvs, "smsHlthNt", true);

        next.netLedEnabled = read_bool(nvs, "netLed", true);
        next.callNotifyEnabled = read_bool(nvs, "callNotify", true);
        next.dataEnabled = read_bool(nvs, "dataEn", false);
        next.roamingEnabled = read_bool(nvs, "roamEn", true);
        next.apn = read_str(nvs, "apn", "", 96);
        next.operatorPlmn = read_str(nvs, "opPlmn", "", 16);
        next.phoneNumber = read_str(nvs, "phoneNum", "", 64);
        for (int i = 0; i < IDF_MAX_SIM_CREDENTIALS; ++i) {
            char key[20];
            IdfSimCredential& item = next.simCredentials[i];
            snprintf(key, sizeof(key), "sim%dIccid", i); item.iccid = read_iccid(nvs, key);
            snprintf(key, sizeof(key), "sim%dPin", i); item.pin = read_sim_secret(nvs, key, 4, 8);
            snprintf(key, sizeof(key), "sim%dPuk", i); item.puk = read_sim_secret(nvs, key, 8, 8);
            snprintf(key, sizeof(key), "sim%dPinMax", i); item.pinMaxAttempts = read_u8(nvs, key, 1);
            snprintf(key, sizeof(key), "sim%dPukMax", i); item.pukMaxAttempts = read_u8(nvs, key, 1);
            snprintf(key, sizeof(key), "sim%dPinFail", i); item.pinFailedAttempts = read_u8(nvs, key, 0);
            snprintf(key, sizeof(key), "sim%dPukFail", i); item.pukFailedAttempts = read_u8(nvs, key, 0);
        }

        for (int i = 0; i < IDF_MAX_PUSH_CHANNELS; ++i) {
            char key[24];
            IdfPushChannel& ch = next.pushChannels[i];
            snprintf(key, sizeof(key), "push%den", i); ch.enabled = read_bool(nvs, key, false);
            snprintf(key, sizeof(key), "push%dtype", i); ch.type = read_u8(nvs, key, 1);
            snprintf(key, sizeof(key), "push%durl", i); ch.url = read_str(nvs, key, "", 512);
            snprintf(key, sizeof(key), "push%dname", i); ch.name = read_str(nvs, key, channel_default_name(i).c_str(), 64);
            snprintf(key, sizeof(key), "push%dk1", i); ch.key1 = read_str(nvs, key, "", 256);
            snprintf(key, sizeof(key), "push%dk2", i); ch.key2 = read_str(nvs, key, "", 512);
            snprintf(key, sizeof(key), "push%dbody", i); ch.customBody = read_str(nvs, key, "", 1024);
        }

        for (int i = 0; i < IDF_MAX_SCHED_TASKS; ++i) {
            char key[16];
            IdfSchedTask& t = next.schedTasks[i];
            snprintf(key, sizeof(key), "st%dSim", i); t.sim = read_u8(nvs, key, IDF_SIM1);
            snprintf(key, sizeof(key), "st%dEn", i); t.enabled = read_bool(nvs, key, false);
            snprintf(key, sizeof(key), "st%dName", i); t.name = read_str(nvs, key, "", 32);
            snprintf(key, sizeof(key), "st%dProf", i); t.profile = read_str(nvs, key, "", 64);
            snprintf(key, sizeof(key), "st%dBack", i); t.switchBack = read_bool(nvs, key, true);
            snprintf(key, sizeof(key), "st%dDays", i); t.intervalDays = read_i32(nvs, key, 30);
            snprintf(key, sizeof(key), "st%dAct", i); t.action = read_u8(nvs, key, 0);
            snprintf(key, sizeof(key), "st%dTgt", i); t.target = read_str(nvs, key, "", 128);
            snprintf(key, sizeof(key), "st%dPay", i); t.payload = read_str(nvs, key, "", 128);
            snprintf(key, sizeof(key), "st%dTime", i); t.startMinute = read_i32(nvs, key, -1);
            snprintf(key, sizeof(key), "st%dSys", i); t.checkSystem = read_bool(nvs, key, false);
            snprintf(key, sizeof(key), "st%dReply", i); t.checkReply = read_bool(nvs, key, false);
            snprintf(key, sizeof(key), "st%dSender", i); t.replySender = read_str(nvs, key, "", 128);
            snprintf(key, sizeof(key), "st%dBody", i); t.replyBody = read_str(nvs, key, "", 128);
            snprintf(key, sizeof(key), "st%dTimeout", i); t.replyTimeoutSec = read_i32(nvs, key, 300);
            snprintf(key, sizeof(key), "st%dLast", i); t.lastRun = read_u32(nvs, key, 0);
        }

        // 旧版(多通道之前)单通道配置一次性迁移：httpUrl/barkMode → 通道1
        if (!next.pushChannels[0].enabled && next.pushChannels[0].url.empty()) {
            std::string legacy_url = read_str(nvs, "httpUrl", "", 512);
            if (!legacy_url.empty()) {
                next.pushChannels[0].enabled = true;
                next.pushChannels[0].type = read_bool(nvs, "barkMode", false) ? 2 : 1;  // 2=Bark 1=POST JSON
                next.pushChannels[0].url = legacy_url;
                idf_log_line("已迁移旧版单通道推送配置到通道1");
            }
        }
        nvs_close(nvs);
    }

    bool has_any_wifi = false;
    for (int i = 0; i < IDF_MAX_WIFI_NETWORKS; ++i) {
        if (!is_blank(next.wifiNetworks[i].ssid)) { has_any_wifi = true; break; }
    }
    if (!has_any_wifi && WIFI_SSID[0]) {
        next.wifiNetworks[0].ssid = WIFI_SSID;
        next.wifiNetworks[0].pass = WIFI_PASS;
        next.wifiFromFallback = true;
    }
    normalize_config(next);

    std::string log_wifi = next.wifiNetworks[0].ssid;
    int log_wifi_extra = 0;
    for (int i = 1; i < IDF_MAX_WIFI_NETWORKS; ++i) {
        if (!next.wifiNetworks[i].ssid.empty()) ++log_wifi_extra;
    }
    if (log_wifi_extra > 0) {
        char extra[24];
        snprintf(extra, sizeof(extra), " (+%d组备用)", log_wifi_extra);
        log_wifi += extra;
    }
    nvs_handle_t second_nvs = 0;
    if (nvs_open_from_partition("smsdata", s_config_bank ? "modem1" : "modem0", NVS_READONLY, &second_nvs) == ESP_OK) {
        nvs_handle_t nvs = second_nvs;
        next.modem2.kaEnabled = read_bool(nvs, "kaEn", false);
        next.modem2.kaIntervalDays = read_i32(nvs, "kaDays", 175);
        next.modem2.kaAction = read_u8(nvs, "kaAct", 1);
        next.modem2.kaTarget = read_str(nvs, "kaTarget", "", 64);
        next.modem2.kaUrl = read_str(nvs, "kaUrl", IDF_KEEPALIVE_DEFAULT_URL, 256);
        next.modem2.kaProfile = read_str(nvs, "kaProfile", "", 64);
        next.modem2.kaLastTime = read_u32(nvs, "kaLast", 0);

        next.modem2.netLedEnabled = read_bool(nvs, "netLed", true);
        next.modem2.callNotifyEnabled = read_bool(nvs, "callNotify", true);
        next.modem2.dataEnabled = read_bool(nvs, "dataEn", false);
        next.modem2.roamingEnabled = read_bool(nvs, "roamEn", true);
        next.modem2.apn = read_str(nvs, "apn", "", 96);
        next.modem2.operatorPlmn = read_str(nvs, "opPlmn", "", 16);
        next.modem2.phoneNumber = read_str(nvs, "phoneNum", "", 64);
        for (int i = 0; i < IDF_MAX_SIM_CREDENTIALS; ++i) {
            char key[20];
            IdfSimCredential& item = next.modem2.simCredentials[i];
            snprintf(key, sizeof(key), "sim%dIccid", i); item.iccid = read_iccid(nvs, key);
            snprintf(key, sizeof(key), "sim%dPin", i); item.pin = read_sim_secret(nvs, key, 4, 8);
            snprintf(key, sizeof(key), "sim%dPuk", i); item.puk = read_sim_secret(nvs, key, 8, 8);
            snprintf(key, sizeof(key), "sim%dPinMax", i); item.pinMaxAttempts = read_u8(nvs, key, 1);
            snprintf(key, sizeof(key), "sim%dPukMax", i); item.pukMaxAttempts = read_u8(nvs, key, 1);
            snprintf(key, sizeof(key), "sim%dPinFail", i); item.pinFailedAttempts = read_u8(nvs, key, 0);
            snprintf(key, sizeof(key), "sim%dPukFail", i); item.pukFailedAttempts = read_u8(nvs, key, 0);
        }

        nvs_close(second_nvs);
    } else return ESP_ERR_INVALID_STATE;
    normalize_config(next);
    bool log_fallback = next.wifiFromFallback;
    std::string log_web_user = next.webUser;
    esp_err_t set_err = replace_config(next);
    if (set_err != ESP_OK) return set_err;
    ESP_LOGI(TAG, "配置已加载: wifi=%s%s, webUser=%s",
             log_wifi.empty() ? "(none)" : log_wifi.c_str(),
             log_fallback ? " (fallback)" : "",
             log_web_user.c_str());
    idf_logf("配置已加载: wifi=%s%s, webUser=%s",
             log_wifi.empty() ? "(none)" : log_wifi.c_str(),
             log_fallback ? " (fallback)" : "",
             log_web_user.c_str());
    return ESP_OK;
}

std::string idf_config_export_text(bool full_export)
{
    std::unique_ptr<IdfConfig> snapshot(new (std::nothrow) IdfConfig(config_snapshot()));
    if (!snapshot) return {};
    const IdfConfig& c = *snapshot;
    std::string out;
    out.reserve(4096);

    // 槽位 0 用旧键名导出，旧固件也能导入最近配网的网络；其余槽位用 wifiNSsid/Pass
    append_kv(out, "wifiSsid", c.wifiNetworks[0].ssid);
    append_kv(out, "wifiPass", full_export ? c.wifiNetworks[0].pass : redact_secret(c.wifiNetworks[0].pass));
    for (int i = 1; i < IDF_MAX_WIFI_NETWORKS; ++i) {
        char key[16];
        snprintf(key, sizeof(key), "wifi%dSsid", i);
        append_kv(out, key, c.wifiNetworks[i].ssid);
        snprintf(key, sizeof(key), "wifi%dPass", i);
        append_kv(out, key, full_export ? c.wifiNetworks[i].pass : redact_secret(c.wifiNetworks[i].pass));
    }
    append_kv_i(out, "wifiTxPowerQuarterDbm", c.wifiTxPowerQuarterDbm);
    append_kv(out, "smtpServer", c.smtpServer);
    append_kv_i(out, "smtpPort", c.smtpPort);
    append_kv(out, "smtpUser", c.smtpUser);
    append_kv(out, "smtpPass", full_export ? c.smtpPass : redact_secret(c.smtpPass));
    append_kv(out, "smtpSendTo", c.smtpSendTo);
    append_kv(out, "adminPhone", c.adminPhone);
    append_kv(out, "webUser", c.webUser);
    append_kv(out, "webPass", full_export ? c.webPass : redact_secret(c.webPass));
    append_kv(out, "numBlkList", c.numberBlackList);
    append_kv(out, "fwdRules", c.forwardRules);
    append_kv_i(out, "emailEnabled", c.emailEnabled ? 1 : 0);
    append_kv_i(out, "pushEnabled", c.pushEnabled ? 1 : 0);

    append_kv_i(out, "tzOffsetMin", c.tzOffsetMin);
    append_kv(out, "ntpServer", c.ntpServer);
    append_kv(out, "mdnsHost", c.mdnsHost);
    append_kv_i(out, "rebootEnabled", c.rebootEnabled ? 1 : 0);
    append_kv_i(out, "rebootHour", c.rebootHour);
    append_kv_i(out, "hbEnabled", c.hbEnabled ? 1 : 0);
    append_kv_i(out, "hbHour", c.hbHour);
    append_kv_i(out, "smsHealthEnabled", c.smsHealthEnabled ? 1 : 0);
    append_kv_i(out, "smsHealthHour", c.smsHealthHour);
    append_kv_i(out, "smsHealthNotify", c.smsHealthNotify ? 1 : 0);

    append_kv_i(out, "kaEnabled", c.kaEnabled ? 1 : 0);
    append_kv_i(out, "kaIntervalDays", c.kaIntervalDays);
    append_kv_i(out, "kaAction", c.kaAction);
    append_kv(out, "kaTarget", c.kaTarget);
    append_kv(out, "kaUrl", c.kaUrl);
    append_kv(out, "kaProfile", c.kaProfile);
    append_kv_u32(out, "kaLastTime", c.kaLastTime);

    append_kv_i(out, "netLedEnabled", c.netLedEnabled ? 1 : 0);
    append_kv_i(out, "callNotifyEnabled", c.callNotifyEnabled ? 1 : 0);
    append_kv_i(out, "dataEnabled", c.dataEnabled ? 1 : 0);
    append_kv_i(out, "roamingEnabled", c.roamingEnabled ? 1 : 0);
    append_kv(out, "apn", c.apn);
    append_kv(out, "operatorPlmn", c.operatorPlmn);
    append_kv(out, "phoneNumber", c.phoneNumber);
    for (int i = 0; i < IDF_MAX_SIM_CREDENTIALS; ++i) {
        char key[20];
        const IdfSimCredential& item = c.simCredentials[i];
        snprintf(key, sizeof(key), "sim%dIccid", i); append_kv(out, key, item.iccid);
        snprintf(key, sizeof(key), "sim%dPin", i); append_kv(out, key, full_export ? item.pin : redact_secret(item.pin));
        snprintf(key, sizeof(key), "sim%dPuk", i); append_kv(out, key, full_export ? item.puk : redact_secret(item.puk));
        snprintf(key, sizeof(key), "sim%dPinMax", i); append_kv_i(out, key, item.pinMaxAttempts);
        snprintf(key, sizeof(key), "sim%dPukMax", i); append_kv_i(out, key, item.pukMaxAttempts);
        snprintf(key, sizeof(key), "sim%dPinFail", i); append_kv_i(out, key, item.pinFailedAttempts);
        snprintf(key, sizeof(key), "sim%dPukFail", i); append_kv_i(out, key, item.pukFailedAttempts);
    }

    for (int i = 0; i < IDF_MAX_PUSH_CHANNELS; ++i) {
        char key[24];
        const IdfPushChannel& ch = c.pushChannels[i];
        snprintf(key, sizeof(key), "push%den", i);
        append_kv_i(out, key, ch.enabled ? 1 : 0);
        snprintf(key, sizeof(key), "push%dtype", i);
        append_kv_i(out, key, ch.type);
        snprintf(key, sizeof(key), "push%durl", i);
        append_kv(out, key, full_export ? ch.url : redact_secret(ch.url));
        snprintf(key, sizeof(key), "push%dname", i);
        append_kv(out, key, ch.name);
        snprintf(key, sizeof(key), "push%dk1", i);
        append_kv(out, key, full_export ? ch.key1 : redact_secret(ch.key1));
        snprintf(key, sizeof(key), "push%dk2", i);
        append_kv(out, key, full_export ? ch.key2 : redact_secret(ch.key2));
        snprintf(key, sizeof(key), "push%dbody", i);
        append_kv(out, key, full_export ? ch.customBody : redact_secret(ch.customBody));
    }

    for (int i = 0; i < IDF_MAX_SCHED_TASKS; ++i) {
        char key[24];
        const IdfSchedTask& t = c.schedTasks[i];
        snprintf(key, sizeof(key), "st%dEn", i);
        append_kv_i(out, key, t.enabled ? 1 : 0);
        snprintf(key, sizeof(key), "st%dSim", i);
        append_kv_i(out, key, t.sim);
        snprintf(key, sizeof(key), "st%dName", i);
        append_kv(out, key, t.name);
        snprintf(key, sizeof(key), "st%dProf", i);
        append_kv(out, key, t.profile);
        snprintf(key, sizeof(key), "st%dBack", i);
        append_kv_i(out, key, t.switchBack ? 1 : 0);
        snprintf(key, sizeof(key), "st%dDays", i);
        append_kv_i(out, key, t.intervalDays);
        snprintf(key, sizeof(key), "st%dAct", i);
        append_kv_i(out, key, t.action);
        snprintf(key, sizeof(key), "st%dTgt", i);
        append_kv(out, key, t.target);
        snprintf(key, sizeof(key), "st%dPay", i);
        append_kv(out, key, t.payload);
        snprintf(key, sizeof(key), "st%dTime", i);
        append_kv_i(out, key, t.startMinute);
        snprintf(key, sizeof(key), "st%dSys", i);
        append_kv_i(out, key, t.checkSystem ? 1 : 0);
        snprintf(key, sizeof(key), "st%dReply", i);
        append_kv_i(out, key, t.checkReply ? 1 : 0);
        snprintf(key, sizeof(key), "st%dSender", i);
        append_kv(out, key, t.replySender);
        snprintf(key, sizeof(key), "st%dBody", i);
        append_kv(out, key, t.replyBody);
        snprintf(key, sizeof(key), "st%dTimeout", i);
        append_kv_i(out, key, t.replyTimeoutSec);
        snprintf(key, sizeof(key), "st%dLast", i);
        append_kv_u32(out, key, t.lastRun);
    }
    std::string second;
    {
        const auto& c = snapshot->modem2;
        std::string out;
    append_kv_i(out, "kaEnabled", c.kaEnabled ? 1 : 0);
    append_kv_i(out, "kaIntervalDays", c.kaIntervalDays);
    append_kv_i(out, "kaAction", c.kaAction);
    append_kv(out, "kaTarget", c.kaTarget);
    append_kv(out, "kaUrl", c.kaUrl);
    append_kv(out, "kaProfile", c.kaProfile);
    append_kv_u32(out, "kaLastTime", c.kaLastTime);

    append_kv_i(out, "netLedEnabled", c.netLedEnabled ? 1 : 0);
    append_kv_i(out, "callNotifyEnabled", c.callNotifyEnabled ? 1 : 0);
    append_kv_i(out, "dataEnabled", c.dataEnabled ? 1 : 0);
    append_kv_i(out, "roamingEnabled", c.roamingEnabled ? 1 : 0);
    append_kv(out, "apn", c.apn);
    append_kv(out, "operatorPlmn", c.operatorPlmn);
    append_kv(out, "phoneNumber", c.phoneNumber);
    for (int i = 0; i < IDF_MAX_SIM_CREDENTIALS; ++i) {
        char key[20];
        const IdfSimCredential& item = c.simCredentials[i];
        snprintf(key, sizeof(key), "sim%dIccid", i); append_kv(out, key, item.iccid);
        snprintf(key, sizeof(key), "sim%dPin", i); append_kv(out, key, full_export ? item.pin : redact_secret(item.pin));
        snprintf(key, sizeof(key), "sim%dPuk", i); append_kv(out, key, full_export ? item.puk : redact_secret(item.puk));
        snprintf(key, sizeof(key), "sim%dPinMax", i); append_kv_i(out, key, item.pinMaxAttempts);
        snprintf(key, sizeof(key), "sim%dPukMax", i); append_kv_i(out, key, item.pukMaxAttempts);
        snprintf(key, sizeof(key), "sim%dPinFail", i); append_kv_i(out, key, item.pinFailedAttempts);
        snprintf(key, sizeof(key), "sim%dPukFail", i); append_kv_i(out, key, item.pukFailedAttempts);
    }

        size_t pos = 0;
        while (pos < out.size()) {
            size_t end = out.find('\n', pos); if (end == std::string::npos) end = out.size();
            second += "sim2." + out.substr(pos, end-pos) + "\n"; pos = end+1;
        }
    }
    out += second;
    return out;
}

static bool apply_import_key(IdfConfig& c, const std::string& input_key, const std::string& value)
{
    std::string key = input_key;
    bool second = key.rfind("sim2.", 0) == 0;
    if (second) key.erase(0, 5);
    auto& modem = idf_config_modem(c, second ? IDF_SIM2 : IDF_SIM1);
    if (second && !(key.rfind("ka", 0) == 0 || key.rfind("sim", 0) == 0 ||
        key == "netLedEnabled" || key == "callNotifyEnabled" || key == "dataEnabled" ||
        key == "roamingEnabled" || key == "apn" || key == "operatorPlmn" || key == "phoneNumber")) return false;
    if (key == "wifiSsid") { c.wifiNetworks[0].ssid = value; return true; }
    if (key == "wifiPass") {
        if (is_redacted_secret(value)) return false;
        c.wifiNetworks[0].pass = value;
        return true;
    }
    if (key.size() == 9 && key.rfind("wifi", 0) == 0 &&
        isdigit(static_cast<unsigned char>(key[4]))) {
        // wifi1Ssid / wifi1Pass … 备用槽位(脱敏导出的密码占位跳过，保留原值)
        int idx = key[4] - '0';
        if (idx < 1 || idx >= IDF_MAX_WIFI_NETWORKS) return false;
        std::string suffix = key.substr(5);
        if (suffix == "Ssid") { c.wifiNetworks[idx].ssid = value; return true; }
        if (suffix == "Pass" && !is_redacted_secret(value)) { c.wifiNetworks[idx].pass = value; return true; }
        return false;
    }
    if (key == "wifiTxPowerQuarterDbm") return import_u8_field(c.wifiTxPowerQuarterDbm, value);
    if (key == "smtpServer") { c.smtpServer = value; return true; }
    if (key == "smtpPort") return import_int_field(c.smtpPort, value);
    if (key == "smtpUser") { c.smtpUser = value; return true; }
    if (key == "smtpPass") {
        if (is_redacted_secret(value)) return false;
        c.smtpPass = value;
        return true;
    }
    if (key == "smtpSendTo") { c.smtpSendTo = value; return true; }
    if (key == "adminPhone") { c.adminPhone = value; return true; }
    if (key == "webUser") {
        if (is_blank(value)) return false;
        c.webUser = value;
        return true;
    }
    if (key == "webPass") {
        if (is_blank(value) || is_redacted_secret(value)) return false;
        c.webPass = value;
        return true;
    }
    if (key == "numBlkList" || key == "numberBlackList") { c.numberBlackList = value; return true; }
    if (key == "fwdRules" || key == "forwardRules") { c.forwardRules = value; return true; }
    if (key == "emailEnabled") { c.emailEnabled = bool_from_text(value); return true; }
    if (key == "pushEnabled") { c.pushEnabled = bool_from_text(value); return true; }
    if (key == "tzOffsetMin") return import_int_field(c.tzOffsetMin, value);
    if (key == "ntpServer") { c.ntpServer = value; return true; }
    if (key == "mdnsHost") { c.mdnsHost = value; return true; }
    if (key == "rebootEnabled") { c.rebootEnabled = bool_from_text(value); return true; }
    if (key == "rebootHour") return import_int_field(c.rebootHour, value);
    if (key == "hbEnabled") { c.hbEnabled = bool_from_text(value); return true; }
    if (key == "hbHour") return import_int_field(c.hbHour, value);
    if (key == "smsHealthEnabled") { c.smsHealthEnabled = bool_from_text(value); return true; }
    if (key == "smsHealthHour") return import_int_field(c.smsHealthHour, value);
    if (key == "smsHealthNotify") { c.smsHealthNotify = bool_from_text(value); return true; }
    if (key == "kaEnabled") { modem.kaEnabled = bool_from_text(value); return true; }
    if (key == "kaIntervalDays") return import_int_field(modem.kaIntervalDays, value);
    if (key == "kaAction") return import_u8_field(modem.kaAction, value);
    if (key == "kaTarget") { modem.kaTarget = value; return true; }
    if (key == "kaUrl") { modem.kaUrl = value.empty() ? IDF_KEEPALIVE_DEFAULT_URL : value; return true; }
    if (key == "kaProfile") { modem.kaProfile = value; return true; }
    if (key == "kaLastTime") return import_u32_field(modem.kaLastTime, value);
    if (key == "netLedEnabled") { modem.netLedEnabled = bool_from_text(value); return true; }
    if (key == "callNotifyEnabled") { modem.callNotifyEnabled = bool_from_text(value); return true; }
    if (key == "dataEnabled") { modem.dataEnabled = bool_from_text(value); return true; }
    if (key == "roamingEnabled") { modem.roamingEnabled = bool_from_text(value); return true; }
    if (key == "apn") { modem.apn = value; return true; }
    if (key == "operatorPlmn") { modem.operatorPlmn = value; return true; }
    if (key == "phoneNumber") { modem.phoneNumber = value; return true; }
    if (key.rfind("sim", 0) == 0 && key.size() > 4 && isdigit(static_cast<unsigned char>(key[3]))) {
        int idx = key[3] - '0';
        if (idx < 0 || idx >= IDF_MAX_SIM_CREDENTIALS) return false;
        std::string suffix = key.substr(4);
        IdfSimCredential& item = modem.simCredentials[idx];
        if (suffix == "Iccid") { item.iccid = value; return true; }
        if (suffix == "Pin" && !is_redacted_secret(value)) { item.pin = value; return true; }
        if (suffix == "Puk" && !is_redacted_secret(value)) { item.puk = value; return true; }
        if (suffix == "PinMax") return import_u8_field(item.pinMaxAttempts, value);
        if (suffix == "PukMax") return import_u8_field(item.pukMaxAttempts, value);
        if (suffix == "PinFail") return import_u8_field(item.pinFailedAttempts, value);
        if (suffix == "PukFail") return import_u8_field(item.pukFailedAttempts, value);
        return false;
    }
    if (key.rfind("st", 0) == 0 && key.size() > 3 && isdigit(static_cast<unsigned char>(key[2]))) {
        int idx = key[2] - '0';
        if (idx < 0 || idx >= IDF_MAX_SCHED_TASKS) return false;
        std::string suffix = key.substr(3);
        IdfSchedTask& t = c.schedTasks[idx];
        if (suffix == "En") { t.enabled = bool_from_text(value); return true; }
        if (suffix == "Sim") return import_u8_field(t.sim, value);
        if (suffix == "Name") { t.name = value; return true; }
        if (suffix == "Prof") { t.profile = value; return true; }
        if (suffix == "Back") { t.switchBack = bool_from_text(value); return true; }
        if (suffix == "Days") return import_int_field(t.intervalDays, value);
        if (suffix == "Act") return import_u8_field(t.action, value);
        if (suffix == "Tgt") { t.target = value; return true; }
        if (suffix == "Pay") { t.payload = value; return true; }
        if (suffix == "Time") return import_int_field(t.startMinute, value);
        if (suffix == "Sys") { t.checkSystem = bool_from_text(value); return true; }
        if (suffix == "Reply") { t.checkReply = bool_from_text(value); return true; }
        if (suffix == "Sender") { t.replySender = value; return true; }
        if (suffix == "Body") { t.replyBody = value; return true; }
        if (suffix == "Timeout") return import_int_field(t.replyTimeoutSec, value);
        if (suffix == "Last") return import_u32_field(t.lastRun, value);
        return false;
    }
    if (key.rfind("push", 0) == 0) {
        size_t pos = 4;
        int idx = 0;
        bool has_digit = false;
        while (pos < key.size() && isdigit(static_cast<unsigned char>(key[pos]))) {
            has_digit = true;
            if (idx >= IDF_MAX_PUSH_CHANNELS) return false;  // 提前截断，杜绝超长数字触发 int 溢出 UB
            idx = idx * 10 + (key[pos] - '0');
            ++pos;
        }
        if (!has_digit || idx < 0 || idx >= IDF_MAX_PUSH_CHANNELS) return false;
        std::string suffix = key.substr(pos);
        IdfPushChannel& ch = c.pushChannels[idx];
        if (suffix == "en") { ch.enabled = bool_from_text(value); return true; }
        if (suffix == "type") return import_u8_field(ch.type, value);
        if (suffix == "url" && !is_redacted_secret(value)) { ch.url = value; return true; }
        if (suffix == "name") { ch.name = value.empty() ? channel_default_name(idx) : value; return true; }
        if (suffix == "k1" && !is_redacted_secret(value)) { ch.key1 = value; return true; }
        if (suffix == "k2" && !is_redacted_secret(value)) { ch.key2 = value; return true; }
        if (suffix == "body" && !is_redacted_secret(value)) { ch.customBody = value; return true; }
        return false;
    }
    return false;
}

esp_err_t idf_config_import_text(const std::string& text, int* applied_count)
{
    if (text.empty() || text.size() > 32768) return ESP_ERR_INVALID_ARG;
    auto base = std::make_unique<IdfConfig>(idf_config_get());
    auto next = std::make_unique<IdfConfig>(*base);
    int applied = 0;
    size_t pos = 0;
    while (pos <= text.size()) {
        size_t end = text.find('\n', pos);
        if (end == std::string::npos) end = text.size();
        std::string line = text.substr(pos, end - pos);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        size_t eq = line.find('=');
        if (eq != std::string::npos && eq > 0) {
            std::string key = idf_util_trim_copy(line.substr(0, eq));
            std::string value = cfg_unescape(line.substr(eq + 1));
            if (!key.empty() && apply_import_key(*next, key, value)) {
                ++applied;
            }
        }
        if (end == text.size()) break;
        pos = end + 1;
    }

    // 导入较旧的备份不得回退运行进度标记(保号/定时任务上次执行时间)：
    // 否则已执行过的计费动作(短信/USSD/流量)会被判为到期而立即重复执行。
    if (next->kaLastTime < base->kaLastTime) next->kaLastTime = base->kaLastTime;
    if (next->modem2.kaLastTime < base->modem2.kaLastTime) next->modem2.kaLastTime = base->modem2.kaLastTime;
    for (int i = 0; i < IDF_MAX_SCHED_TASKS; ++i) {
        if (next->schedTasks[i].lastRun < base->schedTasks[i].lastRun) {
            next->schedTasks[i].lastRun = base->schedTasks[i].lastRun;
        }
    }

    for (const auto& task : next->schedTasks) {
        if (!idf_config_validate_sched_task(task)) return ESP_ERR_INVALID_ARG;
    }
    if (idf_config_validate_forward_rules(next->forwardRules, nullptr) != ESP_OK) return ESP_ERR_INVALID_ARG;
    next->wifiFromFallback = false;
    esp_err_t err = commit_config_update(*next, *base);
    if (err == ESP_OK && applied_count) *applied_count = applied;
    return err;
}

// 两套 NVS bank + 最后写入的单字节选择器：完整提交全局配置与两卡配置。
// 沿用上游字段键与 NVS 类型，使用现有 smsdata 分区的独立命名空间，不改变分区布局。
class ConfigTransaction {
public:
    ConfigTransaction() {
        error_ = ensure_config_mutex();
        if (error_ != ESP_OK) return;
        locked_ = xSemaphoreTake(s_persist_mutex, portMAX_DELAY) == pdTRUE;
        if (!locked_) { error_ = ESP_ERR_TIMEOUT; return; }
        desired_.reset(new (std::nothrow) IdfConfig(config_snapshot()));
        if (!desired_) error_ = ESP_ERR_NO_MEM;
    }
    ~ConfigTransaction() { if (locked_) xSemaphoreGive(s_persist_mutex); }
    ConfigTransaction(const ConfigTransaction&) = delete;
    esp_err_t error() const { return error_; }
    IdfConfig& next() { return *desired_; }
    esp_err_t commit() {
        if (error_ != ESP_OK) return error_;
        error_ = save_config_to_nvs(*desired_);
        if (error_ == ESP_OK) error_ = replace_config(*desired_);
        return error_;
    }
private:
    bool locked_ = false;
    esp_err_t error_ = ESP_OK;
    std::unique_ptr<IdfConfig> desired_;
};

esp_err_t idf_config_factory_reset(void)
{

    ConfigTransaction tx;
    if (tx.error() != ESP_OK) return tx.error();
    tx.next() = IdfConfig();
    return tx.commit();
}

esp_err_t idf_config_set_keepalive_last(IdfModemId sim, uint32_t epoch)
{
    if (!idf_modem_id_valid(sim)) return ESP_ERR_INVALID_ARG;
    ConfigTransaction tx;
    if (tx.error() != ESP_OK) return tx.error();
    idf_config_modem(tx.next(), sim).kaLastTime = epoch;
    esp_err_t err = tx.commit();
    if (err != ESP_OK) {
        // 与上游 1.1.8 一致：NVS 写失败也保留本次运行标记(仅内存)，防止每小时重复保号扣费
        xSemaphoreTake(s_config_mutex, portMAX_DELAY);
        idf_config_modem(s_config, sim).kaLastTime = epoch;
        xSemaphoreGive(s_config_mutex);
        idf_logf("SIM%u 保号执行时间保存失败，仅保留本次运行标记: %s", static_cast<unsigned>(sim), esp_err_to_name(err));
    }
    return err;
}

bool idf_config_same_sched_task(const IdfSchedTask& a, const IdfSchedTask& b)
{
    return a.sim == b.sim &&
           a.enabled == b.enabled &&
           a.name == b.name &&
           a.profile == b.profile &&
           a.switchBack == b.switchBack &&
           a.intervalDays == b.intervalDays &&
           a.action == b.action &&
           a.target == b.target &&
           a.payload == b.payload &&
           a.startMinute == b.startMinute &&
           a.checkSystem == b.checkSystem &&
           a.checkReply == b.checkReply &&
           a.replySender == b.replySender &&
           a.replyBody == b.replyBody &&
           a.replyTimeoutSec == b.replyTimeoutSec;
}

// 与上游 1.1.8 一致：定时任务执行标记写 NVS 失败时仍保留在内存，防止下个周期重复执行计费动作。
// expected 非空时只在任务定义仍未变化时保留，避免把标记写到用户刚改过的任务上。
static void keep_sched_run_marker(int index, uint32_t epoch, const IdfSchedTask* expected, esp_err_t err)
{
    xSemaphoreTake(s_config_mutex, portMAX_DELAY);
    IdfSchedTask& task = s_config.schedTasks[index];
    if (!expected || idf_config_same_sched_task(task, *expected)) task.lastRun = epoch;
    xSemaphoreGive(s_config_mutex);
    idf_logf("定时任务 %d 执行时间保存失败，仅保留本次运行标记: %s", index + 1, esp_err_to_name(err));
}

esp_err_t idf_config_set_sched_last_if(int index, uint32_t epoch, const IdfSchedTask& expected)
{
    if (index < 0 || index >= IDF_MAX_SCHED_TASKS) return ESP_ERR_INVALID_ARG;
    ConfigTransaction tx;
    if (tx.error() != ESP_OK) return tx.error();
    if (!idf_config_same_sched_task(tx.next().schedTasks[index], expected)) return ESP_ERR_INVALID_STATE;
    tx.next().schedTasks[index].lastRun = epoch;
    esp_err_t err = tx.commit();
    if (err != ESP_OK) keep_sched_run_marker(index, epoch, &expected, err);
    return err;
}

esp_err_t idf_config_set_sched_last(int index, uint32_t epoch)
{
    if (index < 0 || index >= IDF_MAX_SCHED_TASKS) return ESP_ERR_INVALID_ARG;
    ConfigTransaction tx;
    if (tx.error() != ESP_OK) return tx.error();
    tx.next().schedTasks[index].lastRun = epoch;
    esp_err_t err = tx.commit();
    if (err != ESP_OK) keep_sched_run_marker(index, epoch, nullptr, err);
    return err;
}

esp_err_t idf_config_set_net_led_enabled(IdfModemId sim, bool enabled)
{
    if (!idf_modem_id_valid(sim)) return ESP_ERR_INVALID_ARG;
    ConfigTransaction tx;
    if (tx.error() != ESP_OK) return tx.error();
    idf_config_modem(tx.next(), sim).netLedEnabled = enabled;
    return tx.commit();
}

esp_err_t idf_config_set_call_notify_enabled(IdfModemId sim, bool enabled)
{
    if (!idf_modem_id_valid(sim)) return ESP_ERR_INVALID_ARG;
    ConfigTransaction tx;
    if (tx.error() != ESP_OK) return tx.error();
    idf_config_modem(tx.next(), sim).callNotifyEnabled = enabled;
    return tx.commit();
}

// 历史 WiFi 全槽位落盘：槽位 0 写旧键(OTA 回滚兼容)，其余写 wifiNSsid/wifiNPass
static esp_err_t write_wifi_networks(nvs_handle_t nvs, const IdfWifiNetwork nets[IDF_MAX_WIFI_NETWORKS])
{
    esp_err_t err = write_str(nvs, "wifiSsid", nets[0].ssid);
    if (err == ESP_OK) err = write_str(nvs, "wifiPass", nets[0].pass);
    for (int i = 1; err == ESP_OK && i < IDF_MAX_WIFI_NETWORKS; ++i) {
        char key[16];
        snprintf(key, sizeof(key), "wifi%dSsid", i);
        err = write_str(nvs, key, nets[i].ssid);
        if (err != ESP_OK) break;
        snprintf(key, sizeof(key), "wifi%dPass", i);
        err = write_str(nvs, key, nets[i].pass);
    }
    return err;
}

static esp_err_t save_second_modem(const IdfModemConfig& c, uint8_t bank)
{
    nvs_handle_t nvs = 0;
    esp_err_t err = nvs_open_from_partition("smsdata", bank ? "modem1" : "modem0", NVS_READWRITE, &nvs);
    if (err != ESP_OK) return err;
    err = nvs_erase_all(nvs);
    if (err == ESP_OK) err = nvs_set_u8(nvs, "kaEn", c.kaEnabled ? 1 : 0);
    if (err == ESP_OK) err = nvs_set_i32(nvs, "kaDays", c.kaIntervalDays);
    if (err == ESP_OK) err = nvs_set_u8(nvs, "kaAct", c.kaAction);
    if (err == ESP_OK) err = write_str(nvs, "kaTarget", c.kaTarget);
    if (err == ESP_OK) err = write_str(nvs, "kaUrl", c.kaUrl.empty() ? IDF_KEEPALIVE_DEFAULT_URL : c.kaUrl);
    if (err == ESP_OK) err = write_str(nvs, "kaProfile", c.kaProfile);
    if (err == ESP_OK) err = nvs_set_u32(nvs, "kaLast", c.kaLastTime);

    if (err == ESP_OK) err = nvs_set_u8(nvs, "netLed", c.netLedEnabled ? 1 : 0);
    if (err == ESP_OK) err = nvs_set_u8(nvs, "callNotify", c.callNotifyEnabled ? 1 : 0);
    if (err == ESP_OK) err = nvs_set_u8(nvs, "dataEn", c.dataEnabled ? 1 : 0);
    if (err == ESP_OK) err = nvs_set_u8(nvs, "roamEn", c.roamingEnabled ? 1 : 0);
    if (err == ESP_OK) err = write_str(nvs, "apn", c.apn);
    if (err == ESP_OK) err = write_str(nvs, "opPlmn", c.operatorPlmn);
    if (err == ESP_OK) err = write_str(nvs, "phoneNum", c.phoneNumber);
    for (int i = 0; err == ESP_OK && i < IDF_MAX_SIM_CREDENTIALS; ++i) {
        char key[20];
        const IdfSimCredential& item = c.simCredentials[i];
        snprintf(key, sizeof(key), "sim%dIccid", i); err = write_str(nvs, key, item.iccid);
        snprintf(key, sizeof(key), "sim%dPin", i); if (err == ESP_OK) err = write_str(nvs, key, item.pin);
        snprintf(key, sizeof(key), "sim%dPuk", i); if (err == ESP_OK) err = write_str(nvs, key, item.puk);
        snprintf(key, sizeof(key), "sim%dPinMax", i); if (err == ESP_OK) err = nvs_set_u8(nvs, key, item.pinMaxAttempts);
        snprintf(key, sizeof(key), "sim%dPukMax", i); if (err == ESP_OK) err = nvs_set_u8(nvs, key, item.pukMaxAttempts);
        snprintf(key, sizeof(key), "sim%dPinFail", i); if (err == ESP_OK) err = nvs_set_u8(nvs, key, item.pinFailedAttempts);
        snprintf(key, sizeof(key), "sim%dPukFail", i); if (err == ESP_OK) err = nvs_set_u8(nvs, key, item.pukFailedAttempts);
    }

    if (err == ESP_OK) err = nvs_commit(nvs);
    nvs_close(nvs);
    return err;
}

static esp_err_t save_config_to_nvs(const IdfConfig& c)
{
    // Worst-case reserve for ~250 typed keys plus all variable string data, GC and metadata.
    nvs_stats_t stats = {};
    esp_err_t capacity = nvs_get_stats("smsdata", &stats);
    if (capacity != ESP_OK) return capacity;
    size_t string_bytes = c.forwardRules.size() + c.numberBlackList.size() + 8192;
    for (const auto& ch : c.pushChannels) string_bytes += ch.url.size() + ch.key1.size() + ch.key2.size() + ch.customBody.size();
    for (const auto& task : c.schedTasks) string_bytes += task.name.size() + task.profile.size() + task.target.size() + task.payload.size() + task.replySender.size() + task.replyBody.size();
    const size_t required_entries = 512 + (string_bytes + 31) / 32;
    if (stats.free_entries < required_entries) return ESP_ERR_NVS_NOT_ENOUGH_SPACE;
    const uint8_t bank = s_config_bank ^ 1;
    nvs_handle_t nvs = 0;
    esp_err_t err = nvs_open_from_partition("smsdata", bank ? "cfg1" : "cfg0", NVS_READWRITE, &nvs);
    if (err != ESP_OK) return err;

    err = nvs_erase_all(nvs);
    if (err == ESP_OK) err = write_wifi_networks(nvs, c.wifiNetworks);
    if (err == ESP_OK) err = nvs_set_u8(nvs, "wifiTxPwr", c.wifiTxPowerQuarterDbm);
    if (err == ESP_OK) err = write_str(nvs, "smtpServer", c.smtpServer);
    if (err == ESP_OK) err = nvs_set_i32(nvs, "smtpPort", c.smtpPort);
    if (err == ESP_OK) err = write_str(nvs, "smtpUser", c.smtpUser);
    if (err == ESP_OK) err = write_str(nvs, "smtpPass", c.smtpPass);
    if (err == ESP_OK) err = write_str(nvs, "smtpSendTo", c.smtpSendTo);
    if (err == ESP_OK) err = write_str(nvs, "adminPhone", c.adminPhone);
    if (err == ESP_OK) err = write_str(nvs, "webUser", c.webUser);
    if (err == ESP_OK) err = write_str(nvs, "webPass", c.webPass);
    if (err == ESP_OK) err = write_str(nvs, "numBlkList", c.numberBlackList);
    if (err == ESP_OK) err = write_str(nvs, "fwdRules", c.forwardRules);
    if (err == ESP_OK) err = nvs_set_u8(nvs, "emailEn", c.emailEnabled ? 1 : 0);
    if (err == ESP_OK) err = nvs_set_u8(nvs, "pushEn", c.pushEnabled ? 1 : 0);

    if (err == ESP_OK) err = nvs_set_u8(nvs, "kaEn", c.kaEnabled ? 1 : 0);
    if (err == ESP_OK) err = nvs_set_i32(nvs, "kaDays", c.kaIntervalDays);
    if (err == ESP_OK) err = nvs_set_u8(nvs, "kaAct", c.kaAction);
    if (err == ESP_OK) err = write_str(nvs, "kaTarget", c.kaTarget);
    if (err == ESP_OK) err = write_str(nvs, "kaUrl", c.kaUrl.empty() ? IDF_KEEPALIVE_DEFAULT_URL : c.kaUrl);
    if (err == ESP_OK) err = write_str(nvs, "kaProfile", c.kaProfile);
    if (err == ESP_OK) err = nvs_set_u32(nvs, "kaLast", c.kaLastTime);

    if (err == ESP_OK) err = nvs_set_i32(nvs, "tzMin", c.tzOffsetMin);
    if (err == ESP_OK) err = write_str(nvs, "ntpSrv", c.ntpServer);
    if (err == ESP_OK) err = write_str(nvs, "mdnsHost", c.mdnsHost);
    if (err == ESP_OK) err = nvs_set_u8(nvs, "rbEn", c.rebootEnabled ? 1 : 0);
    if (err == ESP_OK) err = nvs_set_i32(nvs, "rbHour", c.rebootHour);
    if (err == ESP_OK) err = nvs_set_u8(nvs, "hbEn", c.hbEnabled ? 1 : 0);
    if (err == ESP_OK) err = nvs_set_i32(nvs, "hbHour", c.hbHour);
    if (err == ESP_OK) err = nvs_set_u8(nvs, "smsHlthEn", c.smsHealthEnabled ? 1 : 0);
    if (err == ESP_OK) err = nvs_set_i32(nvs, "smsHlthHr", c.smsHealthHour);
    if (err == ESP_OK) err = nvs_set_u8(nvs, "smsHlthNt", c.smsHealthNotify ? 1 : 0);

    if (err == ESP_OK) err = nvs_set_u8(nvs, "netLed", c.netLedEnabled ? 1 : 0);
    if (err == ESP_OK) err = nvs_set_u8(nvs, "callNotify", c.callNotifyEnabled ? 1 : 0);
    if (err == ESP_OK) err = nvs_set_u8(nvs, "dataEn", c.dataEnabled ? 1 : 0);
    if (err == ESP_OK) err = nvs_set_u8(nvs, "roamEn", c.roamingEnabled ? 1 : 0);
    if (err == ESP_OK) err = write_str(nvs, "apn", c.apn);
    if (err == ESP_OK) err = write_str(nvs, "opPlmn", c.operatorPlmn);
    if (err == ESP_OK) err = write_str(nvs, "phoneNum", c.phoneNumber);
    for (int i = 0; err == ESP_OK && i < IDF_MAX_SIM_CREDENTIALS; ++i) {
        char key[20];
        const IdfSimCredential& item = c.simCredentials[i];
        snprintf(key, sizeof(key), "sim%dIccid", i); err = write_str(nvs, key, item.iccid);
        snprintf(key, sizeof(key), "sim%dPin", i); if (err == ESP_OK) err = write_str(nvs, key, item.pin);
        snprintf(key, sizeof(key), "sim%dPuk", i); if (err == ESP_OK) err = write_str(nvs, key, item.puk);
        snprintf(key, sizeof(key), "sim%dPinMax", i); if (err == ESP_OK) err = nvs_set_u8(nvs, key, item.pinMaxAttempts);
        snprintf(key, sizeof(key), "sim%dPukMax", i); if (err == ESP_OK) err = nvs_set_u8(nvs, key, item.pukMaxAttempts);
        snprintf(key, sizeof(key), "sim%dPinFail", i); if (err == ESP_OK) err = nvs_set_u8(nvs, key, item.pinFailedAttempts);
        snprintf(key, sizeof(key), "sim%dPukFail", i); if (err == ESP_OK) err = nvs_set_u8(nvs, key, item.pukFailedAttempts);
    }

    for (int i = 0; err == ESP_OK && i < IDF_MAX_PUSH_CHANNELS; ++i) {
        char prefix[12];
        snprintf(prefix, sizeof(prefix), "push%d", i);
        auto key = [&](const char* suffix) {
            char buf[24];
            snprintf(buf, sizeof(buf), "%s%s", prefix, suffix);
            return std::string(buf);
        };
        const IdfPushChannel& ch = c.pushChannels[i];
        if (err == ESP_OK) err = nvs_set_u8(nvs, key("en").c_str(), ch.enabled ? 1 : 0);
        if (err == ESP_OK) err = nvs_set_u8(nvs, key("type").c_str(), ch.type);
        if (err == ESP_OK) err = write_str(nvs, key("url").c_str(), ch.url);
        if (err == ESP_OK) err = write_str(nvs, key("name").c_str(), ch.name);
        if (err == ESP_OK) err = write_str(nvs, key("k1").c_str(), ch.key1);
        if (err == ESP_OK) err = write_str(nvs, key("k2").c_str(), ch.key2);
        if (err == ESP_OK) err = write_str(nvs, key("body").c_str(), ch.customBody);
    }

    for (int i = 0; err == ESP_OK && i < IDF_MAX_SCHED_TASKS; ++i) {
        auto key = [&](const char* suffix) {
            char buf[16];
            snprintf(buf, sizeof(buf), "st%d%s", i, suffix);
            return std::string(buf);
        };
        const IdfSchedTask& t = c.schedTasks[i];
        if (err == ESP_OK) err = nvs_set_u8(nvs, key("Sim").c_str(), t.sim);
        if (err == ESP_OK) err = nvs_set_u8(nvs, key("En").c_str(), t.enabled ? 1 : 0);
        if (err == ESP_OK) err = write_str(nvs, key("Name").c_str(), t.name);
        if (err == ESP_OK) err = write_str(nvs, key("Prof").c_str(), t.profile);
        if (err == ESP_OK) err = nvs_set_u8(nvs, key("Back").c_str(), t.switchBack ? 1 : 0);
        if (err == ESP_OK) err = nvs_set_i32(nvs, key("Days").c_str(), t.intervalDays);
        if (err == ESP_OK) err = nvs_set_u8(nvs, key("Act").c_str(), t.action);
        if (err == ESP_OK) err = write_str(nvs, key("Tgt").c_str(), t.target);
        if (err == ESP_OK) err = write_str(nvs, key("Pay").c_str(), t.payload);
        if (err == ESP_OK) err = nvs_set_i32(nvs, key("Time").c_str(), t.startMinute);
        if (err == ESP_OK) err = nvs_set_u8(nvs, key("Sys").c_str(), t.checkSystem ? 1 : 0);
        if (err == ESP_OK) err = nvs_set_u8(nvs, key("Reply").c_str(), t.checkReply ? 1 : 0);
        if (err == ESP_OK) err = write_str(nvs, key("Sender").c_str(), t.replySender);
        if (err == ESP_OK) err = write_str(nvs, key("Body").c_str(), t.replyBody);
        if (err == ESP_OK) err = nvs_set_i32(nvs, key("Timeout").c_str(), t.replyTimeoutSec);
        if (err == ESP_OK) err = nvs_set_u32(nvs, key("Last").c_str(), t.lastRun);
    }

    if (err == ESP_OK) err = nvs_commit(nvs);
    nvs_close(nvs);
    if (err == ESP_OK) err = save_second_modem(c.modem2, bank);
    if (err == ESP_OK) {
        nvs_handle_t meta = 0;
        err = nvs_open_from_partition("smsdata", "dual_cfg", NVS_READWRITE, &meta);
        if (err == ESP_OK) {
            err = nvs_set_u8(meta, "active", bank);
            if (err == ESP_OK) err = nvs_commit(meta);
            nvs_close(meta);
            if (err == ESP_OK) s_config_bank = bank;
        }
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "保存配置失败: %s", esp_err_to_name(err));
        idf_logf("保存配置失败: %s", esp_err_to_name(err));
    } else {
        idf_log_line("配置已保存");
    }
    return err;
}

static void merge_runtime_markers(IdfConfig& next, const IdfConfig& base)
{
    // kaLast/stXLast 是运行时进度。若本次保存没有主动改它们，就带上最新 RAM 值，
    // 避免慢速整包 NVS 保存把后台调度器刚写入的进度回滚。
    xSemaphoreTake(s_config_mutex, portMAX_DELAY);
    if (next.kaLastTime == base.kaLastTime) next.kaLastTime = s_config.kaLastTime;
    if (next.modem2.kaLastTime == base.modem2.kaLastTime) next.modem2.kaLastTime = s_config.modem2.kaLastTime;
    for (int i = 0; i < IDF_MAX_SCHED_TASKS; ++i) {
        if (next.schedTasks[i].lastRun == base.schedTasks[i].lastRun) {
            next.schedTasks[i].lastRun = s_config.schedTasks[i].lastRun;
        }
    }
    xSemaphoreGive(s_config_mutex);
}



static esp_err_t commit_config_update(IdfConfig& next, const IdfConfig& base)
{
    esp_err_t err = ensure_config_mutex();
    if (err != ESP_OK) return err;
    normalize_config(next);

    if (xSemaphoreTake(s_persist_mutex, portMAX_DELAY) != pdTRUE) return ESP_ERR_TIMEOUT;
    merge_runtime_markers(next, base);
    err = save_config_to_nvs(next);
    if (err == ESP_OK) err = replace_config(next);
    xSemaphoreGive(s_persist_mutex);
    return err;
}

esp_err_t idf_config_save_wifi(const std::string& ssid, const std::string& pass,
                               const std::string* mdns_host)
{
    if (ssid.empty() || ssid.size() > 32 || pass.size() > 64) return ESP_ERR_INVALID_ARG;
    std::string next_mdns;
    if (mdns_host) {
        next_mdns = *mdns_host;
        sanitize_mdns_host(next_mdns);
    }

    ConfigTransaction tx;
    if (tx.error() != ESP_OK) return tx.error();
    esp_err_t err = ESP_OK;

    // 上位插入历史列表：同名网络更新密码并提到槽位 0，新网络插入槽位 0 其余后移，
    // 满员时挤掉最旧一组。快照在 persist 锁内取，避免并发保存互相覆盖
    IdfWifiNetwork nets[IDF_MAX_WIFI_NETWORKS];
    xSemaphoreTake(s_config_mutex, portMAX_DELAY);
    for (int i = 0; i < IDF_MAX_WIFI_NETWORKS; ++i) nets[i] = s_config.wifiNetworks[i];
    xSemaphoreGive(s_config_mutex);

    int shift_from = IDF_MAX_WIFI_NETWORKS - 1;
    for (int i = 0; i < IDF_MAX_WIFI_NETWORKS; ++i) {
        if (nets[i].ssid == ssid) { shift_from = i; break; }
    }
    for (int i = shift_from; i > 0; --i) nets[i] = nets[i - 1];
    nets[0].ssid = ssid;
    nets[0].pass = pass;

    if (err == ESP_OK) {
        xSemaphoreTake(s_config_mutex, portMAX_DELAY);
        for (int i = 0; i < IDF_MAX_WIFI_NETWORKS; ++i) tx.next().wifiNetworks[i] = nets[i];
        tx.next().wifiFromFallback = false;
        if (mdns_host) tx.next().mdnsHost = next_mdns;
        xSemaphoreGive(s_config_mutex);
    }
    return tx.commit();
}

esp_err_t idf_config_note_wifi_connected(const std::string& ssid, const std::string& pass)
{
    if (ssid.empty() || ssid.size() > 32 || pass.size() > 64) return ESP_ERR_INVALID_ARG;
    esp_err_t err = ensure_config_mutex();
    if (err != ESP_OK) return err;

    // 列表顺序即"最近使用"序：已在首位(常驻网络重连的常态)直接返回零开销；
    // 在列表但不在首位 → 提到首位，满员时挤掉的末位自然是最久未用的一组(LRU)。
    // 只有真正换网/新网络才触发落盘，且 NVS 对值未变化的键会跳过实际写入
    int found = -1;
    xSemaphoreTake(s_config_mutex, portMAX_DELAY);
    for (int i = 0; i < IDF_MAX_WIFI_NETWORKS; ++i) {
        if (s_config.wifiNetworks[i].ssid == ssid && s_config.wifiNetworks[i].pass == pass) {
            found = i;
            break;
        }
    }
    xSemaphoreGive(s_config_mutex);
    if (found == 0) return ESP_OK;

    err = idf_config_save_wifi(ssid, pass);
    if (err == ESP_OK && found < 0) idf_logf("已连接新网络，自动加入历史 WiFi: %s", ssid.c_str());
    return err;
}

esp_err_t idf_config_save_wifi_networks(const IdfWifiNetwork nets_in[IDF_MAX_WIFI_NETWORKS],
                                         bool preserve_blank_pass, uint8_t wifi_tx_power_quarter_dbm)
{
    // 先校验整表再落盘，避免半程失败留下部分槽位
    if (!wifi_tx_power_valid(wifi_tx_power_quarter_dbm)) return ESP_ERR_INVALID_ARG;
    for (int i = 0; i < IDF_MAX_WIFI_NETWORKS; ++i) {
        if (is_blank(nets_in[i].ssid)) continue;
        if (nets_in[i].ssid.size() > 32 || nets_in[i].pass.size() > 64) return ESP_ERR_INVALID_ARG;
    }

    ConfigTransaction tx;
    if (tx.error() != ESP_OK) return tx.error();
    esp_err_t err = ESP_OK;

    // 压实：跳过空槽/同名重复；已存网络密码留空表示保持原密码(与 SMTP 密码同语义)，
    // 新网络密码留空则按开放网络保存
    IdfWifiNetwork nets[IDF_MAX_WIFI_NETWORKS];
    int w = 0;
    xSemaphoreTake(s_config_mutex, portMAX_DELAY);
    for (int i = 0; i < IDF_MAX_WIFI_NETWORKS; ++i) {
        if (is_blank(nets_in[i].ssid)) continue;
        bool dup = false;
        for (int j = 0; j < w; ++j) {
            if (nets[j].ssid == nets_in[i].ssid) { dup = true; break; }
        }
        if (dup) continue;
        nets[w] = nets_in[i];
        if (preserve_blank_pass && nets[w].pass.empty()) {
            for (int j = 0; j < IDF_MAX_WIFI_NETWORKS; ++j) {
                if (s_config.wifiNetworks[j].ssid == nets[w].ssid) {
                    nets[w].pass = s_config.wifiNetworks[j].pass;
                    break;
                }
            }
        }
        ++w;
    }
    xSemaphoreGive(s_config_mutex);

    if (err == ESP_OK) {
        xSemaphoreTake(s_config_mutex, portMAX_DELAY);
        for (int i = 0; i < IDF_MAX_WIFI_NETWORKS; ++i) tx.next().wifiNetworks[i] = nets[i];
        if (w > 0) tx.next().wifiFromFallback = false;
        tx.next().wifiTxPowerQuarterDbm = wifi_tx_power_quarter_dbm;
        xSemaphoreGive(s_config_mutex);
        if (w == 0) idf_log_line("WiFi 列表已清空，重启后将进入配网热点");
    }
    return tx.commit();
}

esp_err_t idf_config_save_account(const std::string& user, const std::string& pass)
{
    std::string next_user = user;
    std::string next_pass = pass;
    limit_utf8_bytes(next_user, 64);
    limit_utf8_bytes(next_pass, 128);

    // 先取得持久化事务再回填空白字段：与上游 1.1.8 一致，避免锁外读到被并发保存覆盖的旧值
    ConfigTransaction tx;
    if (tx.error() != ESP_OK) return tx.error();
    if (is_blank(next_user)) next_user = tx.next().webUser;
    if (is_blank(next_pass)) next_pass = tx.next().webPass;
    if (is_blank(next_user)) next_user = IDF_DEFAULT_WEB_USER;
    if (is_blank(next_pass)) next_pass = IDF_DEFAULT_WEB_PASS;
    tx.next().webUser = next_user;
    tx.next().webPass = next_pass;
    return tx.commit();
}

esp_err_t idf_config_save_time(int tz_offset_min, const std::string& ntp_server)
{
    int next_tz = clamp_int(tz_offset_min, -720, 840);
    std::string next_ntp = ntp_server;
    limit_utf8_bytes(next_ntp, 128);

    ConfigTransaction tx;
    if (tx.error() != ESP_OK) return tx.error();
    esp_err_t err = ESP_OK;
    if (err == ESP_OK) {
        xSemaphoreTake(s_config_mutex, portMAX_DELAY);
        tx.next().tzOffsetMin = next_tz;
        tx.next().ntpServer = next_ntp;
        xSemaphoreGive(s_config_mutex);
    }
    return tx.commit();
}

esp_err_t idf_config_save_mdns_host(const std::string& host)
{
    std::string next_host = host;
    sanitize_mdns_host(next_host);

    ConfigTransaction tx;
    if (tx.error() != ESP_OK) return tx.error();
    esp_err_t err = ESP_OK;
    if (err == ESP_OK) {
        xSemaphoreTake(s_config_mutex, portMAX_DELAY);
        tx.next().mdnsHost = next_host;
        xSemaphoreGive(s_config_mutex);
        idf_logf("mDNS 主机名已保存: http://%s.local", next_host.c_str());
    }
    return tx.commit();
}

esp_err_t idf_config_save_email(bool enabled, const std::string& server, int port,
                                const std::string& user, const std::string& pass,
                                const std::string& send_to, bool preserve_blank_pass)
{
    std::string next_server = idf_util_trim_copy(server);
    std::string next_user = user;
    std::string next_pass = pass;
    std::string next_send_to = send_to;
    int next_port = (port > 0 && port <= 65535) ? port : 465;
    limit_utf8_bytes(next_server, 128);
    limit_utf8_bytes(next_user, 128);
    limit_utf8_bytes(next_pass, 256);
    limit_utf8_bytes(next_send_to, 256);

    // 先取得持久化事务再回填空白密码：与上游 1.1.8 一致，避免锁外读到旧值
    ConfigTransaction tx;
    if (tx.error() != ESP_OK) return tx.error();
    if (preserve_blank_pass && is_blank(next_pass)) next_pass = tx.next().smtpPass;
    tx.next().smtpServer = next_server;
    tx.next().smtpPort = next_port;
    tx.next().smtpUser = next_user;
    tx.next().smtpPass = next_pass;
    tx.next().smtpSendTo = next_send_to;
    tx.next().emailEnabled = enabled;
    return tx.commit();
}

static void normalize_push_channel_for_save(IdfPushChannel& ch, int index)
{
    ch.type = (ch.type >= 1 && ch.type <= 10) ? ch.type : 1;
    ch.url = idf_util_trim_copy(ch.url);
    ch.name = idf_util_trim_copy(ch.name);
    ch.key1 = idf_util_trim_copy(ch.key1);
    ch.key2 = idf_util_trim_copy(ch.key2);
    if (ch.name.empty()) ch.name = channel_default_name(index);
    if ((ch.type == 2 || ch.type == 6) && ch.key1.empty() && !ch.url.empty() && !looks_like_url(ch.url)) {
        ch.key1 = ch.url;
        ch.url.clear();
    }
    limit_utf8_bytes(ch.name, 64);
    limit_utf8_bytes(ch.url, 512);
    limit_utf8_bytes(ch.key1, 256);
    limit_utf8_bytes(ch.key2, 512);
    limit_utf8_bytes(ch.customBody, 1024);
}

esp_err_t idf_config_save_push(bool enabled, const IdfPushChannel channels[IDF_MAX_PUSH_CHANNELS])
{
    IdfPushChannel next[IDF_MAX_PUSH_CHANNELS];
    for (int i = 0; i < IDF_MAX_PUSH_CHANNELS; ++i) {
        next[i] = channels[i];
        normalize_push_channel_for_save(next[i], i);
    }

    ConfigTransaction tx;
    if (tx.error() != ESP_OK) return tx.error();
    esp_err_t err = ESP_OK;
    if (err == ESP_OK) {
        xSemaphoreTake(s_config_mutex, portMAX_DELAY);
        tx.next().pushEnabled = enabled;
        for (int i = 0; i < IDF_MAX_PUSH_CHANNELS; ++i) tx.next().pushChannels[i] = next[i];
        xSemaphoreGive(s_config_mutex);
    }
    return tx.commit();
}

esp_err_t idf_config_save_filter(const std::string& admin_phone, const std::string& number_blacklist)
{
    std::string next_admin = admin_phone;
    std::string next_blacklist = number_blacklist;
    limit_utf8_bytes(next_admin, 64);
    limit_utf8_bytes(next_blacklist, 1024);

    ConfigTransaction tx;
    if (tx.error() != ESP_OK) return tx.error();
    esp_err_t err = ESP_OK;
    if (err == ESP_OK) {
        xSemaphoreTake(s_config_mutex, portMAX_DELAY);
        tx.next().adminPhone = next_admin;
        tx.next().numberBlackList = next_blacklist;
        xSemaphoreGive(s_config_mutex);
    }
    return tx.commit();
}

esp_err_t idf_config_save_forward_rules(const std::string& rules)
{
    std::string next_rules = rules;
    limit_utf8_bytes(next_rules, 2048);
    esp_err_t valid = idf_config_validate_forward_rules(next_rules, nullptr);
    if (valid != ESP_OK) return valid;

    ConfigTransaction tx;
    if (tx.error() != ESP_OK) return tx.error();
    esp_err_t err = ESP_OK;
    if (err == ESP_OK) {
        xSemaphoreTake(s_config_mutex, portMAX_DELAY);
        tx.next().forwardRules = next_rules;
        xSemaphoreGive(s_config_mutex);
    }
    return tx.commit();
}

esp_err_t idf_config_save_keepalive(IdfModemId sim, bool enabled, int interval_days, uint8_t action,
                                    const std::string& target, const std::string& url,
                                    const std::string& profile)
{
    if (!idf_modem_id_valid(sim)) return ESP_ERR_INVALID_ARG;
    esp_err_t mutex_err = ensure_config_mutex();
    if (mutex_err != ESP_OK) return mutex_err;

    int next_days = interval_days;
    uint8_t next_action = action;
    if (next_days < 1 || next_days > 3650 || next_action > 3) {
        xSemaphoreTake(s_config_mutex, portMAX_DELAY);
        if (next_days < 1 || next_days > 3650) next_days = idf_config_modem(s_config, sim).kaIntervalDays;
        if (next_action > 3) next_action = idf_config_modem(s_config, sim).kaAction <= 3 ? idf_config_modem(s_config, sim).kaAction : 1;
        xSemaphoreGive(s_config_mutex);
    }

    std::string next_target = target;
    std::string next_url = url.empty() ? std::string(IDF_KEEPALIVE_DEFAULT_URL) : url;
    std::string next_profile = idf_util_trim_copy(profile);
    limit_utf8_bytes(next_target, 64);
    limit_utf8_bytes(next_url, 256);
    limit_utf8_bytes(next_profile, 64);

    ConfigTransaction tx;
    if (tx.error() != ESP_OK) return tx.error();
    esp_err_t err = ESP_OK;
    if (err == ESP_OK) {
        xSemaphoreTake(s_config_mutex, portMAX_DELAY);
        idf_config_modem(tx.next(), sim).kaEnabled = enabled;
        idf_config_modem(tx.next(), sim).kaIntervalDays = next_days;
        idf_config_modem(tx.next(), sim).kaAction = next_action;
        idf_config_modem(tx.next(), sim).kaTarget = next_target;
        idf_config_modem(tx.next(), sim).kaUrl = next_url;
        idf_config_modem(tx.next(), sim).kaProfile = next_profile;
        xSemaphoreGive(s_config_mutex);
    }
    return tx.commit();
}

esp_err_t idf_config_save_system_schedule(bool reboot_enabled, int reboot_hour,
                                          bool hb_enabled, int hb_hour,
                                          bool sms_health_enabled, int sms_health_hour,
                                          bool sms_health_notify)
{
    int next_reboot_hour = clamp_int(reboot_hour, 0, 23);
    int next_hb_hour = clamp_int(hb_hour, 0, 23);
    int next_sms_health_hour = clamp_int(sms_health_hour, 0, 23);

    ConfigTransaction tx;
    if (tx.error() != ESP_OK) return tx.error();
    esp_err_t err = ESP_OK;
    if (err == ESP_OK) {
        xSemaphoreTake(s_config_mutex, portMAX_DELAY);
        tx.next().rebootEnabled = reboot_enabled;
        tx.next().rebootHour = next_reboot_hour;
        tx.next().hbEnabled = hb_enabled;
        tx.next().hbHour = next_hb_hour;
        tx.next().smsHealthEnabled = sms_health_enabled;
        tx.next().smsHealthHour = next_sms_health_hour;
        tx.next().smsHealthNotify = sms_health_notify;
        xSemaphoreGive(s_config_mutex);
    }
    return tx.commit();
}

bool idf_config_validate_sched_task(const IdfSchedTask& t, std::string* message)
{
    if (!idf_modem_id_valid(t.sim)) return false;
    auto fail = [&](const char* text) { if (message) *message = text; return false; };
    if (t.startMinute < -1 || t.startMinute > 1439) return fail("任务发送时刻无效");
    if (t.replyTimeoutSec < 5 || t.replyTimeoutSec > 3600) return fail("回复超时应为 5–3600 秒");
    if (t.replySender.size() > 128 || t.replyBody.size() > 128) return fail("回复正则最长 128 字节");
    if (t.checkReply && t.action != 2) return fail("回复检测仅支持发送短信任务");
    if (t.checkReply && t.replySender.empty() && t.replyBody.empty()) return fail("至少填写一个回复正则");
    if (!t.checkReply) return true;
    for (const auto* pattern : {&t.replySender, &t.replyBody}) {
        if (pattern->empty()) continue;
        regex_t compiled;
        std::string translated = idf_config_translate_perl_classes(*pattern);
        if (regcomp(&compiled, translated.c_str(), REG_EXTENDED | REG_NOSUB) != 0)
            return fail("回复正则格式无效（使用 POSIX 扩展语法）");
        regfree(&compiled);
    }
    return true;
}

esp_err_t idf_config_save_sched_tasks(const IdfSchedTask tasks[IDF_MAX_SCHED_TASKS])
{
    esp_err_t mutex_err = ensure_config_mutex();
    if (mutex_err != ESP_OK) return mutex_err;

    for (int i = 0; i < IDF_MAX_SCHED_TASKS; ++i) {
        if (!idf_config_validate_sched_task(tasks[i])) return ESP_ERR_INVALID_ARG;
    }
    IdfSchedTask next[IDF_MAX_SCHED_TASKS];
    uint32_t now = static_cast<uint32_t>(time(nullptr));
    for (int i = 0; i < IDF_MAX_SCHED_TASKS; ++i) {
        next[i] = tasks[i];
        limit_utf8_bytes(next[i].name, 32);
        limit_utf8_bytes(next[i].profile, 64);
        next[i].intervalDays = clamp_int(next[i].intervalDays, 1, 3650);
        if (next[i].action > 3) next[i].action = 0;
        limit_utf8_bytes(next[i].target, 128);
        limit_utf8_bytes(next[i].payload, 128);
    }

    ConfigTransaction tx;
    if (tx.error() != ESP_OK) return tx.error();
    // 运行进度(lastRun)必须在持久化锁内从事务快照读取：若在锁外先读，任务执行线程
    // 恰好在两者之间写入的“本次已尝试”标记会被这里的旧值覆盖，导致计费动作重复执行。
    for (int i = 0; i < IDF_MAX_SCHED_TASKS; ++i) {
        const IdfSchedTask& current = tx.next().schedTasks[i];
        next[i].lastRun = current.lastRun;
        if (next[i].enabled && !current.enabled && next[i].lastRun == 0 && now >= 1700000000u) {
            next[i].lastRun = now;
        }
        tx.next().schedTasks[i] = next[i];
    }
    return tx.commit();
}

esp_err_t idf_config_save_sim(IdfModemId sim, bool data_enabled, bool roaming_enabled, const std::string& apn,
                              const std::string& operator_plmn, const std::string& phone_number,
                              const IdfSimCredential credentials[IDF_MAX_SIM_CREDENTIALS])
{
    if (!idf_modem_id_valid(sim)) return ESP_ERR_INVALID_ARG;
    std::string next_apn = apn;
    std::string next_operator = operator_plmn;
    std::string next_phone = phone_number;
    limit_utf8_bytes(next_apn, 96);
    limit_utf8_bytes(next_operator, 16);
    limit_utf8_bytes(next_phone, 64);
    IdfSimCredential next_credentials[IDF_MAX_SIM_CREDENTIALS];
    for (int i = 0; i < IDF_MAX_SIM_CREDENTIALS; ++i) {
        next_credentials[i] = credentials[i];
        if (next_credentials[i].iccid.empty()) {
            next_credentials[i] = IdfSimCredential();
            continue;
        }
        next_credentials[i].iccid = idf_normalize_iccid(next_credentials[i].iccid);
        if (next_credentials[i].iccid.empty() ||
            (!next_credentials[i].pin.empty() && !digits_only(next_credentials[i].pin, 4, 8)) ||
            (!next_credentials[i].puk.empty() && !digits_only(next_credentials[i].puk, 8, 8))) {
            return ESP_ERR_INVALID_ARG;
        }
        next_credentials[i].pinMaxAttempts = static_cast<uint8_t>(clamp_int(next_credentials[i].pinMaxAttempts, 1, 2));
        next_credentials[i].pukMaxAttempts = static_cast<uint8_t>(clamp_int(next_credentials[i].pukMaxAttempts, 1, 5));
        for (int j = 0; j < i; ++j) {
            if (next_credentials[j].iccid == next_credentials[i].iccid) return ESP_ERR_INVALID_ARG;
        }
    }

    ConfigTransaction tx;
    if (tx.error() != ESP_OK) return tx.error();
    esp_err_t err = ESP_OK;
    IdfSimSettingsView current = idf_config_get_sim_settings_view(sim);
    for (int i = 0; i < IDF_MAX_SIM_CREDENTIALS; ++i) {
        if (next_credentials[i].iccid.empty()) continue;
        bool reset_pin = next_credentials[i].pinFailedAttempts == UINT8_MAX;
        bool reset_puk = next_credentials[i].pukFailedAttempts == UINT8_MAX;
        next_credentials[i].pinFailedAttempts = 0;
        next_credentials[i].pukFailedAttempts = 0;
        for (const auto& old : current.credentials) {
            if (old.iccid != next_credentials[i].iccid) continue;
            if (next_credentials[i].pin.empty()) next_credentials[i].pin = old.pin;
            if (next_credentials[i].puk.empty()) next_credentials[i].puk = old.puk;
            if (!reset_pin && next_credentials[i].pin == old.pin) next_credentials[i].pinFailedAttempts = old.pinFailedAttempts;
            if (!reset_puk && next_credentials[i].puk == old.puk) next_credentials[i].pukFailedAttempts = old.pukFailedAttempts;
            break;
        }
        next_credentials[i].pinFailedAttempts = std::min(next_credentials[i].pinFailedAttempts,
                                                          next_credentials[i].pinMaxAttempts);
        next_credentials[i].pukFailedAttempts = std::min(next_credentials[i].pukFailedAttempts,
                                                          next_credentials[i].pukMaxAttempts);
    }

    if (err == ESP_OK) {
        xSemaphoreTake(s_config_mutex, portMAX_DELAY);
        idf_config_modem(tx.next(), sim).dataEnabled = data_enabled;
        idf_config_modem(tx.next(), sim).roamingEnabled = roaming_enabled;
        idf_config_modem(tx.next(), sim).apn = next_apn;
        idf_config_modem(tx.next(), sim).operatorPlmn = next_operator;
        idf_config_modem(tx.next(), sim).phoneNumber = next_phone;
        for (int i = 0; i < IDF_MAX_SIM_CREDENTIALS; ++i) idf_config_modem(tx.next(), sim).simCredentials[i] = next_credentials[i];
        xSemaphoreGive(s_config_mutex);
    }
    return tx.commit();
}

esp_err_t idf_config_record_sim_unlock_result(IdfModemId sim, const std::string& iccid, bool puk, bool success)
{
    if (!idf_modem_id_valid(sim)) return ESP_ERR_INVALID_ARG;
    const std::string key = idf_normalize_iccid(iccid);
    if (key.empty()) return ESP_ERR_INVALID_ARG;
    ConfigTransaction tx;
    if (tx.error() != ESP_OK) return tx.error();
    for (auto& item : idf_config_modem(tx.next(), sim).simCredentials) {
        if (item.iccid != key) continue;
        uint8_t& count = puk ? item.pukFailedAttempts : item.pinFailedAttempts;
        count = success ? 0 : std::min<int>(count + 1, puk ? item.pukMaxAttempts : item.pinMaxAttempts);
        return tx.commit();
    }
    return ESP_ERR_NOT_FOUND;
}

IdfConfig idf_config_get(void)
{
    return config_snapshot();
}

static bool email_configured_locked()
{
    return !s_config.smtpServer.empty() && !s_config.smtpUser.empty() &&
           !s_config.smtpPass.empty() && !s_config.smtpSendTo.empty();
}

static int enabled_push_count_locked()
{
    int count = 0;
    for (const auto& ch : s_config.pushChannels) {
        if (ch.enabled) ++count;
    }
    return count;
}

IdfConfigStatusView idf_config_get_status_view(IdfModemId sim)
{
    if (!idf_modem_id_valid(sim)) return IdfConfigStatusView{};
    IdfConfigStatusView view;
    if (ensure_config_mutex() != ESP_OK) return view;
    xSemaphoreTake(s_config_mutex, portMAX_DELAY);
    view.tzOffsetMin = s_config.tzOffsetMin;
    view.dataEnabled = idf_config_modem(s_config, sim).dataEnabled;
    view.emailEnabled = s_config.emailEnabled;
    view.pushEnabled = s_config.pushEnabled;
    view.adminPhone = s_config.adminPhone;
    view.phoneNumber = idf_config_modem(s_config, sim).phoneNumber;
    view.apn = idf_config_modem(s_config, sim).apn;
    // 一次持锁取齐 /status 所需派生值：既省两次锁往返，也保证同一快照内自洽
    view.emailConfigured = email_configured_locked();
    view.pushEnabledCount = enabled_push_count_locked();
    xSemaphoreGive(s_config_mutex);
    return view;
}

IdfConfigWebView idf_config_get_web_view(IdfModemId sim)
{
    if (!idf_modem_id_valid(sim)) return IdfConfigWebView{};
    IdfConfigWebView view;
    if (ensure_config_mutex() != ESP_OK) return view;
    xSemaphoreTake(s_config_mutex, portMAX_DELAY);
    view.webUser = s_config.webUser;
    view.webPass = s_config.webPass;
    view.smtpServer = s_config.smtpServer;
    view.smtpPort = s_config.smtpPort;
    view.smtpUser = s_config.smtpUser;
    view.smtpPass = s_config.smtpPass;
    view.smtpSendTo = s_config.smtpSendTo;
    view.adminPhone = s_config.adminPhone;
    view.numberBlackList = s_config.numberBlackList;
    view.forwardRules = s_config.forwardRules;
    view.emailEnabled = s_config.emailEnabled;
    view.pushEnabled = s_config.pushEnabled;
    view.ntpServer = s_config.ntpServer;
    view.mdnsHost = s_config.mdnsHost;
    view.tzOffsetMin = s_config.tzOffsetMin;
    view.rebootEnabled = s_config.rebootEnabled;
    view.rebootHour = s_config.rebootHour;
    view.hbEnabled = s_config.hbEnabled;
    view.hbHour = s_config.hbHour;
    view.smsHealthEnabled = s_config.smsHealthEnabled;
    view.smsHealthHour = s_config.smsHealthHour;
    view.smsHealthNotify = s_config.smsHealthNotify;
    view.dataEnabled = idf_config_modem(s_config, sim).dataEnabled;
    view.roamingEnabled = idf_config_modem(s_config, sim).roamingEnabled;
    view.apn = idf_config_modem(s_config, sim).apn;
    view.phoneNumber = idf_config_modem(s_config, sim).phoneNumber;
    view.operatorPlmn = idf_config_modem(s_config, sim).operatorPlmn;
    view.kaProfile = idf_config_modem(s_config, sim).kaProfile;
    view.netLedEnabled = idf_config_modem(s_config, sim).netLedEnabled;
    view.callNotifyEnabled = idf_config_modem(s_config, sim).callNotifyEnabled;
    view.wifiTxPowerQuarterDbm = s_config.wifiTxPowerQuarterDbm;
    for (int i = 0; i < IDF_MAX_WIFI_NETWORKS; ++i) {
        view.wifiNetworks[i].ssid = s_config.wifiNetworks[i].ssid;
        view.wifiNetworks[i].passSet = !s_config.wifiNetworks[i].pass.empty();
    }
    for (int i = 0; i < IDF_MAX_SIM_CREDENTIALS; ++i) {
        const IdfSimCredential& item = idf_config_modem(s_config, sim).simCredentials[i];
        view.simCredentials[i].iccid = item.iccid;
        view.simCredentials[i].pinSet = !item.pin.empty();
        view.simCredentials[i].pukSet = !item.puk.empty();
        view.simCredentials[i].pinMaxAttempts = item.pinMaxAttempts;
        view.simCredentials[i].pukMaxAttempts = item.pukMaxAttempts;
        view.simCredentials[i].pinFailedAttempts = item.pinFailedAttempts;
        view.simCredentials[i].pukFailedAttempts = item.pukFailedAttempts;
    }
    view.emailConfigured = email_configured_locked();
    for (int i = 0; i < IDF_MAX_PUSH_CHANNELS; ++i) {
        view.pushChannels[i] = s_config.pushChannels[i];
    }
    view.pushEnabledCount = enabled_push_count_locked();
    xSemaphoreGive(s_config_mutex);
    return view;
}

IdfKeepaliveRunView idf_config_get_keepalive_run_view(IdfModemId sim)
{
    if (!idf_modem_id_valid(sim)) return IdfKeepaliveRunView{};
    IdfKeepaliveRunView view;
    if (ensure_config_mutex() != ESP_OK) return view;
    xSemaphoreTake(s_config_mutex, portMAX_DELAY);
    view.kaEnabled = idf_config_modem(s_config, sim).kaEnabled;
    view.kaIntervalDays = idf_config_modem(s_config, sim).kaIntervalDays;
    view.kaAction = idf_config_modem(s_config, sim).kaAction;
    view.kaTarget = idf_config_modem(s_config, sim).kaTarget;
    view.kaUrl = idf_config_modem(s_config, sim).kaUrl;
    view.kaProfile = idf_config_modem(s_config, sim).kaProfile;
    view.kaLastTime = idf_config_modem(s_config, sim).kaLastTime;
    view.tzOffsetMin = s_config.tzOffsetMin;
    view.emailEnabled = s_config.emailEnabled;
    view.dataEnabled = idf_config_modem(s_config, sim).dataEnabled;
    view.apn = idf_config_modem(s_config, sim).apn;
    xSemaphoreGive(s_config_mutex);
    return view;
}

IdfSchedRunView idf_config_get_sched_run_view(IdfModemId sim, int index)
{
    IdfSchedRunView view;
    if (!idf_modem_id_valid(sim)) return view;
    if (index < 0 || index >= IDF_MAX_SCHED_TASKS) return view;
    if (ensure_config_mutex() != ESP_OK) return view;
    xSemaphoreTake(s_config_mutex, portMAX_DELAY);
    view.valid = s_config.schedTasks[index].sim == sim;
    view.task = s_config.schedTasks[index];
    view.kaUrl = idf_config_modem(s_config, sim).kaUrl;
    view.tzOffsetMin = s_config.tzOffsetMin;
    view.emailEnabled = s_config.emailEnabled;
    view.emailConfigured = email_configured_locked();
    view.dataEnabled = idf_config_modem(s_config, sim).dataEnabled;
    view.apn = idf_config_modem(s_config, sim).apn;
    xSemaphoreGive(s_config_mutex);
    return view;
}

IdfSimSettingsView idf_config_get_sim_settings_view(IdfModemId sim)
{
    if (!idf_modem_id_valid(sim)) return IdfSimSettingsView{};
    IdfSimSettingsView view;
    if (ensure_config_mutex() != ESP_OK) return view;
    xSemaphoreTake(s_config_mutex, portMAX_DELAY);
    view.dataEnabled = idf_config_modem(s_config, sim).dataEnabled;
    view.roamingEnabled = idf_config_modem(s_config, sim).roamingEnabled;
    view.apn = idf_config_modem(s_config, sim).apn;
    view.operatorPlmn = idf_config_modem(s_config, sim).operatorPlmn;
    for (int i = 0; i < IDF_MAX_SIM_CREDENTIALS; ++i) view.credentials[i] = idf_config_modem(s_config, sim).simCredentials[i];
    xSemaphoreGive(s_config_mutex);
    return view;
}

IdfSimUnlockView idf_config_get_sim_unlock_view(IdfModemId sim, const std::string& iccid)
{
    if (!idf_modem_id_valid(sim)) return IdfSimUnlockView{};
    IdfSimUnlockView view;
    const std::string key_iccid = idf_normalize_iccid(iccid);
    if (key_iccid.empty()) return view;
    if (ensure_config_mutex() != ESP_OK) return view;
    xSemaphoreTake(s_config_mutex, portMAX_DELAY);
    for (const auto& item : idf_config_modem(s_config, sim).simCredentials) {
        if (item.iccid == key_iccid) {
            view.found = true;
            view.credential = item;
            break;
        }
    }
    xSemaphoreGive(s_config_mutex);
    return view;
}

IdfSmsProcessView idf_config_get_sms_process_view(void)
{
    IdfSmsProcessView view;
    if (ensure_config_mutex() != ESP_OK) return view;
    xSemaphoreTake(s_config_mutex, portMAX_DELAY);
    view.adminPhone = s_config.adminPhone;
    view.numberBlackList = s_config.numberBlackList;
    view.tzOffsetMin = s_config.tzOffsetMin;
    xSemaphoreGive(s_config_mutex);
    return view;
}

IdfPushForwardView idf_config_get_push_forward_view(void)
{
    IdfPushForwardView view;
    if (ensure_config_mutex() != ESP_OK) return view;
    xSemaphoreTake(s_config_mutex, portMAX_DELAY);
    view.forwardRules = s_config.forwardRules;
    view.pushEnabled = s_config.pushEnabled;
    view.emailEnabled = s_config.emailEnabled;
    view.emailConfigured = email_configured_locked();
    for (int i = 0; i < IDF_MAX_PUSH_CHANNELS; ++i) view.pushChannels[i] = s_config.pushChannels[i];
    xSemaphoreGive(s_config_mutex);
    return view;
}

IdfPushNotifyView idf_config_get_push_notify_view(void)
{
    IdfPushNotifyView view;
    if (ensure_config_mutex() != ESP_OK) return view;
    xSemaphoreTake(s_config_mutex, portMAX_DELAY);
    view.pushEnabled = s_config.pushEnabled;
    view.tzOffsetMin = s_config.tzOffsetMin;
    for (int i = 0; i < IDF_MAX_PUSH_CHANNELS; ++i) view.pushChannels[i] = s_config.pushChannels[i];
    xSemaphoreGive(s_config_mutex);
    return view;
}

IdfEmailSettingsView idf_config_get_email_settings_view(void)
{
    IdfEmailSettingsView view;
    if (ensure_config_mutex() != ESP_OK) return view;
    xSemaphoreTake(s_config_mutex, portMAX_DELAY);
    view.emailEnabled = s_config.emailEnabled;
    view.emailConfigured = email_configured_locked();
    view.smtpServer = s_config.smtpServer;
    view.smtpPort = s_config.smtpPort;
    view.smtpUser = s_config.smtpUser;
    view.smtpPass = s_config.smtpPass;
    view.smtpSendTo = s_config.smtpSendTo;
    xSemaphoreGive(s_config_mutex);
    return view;
}

IdfSchedulerView idf_config_get_scheduler_view(IdfModemId sim)
{
    IdfSchedulerView view;
    if (!idf_modem_id_valid(sim)) return view;
    if (ensure_config_mutex() != ESP_OK) return view;
    xSemaphoreTake(s_config_mutex, portMAX_DELAY);
    view.kaEnabled = idf_config_modem(s_config, sim).kaEnabled;
    view.kaIntervalDays = idf_config_modem(s_config, sim).kaIntervalDays;
    view.kaLastTime = idf_config_modem(s_config, sim).kaLastTime;
    view.tzOffsetMin = s_config.tzOffsetMin;
    view.rebootEnabled = s_config.rebootEnabled;
    view.rebootHour = s_config.rebootHour;
    view.hbEnabled = s_config.hbEnabled;
    view.hbHour = s_config.hbHour;
    view.smsHealthEnabled = s_config.smsHealthEnabled;
    view.smsHealthHour = s_config.smsHealthHour;
    view.smsHealthNotify = s_config.smsHealthNotify;
    view.emailEnabled = s_config.emailEnabled;
    for (int i = 0; i < IDF_MAX_SCHED_TASKS; ++i) view.schedTasks[i] = s_config.schedTasks[i];
    xSemaphoreGive(s_config_mutex);
    return view;
}

bool idf_config_get_push_channel(uint8_t channel, IdfPushChannel& out)
{
    if (channel >= IDF_MAX_PUSH_CHANNELS) return false;
    if (ensure_config_mutex() != ESP_OK) return false;
    xSemaphoreTake(s_config_mutex, portMAX_DELAY);
    out = s_config.pushChannels[channel];
    xSemaphoreGive(s_config_mutex);
    return true;
}

// 以下布尔/小字段访问器都在锁内直接求值：全量快照要深拷贝 42 个 std::string，
// 在每个 HTTP 请求上都做一次会造成持续的堆分配抖动与碎片化
std::vector<IdfWifiNetwork> idf_config_get_wifi_networks(void)
{
    std::vector<IdfWifiNetwork> nets;
    if (ensure_config_mutex() != ESP_OK) return nets;
    nets.reserve(IDF_MAX_WIFI_NETWORKS);
    xSemaphoreTake(s_config_mutex, portMAX_DELAY);
    for (int i = 0; i < IDF_MAX_WIFI_NETWORKS; ++i) {
        if (!s_config.wifiNetworks[i].ssid.empty()) nets.push_back(s_config.wifiNetworks[i]);
    }
    xSemaphoreGive(s_config_mutex);
    return nets;
}

int idf_config_wifi_network_count(void)
{
    if (ensure_config_mutex() != ESP_OK) return 0;
    xSemaphoreTake(s_config_mutex, portMAX_DELAY);
    int count = 0;
    for (int i = 0; i < IDF_MAX_WIFI_NETWORKS; ++i) {
        if (!s_config.wifiNetworks[i].ssid.empty()) ++count;
    }
    xSemaphoreGive(s_config_mutex);
    return count;
}

bool idf_config_net_led_enabled(IdfModemId sim)
{
    if (!idf_modem_id_valid(sim)) return false;
    if (ensure_config_mutex() != ESP_OK) return true;
    xSemaphoreTake(s_config_mutex, portMAX_DELAY);
    bool on = idf_config_modem(s_config, sim).netLedEnabled;
    xSemaphoreGive(s_config_mutex);
    return on;
}

bool idf_config_call_notify_enabled(IdfModemId sim)
{
    if (!idf_modem_id_valid(sim)) return false;
    if (ensure_config_mutex() != ESP_OK) return true;
    xSemaphoreTake(s_config_mutex, portMAX_DELAY);
    bool on = idf_config_modem(s_config, sim).callNotifyEnabled;
    xSemaphoreGive(s_config_mutex);
    return on;
}

// 时区/NTP 窄访问器：SNTP 同步回调跑在 tiT(lwip) 任务、事件回调跑在系统事件任务，
// 两者栈都很小(约 3.5KB / 4KB)。全量 idf_config_get() 会把含多个定时任务的大 IdfConfig
// 深拷贝上这些小栈——任务数上调后直接爆栈(Stack protection fault)。这里只锁内取所需字段。
int idf_config_get_tz_offset(void)
{
    if (ensure_config_mutex() != ESP_OK) return 480;
    xSemaphoreTake(s_config_mutex, portMAX_DELAY);
    int tz = s_config.tzOffsetMin;
    xSemaphoreGive(s_config_mutex);
    return tz;
}

std::string idf_config_get_ntp_server(void)
{
    if (ensure_config_mutex() != ESP_OK) return std::string();
    xSemaphoreTake(s_config_mutex, portMAX_DELAY);
    std::string server = s_config.ntpServer;
    xSemaphoreGive(s_config_mutex);
    return server;
}

void idf_config_copy_mdns_host(char* out, size_t cap)
{
    if (!out || cap == 0) return;
    out[0] = '\0';
    if (ensure_config_mutex() != ESP_OK) {
        snprintf(out, cap, "sms");
        return;
    }
    xSemaphoreTake(s_config_mutex, portMAX_DELAY);
    snprintf(out, cap, "%s", s_config.mdnsHost.c_str());
    xSemaphoreGive(s_config_mutex);
    if (out[0] == '\0') snprintf(out, cap, "sms");
}

bool idf_config_email_configured(void)
{
    if (ensure_config_mutex() != ESP_OK) return false;
    xSemaphoreTake(s_config_mutex, portMAX_DELAY);
    bool ok = email_configured_locked();
    xSemaphoreGive(s_config_mutex);
    return ok;
}

// 常数时间比对：逐字节累积差异，不因首字节不匹配提前返回，避免计时侧信道
static bool timing_safe_equals(const std::string& expected, const char* actual)
{
    size_t actual_len = strlen(actual);
    unsigned char diff = (expected.size() == actual_len) ? 0 : 1;
    for (size_t i = 0; i < expected.size(); ++i) {
        unsigned char b = actual_len ? static_cast<unsigned char>(actual[i % actual_len]) : 0;
        diff |= static_cast<unsigned char>(expected[i]) ^ b;
    }
    return diff == 0;
}

bool idf_config_check_web_auth(const char* user, const char* pass)
{
    if (!user || !pass) return false;
    if (ensure_config_mutex() != ESP_OK) return false;
    xSemaphoreTake(s_config_mutex, portMAX_DELAY);
    bool user_ok = timing_safe_equals(s_config.webUser, user);
    bool pass_ok = timing_safe_equals(s_config.webPass, pass);
    xSemaphoreGive(s_config_mutex);
    return user_ok && pass_ok;
}

// 上游单卡 API 的兼容入口，固定 SIM1。
esp_err_t idf_config_save_keepalive(bool enabled, int interval_days, uint8_t action,
                                    const std::string& target, const std::string& url,
                                    const std::string& profile) { return idf_config_save_keepalive(IDF_SIM1, enabled, interval_days, action, target, url, profile); }
esp_err_t idf_config_save_sim(bool data_enabled, bool roaming_enabled, const std::string& apn,
                              const std::string& operator_plmn, const std::string& phone_number,
                              const IdfSimCredential credentials[IDF_MAX_SIM_CREDENTIALS]) { return idf_config_save_sim(IDF_SIM1, data_enabled, roaming_enabled, apn, operator_plmn, phone_number, credentials); }
esp_err_t idf_config_set_keepalive_last(uint32_t epoch) { return idf_config_set_keepalive_last(IDF_SIM1, epoch); }
esp_err_t idf_config_record_sim_unlock_result(const std::string& iccid, bool puk, bool success) { return idf_config_record_sim_unlock_result(IDF_SIM1, iccid, puk, success); }
esp_err_t idf_config_set_net_led_enabled(bool enabled) { return idf_config_set_net_led_enabled(IDF_SIM1, enabled); }
esp_err_t idf_config_set_call_notify_enabled(bool enabled) { return idf_config_set_call_notify_enabled(IDF_SIM1, enabled); }
IdfKeepaliveRunView idf_config_get_keepalive_run_view(void) { return idf_config_get_keepalive_run_view(IDF_SIM1); }
IdfSimSettingsView idf_config_get_sim_settings_view(void) { return idf_config_get_sim_settings_view(IDF_SIM1); }
IdfSimUnlockView idf_config_get_sim_unlock_view(const std::string& iccid) { return idf_config_get_sim_unlock_view(IDF_SIM1, iccid); }
bool idf_config_net_led_enabled(void) { return idf_config_net_led_enabled(IDF_SIM1); }
bool idf_config_call_notify_enabled(void) { return idf_config_call_notify_enabled(IDF_SIM1); }
IdfConfigWebView idf_config_get_web_view(void) { return idf_config_get_web_view(IDF_SIM1); }
IdfConfigStatusView idf_config_get_status_view(void) { return idf_config_get_status_view(IDF_SIM1); }

IdfSchedulerView idf_config_get_scheduler_view(void) { return idf_config_get_scheduler_view(IDF_SIM1); }

IdfSchedRunView idf_config_get_sched_run_view(int index) { return idf_config_get_sched_run_view(IDF_SIM1, index); }
