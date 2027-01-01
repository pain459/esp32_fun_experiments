/**
 * Fireflies in a Jar v2 - ESP32-WROOM-32 + WS2812B-64 (8x8 LED matrix)
 *
 * Ports the fireflyjar_wroom firefly simulation onto the 8x8 matrix:
 * the analog capacitor fade-out becomes a digital exponential fade, and
 * each firefly is a glowing cell (with optional soft glow halo) on the grid.
 *
 * Hardware: WS2812B-64 panel (8x8 matrix, 64 addressable LEDs)
 * Data GPIO: 27 (configurable below)
 *
 * Circuit:
 *   GPIO 27 -> 300-500 Ohm resistor -> DATA IN of the matrix
 *   Matrix 5V -> 5V supply (4A+ recommended for full white)
 *   Matrix GND -> supply GND (common ground with ESP32)
 *   Optional: 470-1000 uF capacitor across the 5V/GND rails near the matrix.
 *
 * Ported behavior (same state machine as fireflyjar_wroom):
 * - IDLE: 2-6 s rest with +/-20% variation
 * - FLASH: 150-400 ms charge with +/-15% variation
 * - DOUBLE-BLINK: 10% chance, second pulse 300-500 ms after the first
 * - SWARM BURST: every 40-50 s, 2-10 fireflies flash in a staggered ripple
 *
 * Digital substitutions for the analog jar:
 * - Capacitor fade-out -> exponential brightness decay (FADE_MS)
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

// ============================================================================
// CONFIGURATION - Tunable Constants
// ============================================================================

// Data pin driving the WS2812B matrix (safe GPIO for ESP32-WROOM-32)
#define DATA_PIN 27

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

// Pulse/charge duration range (milliseconds)
const uint16_t CHARGE_MIN_MS = 150;
const uint16_t CHARGE_MAX_MS = 400;
const uint8_t CHARGE_VARIATION_PERCENT = 15;  // Randomize +/-15%

// Idle rest duration between flashes (milliseconds)
const uint16_t IDLE_MIN_MS = 2000;
const uint16_t IDLE_MAX_MS = 6000;
const uint8_t IDLE_VARIATION_PERCENT = 20;    // Randomize +/-20%

// Double-blink probability and timing
const uint8_t DOUBLE_BLINK_PROBABILITY = 10;  // percentage (0-100)
const uint16_t DOUBLE_BLINK_GAP_MIN_MS = 300;
const uint16_t DOUBLE_BLINK_GAP_MAX_MS = 500;

// Digital capacitor-fade duration (milliseconds) - replaces the analog
// RC discharge of the jar version.
const uint16_t FADE_MS = 550;
// Brightness below which a firefly counts as fully dark
const float FADE_CUTOFF = 0.02f;

// Swarm burst event timing
const uint16_t SWARM_INTERVAL_MIN_MS = 40000;  // 40 seconds
const uint16_t SWARM_INTERVAL_MAX_MS = 50000;  // 50 seconds
const uint8_t SWARM_MIN_FIREFLIES = 2;
const uint8_t SWARM_MAX_FIREFLIES = 10;
const uint16_t SWARM_STAGGER_MIN_MS = 200;
const uint16_t SWARM_STAGGER_MAX_MS = 400;

// Firefly glow: soft halo on neighbors of a lit cell (firefly feel).
// 0 disables; 1 = one-ring halo. Halo brightness falls off per ring.
const uint8_t GLOW_RADIUS = 1;
const uint8_t GLOW_FALLOFF_PERCENT = 35;  // brightness retained per ring away

// Firefly color: warm amber (classic firefly). RGB triplet.
const CRGB FIREFLY_COLOR(255, 165, 40);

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
 * Additively light one grid cell at a brightness fraction (0.0-1.0),
 * saturating so overlapping glows never overflow.
 */
