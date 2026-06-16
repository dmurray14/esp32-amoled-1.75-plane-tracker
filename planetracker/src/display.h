#pragma once
#include "lvgl.h"

// LVGL 8.4 has no public typedef for the indev read callback (it's an inline
// function-pointer field), so name it here.
typedef void (*touch_read_fn_t)(lv_indev_drv_t *indev_drv, lv_indev_data_t *data);

// Initialise the QSPI AMOLED panel + LVGL. `touch_read_cb` is registered as the
// pointer input device's read callback (defined by the app so it can also drive
// gestures). Pass NULL to skip touch.
void display_init(touch_read_fn_t touch_read_cb);

// Rotate the whole GUI to match the physical mount. deg must be 0/90/180/270;
// other values are ignored. Safe to call live (takes the LVGL lock internally).
void display_set_rotation(int deg);

// Serialise all LVGL calls (LVGL is not thread-safe). timeout_ms < 0 == wait forever.
bool lvgl_lock(int timeout_ms);
void lvgl_unlock(void);
