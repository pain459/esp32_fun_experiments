# Patterns v3 - Ambient Nostalgia & Generative Art

Calm, crafted, alive: multi-frame animated 8-bit pixel-art sprites mixed with
procedural ambient effects, rotated in **shuffled-bag order** with smooth
transitions — at a barely-there brightness (2/255), hue-preserved via gamma
scaling so colors stay pure.

**Configured for ESP32-WROOM-32 (DevKit) + FastLED driver.**

## Wiring

| # | Wire | From → To |
|---|------|-----------|
| 1 | **Data** | ESP32 **GPIO 27** → 300–500Ω resistor (ESP32 end) → matrix **DIN** |
| 2 | **+5V** | PSU **(+) → matrix 5V** |
| 3 | **GND** | PSU **(−)** ↔ **ESP32 GND** ↔ **matrix GND** — one common rail |

Plus a 470–1000µF capacitor across the 5V/GND rails near the matrix.

## The Pattern Library (14 entries in the shuffle bag)

| # | Pattern | Type | Frames | Motion / animation |
|---|---------|------|--------|--------------------|
| 1 | pacman | sprite | 3 | chomp cycle (closed→half→wide), horizontal sway |
| 2 | ghost | sprite | 2 | skirt wiggle, eyes shift left/right |
| 3 | space_invader | sprite | 2 | arm/leg march, horizontal sway |
| 4 | coin | sprite | 4 | spin illusion (full→3/4→edge→3/4) |
| 5 | heart | sprite | 2 | lub-dub pulse + sine breathing glow |
| 6 | campfire | sprite | 4 | red/orange/yellow/white ember flicker |
| 7 | rain_cloud | sprite | 2 | falling raindrops |
| 8 | mushroom | sprite | 1 | vertical bounce |
| 9 | pokeball | sprite | 2 | blinking center button |
| 10 | creeper | sprite | 2 | occasional eye blink |
| 11 | triforce | sprite | 1 | traveling white shimmer along edges |
| 12 | tetris_drop | sprite | 1 | T-piece drops row-by-row |
| 13 | fireflies | procedural | — | warm-gold twinkles, sine envelopes, slow drift |
| 14 | aurora | procedural | — | slow plasma field (blues/teals/greens) |

Every pattern plays **exactly once per cycle** in random order (Fisher-Yates
shuffle bag), with no back-to-back repeats across cycle boundaries. Transitions
vary per pattern: crossfade, horizontal wipe, or vertical curtain (smoothstep
easing). Per-pattern `holdMs` (3.5–5 s) and `frameMs` are tunable in the
`PATTERNS[]` table.

## Quick Tuning Guide

- **Brightness:** `GLOBAL_BRIGHTNESS` (top of `src/main.cpp`) — current value
  2 is a barely-there ambient glow; raise toward 10–20 for a room-lit look.
  The `hueScale()` gamma renderer keeps hues pure at any level.
- **Hold / pace:** per-pattern `holdMs` in the `PATTERNS[]` table controls how
  long each pattern stays up; `LOGO_FADE_IN_MS` / `LOGO_FADE_OUT_MS` control
  transition speed; `frameMs` per pattern controls sprite animation speed.
- **Add a new sprite:** copy any `*_FRAMES` array as an 8×8 char grid
  (`.` = off, `1`–`6` = palette index), add it to `PATTERNS[]` with a palette
  — `NUM_PATTERNS` updates automatically via `sizeof`.

## Optional Touch Interaction

Set `#define ENABLE_TOUCH_SKIP 1` and wire a touch pad to **GPIO 4**:
tap = skip to next pattern, long press = toggle brightness 2 ↔ 12.

## Installation

```bash
pio run --target upload --upload-port /dev/ttyUSB0
```

## Notes

- Fully non-blocking (~60 FPS frame limiter, `millis()` timing) so FastLED's
  temporal dithering works and the data line isn't flooded.
- Sprites are drawn with direct assignment (`=`) after `clearAll()` — no
  accumulation drift.
- No heap allocations in `loop()`; all pattern data is static/const.
- If colors look wrong, try `GRB` → `RGB` in the `FastLED.addLeds` call.

## License

Open source - use it, modify it, share it!