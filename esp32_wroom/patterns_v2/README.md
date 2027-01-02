# Patterns v2 - Nostalgia Logo Parade

Classic 8-bit pixel-art logos displayed **one after another in shuffled-bag
order** on the 8×8 WS2812B matrix — every logo appears exactly once per
cycle, with smooth fade-in/fade-out transitions (smoothstep easing) and
subtle 2-frame idle animations. Pure nostalgia, no music sync needed.

**Configured for ESP32-WROOM-32 (DevKit) + FastLED driver.**

## Hardware Requirements

- **Microcontroller:** ESP32-WROOM-32 (DevKit board)
- **LED Matrix:** WS2812B-64 (8×8 panel, 64 addressable LEDs)
- **Data GPIO:** GPIO 27 (configurable in `src/main.cpp`)
- **Power:** 5V supply sized for your brightness (64 full-white LEDs ≈ 4A;
  `GLOBAL_BRIGHTNESS` default 110/255 keeps typical use modest).

## Wiring

![Wiring diagram](../rgb_dancefloor/wiring.png)

Same wiring as the other matrix projects:

| # | Wire | From → To |
|---|------|-----------|
| 1 | **Data** | ESP32 **GPIO 27** → 300–500Ω resistor (ESP32 end) → matrix **DIN** |
| 2 | **+5V** | PSU **(+) → matrix 5V** |
| 3 | **GND** | PSU **(−)** ↔ **ESP32 GND** ↔ **matrix GND** — one common rail |

Plus a 470–1000µF capacitor across the 5V/GND rails near the matrix.

## The Parade

Ten logos, each faded in (~0.5 s), held ~3.5 s with a subtle idle animation,
faded out (~0.5 s), then the next from a **Fisher-Yates shuffle bag** —
every logo plays exactly once per cycle in random order, and the cycle
boundary never repeats the same logo twice in a row:

| # | Logo | Colors |
|---|------|--------|
| 1 | **pacman** | yellow |
| 2 | **space_invader** | green |
| 3 | **mushroom** (1-UP) | red / white / tan |
| 4 | **pokeball** | red / black / white |
| 5 | **creeper** | green / black |
| 6 | **triforce** | gold |
| 7 | **heart** | red |
| 8 | **star** | yellow |
| 9 | **ring** | gold |
| 10 | **tetris_t** | purple |

Sprites are stored as 8×8 string arrays (`.` = off, digits = palette index),
so adding a new logo is a 10-line affair: append a `Logo` entry with its
pixel rows and palette.

## Installation

### Using PlatformIO (Recommended)

1. Install [PlatformIO](https://platformio.org/) for VS Code or CLI
2. Open the `patterns_v2` folder in PlatformIO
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

```cpp
#define DATA_PIN 27
const uint8_t GLOBAL_BRIGHTNESS = 2;    // user preference: dim ambient glow
const uint16_t LOGO_FADE_IN_MS = 500;   // fade-in length
const uint16_t LOGO_HOLD_MS = 3500;     // how long each logo stays up
const uint16_t LOGO_FADE_OUT_MS = 500;  // fade-out length
const uint16_t ANIM_FRAME_MS = 450;     // idle animation frame rate
```

## Debug Mode

```cpp
#define DEBUG_LOG 1
```
Serial Monitor at 115200 prints each logo as it takes the floor.

## Startup Self-Test

Row-by-row sweep in **R, G, and B** — visual confirmation that every LED
sub-channel and the data line work. (At `GLOBAL_BRIGHTNESS = 2` the sweep is
very faint by design.)

## Notes

- Fully non-blocking (`millis()` timing, no `delay()` in the loop).
- If colors look wrong, try `GRB` → `RGB` in the `FastLED.addLeds` call.
- To add your own logo: append an entry to the `LOGOS[]` array — 8 strings
  of 8 chars plus a palette. The parade picks it up automatically.

## License

Open source - use it, modify it, share it!

## Troubleshooting

**Matrix dark / partial lighting:**
- Common ground, data continuity, series resistor — see the dancefloor README

**Logo looks wrong / mirrored:**
- Check `SERPENTINE_LAYOUT` matches your panel wiring