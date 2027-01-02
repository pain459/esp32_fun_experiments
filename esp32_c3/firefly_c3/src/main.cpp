/**
 * Fireflies in a Jar - ESP32-C3 + WS2812B-64 (8x8 LED matrix)
 *
 * ESP32-C3 port of firefly_v2 (identical simulation behavior):
 * the analog capacitor fade-out becomes a digital exponential fade, and
 * each firefly is a glowing cell (with optional soft glow halo) on the grid.
 *
 * C3-specific changes vs the WROOM version:
 * - Data pin moved 27 -> 4 (GPIO 27 does not exist on the ESP32-C3).
 *   Adjust DATA_PIN below if your wiring uses a different GPIO.
 * - USB CDC on boot enabled (platformio.ini build flag) so DEBUG_LOG
 *   Serial output appears on the board's native USB port.
 * - FastLED picks the optimal driver automatically (RMT/SPI on the C3).
 *
 * Hardware: WS2812B-64 panel (8x8 matrix, 64 addressable LEDs)
 * Data GPIO: 4 (configurable below)
 *
 * Circuit:
 *   GPIO 4 -> 300-500 Ohm resistor -> DATA IN of the matrix
 *   Matrix 5V -> 5V supply (4A+ recommended for full white)
 *   Matrix GND -> supply GND (common ground with ESP32)
 *   Optional: 470-1000 uF capacitor across the 5V/GND rails near the matrix.
 *
 * Ported behavior (same state machine as fireflyjar_wroom):
 * - IDLE: 3-12 s rest with +/-30% variation (natural firefly cadence)
 * - FLASH: 120-600 ms charge with +/-30% variation (wide randomization)
 * - DOUBLE-BLINK: 10% chance, second pulse 300-800 ms after the first
 * - SWARM BURST: every 40-50 s, 2-3 fireflies flash in a staggered ripple
 * - CAP: at most 1 of the 64 LEDs lit at a time (glow halos off by default,
 *   so 1 fly = exactly 1 pixel); timings keep their natural randomized delays
 * - SYNCHRONIZATION: pulse-coupled oscillators (Mirollo-Strogatz style) —
 *   each fly is a phase oscillator; a flash nudges nearby flies' phases
 *   forward, so neighbors gradually fall into unison (the famous
 *   synchronized firefly displays, emergently)
 *
 * Improvements over the jar port:
 * - COLORFUL flies: each firefly gets a random vivid hue (full RGB)
 * - SPACING: no two fireflies side by side (Chebyshev distance >= 2)
 * - DIGITAL RC: no variable caps/resistors on addressable LEDs, so each
 *   firefly emulates its own capacitance (fadeMs 350-900) and drive
 *   current (peakBrightness 60-100%) per flash cycle
 *
 * Digital substitutions for the analog jar:
 * - Capacitor fade-out -> exponential brightness decay (per-firefly tau)
 * - One LED per channel -> one glowing cell per firefly on the grid
 * - Optional GLOW halos soften single pixels into firefly-like points
 *
 * Key Techniques:
 * - FastLED drives the strip (RMT on ESP32); brightness-scaled warm amber.
 * - Fully non-blocking millis() state machines, one per firefly.
 * - esp_random() hardware entropy for all randomized timings.
 */

#include <Arduino.h>
#include <esp_random.h>
#include <FastLED.h>
#include <WiFi.h>
#include <ArduinoOTA.h>
#include "wifi_secrets.h"   // WIFI_SSID / WIFI_PASS / OTA_HOSTNAME (gitignored)

// ============================================================================
// CONFIGURATION - Tunable Constants
// ============================================================================

// Data pin driving the WS2812B matrix. GPIO 27 does not exist on the
// ESP32-C3; GPIO 4 is a safe free pin on C3-DevKit boards. Change to
// match your physical wiring.
#define DATA_PIN 4

