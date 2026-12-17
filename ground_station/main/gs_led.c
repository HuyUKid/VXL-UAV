#include "gs_led.h"

#include <stdbool.h>
#include "driver/rmt_tx.h"
#include "soc/gpio_num.h"

#define WS2812_RES_HZ 10000000 /* 10 MHz -> 0.1 us per tick */

typedef struct {
    gpio_num_t           gpio;
    rmt_channel_handle_t chan;
    rmt_encoder_handle_t enc;
    bool                 ready;
} ws2812_slot_t;

static ws2812_slot_t s_slots[2] = {
    { .gpio = GPIO_NUM_48 },
    { .gpio = GPIO_NUM_38 },
};

static void init_slot(ws2812_slot_t *slot)
{
    rmt_tx_channel_config_t tx_cfg = {
        .clk_src           = RMT_CLK_SRC_DEFAULT,
        .gpio_num          = slot->gpio,
        .mem_block_symbols = 64,
        .resolution_hz     = WS2812_RES_HZ,
        .trans_queue_depth = 4,
    };
    if (rmt_new_tx_channel(&tx_cfg, &slot->chan) != ESP_OK) {
        return;
    }

    rmt_bytes_encoder_config_t enc_cfg = {
        .bit0 = { .level0 = 1, .duration0 = 4, .level1 = 0, .duration1 = 8 },
        .bit1 = { .level0 = 1, .duration0 = 8, .level1 = 0, .duration1 = 4 },
        .flags.msb_first = 1,
    };
    if (rmt_new_bytes_encoder(&enc_cfg, &slot->enc) != ESP_OK) {
        return;
    }
    if (rmt_enable(slot->chan) != ESP_OK) {
        return;
    }
    slot->ready = true;
}

void gs_led_init(void)
{
    for (int i = 0; i < 2; i++) {
        init_slot(&s_slots[i]);
    }
    gs_led_set_rgb(0, 0, 0);
}

void gs_led_set_rgb(uint8_t r, uint8_t g, uint8_t b)
{
    uint8_t grb[3] = { g, r, b };
    rmt_transmit_config_t tx_cfg = { .loop_count = 0 };

    for (int i = 0; i < 2; i++) {
        if (!s_slots[i].ready) {
            continue;
        }
        if (rmt_transmit(s_slots[i].chan, s_slots[i].enc, grb, sizeof(grb), &tx_cfg) == ESP_OK) {
            (void)rmt_tx_wait_all_done(s_slots[i].chan, 50);
        }
    }
}
