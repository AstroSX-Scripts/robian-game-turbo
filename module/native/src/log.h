#pragma once
#include <android/log.h>
#define RTX_INFO(...) __android_log_print(ANDROID_LOG_INFO, "RTX_SPOOF_ZN", __VA_ARGS__)
#define RTX_WARN(...) __android_log_print(ANDROID_LOG_WARN, "RTX_SPOOF_ZN", __VA_ARGS__)
#define RTX_ERROR(...) __android_log_print(ANDROID_LOG_ERROR, "RTX_SPOOF_ZN", __VA_ARGS__)