// Matrix geometry. WS2812B-64 panels are 8x8 with serpentine wiring
// (row 0 left->right, row 1 right->left, ...). Set SERPENTINE_LAYOUT to
// false only if your panel is wired row-major.
const uint8_t GRID_W = 8;
const uint8_t GRID_H = 8;
const bool SERPENTINE_LAYOUT = true;

// Global brightness cap (0-255). Fireflies are sparse; this can be higher
// than a full-matrix dancefloor without stressing the supply.
const uint8_t GLOBAL_BRIGHTNESS = 140;

// Frame rate of the render engine
const uint16_t FRAME_INTERVAL_MS = 20;  // ~50 fps

// Number of fireflies (mirrors the 10 LED channels of the jar)
const uint8_t NUM_FIREFLIES = 10;

// Pulse/charge duration range (milliseconds) - natural firefly flash length
const uint16_t CHARGE_MIN_MS = 120;
const uint16_t CHARGE_MAX_MS = 600;
const uint8_t CHARGE_VARIATION_PERCENT = 30;  // Randomize +/-30% - wide randomization

// Idle rest duration between flashes (milliseconds) - natural fireflies
// rest for many seconds between signals; ranges increased per user request
// for a more graceful, unhurried look
const uint16_t IDLE_MIN_MS = 4000;
const uint16_t IDLE_MAX_MS = 15000;

// HARD FLOOR: no inter-flash gap below this (user requirement: >= 4 s)
const uint16_t MIN_INTERFLASH_MS = 4000;

// Double-blink probability and timing (gap between the two pulses >= 4 s)
const uint8_t DOUBLE_BLINK_PROBABILITY = 10;  // percentage (0-100)
const uint16_t DOUBLE_BLINK_GAP_MIN_MS = 4000;
const uint16_t DOUBLE_BLINK_GAP_MAX_MS = 5500;

// Colorful fireflies: each firefly gets a random hue at boot (full RGB
// spectrum). Saturation floor keeps them vivid, not pastel.
const uint8_t FLY_SATURATION_MIN = 200;
const uint8_t FLY_SATURATION_MAX = 255;

// Digital RC emulation: addressable LEDs have no variable capacitors or
// resistors, so each firefly gets randomized digital "components" — its
// own fade time constant (emulated capacitance) and peak brightness
// (emulated drive current/resistance).
// Fade range = baseline (no bulk capacitor on the bench as of 2027-01-02;
// the 1000uF cap was removed). History: 680uF era used these same values;
// the 1000uF fit scaled them x1.47 (500-1300ms), now reverted per the
// hardware<->firmware lockstep rule (RC proportional to capacitance).
const uint16_t FADE_MS_MIN = 350;             // digital capacitance range
const uint16_t FADE_MS_MAX = 900;
const uint8_t PEAK_BRIGHTNESS_MIN_PERCENT = 60;  // digital resistance range
const uint8_t PEAK_BRIGHTNESS_MAX_PERCENT = 100;

// Concurrent LED cap: at most this many of the 64 LEDs lit at any moment.
// With GLOW_RADIUS = 0 each fly is exactly ONE pixel, so the cap means
// "1 fly = 1 LED". Busy fireflies wait for the next free slot.
const uint8_t MAX_CONCURRENT_FLIES = 1;

// Digital capacitor-fade cutoff: brightness below which a firefly counts
// as fully dark
const float FADE_CUTOFF = 0.02f;

// Synchronization behavior (pulse-coupled oscillators, Mirollo-Strogatz style):
// each firefly is a phase oscillator accumulating at its own intrinsic rate;
// when a firefly flashes, every IDLE firefly within COUPLING_RADIUS gets its
// phase nudged forward by COUPLING_EPSILON. Repeated nudges pull nearby
// flies toward unison — the famous synchronized firefly displays, emergently.
const uint8_t COUPLING_RADIUS = 3;     // Chebyshev distance for coupling
const float COUPLING_EPSILON = 0.15;   // phase nudge per observed flash

