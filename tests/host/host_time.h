#pragma once
#include <ctime>
#ifdef _WIN32
// Windows 主机 C 库适配；固件仍编译 SDK 原生 gmtime_r。
inline std::tm* gmtime_r(const std::time_t* input,std::tm* output){
    const auto* value=std::gmtime(input);if(!value)return nullptr;*output=*value;return output;
}
#endif
