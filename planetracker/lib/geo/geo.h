#pragma once

struct ScreenPoint { float x; float y; bool in_range; };

// Great-circle distance (km) between two lat/lon points.
float haversine_km(float lat1, float lon1, float lat2, float lon2);

// Initial bearing (degrees, 0..360, 0=N) from point 1 to point 2.
float bearing_deg(float lat1, float lon1, float lat2, float lon2);

float km_to_nm(float km);

// Project a target at (bearing_deg from north, dist_nm) onto a radar of radius
// `radius_px` centred at (cx,cy), rotated so `heading_deg` points up. Screen Y
// grows downward. `in_range` is false when dist_nm > range_nm (point is clamped
// to the rim).
ScreenPoint radar_project(float bearing, float dist_nm, float range_nm,
                          float heading_deg, float cx, float cy, float radius_px);