// Swarm burst event timing
const uint16_t SWARM_INTERVAL_MIN_MS = 40000;  // 40 seconds
const uint16_t SWARM_INTERVAL_MAX_MS = 50000;  // 50 seconds
const uint8_t SWARM_MIN_FIREFLIES = 2;
const uint8_t SWARM_MAX_FIREFLIES = 3;  // capped by MAX_CONCURRENT_FLIES
const uint16_t SWARM_STAGGER_MIN_MS = 200;
const uint16_t SWARM_STAGGER_MAX_MS = 400;

// Firefly glow: soft halo on neighbors of a lit cell. DEFAULT 0 = one
// pixel per fly, so MAX_CONCURRENT_FLIES caps the count of LIT LEDs
// (3 flies = 3 LEDs of 64). Set 1 for halos — prettier, but each fly then
// lights up to 9 extra pixels. Halo brightness falls off per ring.
const uint8_t GLOW_RADIUS = 0;
const uint8_t GLOW_FALLOFF_PERCENT = 35;  // brightness retained per ring away

// Startup self-test timing
const uint16_t SELFTEST_ROW_MS = 60;

// Debug logging (set to 1 to enable, 0 to disable)
#define DEBUG_LOG 0

#if DEBUG_LOG
  #define DEBUG_PRINT(x) Serial.print(x)
  #define DEBUG_PRINTLN(x) Serial.println(x)
#else
  #define DEBUG_PRINT(x)
  #define DEBUG_PRINTLN(x)
#endif

// ============================================================================
// LED STRIP + PIXEL MAPPING
// ============================================================================

const uint16_t NUM_LEDS = GRID_W * GRID_H;
CRGB leds[NUM_LEDS];

/**
 * Map (x, y) grid coordinates to the physical LED index.
 * Serpentine panels alternate row direction so each row reverses.
 */
uint16_t pixXY(uint8_t x, uint8_t y) {
  if (SERPENTINE_LAYOUT && (y & 1)) {
    return (uint16_t)(y * GRID_W + (GRID_W - 1 - x));
  }
  return (uint16_t)(y * GRID_W + x);
}

/**
 * HSV -> RGB conversion (hue 0-255, sat/val 0-255) for colorful fireflies.
 */
void hsv2rgb(uint8_t h, uint8_t s, uint8_t v, CRGB &out) {
  uint16_t hf = (uint16_t)((uint32_t)h * 255 / 256);
  uint8_t region = hf / 43;
  uint8_t remainder = (hf % 43) * 6;
  uint8_t p = (uint8_t)((v * (255 - s)) / 255);
  uint8_t q = (uint8_t)((v * (255 - ((s * remainder) / 255))) / 255);
  uint8_t t = (uint8_t)((v * (255 - ((s * (255 - remainder)) / 255))) / 255);
  switch (region) {
    case 0:  out = CRGB(v, t, p);   break;
    case 1:  out = CRGB(q, v, p);   break;
    case 2:  out = CRGB(p, v, t);   break;
    case 3:  out = CRGB(p, q, v);   break;
    case 4:  out = CRGB(t, p, v);   break;
    default: out = CRGB(v, p, q);   break;
  }
}

/**
 * Additively light one grid cell at a brightness fraction (0.0-1.0) in the
 * firefly's own color, saturating so overlapping glows never overflow.
 */
void addGlow(uint8_t x, uint8_t y, const CRGB &color, float brightness) {
  if (brightness <= 0.0f) return;
  if (x >= GRID_W || y >= GRID_H) return;
  uint8_t v = (uint8_t)(brightness * 255.0f);
  leds[pixXY(x, y)] += CRGB(
    (color.r * v) / 255,
    (color.g * v) / 255,
    (color.b * v) / 255);
}

// ============================================================================
// UTILITY FUNCTIONS
// ============================================================================

/**
 * Generate random number in range [min, max] using hardware entropy.
 */
uint16_t randomRange(uint16_t min, uint16_t max) {
  if (max <= min) return min;
  uint32_t range = max - min + 1;
  return min + (esp_random() % range);
}

