/* HID report of the USB joystick: eight 16-bit axes and eight buttons. Portable C. */
#pragma once

#include <stdint.h>

#define JOYSTICK_CHANNELS        8
#define JOYSTICK_REPORT_SIZE     17
#define JOYSTICK_DESCRIPTOR_SIZE 51

extern const uint8_t joystick_descriptor[]; /* JOYSTICK_DESCRIPTOR_SIZE bytes */

/* Channels are in CRSF units (172 to 1811 is 988 to 2012 us), 0 if not received yet. Channels 1
 * to 8 are the axes X, Y, Z, Rx, Ry, Rz, slider and dial, from -32767 to 32767, in the order of an
 * EdgeTX radio: roll, pitch, throttle, yaw and AUX1 to AUX4. The buttons are never pressed; some
 * games ignore controllers without any. */
void joystick_pack(uint8_t report[JOYSTICK_REPORT_SIZE], const uint16_t crsf[JOYSTICK_CHANNELS]);
/* Without a signal: throttle (channel 3) low, everything else in the middle. A switch in the middle
 * is at neither end, so an arm switch reads as off whichever end the simulator arms on. */
void joystick_neutral(uint8_t report[JOYSTICK_REPORT_SIZE]);
