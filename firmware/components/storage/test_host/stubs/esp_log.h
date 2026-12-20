#pragma once
/* Host stand-in: silent unless built with -DREADER_TEST_LOG (formats are still checked). */
#include <stdio.h>
#ifdef READER_TEST_LOG
#define READER_TEST_LOG_ON 1
#else
#define READER_TEST_LOG_ON 0
#endif
#define ESP_LOG_HOST_(lvl, tag, fmt, ...)                                                          \
    do {                                                                                           \
        if (READER_TEST_LOG_ON) {                                                                  \
            fprintf(stderr, lvl " %s: " fmt "\n", tag, ##__VA_ARGS__);                             \
        }                                                                                          \
    } while (0)
#define ESP_LOGE(tag, fmt, ...) ESP_LOG_HOST_("E", tag, fmt, ##__VA_ARGS__)
#define ESP_LOGW(tag, fmt, ...) ESP_LOG_HOST_("W", tag, fmt, ##__VA_ARGS__)
#define ESP_LOGI(tag, fmt, ...) ESP_LOG_HOST_("I", tag, fmt, ##__VA_ARGS__)
#define ESP_LOGD(tag, fmt, ...) ESP_LOG_HOST_("D", tag, fmt, ##__VA_ARGS__)