/**
 * Apply random variation to a base value (+/- variation percent).
 */
uint16_t varyTiming(uint16_t baseValue, uint8_t variationPercent) {
  if (variationPercent == 0) return baseValue;
  int32_t variation = (baseValue * variationPercent) / 100;
  int32_t randomOffset = (esp_random() % (2 * variation + 1)) - variation;
  int32_t result = (int32_t)baseValue + randomOffset;
  if (result < 10) result = 10;
  if (result > 65535) result = 65535;
  return (uint16_t)result;
}

/**
 * CUSTOM PER-FLASH RANDOMIZER: draws this flash's inter-flash delay with
 * FRESH hardware entropy on every call — the delay is never reused between
 * flashes. Shape: uniform base range, plus a 15% chance of an extra-long
 * rest (natural fireflies pause irregularly). HARD FLOOR: the result is
 * never below MIN_INTERFLASH_MS (4 s), per user requirement.
 */
uint16_t nextFlashDelay() {
  uint32_t roll = esp_random();
  uint16_t span = IDLE_MAX_MS - IDLE_MIN_MS;
  uint16_t delay = IDLE_MIN_MS + (uint16_t)(roll % span);
  // Occasional long rest: natural fireflies don't keep a steady cadence
  if ((roll >> 16) % 100 < 15) {
    delay += randomRange(2000, 8000);
  }
  if (delay < MIN_INTERFLASH_MS) delay = MIN_INTERFLASH_MS;
  return delay;
}

/**
 * Clear the whole buffer.
 */
void clearAll() {
  for (uint16_t i = 0; i < NUM_LEDS; i++) leds[i] = CRGB::Black;
}

// ============================================================================
// FIREFLY STATE MACHINE (ported from fireflyjar_wroom)
// ============================================================================

enum FireflyState {
  IDLE,              // Waiting for next flash
  CHARGING,          // Flash at full brightness
  FADE,              // Digital capacitor fade-out (exponential decay)
  DOUBLE_FLASH_GAP,  // Waiting before the second flash of a double-blink
  SWARM_WAIT         // Waiting for stagger delay in a swarm burst
};

struct Firefly {
  uint8_t x;                 // cell on the matrix
  uint8_t y;
  CRGB color;                // this firefly's random hue
  uint16_t fadeMs;           // digital capacitance (fade time constant)
  uint8_t peakBrightness;    // digital drive level (0-255)
  float brightness;          // current rendered brightness (0.0-1.0)
  float phase;               // sync oscillator phase (0..1, flashes at >= 1)
  FireflyState state;
  unsigned long stateStartTime;
  unsigned long lastFlashStartMs; // when this fly last began flashing (floor check)
  uint16_t chargeDuration;
  uint16_t idleDuration;
  bool willDoubleBlink;
  uint16_t doubleBlinkGap;
};

Firefly fireflies[NUM_FIREFLIES];

// Swarm burst state
bool swarmActive = false;
unsigned long swarmStartTime = 0;
unsigned long nextSwarmTime = 0;
uint8_t swarmFireflies[NUM_FIREFLIES];
uint8_t swarmCount = 0;
unsigned long swarmStaggerDelays[NUM_FIREFLIES];

// Defined below; forward-declared so the swarm gate can use it
uint8_t countLitFireflies();
// Defined below; a flash nudges nearby flies' phases toward unison
void coupleNeighbors(uint8_t index);

/**
 * Roll fresh randomized timings and digital "components" for a firefly:
 * charge/idle durations, double-blink chance, its own fade time constant
 * (digital capacitance), peak drive level (digital resistance), and hue.
 */
