#include "geo.h"
#include <math.h>

static const float DEG2RAD = 0.017453292519943295f;
static const float RAD2DEG = 57.29577951308232f;
static const float EARTH_RADIUS_KM = 6371.0f;

float haversine_km(float lat1, float lon1, float lat2, float lon2) {
    float dLat = (lat2 - lat1) * DEG2RAD;
    float dLon = (lon2 - lon1) * DEG2RAD;
    float a = sinf(dLat / 2) * sinf(dLat / 2) +
              cosf(lat1 * DEG2RAD) * cosf(lat2 * DEG2RAD) *
              sinf(dLon / 2) * sinf(dLon / 2);
    return EARTH_RADIUS_KM * 2 * atan2f(sqrtf(a), sqrtf(1 - a));
}

float bearing_deg(float lat1, float lon1, float lat2, float lon2) {
    float dLon = (lon2 - lon1) * DEG2RAD;
    float y = sinf(dLon) * cosf(lat2 * DEG2RAD);
    float x = cosf(lat1 * DEG2RAD) * sinf(lat2 * DEG2RAD) -
              sinf(lat1 * DEG2RAD) * cosf(lat2 * DEG2RAD) * cosf(dLon);
    return fmodf(atan2f(y, x) * RAD2DEG + 360.0f, 360.0f);
}

float km_to_nm(float km) { return km / 1.852f; }

ScreenPoint radar_project(float bearing, float dist_nm, float range_nm,
                          float heading_deg, float cx, float cy, float radius_px) {
    float ang = (bearing - heading_deg) * DEG2RAD;
    float frac = range_nm > 0 ? dist_nm / range_nm : 0;
    bool in_range = frac <= 1.0f;
    if (frac > 1.0f) frac = 1.0f;
    float r = frac * radius_px;
    ScreenPoint p;
    p.x = cx + r * sinf(ang);
    p.y = cy - r * cosf(ang);
    p.in_range = in_range;
    return p;
}
