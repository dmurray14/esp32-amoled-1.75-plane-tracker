#pragma once
#include <stdbool.h>

#define MAX_AIRCRAFT 40

struct Aircraft {
    char  callsign[16];
    char  type[8];
    char  reg[12];
    float lat, lon;
    int   alt_baro;     // feet
    float gs;           // knots
    float track;        // degrees
    int   vert_rate;    // ft/min
    float dist_km;
    float bearing;      // degrees from us
    bool  on_ground;    // adsb.lol reports alt_baro == "ground"
};

struct AircraftSet {
    Aircraft list[MAX_AIRCRAFT];
    int  count;          // valid entries in list[]
    int  total;          // total aircraft reported by API (may exceed count)
    int  closest_index;  // -1 if none
    bool ok;             // last fetch succeeded
};

// Fetch aircraft within `radius_nm` of (lat,lon) from adsb.lol and fill `out`.
// When `suppress_ground` is true, aircraft on the ground are excluded entirely
// (count, closest, and display).
void fetch_aircraft(float lat, float lon, int radius_nm, bool suppress_ground, AircraftSet *out);