void rollTimings(Firefly &fly) {
  uint16_t baseCharge = randomRange(CHARGE_MIN_MS, CHARGE_MAX_MS);
  fly.chargeDuration = varyTiming(baseCharge, CHARGE_VARIATION_PERCENT);

  // Custom per-flash randomizer: FRESH entropy for every flash, never
  // reused; hard floor MIN_INTERFLASH_MS (1 s) between flashes
  fly.idleDuration = nextFlashDelay();

  fly.willDoubleBlink = (esp_random() % 100) < DOUBLE_BLINK_PROBABILITY;
  fly.doubleBlinkGap = randomRange(DOUBLE_BLINK_GAP_MIN_MS, DOUBLE_BLINK_GAP_MAX_MS);

  // Digital RC: each firefly emulates its own capacitor + drive level
  fly.fadeMs = randomRange(FADE_MS_MIN, FADE_MS_MAX);
  fly.peakBrightness = (uint8_t)(
    (255UL * randomRange(PEAK_BRIGHTNESS_MIN_PERCENT, PEAK_BRIGHTNESS_MAX_PERCENT)) / 100);

  // Colorful firefly: random hue, vivid saturation
  hsv2rgb((uint8_t)(esp_random() & 0xFF),
           (uint8_t)randomRange(FLY_SATURATION_MIN, FLY_SATURATION_MAX),
           255, fly.color);

  // Fresh sync cycle: phase starts at zero (intrinsic rate comes from
  // idleDuration, so each fly keeps its own natural tempo)
  fly.phase = 0.0f;
}

/**
 * Assign each firefly a distinct cell on the matrix with strict spacing:
 * Chebyshev distance >= 2, so NO two fireflies are ever side by side
 * (orthogonal or diagonal neighbors excluded), with retry fallback.
 */
void placeFireflies() {
  bool placed[NUM_LEDS] = {false};

  for (uint8_t i = 0; i < NUM_FIREFLIES; i++) {
    uint8_t x = 0, y = 0;
    bool ok = false;
    for (uint8_t attempt = 0; attempt < 64 && !ok; attempt++) {
      x = esp_random() % GRID_W;
      y = esp_random() % GRID_H;
      ok = !placed[pixXY(x, y)];
      if (ok) {
        // No side-by-side: Chebyshev distance >= 2 from every placed firefly
        for (uint8_t j = 0; j < i; j++) {
          int8_t dx = (int8_t)x - (int8_t)fireflies[j].x;
          int8_t dy = (int8_t)y - (int8_t)fireflies[j].y;
          if (dx < 0) dx = -dx;
          if (dy < 0) dy = -dy;
          int8_t cheb = dx > dy ? dx : dy;
          if (cheb < 2) { ok = false; break; }
        }
      }
    }
    if (!ok) {
      // Spacing unsatisfiable on retries - fall back to the first free cell
      for (uint16_t c = 0; c < NUM_LEDS; c++) {
        if (!placed[c]) {
          uint8_t fx = c % GRID_W;
          uint8_t fy = c / GRID_W;
          x = SERPENTINE_LAYOUT && (fy & 1) ? (uint8_t)(GRID_W - 1 - fx) : fx;
          y = fy;
          break;
        }
      }
    }
    fireflies[i].x = x;
    fireflies[i].y = y;
    placed[pixXY(x, y)] = true;
  }
}

/**
 * Initialize one firefly with a random initial state.
 */
void initFirefly(uint8_t index) {
  Firefly &fly = fireflies[index];
  fly.brightness = 0.0f;
  fly.state = IDLE;
  // Wide stagger across the idle range so boot-up looks organic; the first
  // gap also honors the 4 s minimum (user requirement)
  fly.stateStartTime = millis() + randomRange(MIN_INTERFLASH_MS, IDLE_MAX_MS);
  fly.lastFlashStartMs = millis();
  rollTimings(fly);
}

/**
 * Schedule the next swarm burst.
 */
void scheduleNextSwarm() {
  nextSwarmTime = millis() + randomRange(SWARM_INTERVAL_MIN_MS, SWARM_INTERVAL_MAX_MS);
}

/**
 * Start a swarm burst: pick a random subset, stagger their flash starts.
 */