void addGlow(uint8_t x, uint8_t y, float brightness) {
  if (brightness <= 0.0f) return;
  if (x >= GRID_W || y >= GRID_H) return;
  uint8_t v = (uint8_t)(brightness * 255.0f);
  leds[pixXY(x, y)] += CRGB(
    (FIREFLY_COLOR.r * v) / 255,
    (FIREFLY_COLOR.g * v) / 255,
    (FIREFLY_COLOR.b * v) / 255);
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
  float brightness;          // current rendered brightness (0.0-1.0)
  FireflyState state;
  unsigned long stateStartTime;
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

/**
 * Roll fresh randomized timings for a firefly (charge + idle + blink chance).
 */
void rollTimings(Firefly &fly) {
  uint16_t baseCharge = randomRange(CHARGE_MIN_MS, CHARGE_MAX_MS);
  fly.chargeDuration = varyTiming(baseCharge, CHARGE_VARIATION_PERCENT);

  uint16_t baseIdle = randomRange(IDLE_MIN_MS, IDLE_MAX_MS);
  fly.idleDuration = varyTiming(baseIdle, IDLE_VARIATION_PERCENT);

  fly.willDoubleBlink = (esp_random() % 100) < DOUBLE_BLINK_PROBABILITY;
  fly.doubleBlinkGap = randomRange(DOUBLE_BLINK_GAP_MIN_MS, DOUBLE_BLINK_GAP_MAX_MS);
}

/**
 * Assign each firefly a distinct cell on the matrix (min 2-cell spacing
 * between fireflies, with retry fallback so placement always completes).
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
        // Enforce spacing from already-placed fireflies when possible
        for (uint8_t j = 0; j < i; j++) {
          int8_t dx = (int8_t)x - (int8_t)fireflies[j].x;
          int8_t dy = (int8_t)y - (int8_t)fireflies[j].y;
          if (dx < 0) dx = -dx;
          if (dy < 0) dy = -dy;
          if (dx + dy < 3) { ok = false; break; }  // Manhattan distance >= 3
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
  fly.stateStartTime = millis() + randomRange(0, IDLE_MIN_MS);  // stagger starts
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
      fly.state = CHARGING;
      fly.brightness = 1.0f;
      fly.stateStartTime = now;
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
 * Update one firefly's state machine (fully non-blocking).
 */
void updateFirefly(uint8_t index, unsigned long now) {
  Firefly &fly = fireflies[index];
  unsigned long elapsed = now - fly.stateStartTime;

  switch (fly.state) {
    case IDLE:
      if (elapsed >= fly.idleDuration) {
        DEBUG_PRINT("Firefly ");
        DEBUG_PRINT(index);
        DEBUG_PRINT(" flashing\n");
        fly.state = CHARGING;
        fly.brightness = 1.0f;
        fly.stateStartTime = now;
      }
      break;

    case CHARGING:
      if (elapsed >= fly.chargeDuration) {
        DEBUG_PRINT("Firefly ");
        DEBUG_PRINT(index);
        DEBUG_PRINT(" fading\n");
        endFlash(fly, now);
      }
      break;

    case FADE: {
      // Exponential decay mirroring the capacitor discharge curve
      float tau = (float)FADE_MS / 3.0f;
      fly.brightness = expf(-(float)elapsed / tau);
      if (fly.brightness < FADE_CUTOFF || elapsed >= (unsigned long)FADE_MS) {
        endFade(fly, now);
      }
      break;
    }

    case DOUBLE_FLASH_GAP:
      if (elapsed >= fly.doubleBlinkGap) {
        DEBUG_PRINT("Firefly ");
        DEBUG_PRINT(index);
        DEBUG_PRINT(" double-flash\n");
        fly.state = CHARGING;
        fly.brightness = 1.0f;
        fly.stateStartTime = now;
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
#if DEBUG_LOG
  Serial.begin(115200);
  delay(1000);
  DEBUG_PRINTLN("\n\n=== Fireflies in a Jar v2 ===");
#endif

  FastLED.addLeds<WS2812B, DATA_PIN, GRB>(leds, NUM_LEDS);
  FastLED.setBrightness(GLOBAL_BRIGHTNESS);
  FastLED.clear(true);

  placeFireflies();
  for (uint8_t i = 0; i < NUM_FIREFLIES; i++) initFirefly(i);
  scheduleNextSwarm();
  lastFrameMs = millis();
}

void loop() {
  unsigned long now = millis();

  // Frame-rate limiter
  if (now - lastFrameMs < FRAME_INTERVAL_MS) return;
  lastFrameMs = now;

  // Swarm burst scheduling
  if (!swarmActive && now >= nextSwarmTime) startSwarmBurst();
  updateSwarmBurst(now);

  // Update all fireflies (skip those mid-swarm-stagger)
  for (uint8_t i = 0; i < NUM_FIREFLIES; i++) {
    updateFirefly(i, now);
  }

  // Render: clear + additive glows
  clearAll();
  for (uint8_t i = 0; i < NUM_FIREFLIES; i++) {
    Firefly &fly = fireflies[i];
    if (fly.brightness <= FADE_CUTOFF) continue;
    addGlow(fly.x, fly.y, fly.brightness);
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
          if (gx < GRID_W && gy < GRID_H) addGlow(gx, gy, halo);
        }
      }
      halo *= falloff;  // each ring dimmer than the last
    }
  }
  FastLED.show();

  // No delay() - fully non-blocking!
}