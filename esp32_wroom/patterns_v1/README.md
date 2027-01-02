# Patterns v1 - ESP32-WROOM-32 + WS2812B-64 Matrix

A playful collection of light patterns for the 8×8 WS2812B matrix — pure
fun, no music sync needed. Eight patterns rotate on a randomized schedule
(5–12 s each), always switching to a *different* random pattern.

**Configured for ESP32-WROOM-32 (DevKit) + FastLED driver.**

## Hardware Requirements

- **Microcontroller:** ESP32-WROOM-32 (DevKit board)
- **LED Matrix:** WS2812B-64 (8×8 panel, 64 addressable LEDs)
- **Data GPIO:** GPIO 27 (configurable in `src/main.cpp`)
- **Power:** 5V supply sized for your brightness — 64 LEDs at full white
  draw ~4A; `GLOBAL_BRIGHTNESS` (default 100/255) keeps typical use modest.

## Wiring

![Wiring diagram](../rgb_dancefloor/wiring.png)

Same wiring as the dancefloor project:

| # | Wire | From → To |
|---|------|-----------|
| 1 | **Data** | ESP32 **GPIO 27** → 300–500Ω resistor (ESP32 end) → matrix **DIN** |
| 2 | **+5V** | PSU **(+) → matrix 5V** |
| 3 | **GND** | PSU **(−)** ↔ **ESP32 GND** ↔ **matrix GND** — one common rail |

Plus a 470–1000µF capacitor across the 5V/GND rails near the matrix.

## Patterns

| # | Pattern | Behavior |
|---|---------|----------|
| 1 | **game_of_life** | Conway's Game of Life on a toroidal 8×8 grid — cells colored by age (green → yellow → white-hot), auto re-seeds on stagnation |
| 2 | **bouncing_ball** | DVD-style bouncing dot with a whitened core and fading trail; new random color each visit |
| 3 | **matrix_rain** | Falling code-rain columns with green-white heads and fading trails |
| 4 | **fireworks** | Random bursts bloom as expanding rings, fade, and respawn (max 3 active) |
| 5 | **sine_scanner** | A bright wave band sweeps the floor in rainbow columns |
| 6 | **random_walk** | A drunk ember pixel wanders the grid leaving a fading trail |
| 7 | **hue_rotation** | The whole grid slowly cycles through the spectrum |
| 8 | **spiral_arms** | Three rotating spiral arms around the center |

## Installation

### Using PlatformIO (Recommended)

1. Install [PlatformIO](https://platformio.org/) for VS Code or CLI
2. Open the `patterns_v1` folder in PlatformIO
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
const uint8_t GLOBAL_BRIGHTNESS = 100;   // current cap
const uint16_t PATTERN_MIN_MS = 5000;    // schedule range
const uint16_t PATTERN_MAX_MS = 12000;
```

Per-pattern tuning (step rates, speeds, fade amounts, densities) is grouped
in the same configuration block.

## Debug Mode

```cpp
#define DEBUG_LOG 1
```
Serial Monitor at 115200 shows pattern switches.

## Startup Self-Test

Row-by-row white sweep across all 64 LEDs — visual confirmation that every
LED and the data line work.

## Notes

- All patterns are fully non-blocking (`millis()` timing, ~50 fps engine).
- If colors look wrong, try `GRB` → `RGB` in the `FastLED.addLeds` call.
- `GLOBAL_BRIGHTNESS` scales every color channel before the frame is pushed.

## License

Open source - use it, modify it, share it!

## Troubleshooting

**Matrix dark / partial lighting:**
- Common ground, data continuity, series resistor — see the dancefloor README

**Game of Life freezes:**
- It auto re-seeds after 6 stagnant generations; if it looks stuck, check
  `GOL_STEP_MS` isn't too large

**Patterns switch too fast/slow:**
- Adjust `PATTERN_MIN_MS` / `PATTERN_MAX_MS`