void startSwarmBurst() {
  DEBUG_PRINTLN("Swarm burst triggered!");
  swarmActive = true;
  swarmStartTime = millis();

  swarmCount = randomRange(SWARM_MIN_FIREFLIES, SWARM_MAX_FIREFLIES);

  // Pick distinct firefly indices (used[] guards against duplicates)
  bool used[NUM_FIREFLIES] = {false};
  uint8_t picked = 0;
  while (picked < swarmCount) {
    uint8_t idx = esp_random() % NUM_FIREFLIES;
    if (used[idx]) continue;
    used[idx] = true;
    swarmFireflies[picked] = idx;

    Firefly &fly = fireflies[idx];
    fly.state = SWARM_WAIT;
    fly.stateStartTime = millis();
    swarmStaggerDelays[picked] = randomRange(SWARM_STAGGER_MIN_MS, SWARM_STAGGER_MAX_MS);
    rollTimings(fly);
    picked++;
  }
}

/**
 * Update one swarm member's stagger wait.
 */
void updateSwarmBurst(unsigned long now) {
  if (!swarmActive) return;

  bool allDone = true;
  for (uint8_t i = 0; i < swarmCount; i++) {
    Firefly &fly = fireflies[swarmFireflies[i]];
    if (fly.state != SWARM_WAIT) continue;  // already flashing/faded

    if (now >= fly.stateStartTime + swarmStaggerDelays[i]) {
      // Swarm bursts fire on their own timer — still honor each fly's
      // personal minimum inter-flash interval
      if (countLitFireflies() < MAX_CONCURRENT_FLIES &&
          now - fly.lastFlashStartMs >= MIN_INTERFLASH_MS) {
        fly.state = CHARGING;
        fly.brightness = (float)fly.peakBrightness / 255.0f;
        fly.stateStartTime = now;
        fly.lastFlashStartMs = now;
        coupleNeighbors(swarmFireflies[i]);  // swarm flash also couples
      } else {
        allDone = false;  // cap busy or floor not passed - wait for next frame
      }
    } else {
      allDone = false;
    }
  }

  // Burst "complete" once every member has left SWARM_WAIT
  // (their flash/fade continues through the normal state machine)
  if (allDone) {
    swarmActive = false;
    scheduleNextSwarm();
  }
}

/**
 * Count fireflies currently lit (CHARGING or fading) - enforces the
 * MAX_CONCURRENT_FLIES cap.
 */
uint8_t countLitFireflies() {
  uint8_t n = 0;
  for (uint8_t i = 0; i < NUM_FIREFLIES; i++) {
    FireflyState st = fireflies[i].state;
    if (st == CHARGING || st == FADE) n++;
  }
  return n;
}

/**
 * End a flash: start the digital capacitor fade-out, then decide the
 * firefly's next behavior (double-blink or fresh idle).
 */
void endFlash(Firefly &fly, unsigned long now) {
  fly.state = FADE;
  fly.stateStartTime = now;
}

/**
 * Finish the fade: double-blink if rolled, else fresh idle with new timings.
 */
void endFade(Firefly &fly, unsigned long now) {
  fly.brightness = 0.0f;
  if (fly.willDoubleBlink) {
    fly.state = DOUBLE_FLASH_GAP;
    fly.stateStartTime = now;
    fly.doubleBlinkGap = randomRange(DOUBLE_BLINK_GAP_MIN_MS, DOUBLE_BLINK_GAP_MAX_MS);
    fly.willDoubleBlink = false;  // Reset for the next cycle
  } else {
    fly.state = IDLE;
    fly.stateStartTime = now;
    rollTimings(fly);
  }
}

/**
 * Pulse coupling: when firefly `index` flashes, every IDLE firefly within
 * COUPLING_RADIUS (Chebyshev) gets its phase nudged forward. Repeated
 * nudges pull neighbors toward unison — emergent synchronization.
 */
