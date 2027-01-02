# esp32_fun_experiments

Fun projects with ESP32 — firmware organized by the physical device it runs on.

## Repository layout

| Folder | Device | Projects |
|--------|--------|----------|
| `esp32_wroom/` | ESP32-WROOM-32 (DevKit) | fireflyjar_wroom, firefly_v2, rgb_dancefloor, patterns_v1, patterns_v2, patterns_v3 |
| `esp32_c3/` | ESP32-C3 (DevKitM) | firefly_c3, rgb_dancefloor_c3 |
| `esp32_s3/` | ESP32-S3 (DevKitC) | esp32_pet, fireflyjar |

Each project is a self-contained PlatformIO project (`platformio.ini` + `src/`).
The C3 projects include Wi-Fi + OTA support (credentials in gitignored
`include/wifi_secrets.h`; see each project's README).

## Build & flash

```bash
cd <project>
pio run --target upload          # USB (first flash must be over USB)
```

C3 projects support wireless updates once flashed:

```bash
pio run -t upload --upload-port 192.168.68.61
```