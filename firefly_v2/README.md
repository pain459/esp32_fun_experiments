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
| **Idle rest** | 3–12 s per firefly, ±30% variation (natural firefly cadence) |
| **Flash (charge)** | 120–600 ms, ±30% variation (wide randomization) |
| **Double-blink** | 10% chance; second pulse 300–800 ms after the first |
| **Swarm burst** | Every 40–50 s, 2–3 fireflies flash in a staggered ripple (200–400 ms apart) |
| **Synchronization** | Pulse-coupled oscillators: a flash nudges nearby flies' phases forward (`COUPLING_RADIUS` = 3 cells, `COUPLING_EPSILON` = 0.15) — neighbors gradually fall into unison, like real *Photinus carolinus* displays |
| **Concurrency cap** | **Only 1 of the 64 LEDs lit at a time** — glow halos off by default, so 1 fly = exactly 1 pixel; other fireflies wait for the single free slot |

### Improvements over the first port

- **Colorful flies:** each firefly gets a random vivid hue (full RGB spectrum,
  saturation ≥ 200/255) — re-rolled after every fade cycle.
- **No side-by-side fireflies:** placement enforces Chebyshev distance ≥ 2,
  so no two fireflies are orthogonally or diagonally adjacent.
- **Digital RC emulation:** addressable LEDs have no variable capacitors or
  resistors, so each firefly gets its own randomized digital "components":
  - **digital capacitance** → per-firefly fade time constant (`FADE_MS_MIN`–`FADE_MS_MAX`, 500–1300 ms — scaled ×1.47 for the 1000µF bench capacitor, was tuned for 680µF)
  - **digital resistance/drive** → per-firefly peak brightness (`PEAK_BRIGHTNESS_MIN/MAX_PERCENT`, 60–100%)

### Digital substitutions for the analog jar

The original jar fades each LED through a physical RC capacitor discharge
(High-Z pin trick). On addressable LEDs there is no capacitor — the port
substitutes:

- **Analog capacitor fade → exponential brightness decay** with a
  **per-firefly time constant** (`FADE_MS_MIN`–`FADE_MS_MAX`) — the digital
  capacitance of the port.
- **One LED per channel → one glowing cell per firefly** on random, spaced
  grid positions (Chebyshev distance ≥ 2 — never side by side).
- **Soft glow halos** (`GLOW_RADIUS`, `GLOW_FALLOFF_PERCENT`) soften single
  pixels into firefly-like points with additive compositing.

### Synchronization behavior

Each firefly is a **phase oscillator** accumulating at its own intrinsic rate
(`1/idleDuration` — every fly keeps its natural tempo). When a firefly
flashes, every IDLE firefly within `COUPLING_RADIUS` gets its phase nudged
forward by `COUPLING_EPSILON` (pulse coupling, Mirollo–Strogatz style).
Neighbors that observe each other's flashes gradually **fall into unison** —
the synchronized displays real *Photinus carolinus* fireflies are famous
for, emerging from local coupling with no central conductor. Swarm flashes
couple too. Tunables: `COUPLING_RADIUS` (3 cells), `COUPLING_EPSILON`
(0.15 per flash).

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
const uint8_t MAX_CONCURRENT_FLIES = 1;  // cap = lit LEDs (1 of 64)
const uint16_t CHARGE_MIN_MS = 120;      // flash duration range
const uint16_t CHARGE_MAX_MS = 600;
const uint8_t CHARGE_VARIATION_PERCENT = 30;  // wide flash randomization
const uint16_t IDLE_MIN_MS = 3000;       // natural rest range
const uint16_t IDLE_MAX_MS = 12000;
const uint16_t FADE_MS_MIN = 500;        // digital capacitance (1000uF-scaled)
const uint16_t FADE_MS_MAX = 1300;
const uint8_t PEAK_BRIGHTNESS_MIN_PERCENT = 60;  // digital drive range
const uint8_t GLOW_RADIUS = 0;           // 0 = one pixel per fly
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

- Firefly positions are assigned at boot (distinct, non-adjacent cells);
  reset the board to re-scatter them.
- Each firefly is a different color (random hue, re-rolled every cycle) —
  the jar's amber uniformity becomes a colorful swarm.
- Set `GLOW_RADIUS = 1` for soft halos — prettier, but each fly then lights
  up to 9 extra pixels, so the "3 lit LEDs" cap becomes a "3 flies" cap
  instead of a pixel cap. Default 0 keeps one pixel per fly.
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