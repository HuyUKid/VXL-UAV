#pragma once

#include "esp_heap_caps.h"
#include "esp_log.h"

#define RAM_PROBE_CAPS (MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)

static inline void ram_probe_checkpoint(const char *stage)
{
    ESP_LOGI("RAM", "stage=%s heap_free_b=%zu", stage, heap_caps_get_free_size(RAM_PROBE_CAPS));
}
