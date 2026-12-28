/* What elrs_c3.h needs from the chip and the output when it runs on the ESP32-S3 as a USB
 * joystick. The capture and the decoder are those of the ESP32-C3: 2 ms from the downchirps on
 * leave time for every packet at 250 Hz, which the buffered decoder (elrs_follow.h) does not. */
#pragma once

#include "joystick_report.h"
#include "usb_joystick.h"
#include "lora_c3.h"
#include "lora_tx.h"
#include "rgb_led.h"

/* User LED of the Seeed Studio XIAO ESP32S3, lit when low. */
#define FOLLOW_LED_GPIO    21
#define FOLLOW_OTG         1
#define follow_status      rgb_led_status
#define FOLLOW_CAN_ANSWER  true
#define FOLLOW_ANSWER_DEFAULT false /* transmitting was not measured, so it has to be chosen */
#define FOLLOW_AHEAD       1     /* tuning takes 0.8 ms, more than decoding leaves */
#define OUTPUT_ERROR       "ERR joystick\n"
#define JOYSTICK_LOST_US   1000000
#define JOYSTICK_REPEAT_US 100000

/* ---- Radio -------------------------------------------------------------- */

static void follow_chip_tune(unsigned channel) {
    set_rf_freq_offset(0, 2396 + channel, 400);
}

/* A fixed gain, or the automatic one if index < 0. That one is made for Wi-Fi and changes with every
 * burst, also within our packets: it received 96.5% where fixed ones received all. */
#define FOLLOW_GAIN 1
static bool follow_chip_gain(int index) {
    return rx_gain_verified_apply(index >= 0, index >= 0 ? (unsigned)index : 0);
}

/* ---- Output ------------------------------------------------------------- */

static int64_t joystick_us; /* last RC packet, 0 before the first of a run */
static uint16_t joystick_channel[ELRS_CHANNELS];

static void joystick_release(void) {
    uint8_t report[JOYSTICK_REPORT_SIZE];
    joystick_neutral(report);
    usb_joystick_send(report);
}
static bool output_begin(void) {
    joystick_us = 0;
    memset(joystick_channel, 0, sizeof(joystick_channel));
    return true;
}
/* New values are not 0. */
static void output_packet(const uint16_t fresh[ELRS_CHANNELS], int dbm, unsigned quality) {
    (void)dbm;
    (void)quality;
    uint8_t report[JOYSTICK_REPORT_SIZE];
    for (unsigned i = 0; i < ELRS_CHANNELS; i++)
        if (fresh[i]) joystick_channel[i] = fresh[i];
    joystick_pack(report, joystick_channel);
    usb_joystick_send(report);
    joystick_us = esp_timer_get_time();
}
/* Between captures, often. One second after the last packet the controls are released. */
static void output_poll(void) {
    usb_joystick_poll();
    if (!joystick_us || esp_timer_get_time() - joystick_us < JOYSTICK_LOST_US) return;
    joystick_release();
    joystick_us += JOYSTICK_REPEAT_US;
}
static void output_link(int64_t heard_us, int dbm, unsigned quality, int snr) {
    (void)heard_us;
    (void)dbm;
    (void)quality;
    (void)snr;
}
static void output_end(void) {
    if (joystick_us) joystick_release();
}
