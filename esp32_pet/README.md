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
  chirp + eager bouncing eyes + wiggly mouth. Gesture → reaction. Ignored → SAD.
- **SAD** — neglected: eyes masked by **black right-triangles cutting the
  outer-top corners** (`\ /` droop) + frown + slow blink + downward gaze.
  Gesture → reaction. Ignored → DISAPPOINTED.
- **DISAPPOINTED** — heavier neglect: **top ~45% flatly masked** (half-closed
  eyelids) + eyes lowered + slow sigh dip + tiny offset mouth. Ignored → ANGRY.
- **ANGRY** — grumpy: eyes masked by **black triangles cutting the inner-top
  corners** (`/ \` furrow toward the nose) + tight mouth + small shudder.
  Gesture → reaction. Ignored → RAGE.
- **RAGE** — steep/lower furrow masks cutting ~half the eye + **gritting-teeth
  mouth** + rapid horizontal shake. Ignored → SLEEP (gives up).
- **HAPPY** — **hold-driven petting** (long hold ≥ `LONG_HOLD_MS`): keeps the
  **full white rounded-rect eyes** and animates a **black cheek-push circle**
  sliding up from below to carve a soft smiling crescent (organic smile, eased
  over `HAPPY_ENTER_MS`) + a smile mouth + a gentle **slow** cozy bounce
  (`HAPPY_COZY_MS`). Happy tone plays **once on entry** (cooldown-limited),
  never spammed while held. The smile lives **as long as the finger stays on
  the pad**; on release the circle slides back down to IDLE over `HAPPY_EXIT_MS`.
- **CURIOUS** — **single tap** (quick poke): eyes widen slightly (+12%) and
  glance up toward the touch sensor for `CURIOUS_DURATION_MS` (600ms), with a
  short soft "boop" blip. While asleep, any press wakes immediately (no tap
  window) via the WAKING sequence.
- **EXCITED** — **double tap** (playful pat): organic smile eyes + a quick
  **double-hop** vertical bounce (2× ~3px hops) + a cheerful rising
  double-chirp, for `EXCITED_DURATION_MS` (1.2s). Resets `lastInteractionTime`
  and the ignored/sad counters.
- **SLEEP** — after `SLEEP_TIMEOUT_MS` (3 min): an expressive, living sleep.
  Smooth entry (`SLEEP_DROOP_MS` 600ms: half-closed → heavy blink → sink),
  then thick **bowed resting lids** (`˘ ˘`, same eye footprint, below the
  awake centre line) driven by a **~4s sine breathing loop** (face lifts 1–2px
  on inhale; mouth syncs: relaxed dot on inhale → tiny hollow sigh-oval on
  exhale). Random **micro-movements** every 8–15s: REM twitch (1px lid
  flutter), cozy head shift (3px eased drift + hold + ease back), happy dream
  flicker (lids curl up + smile ~1s). Three **staggered growing zzz** (small
  z → medium z → big Z) drift up-right with sinus sway and fade near the top.
- **WAKING** — press while asleep (immediate, no tap window): a smooth
  multi-stage organic wake — **stirring** (closed lines nudge up + expand,
  `WAKE_STIR_MS`) → **heavy eyelids** (grow + top-45% mask, `WAKE_HEAVY_MS`) →
  **groggy blink** (crisp 2px blink, hold `WAKE_BLINK_HOLD_MS`, then full open)
  → contented settle. Zzz stops on touch.

**Gesture classifier** (`tickGesture`, all thresholds at the top of `main.cpp`):
the TTP223 pads are debounced (25–40ms) and combined into ONE sensor (any pad
HIGH = touched), then classified non-blocking from `millis()`:
- **Single tap** — press released < `TAP_MAX_MS` (300ms), no follow-up tap
  within `TAP_WINDOW_MS` (350ms) → CURIOUS + boop.
- **Double tap** — two quick taps within the window → EXCITED + double-chirp.
- **Triple tap / rapid poke** — 3+ taps within the window → ANGRY (grumpy
  masks + zig-zag mouth + shudder) + low double-buzz, held `GRUMPY_HOLD_MS`
  (1.5s) then calms to IDLE (does NOT escalate the RAGE ladder).
- **Long hold (petting)** — held ≥ `LONG_HOLD_MS` (500ms) → HAPPY for as long
  as the finger stays down; release slides the smile back to IDLE.
The tap window only delays **single-tap classification** — waking from SLEEP
and starting a LONG_HOLD reaction fire immediately on the press/hold edge.
Every valid gesture resets the sleep inactivity timer.

Expressions use the guide's **black-triangle-mask** technique: draw the white
rounded-rect eye first, then slice eyelids with black triangles/rects — crisp at
any resolution, with a consistent eye footprint across every emotion.

Touch is debounced and classified into **gestures** (tap / double / triple /
long hold) by a non-blocking `millis()` classifier. Audio is a non-blocking
LEDC tone sequencer stepped from `sound.tick()`, so eye and zzz animations
stay smooth.

## Wiring notes

The gesture classifier needs **no wiring changes** — all three TTP223B pads
act as ONE sensor (any pad HIGH = touched), so the existing PET/FEED/PLAY
wiring on GPIO 4/5/6 works as-is. TTP223B modules ship with the **active-HIGH
jumper** by default, matching the firmware's `digitalRead == HIGH` logic. If
you prefer a single sensor, wire one module's SIG to any one of GPIO 4/5/6
and leave the others unconnected. Keep pads away from the buzzer's GPIO 10
wire to avoid capacitive crosstalk, and keep the I2C runs (GPIO 8/9) short.

- **THINKING** — the brain decided on its own (not a touch reflex): eyes keep
  the same footprint, shifted slightly **up-right** with a thin ~22% top squint
  mask; **staggered thinking dots** (`•` → `• •` → `• • •`) appear near the top
  corner; the mouth becomes a tiny dash shifted aside. Lasts `THINKING_MS`
  (500ms), then smoothly enters the winning expression.

## Offline Brain (utility-based "thinking", 100% on-device)

`Brain.h/.cpp` — no Wi-Fi/HTTP/LLM; everything `millis()`-driven:

- **Internal drives (0–100):** `energy` (drains awake ~5min 100→25, recharges
  in SLEEP), `affection` (grows with petting, slowly decays when ignored),
  `boredom` (rises in IDLE, drops on interaction), `curiosity` (spikes on
  quick taps/waking, decays), `annoyance` (rapid pokes / repeated low-energy
  wakes), and derived `mood` (affection·0.5 + energy·0.3 − boredom·0.2).
- **Decision engine:** every `BRAIN_TICK_MS` (2s) while awake, candidate states
  are utility-scored (`score(SLEEP)` rises sharply as energy < 25;
  `score(WANT_PLAY)` from boredom + energy + `playReward`; `score(SAD)` from
  low affection + high boredom; `score(ANGRY)` from annoyance / repeated
  low-energy wakes; `score(CURIOUS)` from curiosity spikes) plus small random
  jitter — the pet feels organic, never rigidly timed. A winner plays
  THINKING, then the winning expression. Replaces the old random WANT_PLAY timer.
- **Habit learning (NVS / `Preferences.h`):** `playReward` (raised when petted
  shortly after WANT_PLAY, lowered when ignored — adjusts play eagerness) and
  `interactionCount` (total valid touches — the pet becomes **more affectionate**
  and **quicker to smile** over time). Written **only** every 5 minutes and
  before entering SLEEP — never per-tick.
- **Single entry point:** all touch gestures route through `onBrainEvent()`.
  `BrainEvent` includes placeholders `EVENT_SLIDE/SHAKE/LIFT/CLAP` so an
  accelerometer/audio sensor plugs into the same brain logic later.

## Project layout

```
esp32_pet/
├── platformio.ini
└── src/
    ├── main.cpp     # CONFIG (pins + timing) + 12-state FSM + gesture classifier + emoji face
    ├── Brain.h/.cpp # offline brain: drives, utility decisions, NVS habit learning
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