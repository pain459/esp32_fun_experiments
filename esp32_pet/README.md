# ESP32-Pet

A touch-controlled virtual pet on ESP32-S3: pet it, feed it, and play with it.
The pet lives on a small OLED, has moods, needs that decay over time, and
vocalises through a passive buzzer.

- **Board:** ESP32-S3 (16 MB flash / 8 MB PSRAM module — `esp32-s3-devkitc-1-n16r8`)
- **Framework:** PlatformIO + Arduino (same convention as `fireflyjar`)
- **Inputs:** 3x TTP223B capacitive touch modules
- **Display:** SSD1306 128x64 OLED over I2C
- **Sound:** Passive buzzer driven by LEDC (melodies: chirps, purrs, whines, fanfares)

## Pin layout (40-pin ESP32-S3 board)

Chosen GPIOs avoid strapping pins (0/3/45/46), SPI flash (26–32) and USB (19/20).

### TTP223B capacitive touch modules (SIG / VCC / GND)

| Module pin | Function              | Board pin |
|------------|-----------------------|-----------|
| SIG        | Digital output (HIGH = touched) | GPIO 4 — PET  |
| SIG        | Digital output (HIGH = touched) | GPIO 5 — FEED |
| SIG        | Digital output (HIGH = touched) | GPIO 6 — PLAY |
| VCC        | Power                 | 3V3       |
| GND        | Ground                | GND       |

### OLED SSD1306 128x64, 4-pin (GND / VDD / SCK / SDA)

| Module pin | Board pin |
|------------|-----------|
| SDA        | GPIO 8    |
| SCK        | GPIO 9    |
| VDD        | 3V3       |
| GND        | GND       |

I2C address 0x3C (change `OLED_I2C_ADDR` at the top of `src/main.cpp` if yours is 0x3D).

### Passive buzzer module (S / V / G)

| Module pin | Board pin |
|------------|-----------|
| S          | GPIO 10   |
| V          | 3V3 (or 5V — louder) |
| G          | GND       |

All pins and timing constants live at the **top of `src/main.cpp`** for easy tuning.

## How the pet works

A non-blocking finite state machine (all `millis()`-based, no `delay()`). The
OLED shows an emoji-style face drawn with crisp geometric primitives (rounded
rects, thick arcs, slanted masks) on a pure black background, with a **consistent
large eye footprint across every emotion** so the face stays cohesive.

**States (emotional ladder):**
- **IDLE** — awake default: two large vertically-elongated rounded-rectangle
  eyes + a small dash mouth. Blinks periodically and shifts its gaze to feel
  alive. Tracks `lastInteractionTime`.
- **WANT_PLAY** — random interval (`WANT_PLAY_MIN_MS`–`MAX_MS`, 45–120s): rising
  chirp + eager bouncing eyes + wiggly mouth. Touch → HAPPY. Ignored → SAD.
- **SAD** — neglected: eyes masked by **black right-triangles cutting the
  outer-top corners** (`\ /` droop) + frown + slow blink + downward gaze.
  Touch → HAPPY. Ignored → DISAPPOINTED.
- **DISAPPOINTED** — heavier neglect: **top ~45% flatly masked** (half-closed
  eyelids) + eyes lowered + slow sigh dip + tiny offset mouth. Ignored → ANGRY.
- **ANGRY** — grumpy: eyes masked by **black triangles cutting the inner-top
  corners** (`/ \` furrow toward the nose) + tight mouth + small shudder.
  Touch → HAPPY. Ignored → RAGE.
- **RAGE** — steep/lower furrow masks cutting ~half the eye + **gritting-teeth
  mouth** + rapid horizontal shake. Ignored → SLEEP (gives up).
- **HAPPY** — any fresh touch: keeps the **full white rounded-rect eyes** and
  animates a **black cheek-push circle** sliding up from below to carve a soft
  smiling crescent (organic smile, eased over `HAPPY_ENTER_MS`, held
  `HAPPY_HOLD_MS`) + a smile mouth + gentle bounce; trill (cooldown-limited).
  Resets timers/counters. Returns to IDLE by sliding the circle back down
  (`HAPPY_EXIT_MS`) + flattening the mouth.
- **SLEEP** — after `SLEEP_TIMEOUT_MS` (3 min): an expressive, living sleep.
  Smooth entry (`SLEEP_DROOP_MS` 600ms: half-closed → heavy blink → sink),
  then thick **bowed resting lids** (`˘ ˘`, same eye footprint, below the
  awake centre line) driven by a **~4s sine breathing loop** (face lifts 1–2px
  on inhale; mouth syncs: relaxed dot on inhale → tiny hollow sigh-oval on
  exhale). Random **micro-movements** every 8–15s: REM twitch (1px lid
  flutter), cozy head shift (3px eased drift + hold + ease back), happy dream
  flicker (lids curl up + smile ~1s). Three **staggered growing zzz** (small
  z → medium z → big Z) drift up-right with sinus sway and fade near the top.
- **WAKING** — touch while asleep: a smooth multi-stage organic wake —
  **stirring** (closed lines nudge up + expand, `WAKE_STIR_MS`) → **heavy
  eyelids** (grow + top-45% mask, `WAKE_HEAVY_MS`) → **groggy blink** (crisp
  2px blink, hold `WAKE_BLINK_HOLD_MS`, then full open) → HAPPY. Zzz stops on touch.

Expressions use the guide's **black-triangle-mask** technique: draw the white
rounded-rect eye first, then slice eyelids with black triangles/rects — crisp at
any resolution, with a consistent eye footprint across every emotion.

Touch is debounced and distinguishes a **fresh** touch (rising edge) from a
**held** touch. Audio is a non-blocking LEDC tone sequencer stepped from
`sound.tick()`, so eye and zzz animations stay smooth.

## Project layout

```
esp32_pet/
├── platformio.ini
└── src/
    ├── main.cpp     # CONFIG (pins + timing) + 7-state FSM + touch debounce + emoji face
    └── Sound.h/.cpp # LEDC passive-buzzer non-blocking tone sequencer
```

All pins and timing constants are at the top of `main.cpp`.

## Build & flash

```sh
pio run -d esp32_pet          # build
pio run -d esp32_pet -t upload   # build + flash (adjust upload_port if needed)
pio device monitor -d esp32_pet
```

First build downloads the espressif32 platform and the U8g2 library.