# Overhead Plane Tracker — Radar

Firmware for the **Waveshare ESP32-S3-Touch-AMOLED-1.75** that turns the round
AMOLED into a live, **STARS-style radar scope** of the aircraft flying near you,
using the free [adsb.lol](https://adsb.lol) ADS-B feed.

You're the center of the scope. Every aircraft in range is a cyan position symbol
trailed by a **fading history** of where it's been, with a tethered **data block**
showing its callsign, altitude, speed, and type. **Tap** a data block to track
that aircraft in a detail card.

## Hardware

Built for the Waveshare ESP32-S3-Touch-AMOLED-1.75 development board
([wiki](https://docs.waveshare.com/ESP32-S3-Touch-AMOLED-1.75)):

- **MCU:** ESP32-S3 (dual-core, Wi-Fi + BLE), 16 MB flash, OPI PSRAM
- **Display:** 1.75" round AMOLED, **466 × 466**, CO5300 driver (QSPI)
- **Touch:** CST9217 capacitive controller (I2C), 2-point — drives tap-to-track
  and pinch-to-zoom
- **Also on board (unused by this firmware):** AXP2101 PMIC, PCF85063 RTC,
  QMI8658 IMU, dual microphones. The display powers on without configuring the
  PMIC, so none of these are required here.

## How it works

1. **First boot** — the device starts a Wi-Fi access point named `PlaneTracker-XXXX`
   with a captive portal. Connect to it from a phone or laptop; any URL redirects
   to the setup page at `http://192.168.4.1`.
2. **Setup** — enter your Wi-Fi credentials and your location (latitude/longitude).
   Everything else has a live control on the settings page (below). Settings are
   saved to flash (NVS) and persist across reboots.
3. **Radar** — the device connects to your Wi-Fi, polls adsb.lol for aircraft near
   your coordinates, and plots them on the scope.

### On the scope

- **Position symbol + trail** — each aircraft is a cyan dot followed by its last
  few positions as progressively faded blue dots, showing its direction of travel.
- **Data blocks** (STARS-style), tethered by a leader line that auto-offsets (and
  flips direction) to avoid overlapping neighbours:
  - line 1 — callsign / N-number
  - line 2 — alternates every ~3 s between `‹altitude-hundreds›↑ ‹groundspeed›`
    (e.g. `340▲ 450`) and the aircraft **type** (e.g. `B738`)
- **Tap a data block** to track that aircraft: its block turns orange and a detail
  card shows callsign, type, distance, altitude, speed, and climb/descent. Tap a
  different block to switch; **tap the card** to dismiss it.
- **Pinch** with two fingers to zoom through **2 / 5 / 10 / 20 nm**. Data is always
  fetched at the widest range, so zooming is instant.
- **N/E/S/W** on the rim rotate to your configured device facing.
- **Ground traffic** is hidden by default.

To wipe the saved Wi-Fi and return to setup mode, **hold the screen for 3 seconds**
during connection. Defaults to Philadelphia International (PHL) coordinates until
you set your own.

## Web settings

Reachable through the captive portal during setup, or at the device's LAN IP once
connected.

**Saved form (reboots on Save):**
- Wi-Fi SSID / password
- Location (latitude / longitude)
- Refresh interval (seconds; default **5** — be kind to a free API)
- Device facing (°) — which compass bearing is "up" on the scope

**Live controls (apply instantly, no reboot):**
- **Display rotation** — 0 / 90 / 180 / 270° to match how the round screen is
  physically mounted
- **Default range** — 2 / 5 / 10 / 20 nm starting zoom
- **Suppress ground traffic** — on by default
- **Position trails** — on by default
- **Display Test** — shows a 5 s colour-bar + perimeter test pattern, then reverts

## Building

This is a [PlatformIO](https://platformio.org/) project. The build configuration
lives in [`planetracker/platformio.ini`](planetracker/platformio.ini).

```bash
cd planetracker
pio run                              # build firmware
pio run -t upload                    # flash to the board
pio device monitor                   # serial console (115200 baud)
pio test -e native                   # run host unit tests (geo math)
```

Dependencies (LVGL 8.4, ArduinoJson 7, SensorLib) are pulled automatically by
PlatformIO.

## Project layout

```
planetracker/
├── platformio.ini        # build configuration (env: waveshare_amoled_175 + native)
├── lib/geo/              # pure math (haversine, bearing, radar projection)
├── test/test_geo/        # host unit tests for lib/geo
└── src/
    ├── main.cpp          # app: Wi-Fi/captive portal, web settings, NVS, state machine
    ├── pin_config.h      # board pin map & display resolution
    ├── display.*         # esp_lcd CO5300 panel + LVGL init + rotation
    ├── touch.*           # CST9217 touch driver (SensorLib)
    ├── adsb.*            # adsb.lol fetch + parse into the aircraft set
    ├── radar.*           # scope: symbols, trails, data blocks, tap-to-track, test pattern
    └── esp_lcd_sh8601.*  # AMOLED QSPI panel driver (CO5300-compatible)
```

## Notes

- adsb.lol is a free, community-run, keyless API. Be gentle.
- HTTPS uses an explicit `WiFiClientSecure` with certificate validation skipped —
  appropriate for a public, keyless endpoint.
- Aircraft coverage depends on adsb.lol receivers in your area; a tight scope away
  from busy airspace will often be empty.
