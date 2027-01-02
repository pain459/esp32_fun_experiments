# RGB Dancefloor - ESP32-WROOM-32 + WS2812B-64 Matrix

A beat-driven dancefloor simulator for the **WS2812B-64** 8×8 addressable LED
matrix, driven by an ESP32-WROOM-32. Six rotating light patterns keep the floor
moving to a virtual 125 BPM beat — all timing is non-blocking.

**Configured for ESP32-WROOM-32 (DevKit) + FastLED driver.**

## Hardware Requirements

- **Microcontroller:** ESP32-WROOM-32 (DevKit board)
- **LED Matrix:** WS2812B-64 (8×8 panel, 64 addressable LEDs)
- **Data GPIO:** GPIO 27 (configurable in `src/main.cpp`)
- **Power:** 5V supply sized for your brightness — 64 LEDs at full white draw
  ~4A. `GLOBAL_BRIGHTNESS` (default 70/255) keeps typical use under ~1.5A.

## Wiring

![Wiring diagram](wiring.png)

| # | Wire | From → To | Color in diagram |
|---|------|-----------|------------------|
| 1 | **Data** | ESP32 **GPIO 27** → 300–500Ω resistor (at the ESP32 end) → matrix **DIN** | orange |
| 2 | **+5V** | PSU **(+) → matrix 5V** — PSU feeds the matrix *only* | red |
| 3 | **GND** | PSU **(−)** ↔ **ESP32 GND** ↔ **matrix GND** — one common ground rail | black |

Plus a **470–1000µF capacitor** across the 5V/GND rails, physically near the
matrix (absorbs flash inrush from the strobe pattern).

```
ESP32 GPIO 27 ── 300-500Ω resistor ──► DATA IN (matrix)
5V supply (+)  ──────────────────────► 5V  (matrix)
5V supply (−)  ──┬────────────────────► GND (matrix)
                 └────────────────────► GND (ESP32 DevKit)
```

- **Common ground** between the 5V supply and the ESP32 is mandatory.
- Add a **470–1000µF capacitor** across the 5V/GND rails near the matrix to
  absorb inrush when patterns flash.
- Feed power to the matrix at **both ends** if the panel has dual power pads —
  single-end feeding can dim the far corners at high brightness.
- The 300–500Ω series resistor on the data line protects the first LED and
  reduces edge ringing on long jumper wires.

## Pixel Mapping

WS2812B-64 panels use **serpentine** wiring: row 0 runs left→right, row 1
right→left, and so on. `pixXY(x, y)` in `src/main.cpp` translates grid
coordinates to the physical LED index. If your panel happens to be wired
row-major, set `SERPENTINE_LAYOUT = false`.

## Patterns

The scheduler runs one pattern for a random 6–14 seconds, then switches to a
different random pattern. All patterns share the beat clock (`BEAT_BPM`).

| # | Pattern | Behavior |
|---|---------|----------|
| 1 | **saturday_night_fever** | 2×2 disco tiles pop in saturated neon (magenta/cyan/yellow/electric blue), fade out smoothly via `fadeToBlackBy` |
| 2 | **bass_ripples** | Square rings expand from the center on every beat — vaporwave palette, hypnotic tunnel |
| 3 | **spectrum_analyzer** | 8 noise-driven EQ columns (`inoise8` Perlin), green→yellow→red gradient, white falling-peak dots |
| 4 | **disco_ball** | Rotating cross beam spinning around the center, bright core with pastel shimmering trail |
| 5 | **corner_strobe** | Alternating quadrant bursts (TL+BR vs TR+BL), sharp white vs deep purple/blue — club drop |
| 6 | **pacman_chaser** | Neon train chasing along the perimeter, spiraling ring by ring inward, white burst at the center |
| 7 | **lava_plasma** | 2D Perlin plasma (`inoise8(x, y, z)`) morphing through deep violet → hot pink → fiery orange |
| 8 | **starlight_sparkle** | Midnight-blue base layer with crisp white and gold glitter sparkles fading like camera flashes |

## Installation

### Using PlatformIO (Recommended)

1. Install [PlatformIO](https://platformio.org/) for VS Code or CLI
2. Open the `rgb_dancefloor` folder in PlatformIO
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
const uint8_t LED_PIN = 27;             // data line
const bool SERPENTINE_LAYOUT = true;    // panel wiring order
const uint8_t GLOBAL_BRIGHTNESS = 70;   // current cap (0-255)
const uint16_t BEAT_BPM = 125;          // dancefloor tempo
const uint16_t PATTERN_MIN_MS = 6000;   // pattern switch range
const uint16_t PATTERN_MAX_MS = 14000;
const uint16_t STROBE_FLASH_MS = 90;    // strobe flash length
```

Per-pattern tuning (decay rates, rise/fall speeds, wipe speed, rain speeds)
is grouped in the same configuration block.

## Debug Mode

Enable debug output by changing:
```cpp
#define DEBUG_LOG 1
```
Then open Serial Monitor at 115200 baud to see pattern switches.

## Behavior

### Startup Self-Test
- Row-by-row white sweep across all 64 LEDs — visual confirmation that every
  LED and the data line work.

### Runtime
- Pattern engine renders at ~50 fps (`FRAME_INTERVAL_MS = 20`)
- Beat clock at 125 BPM drives strobe, checker, twinkle and equalizer hits
- Pattern selection uses `esp_random()` hardware entropy

## Notes

- Lower `GLOBAL_BRIGHTNESS` if your supply browns out — the cap scales every
  color channel before the frame is pushed to the strip.
- GPIO 27 is a safe choice on WROOM-32 boards; avoid 6–11 (SPI flash) and
  strapping pins (0, 2, 15) for the data line.
- If colors look wrong (e.g. red/green swapped), your panel may use a
  different color order — try `GRB` → `RGB` in the `FastLED.addLeds` call.

## License

Open source - use it, modify it, share it!

## Troubleshooting

**Matrix dark / partial lighting:**
- Verify common ground between supply and ESP32
- Check the data line continuity and the series resistor
- Lower `GLOBAL_BRIGHTNESS` if the supply current-limits

**Colors scrambled or offset:**
- Your panel wiring may not be serpentine — flip `SERPENTINE_LAYOUT`
- Check `NEO_GRB` vs `NEO_RGB` color order

**Pattern switch feels too fast/slow:**
- Adjust `PATTERN_MIN_MS` / `PATTERN_MAX_MS`

**Uneven brightness across the panel:**
- Feed 5V at both ends of the matrix; add the bulk capacitor