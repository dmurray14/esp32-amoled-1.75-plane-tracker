#pragma once
#include <stdint.h>

// Bring up the shared I2C bus (Wire) and the CST9217 controller. Returns false
// if the controller is not found.
bool touch_init(void);

// Read the current touch points. Fills x[2]/y[2] in panel pixel coordinates and
// returns the number of fingers down (0, 1, or 2).
uint8_t touch_read_raw(int16_t x[2], int16_t y[2]);
