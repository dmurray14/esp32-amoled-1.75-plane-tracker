#pragma once
#include "lvgl.h"
#include "adsb.h"

// Zoom steps in nautical miles.
extern const float RADAR_RANGES[4];

void      radar_create(int heading_deg);   // build the screen object tree
lv_obj_t *radar_screen(void);              // the lv screen to load
void      radar_set_heading(int heading_deg);
void      radar_set_trails(bool on);

// Push a new data set; redraws blips + hero card. Pass ok=false on API error.
void radar_update(const AircraftSet *set, bool ok);

// Gestures (driven from the app touch callback).
void  radar_zoom_step(int delta);          // +1 zoom out, -1 zoom in (clamped)
void  radar_set_range(int nm);             // snap scope to 2/5/10/20 nm
void  radar_display_test(void);            // show a 5s color-bar test pattern
float radar_range_nm(void);                // current zoom range
