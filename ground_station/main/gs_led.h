#ifndef GS_LED_H
#define GS_LED_H

#include <stdint.h>

/** Initialize onboard WS2812 RGB LED channels (GPIO 48 & GPIO 38) on ESP32-S3. */
void gs_led_init(void);

/** Set onboard WS2812 RGB LED color (0..255 per channel). */
void gs_led_set_rgb(uint8_t r, uint8_t g, uint8_t b);

#endif /* GS_LED_H */
