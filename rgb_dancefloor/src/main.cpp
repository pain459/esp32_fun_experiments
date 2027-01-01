/**
 * RGB Dancefloor - ESP32-WROOM-32 + WS2812B-64 (8x8 LED matrix)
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
 * Key Techniques:
 * - Adafruit NeoPixel driver (RMT on ESP32) drives the 64-LED strip.
 * - Beat-driven pattern engine: patterns switch on a schedule, each runs
 *   for a randomized duration, all timing is non-blocking (millis()).
 * - Serpentine pixel mapping: 8x8 panels wire rows alternating direction,
 *   so (x, y) is translated to the physical LED index.
 * - esp_random() for hardware entropy in pattern selection and colors.
 * - GLOBAL_BRIGHTNESS caps current draw (64 LEDs full white ~4A @ 5V).
 *
 * Patterns:
 * - TWINKLE:    random cells flash and decay on the beat
 * - EQUALIZER:  8 columns as audio-style bars (green -> red by height)
 * - COLOR_WIPE: rainbow waves scrolling across the floor
 * - STROBE:     full-grid flashes synced to the beat
 * - CHECKER:    checkerboard pulse alternating two hues on the beat
 * - RAIN:       colored drops falling with fading trails
 */

#include <Arduino.h>
#include <esp_random.h>
#include <Adafruit_NeoPixel.h>

// ============================================================================
// CONFIGURATION - Tunable Constants
// ============================================================================

// Data pin driving the WS2812B matrix (safe GPIO for ESP32-WROOM-32)
const uint8_t LED_PIN = 27;

// Matrix geometry. WS2812B-64 panels are 8x8 with serpentine wiring
// (row 0 left->right, row 1 right->left, ...). Set SERPENTINE_LAYOUT to
// false only if your panel is wired row-major (straight snake-free).
const uint8_t GRID_W = 8;
const uint8_t GRID_H = 8;
const bool SERPENTINE_LAYOUT = true;

// Global brightness cap (0-255). Keep moderate: 64 LEDs at full white
// draw ~4A from a 5V supply.
const uint8_t GLOBAL_BRIGHTNESS = 70;

// Frame rate of the pattern engine
const uint16_t FRAME_INTERVAL_MS = 20;  // ~50 fps

// Dancefloor tempo
const uint16_t BEAT_BPM = 125;  // beats per minute

// Pattern scheduling: each pattern runs this long before switching
const uint16_t PATTERN_MIN_MS = 6000;
const uint16_t PATTERN_MAX_MS = 14000;

// Strobe flash length within a beat
const uint16_t STROBE_FLASH_MS = 90;

// Twinkle: how many cells light up per beat
const uint8_t TWINKLE_PER_BEAT_MIN = 4;
const uint8_t TWINKLE_PER_BEAT_MAX = 9;
const float TWINKLE_DECAY = 0.90f;  // per-frame brightness multiplier

// Equalizer: bar rise/fall speeds (matrix rows per second)
const float EQ_RISE_SPEED = 14.0f;
const float EQ_FALL_SPEED = 4.0f;

// Color wipe: scroll speed (hue degrees per second)
const float WIPE_SPEED_DEG_PER_SEC = 220.0f;

// Rain: drop fall speeds (rows per second) and trail length
const float RAIN_SPEED_MIN = 4.0f;
const float RAIN_SPEED_MAX = 9.0f;
const float RAIN_TRAIL_LENGTH = 3.0f;

// Startup self-test: per-row sweep timing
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
Adafruit_NeoPixel strip(NUM_LEDS, LED_PIN, NEO_GRB + NEO_KHZ800);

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
 * Apply the global brightness cap to one color channel.
 */
uint8_t scaleChannel(uint8_t v) {
  return (uint8_t)(((uint32_t)v * GLOBAL_BRIGHTNESS) / 255);
}

/**
 * Set one grid cell (global brightness applied). Clears on v == 0.
 */
void setPixel(uint8_t x, uint8_t y, uint8_t r, uint8_t g, uint8_t b) {
  strip.setPixelColor(pixXY(x, y), scaleChannel(r), scaleChannel(g), scaleChannel(b));
}

