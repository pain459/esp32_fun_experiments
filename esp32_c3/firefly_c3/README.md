# Fireflies in a Jar — ESP32-C3 Port

The firefly_v2 simulation ported to the **ESP32-C3** — identical behavior
(random hues, randomized natural timings, digital RC emulation, emergent
neighbor synchronization, swarm bursts), retargeted for the C3.

## C3-specific changes vs firefly_v2

| Item | WROOM version | C3 version |
|---|---|---|
| Board target | `esp32dev` | `esp32-c3-devkitm-1` |
| Data pin | GPIO 27 | **GPIO 4** (27 doesn't exist on the C3 — change `DATA_PIN` if your wiring differs) |
| Serial | UART0 | USB-CDC on boot (`-DARDUINO_USB_CDC_ON_BOOT=1`) |
| Upload port | `/dev/ttyUSB0` | `/dev/ttyACM0` (native USB) |

## Hardware Requirements

- **Microcontroller:** ESP32-C3 (DevKit board)
- **LED Matrix:** WS2812B-64 (8×8 panel, 64 addressable LEDs)
- **Data GPIO:** GPIO 4 (configurable in `src/main.cpp`)
- **Power:** 5V supply sized for your brightness (1 fly = 1 LED lit at a
  time, so draw is modest; `GLOBAL_BRIGHTNESS` default 140).

## Wiring

| # | Wire | From → To |
|---|------|-----------|
| 1 | **Data** | ESP32-C3 **GPIO 4** → 300–500Ω resistor (ESP32 end) → matrix **DIN** |
| 2 | **+5V** | PSU **(+) → matrix 5V** |
| 3 | **GND** | PSU **(−)** ↔ **ESP32 GND** ↔ **matrix GND** — one common rail |

The data-line series resistor (300–500Ω) stays — it protects the first
LED's data input from overburn. No bulk capacitor on the bench (the 1000µF
was removed 2027-01-02); the digital RC fade constants (FADE_MS 350–900)
are the matching baseline — any physical capacitor change must still be
mirrored in `FADE_MS_MIN`/`FADE_MS_MAX`.

## Behavior (same as firefly_v2)

- IDLE 4–15 s drawn by a custom per-flash randomizer (fresh entropy each
  flash, 15% chance of an extra-long rest); hard floor 4 s between flashes;
  FLASH 120–600 ms; 10% double-blinks (gap 4–5.5 s)
- Swarm bursts every 40–50 s (2–3 flies, staggered ripple)
- Max 1 of the 64 LEDs lit at a time (1 fly = 1 pixel)
- Random vivid hue per fly; no two flies side by side (Chebyshev ≥ 2)
- Digital RC: per-fly emulated capacitance (fade 350–900 ms baseline) and
  drive current (peak brightness 60–100%)
- **Synchronization:** pulse-coupled oscillators (Mirollo-Strogatz style) —
  nearby flies gradually drift into unison

## Installation

```bash
pio run --target upload          # first flash MUST be over USB (upload_port=/dev/ttyACM0)
```

## OTA — wireless firmware updates

The board joins Wi-Fi at boot (credentials in `include/wifi_secrets.h`,
gitignored; template: `wifi_secrets.h.example`) and listens for ArduinoOTA
on port 3232. The board's IP is printed on the USB serial at boot.

Reserved IP on the bench network: **192.168.68.61**

```bash
pio run -t upload --upload-port 192.168.68.61     # wireless update
pio run -t upload --upload-port firefly-c3.local  # mDNS (if your host resolves .local)
```

USB remains the fallback if Wi-Fi is ever unreachable.

## Configuration

All tunable constants are at the top of `src/main.cpp` (brightness, frame
rate, timings, glow, coupling, swarm, self-test).

## Debug Mode

```cpp
#define DEBUG_LOG 1
```
With `ARDUINO_USB_CDC_ON_BOOT=1` set, `Serial Monitor` on the native USB
port shows flash/fade events.

## License

Open source - use it, modify it, share it!