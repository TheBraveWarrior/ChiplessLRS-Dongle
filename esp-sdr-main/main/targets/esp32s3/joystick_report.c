/* See joystick_report.h. */
#include "joystick_report.h"

#define AXES   8
#define THROTTLE 2 /* channel 3 */
#define LOW    172
#define CENTER 992
#define HIGH   1811
#define TOP    32767

const uint8_t joystick_descriptor[] = {
    0x05, 0x01,       /* Usage Page (Generic Desktop) */
    0x09, 0x05,       /* Usage (Game Pad) */
    0xa1, 0x01,       /* Collection (Application) */
    0x16, 0x01, 0x80, /*   Logical Minimum (-32767) */
    0x26, 0xff, 0x7f, /*   Logical Maximum (32767) */
    0x75, 0x10,       /*   Report Size (16) */
    0x95, 0x08,       /*   Report Count (8) */
    0x09, 0x30,       /*   Usage (X) */
    0x09, 0x31,       /*   Usage (Y) */
    0x09, 0x32,       /*   Usage (Z) */
    0x09, 0x33,       /*   Usage (Rx) */
    0x09, 0x34,       /*   Usage (Ry) */
    0x09, 0x35,       /*   Usage (Rz) */
    0x09, 0x36,       /*   Usage (Slider) */
    0x09, 0x37,       /*   Usage (Dial): some hosts drop a second slider */
    0x81, 0x02,       /*   Input (Data, Variable, Absolute) */
    0x05, 0x09,       /*   Usage Page (Button) */
    0x19, 0x01,       /*   Usage Minimum (1) */
    0x29, 0x08,       /*   Usage Maximum (8) */
    0x15, 0x00,       /*   Logical Minimum (0) */
    0x25, 0x01,       /*   Logical Maximum (1) */
    0x75, 0x01,       /*   Report Size (1) */
    0x95, 0x08,       /*   Report Count (8) */
    0x81, 0x02,       /*   Input (Data, Variable, Absolute) */
    0xc0,             /* End Collection */
};
_Static_assert(JOYSTICK_CHANNELS == AXES, "one axis per channel");
_Static_assert(sizeof(joystick_descriptor) == JOYSTICK_DESCRIPTOR_SIZE, "JOYSTICK_DESCRIPTOR_SIZE is wrong");

/* Rounded to nearest. The halves of a stick differ by one step (820 and 819), so each has its own
 * scale and 992 is exactly 0. The throttle has no middle: one scale for all of it. */
static int32_t axis(unsigned channel, int32_t v) {
    if (v <= LOW) return -TOP;
    if (v >= HIGH) return TOP;
    if (channel == THROTTLE) return ((v - LOW) * 2 * TOP + (HIGH - LOW) / 2) / (HIGH - LOW) - TOP;
    if (v < CENTER) return ((v - CENTER) * TOP - (CENTER - LOW) / 2) / (CENTER - LOW);
    return ((v - CENTER) * TOP + (HIGH - CENTER) / 2) / (HIGH - CENTER);
}

void joystick_pack(uint8_t report[JOYSTICK_REPORT_SIZE], const uint16_t crsf[JOYSTICK_CHANNELS]) {
    for (unsigned i = 0; i < AXES; i++) {
        const uint16_t v = (uint16_t)axis(i, crsf[i] ? crsf[i] : i == THROTTLE ? LOW : CENTER);
        report[2 * i] = (uint8_t)v;
        report[2 * i + 1] = (uint8_t)(v >> 8);
    }
    report[2 * AXES] = 0;
}

void joystick_neutral(uint8_t report[JOYSTICK_REPORT_SIZE]) {
    static const uint16_t none[JOYSTICK_CHANNELS];
    joystick_pack(report, none);
}
