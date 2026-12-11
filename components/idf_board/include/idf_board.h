#pragma once
#include <stdint.h>

// 对外卡号固定为 1/2；对象和任务显式保存卡号，不依赖全局选卡。
using IdfModemId = uint8_t;
constexpr IdfModemId IDF_SIM1 = 1;
constexpr IdfModemId IDF_SIM2 = 2;
constexpr unsigned IDF_MODEM_COUNT = 2;
constexpr bool idf_modem_id_valid(IdfModemId id) { return id >= 1 && id <= IDF_MODEM_COUNT; }
struct IdfModemPins { int uart; int tx; int rx; int en; };

// 引脚来自 main/Kconfig.projbuild（C3 默认值见 sdkconfig.defaults.esp32c3）；
// 主机测试没有 sdkconfig，回落到与 C3 默认一致的接线。
#ifdef ESP_PLATFORM
#include "sdkconfig.h"
#endif
#ifndef CONFIG_SMS_MODEM_UART_TXD
#define CONFIG_SMS_MODEM_UART_TXD 3
#endif
#ifndef CONFIG_SMS_MODEM_UART_RXD
#define CONFIG_SMS_MODEM_UART_RXD 4
#endif
#ifndef CONFIG_SMS_MODEM_EN_PIN
#define CONFIG_SMS_MODEM_EN_PIN 5
#endif
#ifndef CONFIG_SMS_MODEM2_UART_TXD
#define CONFIG_SMS_MODEM2_UART_TXD 6
#endif
#ifndef CONFIG_SMS_MODEM2_UART_RXD
#define CONFIG_SMS_MODEM2_UART_RXD 7
#endif
#ifndef CONFIG_SMS_MODEM2_EN_PIN
#define CONFIG_SMS_MODEM2_EN_PIN 10
#endif

// SIM1 固定 UART1，SIM2 固定 UART0（C3 只有两路 UART，控制台走 USB Serial/JTAG）。
constexpr IdfModemPins IDF_MODEM_PINS[IDF_MODEM_COUNT] = {
    {1, CONFIG_SMS_MODEM_UART_TXD, CONFIG_SMS_MODEM_UART_RXD, CONFIG_SMS_MODEM_EN_PIN},
    {0, CONFIG_SMS_MODEM2_UART_TXD, CONFIG_SMS_MODEM2_UART_RXD, CONFIG_SMS_MODEM2_EN_PIN},
};
constexpr bool idf_board_pins_valid()
{
    int pins[6] = {IDF_MODEM_PINS[0].tx, IDF_MODEM_PINS[0].rx, IDF_MODEM_PINS[0].en,
                   IDF_MODEM_PINS[1].tx, IDF_MODEM_PINS[1].rx, IDF_MODEM_PINS[1].en};
    for (const auto& modem : IDF_MODEM_PINS) if (modem.uart < 0 || modem.uart > 1) return false;
    if (IDF_MODEM_PINS[0].uart == IDF_MODEM_PINS[1].uart) return false;
    for (unsigned i = 0; i < 6; ++i) {
        if (pins[i] < 0 || pins[i] > 10 || pins[i] == 2 || pins[i] == 8 || pins[i] == 9) return false;
        for (unsigned j = 0; j < i; ++j) if (pins[i] == pins[j]) return false;
    }
    return true;
}
static_assert(idf_board_pins_valid(), "Modem pins conflict with each other, boot straps, LED or USB");

#ifdef ESP_PLATFORM
#if !CONFIG_IDF_TARGET_ESP32C3 || !CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG
#error "Dual modem board requires ESP32-C3 and USB Serial/JTAG console; UART0 belongs to SIM2"
#endif
#endif