void coupleNeighbors(uint8_t index) {
  Firefly &src = fireflies[index];
  for (uint8_t j = 0; j < NUM_FIREFLIES; j++) {
    if (j == index) continue;
    Firefly &nbr = fireflies[j];
    if (nbr.state != IDLE) continue;  // only resting flies get nudged

    int8_t dx = (int8_t)src.x - (int8_t)nbr.x;
    int8_t dy = (int8_t)src.y - (int8_t)nbr.y;
    if (dx < 0) dx = -dx;
    if (dy < 0) dy = -dy;
    int8_t cheb = dx > dy ? dx : dy;
    if (cheb <= COUPLING_RADIUS) {
      nbr.phase += COUPLING_EPSILON;
      if (nbr.phase > 1.0f) nbr.phase = 1.0f;  // hold at 1.0 until it can flash
    }
  }
}

/**
 * Update one firefly's state machine (fully non-blocking).
 * IDLE is phase-driven: the firefly accumulates phase at its intrinsic
 * rate (1/idleDuration) and flashes when phase reaches 1.0, honoring the
 * MAX_CONCURRENT_FLIES cap (phase holds at 1.0 until a slot frees).
 */
void updateFirefly(uint8_t index, unsigned long now, float dt) {
  Firefly &fly = fireflies[index];
  unsigned long elapsed = now - fly.stateStartTime;

  switch (fly.state) {
    case IDLE: {
      // Phase oscillator: intrinsic rate from this firefly's idle duration
      fly.phase += (1000.0f / (float)fly.idleDuration) * dt;
      if (fly.phase >= 1.0f) {
        if (countLitFireflies() >= MAX_CONCURRENT_FLIES) {
          break;  // cap busy — hold phase at 1.0, flash when a slot frees
        }
        // HARD minimum inter-flash interval: pulse coupling can pull the
        // phase forward, so re-check the floor at the moment of flashing
        if (now - fly.lastFlashStartMs < MIN_INTERFLASH_MS) {
          break;  // hold phase at 1.0 until the floor has passed
        }
        DEBUG_PRINT("Firefly ");
        DEBUG_PRINT(index);
        DEBUG_PRINT(" flashing\n");
        fly.phase = 0.0f;
        fly.state = CHARGING;
        fly.brightness = (float)fly.peakBrightness / 255.0f;
        fly.stateStartTime = now;
        fly.lastFlashStartMs = now;
        coupleNeighbors(index);  // this flash couples nearby flies
      }
      break;
    }

    case CHARGING:
      if (elapsed >= fly.chargeDuration) {
        DEBUG_PRINT("Firefly ");
        DEBUG_PRINT(index);
        DEBUG_PRINT(" fading\n");
        endFlash(fly, now);
      }
      break;

    case FADE: {
      // Exponential decay using THIS firefly's digital capacitance
      float tau = (float)fly.fadeMs / 3.0f;
      fly.brightness = expf(-(float)elapsed / tau);
      if (fly.brightness < FADE_CUTOFF || elapsed >= (unsigned long)fly.fadeMs) {
        endFade(fly, now);
      }
      break;
    }

    case DOUBLE_FLASH_GAP:
      if (elapsed >= fly.doubleBlinkGap) {
        if (countLitFireflies() >= MAX_CONCURRENT_FLIES) {
          break;  // Cap still busy - hold the gap and retry next frame
        }
        // HARD floor re-checked at the moment of flashing (see IDLE case)
        if (now - fly.lastFlashStartMs < MIN_INTERFLASH_MS) {
          break;
        }
        DEBUG_PRINT("Firefly ");
        DEBUG_PRINT(index);
        DEBUG_PRINT(" double-flash\n");
        fly.state = CHARGING;
        fly.brightness = (float)fly.peakBrightness / 255.0f;
        fly.stateStartTime = now;
        fly.lastFlashStartMs = now;
      }
      break;

    case SWARM_WAIT:
      // Handled by updateSwarmBurst (needs stagger delays)
      break;
  }
}

