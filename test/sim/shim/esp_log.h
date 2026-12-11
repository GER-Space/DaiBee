#pragma once
#include <cstdio>
#define DAIBEE_SHIM_LOG(l, tag, fmt, ...) fprintf(stderr, l " (%s) " fmt "\n", tag, ##__VA_ARGS__)
#define ESP_LOGE(tag, fmt, ...) DAIBEE_SHIM_LOG("E", tag, fmt, ##__VA_ARGS__)
#define ESP_LOGW(tag, fmt, ...) DAIBEE_SHIM_LOG("W", tag, fmt, ##__VA_ARGS__)
#define ESP_LOGI(tag, fmt, ...) DAIBEE_SHIM_LOG("I", tag, fmt, ##__VA_ARGS__)
#define ESP_LOGD(tag, fmt, ...) DAIBEE_SHIM_LOG("D", tag, fmt, ##__VA_ARGS__)