/**
 * HSV -> RGB conversion (hue 0-359, sat/val 0-255).
 */
void hsv2rgb(uint16_t hue, uint8_t sat, uint8_t val, uint8_t &r, uint8_t &g, uint8_t &b) {
  hue %= 360;
  uint16_t hf = (uint16_t)((uint32_t)hue * 255 / 360);  // 0..254
  uint8_t region = hf / 43;
  uint8_t remainder = (hf % 43) * 6;

  uint8_t p = (uint8_t)((val * (255 - sat)) / 255);
  uint8_t q = (uint8_t)((val * (255 - ((sat * remainder) / 255))) / 255);
  uint8_t t = (uint8_t)((val * (255 - ((sat * (255 - remainder)) / 255))) / 255);

  switch (region) {
    case 0:  r = val; g = t;   b = p;   break;
    case 1:  r = q;   g = val; b = p;   break;
    case 2:  r = p;   g = val; b = t;   break;
    case 3:  r = p;   g = q;   b = val; break;
    case 4:  r = t;   g = p;   b = val; break;
    default: r = val; g = p;   b = q;   break;
  }
}

/**
 * Set one grid cell from HSV.
 */
void setPixelHsv(uint8_t x, uint8_t y, uint16_t hue, uint8_t sat, uint8_t val) {
  uint8_t r, g, b;
  hsv2rgb(hue, sat, val, r, g, b);
  setPixel(x, y, r, g, b);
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
 * Beat period in milliseconds.
 */
uint16_t beatPeriodMs() {
  return (uint16_t)(60000UL / BEAT_BPM);
}

/**
 * Detect a new beat since the last check. Returns true once per beat
 * and updates lastBeatIndex.
 */
bool beatOccurred(unsigned long &lastBeatIndex, unsigned long now) {
  unsigned long idx = now / beatPeriodMs();
  if (idx != lastBeatIndex) {
    lastBeatIndex = idx;
    return true;
  }
  return false;
}

/**
 * Clear the whole buffer.
 */
void clearAll() {
  for (uint16_t i = 0; i < NUM_LEDS; i++) {
    strip.setPixelColor(i, 0, 0, 0);
  }
}

// ============================================================================
// PATTERN 1: TWINKLE - random cells flash and decay
// ============================================================================

struct TwinkleState {
  float brightness[NUM_LEDS];
  uint16_t hue[NUM_LEDS];
  unsigned long lastBeatIndex;
};
TwinkleState twinkle;

void twinkleReset() {
  for (uint16_t i = 0; i < NUM_LEDS; i++) {
    twinkle.brightness[i] = 0.0f;
    twinkle.hue[i] = randomRange(0, 359);
  }
  twinkle.lastBeatIndex = millis() / beatPeriodMs();
}

void twinkleUpdate(unsigned long now, float dt) {
  // Light up a random set of cells on each beat
  if (beatOccurred(twinkle.lastBeatIndex, now)) {
    uint8_t count = randomRange(TWINKLE_PER_BEAT_MIN, TWINKLE_PER_BEAT_MAX);
    for (uint8_t i = 0; i < count; i++) {
      uint16_t idx = esp_random() % NUM_LEDS;
      twinkle.brightness[idx] = 1.0f;
      twinkle.hue[idx] = randomRange(0, 359);
    }
  }

  // Exponential decay, then render
  for (uint8_t y = 0; y < GRID_H; y++) {
    for (uint8_t x = 0; x < GRID_W; x++) {
      uint16_t idx = pixXY(x, y);
      twinkle.brightness[idx] *= TWINKLE_DECAY;
      if (twinkle.brightness[idx] < 0.02f) twinkle.brightness[idx] = 0.0f;
      uint8_t val = (uint8_t)(twinkle.brightness[idx] * 255.0f);
      setPixelHsv(x, y, twinkle.hue[idx], 220, val);
    }
  }
}

// ============================================================================
// PATTERN 2: EQUALIZER - columns as bars, green low / red high
// ============================================================================

struct EqualizerState {
  float level[GRID_W];    // current bar height in rows
  float target[GRID_W];   // target height, re-rolled each beat
  unsigned long lastBeatIndex;
};
EqualizerState eq;

void equalizerReset() {
  for (uint8_t x = 0; x < GRID_W; x++) {
    eq.level[x] = 0.0f;
    eq.target[x] = randomRange(0, GRID_H - 1);
  }
  eq.lastBeatIndex = millis() / beatPeriodMs();
}

void equalizerUpdate(unsigned long now, float dt) {
  // Re-roll bar targets on the beat - feels like music hits
  if (beatOccurred(eq.lastBeatIndex, now)) {
    for (uint8_t x = 0; x < GRID_W; x++) {
      eq.target[x] = (float)randomRange(0, GRID_H - 1);
    }
  }

  // Move toward targets: rise fast, fall slow (pump effect)
  for (uint8_t x = 0; x < GRID_W; x++) {
    if (eq.target[x] > eq.level[x]) {
      eq.level[x] += EQ_RISE_SPEED * dt;
      if (eq.level[x] > eq.target[x]) eq.level[x] = eq.target[x];
    } else {
      eq.level[x] -= EQ_FALL_SPEED * dt;
      if (eq.level[x] < eq.target[x]) eq.level[x] = eq.target[x];
    }
  }

  // Render bars from the bottom; hue green at the base, red at the top
  for (uint8_t x = 0; x < GRID_W; x++) {
    uint8_t height = (uint8_t)eq.level[x];
    for (uint8_t y = 0; y < GRID_H; y++) {
      if (y >= (uint8_t)(GRID_H - height)) {
        // Bars fill from the bottom (y = GRID_H-1). Green at the base,
        // red at the top: hue 0 (red) at y=0, hue 120 (green) at the base.
        uint16_t hue = (uint16_t)(120 * y / (GRID_H - 1));
        setPixelHsv(x, y, hue, 255, 200);
      } else {
        setPixel(x, y, 0, 0, 0);
      }
    }
  }
}

// ============================================================================
// PATTERN 3: COLOR_WIPE - rainbow waves scrolling across the floor
// ============================================================================

struct WipeState {
  float hueOffset;      // degrees
  uint16_t direction;   // 0: diagonal +x, 1: diagonal -x
  unsigned long lastSwitchMs;
};
WipeState wipe;

void wipeReset() {
  wipe.hueOffset = (float)randomRange(0, 359);
  wipe.direction = esp_random() & 1;
}

void wipeUpdate(unsigned long now, float dt) {
  wipe.hueOffset += WIPE_SPEED_DEG_PER_SEC * dt;
  if (wipe.hueOffset > 359.0f) wipe.hueOffset -= 360.0f;

  for (uint8_t y = 0; y < GRID_H; y++) {
    for (uint8_t x = 0; x < GRID_W; x++) {
      uint8_t axis = wipe.direction ? (GRID_W - 1 - x) : x;
      uint16_t hue = (uint16_t)((uint32_t)wipe.hueOffset + axis * 30 + y * 15) % 360;
      // Brightness wave so the wipe has structure, not a flat rainbow
      uint8_t wave = (uint8_t)(128 + 100 * (int32_t)sinf(
        (axis + y) * 0.8f + wipe.hueOffset * 0.05f));
      setPixelHsv(x, y, hue, 230, wave);
    }
  }
}

// ============================================================================
// PATTERN 4: STROBE - full-grid flashes synced to the beat
// ============================================================================

struct StrobeState {
  unsigned long flashUntilMs;
  uint16_t hue;
  unsigned long lastBeatIndex;
};
StrobeState strobe;

void strobeReset() {
  strobe.flashUntilMs = 0;
  strobe.hue = randomRange(0, 359);
  strobe.lastBeatIndex = millis() / beatPeriodMs();
}

void strobeUpdate(unsigned long now, float dt) {
  if (beatOccurred(strobe.lastBeatIndex, now)) {
    strobe.flashUntilMs = now + STROBE_FLASH_MS;
    strobe.hue = randomRange(0, 359);
  }

  if (now < strobe.flashUntilMs) {
    // Flash: whole floor in the beat color
    for (uint8_t y = 0; y < GRID_H; y++) {
      for (uint8_t x = 0; x < GRID_W; x++) {
        setPixelHsv(x, y, strobe.hue, 255, 255);
      }
    }
  } else {
    // Between flashes: a faint ember so the floor doesn't look dead
    for (uint8_t y = 0; y < GRID_H; y++) {
      for (uint8_t x = 0; x < GRID_W; x++) {
        setPixelHsv(x, y, strobe.hue, 255, 12);
      }
    }
  }
}

// ============================================================================
// PATTERN 5: CHECKER - checkerboard pulse alternating two hues
// ============================================================================

struct CheckerState {
  unsigned long lastBeatIndex;
  uint16_t hueA;
  uint16_t hueB;
};
CheckerState checker;

void checkerReset() {
  checker.hueA = randomRange(0, 359);
  checker.hueB = (checker.hueA + 180) % 360;
  checker.lastBeatIndex = millis() / beatPeriodMs();
}

void checkerUpdate(unsigned long now, float dt) {
  if (beatOccurred(checker.lastBeatIndex, now)) {
    // Occasionally swap the palette for variety
    if ((esp_random() % 4) == 0) {
      uint16_t tmp = checker.hueA;
      checker.hueA = checker.hueB;
      checker.hueB = tmp;
    }
  }

  // Brightness ramps up within each beat (build-up), then drops on the hit
  unsigned long beatMs = beatPeriodMs();
  unsigned long beatPos = now % beatMs;
  uint8_t ramp = (uint8_t)((beatPos * 255UL) / beatMs);

  uint8_t phase = (now / beatMs) & 1;
  for (uint8_t y = 0; y < GRID_H; y++) {
    for (uint8_t x = 0; x < GRID_W; x++) {
      bool on = ((x + y) & 1) == phase;
      uint8_t val = on ? ramp : (uint8_t)(ramp / 8);  // losers stay as embers
      uint16_t hue = on ? checker.hueA : checker.hueB;
      setPixelHsv(x, y, hue, 240, val);
    }
  }
}

// ============================================================================
// PATTERN 6: RAIN - colored drops falling with fading trails
// ============================================================================

struct RainState {
  float dropY[GRID_W];     // head position in rows (can be negative)
  float speed[GRID_W];     // rows per second
  uint16_t hue[GRID_W];
};
RainState rain;

void rainReset() {
  for (uint8_t x = 0; x < GRID_W; x++) {
    rain.dropY[x] = -(float)randomRange(0, 6);  // stagger entries above the grid
    rain.speed[x] = RAIN_SPEED_MIN + (RAIN_SPEED_MAX - RAIN_SPEED_MIN)
                    * ((esp_random() % 1000) / 1000.0f);
    rain.hue[x] = randomRange(0, 359);
  }
}

void rainUpdate(unsigned long now, float dt) {
  for (uint8_t x = 0; x < GRID_W; x++) {
    rain.dropY[x] += rain.speed[x] * dt;
    if (rain.dropY[x] > (float)(GRID_H - 1)) {
      // Head exited the floor - respawn above with new color/speed
      rain.dropY[x] = -(float)randomRange(0, 4);
      rain.speed[x] = RAIN_SPEED_MIN + (RAIN_SPEED_MAX - RAIN_SPEED_MIN)
                      * ((esp_random() % 1000) / 1000.0f);
      rain.hue[x] = randomRange(0, 359);
    }
  }

  for (uint8_t x = 0; x < GRID_W; x++) {
    for (uint8_t y = 0; y < GRID_H; y++) {
      // y grows downward; head sits at dropY. Cells above the head
      // (y < dropY) get the trail: dist in [0, TRAIL) behind the head.
      float dist = rain.dropY[x] - (float)y;
      if (dist >= 0.0f && dist < RAIN_TRAIL_LENGTH) {
        // Head bright and whitened, trail fades toward the tail
        float fade = 1.0f - (dist / RAIN_TRAIL_LENGTH);
        uint8_t val = (uint8_t)(fade * 255.0f);
        uint8_t sat = (dist < 0.5f) ? 60 : 230;  // head is whitish
        setPixelHsv(x, y, rain.hue[x], sat, val);
      } else {
        setPixel(x, y, 0, 0, 0);
      }
    }
  }
}

// ============================================================================
// PATTERN SCHEDULER
// ============================================================================

enum PatternId {
  TWINKLE,
  EQUALIZER,
  COLOR_WIPE,
  STROBE,
  CHECKER,
  RAIN,
  PATTERN_COUNT
};

typedef void (*PatternFn)(unsigned long now, float dt);
typedef void (*PatternResetFn)();

struct PatternEntry {
  PatternId id;
  const char *name;
  PatternResetFn reset;
  PatternFn update;
};

const PatternEntry PATTERNS[PATTERN_COUNT] = {
  { TWINKLE,    "twinkle",    twinkleReset,    twinkleUpdate },
  { EQUALIZER,  "equalizer",  equalizerReset,  equalizerUpdate },
  { COLOR_WIPE, "color_wipe", wipeReset,       wipeUpdate },
  { STROBE,     "strobe",     strobeReset,     strobeUpdate },
  { CHECKER,    "checker",    checkerReset,    checkerUpdate },
  { RAIN,       "rain",       rainReset,       rainUpdate },
};

PatternId currentPattern = TWINKLE;
unsigned long patternEndMs = 0;

/**
 * Switch to a new random pattern (different from the current one).
 */
void switchPattern(unsigned long now) {
  PatternId next;
  do {
    next = (PatternId)(esp_random() % PATTERN_COUNT);
  } while (next == currentPattern);

  currentPattern = next;
  patternEndMs = now + randomRange(PATTERN_MIN_MS, PATTERN_MAX_MS);
  PATTERNS[currentPattern].reset();

  DEBUG_PRINTLN("Pattern: ");
  DEBUG_PRINTLN(PATTERNS[currentPattern].name);
}

// ============================================================================
// STARTUP SELF-TEST
// ============================================================================

/**
 * Row-by-row white sweep to verify all 64 LEDs and the data line.
 */
void runSelfTest() {
  DEBUG_PRINTLN("RGB Dancefloor - Starting Self-Test");
  DEBUG_PRINTLN("Sweeping all 64 LEDs row by row...");

  for (uint8_t y = 0; y < GRID_H; y++) {
    for (uint8_t x = 0; x < GRID_W; x++) {
      setPixel(x, y, 255, 255, 255);
    }
    strip.show();
    delay(SELFTEST_ROW_MS);  // Blocking delay OK in self-test
  }

  clearAll();
  strip.show();
  DEBUG_PRINTLN("Self-test complete!");
  DEBUG_PRINTLN("Dancefloor starting...\n");
}

// ============================================================================
// ARDUINO SETUP & LOOP
// ============================================================================

unsigned long lastFrameMs = 0;

void setup() {
#if DEBUG_LOG
  Serial.begin(115200);
  delay(1000);  // Brief delay for serial initialization
  DEBUG_PRINTLN("\n\n=== RGB Dancefloor ===");
#endif

  strip.begin();
  strip.clear();
  strip.show();

  runSelfTest();

  // Kick off the first pattern
  patternEndMs = 0;  // force an immediate switch on the first frame
  lastFrameMs = millis();
}

void loop() {
  unsigned long now = millis();

  // Frame-rate limiter: pattern engine runs at ~50 fps
  if (now - lastFrameMs < FRAME_INTERVAL_MS) return;
  float dt = (now - lastFrameMs) / 1000.0f;
  lastFrameMs = now;

  // Pattern scheduler: swap when the timer expires
  if (now >= patternEndMs) {
    switchPattern(now);
  }

  // Render the current pattern
  clearAll();
  PATTERNS[currentPattern].update(now, dt);
  strip.show();

  // No delay() - fully non-blocking!
}