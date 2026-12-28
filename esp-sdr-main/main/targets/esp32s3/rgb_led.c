/* See rgb_led.h. Colors and rhythms are those of devRGB.cpp in ExpressLRS 3.6.4, less bright. */
#include "sdkconfig.h"
#if CONFIG_ELRS_OUTPUT_JOYSTICK
#include "rgb_led.h"
#include <stdbool.h>
#include <stdint.h>
#include "driver/rmt_tx.h"
#include "esp_timer.h"
#include "burst_gpio.h"

#define HUE_ORANGE 10
#define HUE_250HZ  153 /* place in the list of packet rates, 6 of 10, times 256 */
#define FLASH      64
#define STEADY     48
#define DIM        10

static rgb_status_t status = RGB_START;

void rgb_led_status(rgb_status_t s) {
    status = s;
}

#if CONFIG_ELRS_RGB_LED_GPIO >= 0
static uint32_t color(unsigned hue, unsigned v) { /* red, green, blue */
    const unsigned part = hue % 256 / 43, rest = hue % 256 % 43 * 6, down = v * (255 - rest) >> 8, up = v * rest >> 8;
    switch (part) {
    case 0: return v << 16 | up << 8;
    case 1: return down << 16 | v << 8;
    case 2: return v << 8 | up;
    case 3: return down << 8 | v;
    case 4: return up << 16 | v;
    default: return v << 16 | down;
    }
}

static uint32_t wanted(void) {
    const unsigned ms = (unsigned)(esp_timer_get_time() / 1000), beat = ms % 1300;
    switch (status) {
    case RGB_START: return color(ms % 3000 * 256 / 3000 & ~3u, STEADY);
    case RGB_UNBOUND: return beat < 100 || (beat >= 200 && beat < 300) ? color(HUE_ORANGE, FLASH) : 0;
    case RGB_SEARCHING: return ms % 1000 < 500 ? color(HUE_ORANGE, FLASH) : 0;
    case RGB_TENTATIVE: return color(HUE_250HZ, DIM);
    case RGB_CONNECTED: return color(HUE_250HZ, STEADY);
    default: return 0;
    }
}

static bool begin(rmt_channel_handle_t *channel, rmt_encoder_handle_t *encoder) {
    if (!burst_gpio_claim(CONFIG_ELRS_RGB_LED_GPIO)) return false;
    const rmt_tx_channel_config_t c = {
        .gpio_num = CONFIG_ELRS_RGB_LED_GPIO,
        .clk_src = RMT_CLK_SRC_DEFAULT,
        .resolution_hz = 10000000,
        .mem_block_symbols = 48, /* holds a whole color, so no interrupt has to be in time */
        .trans_queue_depth = 1,
    };
    const rmt_bytes_encoder_config_t e = {
        .bit0 = {.level0 = 1, .duration0 = 3, .level1 = 0, .duration1 = 9},
        .bit1 = {.level0 = 1, .duration0 = 9, .level1 = 0, .duration1 = 3},
        .flags.msb_first = 1,
    };
    return rmt_new_tx_channel(&c, channel) == ESP_OK && rmt_new_bytes_encoder(&e, encoder) == ESP_OK &&
           rmt_enable(*channel) == ESP_OK;
}

void rgb_led_poll(void) {
    static enum { NEW, READY, FAILED } state;
    static rmt_channel_handle_t channel;
    static rmt_encoder_handle_t encoder;
    static uint32_t shown = UINT32_MAX;
    static int64_t sent_us;
    static uint8_t bytes[3];
    if (state == NEW) state = begin(&channel, &encoder) ? READY : FAILED;
    if (state == FAILED) return;
    const uint32_t rgb = wanted();
    /* The LED takes a color after a pause of 0.3 ms. */
    if (rgb == shown || esp_timer_get_time() - sent_us < 1000) return;
    bytes[0] = (uint8_t)(rgb >> 8);
    bytes[1] = (uint8_t)(rgb >> 16);
    bytes[2] = (uint8_t)rgb;
    const rmt_transmit_config_t t = {.flags.queue_nonblocking = 1};
    if (rmt_transmit(channel, encoder, bytes, sizeof(bytes), &t) == ESP_OK) shown = rgb;
    sent_us = esp_timer_get_time();
}
#else
void rgb_led_poll(void) {}
#endif
#endif
