#pragma once
#include <android/log.h>
#define MODULE_INFO(...) __android_log_print(ANDROID_LOG_INFO, "RobianModule", __VA_ARGS__)
#define MODULE_WARN(...) __android_log_print(ANDROID_LOG_WARN, "RobianModule", __VA_ARGS__)
#define MODULE_ERROR(...) __android_log_print(ANDROID_LOG_ERROR, "RobianModule", __VA_ARGS__)