// ============================================================================
// ARDUINO SETUP & LOOP
// ============================================================================

unsigned long lastFrameMs = 0;

void setup() {
  // Always init USB CDC serial (needed for the WiFi/IP status line and any
  // future runtime logging); DEBUG_LOG only gates the verbose event prints.
  Serial.begin(115200);
#if DEBUG_LOG
  delay(1000);
  DEBUG_PRINTLN("\n\n=== Fireflies in a Jar v2 ===");
#endif

  FastLED.addLeds<WS2812B, DATA_PIN, GRB>(leds, NUM_LEDS);
  FastLED.setBrightness(GLOBAL_BRIGHTNESS);
  FastLED.clear(true);

  // Wi-Fi + OTA: connect (capped wait so boot never hangs), then expose
  // the ArduinoOTA port for wireless firmware updates. The first flash
  // must be over USB; later updates can use:
  //   pio run -t upload --upload-port <OTA_HOSTNAME>.local
  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  {
    unsigned long wifiStart = millis();
    while (WiFi.status() != WL_CONNECTED && millis() - wifiStart < 15000) {
      delay(250);
    }
  }

  // Report connectivity + IP on the native USB serial so OTA targets can
  // be found deterministically (mDNS .local may not resolve on every host)
  if (WiFi.status() == WL_CONNECTED) {
    Serial.printf("WiFi connected, IP: %s\n", WiFi.localIP().toString().c_str());
  } else {
    Serial.println("WiFi not connected (check wifi_secrets.h)");
  }

  ArduinoOTA.setHostname(OTA_HOSTNAME);
  ArduinoOTA.onStart([]() { FastLED.clear(true); });
  ArduinoOTA.begin();

  placeFireflies();
  for (uint8_t i = 0; i < NUM_FIREFLIES; i++) initFirefly(i);
  scheduleNextSwarm();
  lastFrameMs = millis();
}

void loop() {
  ArduinoOTA.handle();

  unsigned long now = millis();

  // Frame-rate limiter
  if (now - lastFrameMs < FRAME_INTERVAL_MS) return;
  float dt = (now - lastFrameMs) / 1000.0f;
  lastFrameMs = now;

  // Swarm burst scheduling
  if (!swarmActive && now >= nextSwarmTime) startSwarmBurst();
  updateSwarmBurst(now);

  // Update all fireflies (skip those mid-swarm-stagger)
  for (uint8_t i = 0; i < NUM_FIREFLIES; i++) {
    updateFirefly(i, now, dt);
  }

  // Render: clear + additive glows in each firefly's own color
  clearAll();
  for (uint8_t i = 0; i < NUM_FIREFLIES; i++) {
    Firefly &fly = fireflies[i];
    if (fly.brightness <= FADE_CUTOFF) continue;
    addGlow(fly.x, fly.y, fly.color, fly.brightness);
    // Soft halo rings around the lit cell (firefly feel, not harsh pixels)
    float falloff = (float)GLOW_FALLOFF_PERCENT / 100.0f;
    float halo = fly.brightness * falloff;
    for (uint8_t ring = 1; ring <= GLOW_RADIUS; ring++) {
      for (int8_t dx = -(int8_t)ring; dx <= (int8_t)ring; dx++) {
        for (int8_t dy = -(int8_t)ring; dy <= (int8_t)ring; dy++) {
          int8_t adx = dx < 0 ? -dx : dx;
          int8_t ady = dy < 0 ? -dy : dy;
          int8_t cheb = adx > ady ? adx : ady;
          if (cheb != ring) continue;  // ring perimeter only
          uint8_t gx = fly.x + (uint8_t)dx;
          uint8_t gy = fly.y + (uint8_t)dy;
          if (gx < GRID_W && gy < GRID_H) addGlow(gx, gy, fly.color, halo);
        }
      }
      halo *= falloff;  // each ring dimmer than the last
    }
  }
  FastLED.show();

  // No delay() - fully non-blocking!
}