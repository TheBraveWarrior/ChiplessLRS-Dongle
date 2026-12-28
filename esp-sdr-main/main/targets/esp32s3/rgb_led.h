/* RGB LED (WS2812) that shows the state of the link with the colors of an ExpressLRS receiver. */
#pragma once

typedef enum {
    RGB_START,     /* rainbow: starting, or no USB host yet */
    RGB_UNBOUND,   /* two orange flashes per second: no binding phrase stored */
    RGB_SEARCHING, /* orange, half a second on and off: no signal */
    RGB_TENTATIVE, /* dim blue: a signal, not confirmed yet */
    RGB_CONNECTED, /* blue, the color of 250 Hz */
    RGB_OFF,       /* reception paused by a serial command */
} rgb_status_t;

void rgb_led_status(rgb_status_t status);
/* Call often. Sends only when the color changes, which the RMT peripheral then does by itself. */
void rgb_led_poll(void);
