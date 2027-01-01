# Fireflies in a Jar v2 - ESP32-WROOM-32 + WS2812B-64 Matrix

The classic **Fireflies in a Jar** simulation ported onto the 8×8
WS2812B matrix — glowing fireflies scattered across the grid, each with its
own randomized state machine, digital capacitor-fade outs, double-blinks,
and periodic swarm bursts.

**Configured for ESP32-WROOM-32 (DevKit) + FastLED driver.**

## Hardware Requirements

- **Microcontroller:** ESP32-WROOM-32 (DevKit board)
- **LED Matrix:** WS2812B-64 (8×8 panel, 64 addressable LEDs)
- **Data GPIO:** GPIO 27 (configurable in `src/main.cpp`)
- **Power:** 5V supply sized for your brightness — fireflies are sparse, so
  ~140/255 brightness cap draws well under 1A in practice.

## Wiring

![Wiring diagram](../rgb_dancefloor/wiring.png)

Same wiring as the dancefloor project:

| # | Wire | From → To |
|---|------|-----------|
| 1 | **Data** | ESP32 **GPIO 27** → 300–500Ω resistor (ESP32 end) → matrix **DIN** |
| 2 | **+5V** | PSU **(+) → matrix 5V** |
| 3 | **GND** | PSU **(−)** ↔ **ESP32 GND** ↔ **matrix GND** — one common rail |

Plus a 470–1000µF capacitor across the 5V/GND rails near the matrix.

## Ported Behavior (same state machine as `fireflyjar_wroom`)

| Behavior | Timing |
|---|---|
| **Idle rest** | 2–6 s per firefly, ±20% variation |
| **Flash (charge)** | 150–400 ms, ±15% variation |
| **Double-blink** | 10% chance; second pulse 300–500 ms after the first |
| **Swarm burst** | Every 40–50 s, 2–10 fireflies flash in a staggered ripple (200–400 ms apart) |

### Digital substitutions for the analog jar

The original jar fades each LED through a physical RC capacitor discharge
(High-Z pin trick). On addressable LEDs there is no capacitor — the port
substitutes:

- **Analog capacitor fade → exponential brightness decay** (`FADE_MS`, τ = FADE_MS/3)
  matching the discharge curve feel.
- **One LED per channel → one glowing cell per firefly** on random, spaced
  grid positions (Manhattan distance ≥ 3 where possible).
- **Soft glow halos** (`GLOW_RADIUS`, `GLOW_FALLOFF_PERCENT`) soften single
  pixels into firefly-like points with additive compositing.

## Installation

### Using PlatformIO (Recommended)

1. Install [PlatformIO](https://platformio.org/) for VS Code or CLI
2. Open the `firefly_v2` folder in PlatformIO
3. Connect your ESP32-WROOM-32 and upload:
   ```bash
   pio run --target upload
   ```
   The FastLED library is pulled automatically via `lib_deps`.

### Using Arduino IDE

1. Install [ESP32 board support](https://docs.espressif.com/projects/arduino-esp32/en/latest/installing.html)
2. Install the **FastLED** library via Library Manager
3. Open `src/main.cpp` (rename to `main.ino` if needed)
4. Select board: "ESP32 Dev Module" → Upload

## Configuration

All tunable constants are at the top of `src/main.cpp`:

```cpp
#define DATA_PIN 27
const uint8_t GLOBAL_BRIGHTNESS = 140;   // current cap
const uint8_t NUM_FIREFLIES = 10;        // one per original jar channel
const uint16_t CHARGE_MIN_MS = 150;      // flash duration range
const uint16_t CHARGE_MAX_MS = 400;
const uint16_t IDLE_MIN_MS = 2000;       // rest range
const uint16_t IDLE_MAX_MS = 6000;
const uint16_t FADE_MS = 550;            // digital capacitor fade
const uint8_t GLOW_RADIUS = 1;           // halo rings (0 = off)
const uint8_t GLOW_FALLOFF_PERCENT = 35; // halo brightness per ring
```

## Debug Mode

```cpp
#define DEBUG_LOG 1
```
Serial Monitor at 115200 shows flash/fade/double-flash/swarm events.

## Startup Self-Test

Row-by-row white sweep across all 64 LEDs — visual confirmation that every
LED and the data line work.

## Notes

- Firefly positions are assigned at boot (distinct, spaced cells); reset the
  board to re-scatter them.
- Set `GLOW_RADIUS = 0` for crisp single-pixel fireflies; 1 (default) gives
  the soft halo that reads as a glowing bug on a dark floor.
- Warm amber (`255, 165, 40`) is the classic firefly color — tweak
  `FIREFLY_COLOR` for a different species.
- If colors look wrong, try `GRB` → `RGB` in the `FastLED.addLeds` call.

## License

Open source - use it, modify it, share it!

## Troubleshooting

**Fireflies clustered in one corner:**
- Placement retries use hardware entropy; reset for a new scatter
- Reduce `NUM_FIREFLIES` if spacing enforcement struggles

**Flashes look instant, no fade:**
- Increase `FADE_MS` (slower capacitor discharge feel)
- Check `FADE_CUTOFF` isn't truncating the decay early

**Matrix dark / partial lighting:**
- Common ground, data continuity, series resistor — see the dancefloor README