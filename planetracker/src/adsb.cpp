#include "adsb.h"
#include "geo.h"
#include <Arduino.h>
#include <HTTPClient.h>
#include <WiFiClientSecure.h>
#include <ArduinoJson.h>
#include <string.h>

#define API_BASE "https://api.adsb.lol/v2/point"

static void copy_trimmed(char *dst, size_t dn, const char *src) {
    strncpy(dst, src, dn - 1);
    dst[dn - 1] = '\0';
    for (int i = (int)strlen(dst) - 1; i >= 0 && dst[i] == ' '; i--) dst[i] = '\0';
}

void fetch_aircraft(float lat, float lon, int radius_nm, bool suppress_ground, AircraftSet *out) {
    out->count = 0; out->total = 0; out->closest_index = -1; out->ok = false;

    char url[128];
    snprintf(url, sizeof(url), "%s/%.4f/%.4f/%d", API_BASE, lat, lon, radius_nm);

    WiFiClientSecure client;
    client.setInsecure();   // adsb.lol is a public, keyless API — skip cert validation

    HTTPClient http;
    http.begin(client, url);
    http.setTimeout(8000);
    int code = http.GET();
    if (code != 200) { Serial.printf("HTTP error: %d\n", code); http.end(); return; }
    String payload = http.getString();
    http.end();

    JsonDocument filter;
    const char *keys[] = {"lat","lon","flight","t","r","squawk","alt_baro","gs","track","baro_rate"};
    for (const char *k : keys) filter["ac"][0][k] = true;

    JsonDocument doc;
    DeserializationError err = deserializeJson(doc, payload, DeserializationOption::Filter(filter));
    if (err) { Serial.printf("JSON error: %s\n", err.c_str()); return; }

    JsonArray ac = doc["ac"];
    out->ok = true;

    float min_dist = 1e9f;
    for (JsonObject p : ac) {
        if (p["lat"].isNull() || p["lon"].isNull()) continue;
        const char *ab = p["alt_baro"].is<const char *>() ? p["alt_baro"].as<const char *>() : "";
        bool on_ground = (strcmp(ab, "ground") == 0);
        if (suppress_ground && on_ground) continue;

        out->total++;                              // count every relevant aircraft
        if (out->count >= MAX_AIRCRAFT) continue;  // ...but only store up to the cap

        Aircraft &a = out->list[out->count];
        memset(&a, 0, sizeof(a));
        a.lat = p["lat"].as<float>();
        a.lon = p["lon"].as<float>();
        copy_trimmed(a.callsign, sizeof(a.callsign), p["flight"] | "");
        copy_trimmed(a.type,     sizeof(a.type),     p["t"] | "");
        copy_trimmed(a.reg,      sizeof(a.reg),      p["r"] | "");
        a.on_ground = on_ground;
        a.alt_baro  = p["alt_baro"].is<int>() ? p["alt_baro"].as<int>() : 0;
        a.gs        = p["gs"] | 0.0f;
        a.track     = p["track"] | 0.0f;
        a.vert_rate = p["baro_rate"] | 0;
        a.dist_km   = haversine_km(lat, lon, a.lat, a.lon);
        a.bearing   = bearing_deg(lat, lon, a.lat, a.lon);

        if (a.dist_km < min_dist) { min_dist = a.dist_km; out->closest_index = out->count; }
        out->count++;
    }
}
