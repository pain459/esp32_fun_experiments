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
 * Key Techniques (FastLED):
 * - FastLED drives the strip (RMT on ESP32); palette engine + noise.
 * - fadeToBlackBy() for smooth exponential-ish decay trails.
 * - inoise8() (FastLED Perlin noise) drives the spectrum analyzer and plasma.
 * - Glitter layers composited over base layers for the sparkle floor.
 * - Beat-driven pattern engine: patterns switch on a schedule, each runs
 *   for a randomized duration, all timing is non-blocking (millis()).
 * - Serpentine pixel mapping: 8x8 panels wire rows alternating direction,
 *   so (x, y) is translated to the physical LED index.
 * - esp_random() for hardware entropy in pattern selection and pops.
 * - FastLED.setBrightness() caps current draw (64 LEDs full white ~4A @ 5V).
 *
 * Patterns:
 * 1. SATURDAY_FEVER:  2x2 disco tiles pop in neon, fadeToBlack out
 * 2. BASS_RIPPLES:    square rings pulse in/out from center, vaporwave palette
 * 3. SPECTRUM:        8 noise-driven EQ columns, green->red, white peak dots
 * 4. DISCO_BALL:      rotating cross beam with pastel shimmering trail
 * 5. CORNER_STROBE:   alternating quadrant bursts, white vs deep purple/blue
 * 6. PACMAN_CHASER:   neon train spiraling the perimeter, center burst
 * 7. LAVA_PLASMA:     2D Perlin plasma, violet->pink->orange warm palette
 * 8. STARLIGHT:       midnight-blue base + white/gold glitter sparkles
 */

#include <Arduino.h>
#include <esp_random.h>
#include <FastLED.h>
#include <math.h>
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

// -- Pattern 1: Saturday Night Fever ----------------------------------------
// Tile pop cadence and per-frame fade amount (higher = faster fade-out)
const uint16_t FEVER_POP_MIN_MS = 60;
const uint16_t FEVER_POP_MAX_MS = 180;
const uint8_t FEVER_TILES_PER_POP_MIN = 1;
const uint8_t FEVER_TILES_PER_POP_MAX = 3;
const uint8_t FEVER_FADE_PER_FRAME = 22;  // fadeToBlackBy amount @ 50fps

// -- Pattern 2: Concentric Bass Ripples -------------------------------------
// One expanding wavefront per beat; ring band half-width in cells
const float RIPPLE_BAND = 0.8f;

// -- Pattern 3: Spectrum Analyzer --------------------------------------------
// Noise coordinate spacing between columns and per-frame noise offset step
const uint16_t EQ_COL_SPACING = 1000;
const uint16_t EQ_NOISE_STEP = 8;  // added to noise offset every frame

// -- Pattern 4: Disco Ball Spotlight -----------------------------------------
const float BALL_ROTATE_DEG_PER_SEC = 110.0f;  // beam rotation speed
const uint8_t BALL_TRAIL_FADE = 14;            // fadeToBlackBy on trail layer
const uint8_t BALL_SPEAKES = 4;                // rotating cross: 4 spokes

// -- Pattern 5: Strobe & Corner Flash ----------------------------------------
const uint16_t CORNER_HIT_MS = 130;       // group swap cadence (rapid)
const uint16_t CORNER_FLASH_MS = 120;     // burst decay length

// -- Pattern 6: Pac-Man / Retro Arcade Chaser --------------------------------
const float PACMAN_CELLS_PER_SEC = 14.0f;  // head speed along the spiral path
const uint8_t PACMAN_TRAIL_LEN = 9;        // train length behind the head

// -- Pattern 7: Lava Lamp / Plasma Wave ---------------------------------------
const uint16_t PLASMA_COL_SCALE = 700;  // noise x/y coordinate scale per cell
const float PLASMA_Z_PER_SEC = 70.0f;   // noise z drift speed

// -- Pattern 8: Starlight Sparkle Floor ---------------------------------------
const uint8_t STARLIGHT_FADE = 18;          // glitter layer fade per frame
const uint8_t SPARKLES_PER_FRAME = 3;       // max sparkles added per frame
const uint8_t GOLD_SPARKLE_PERCENT = 20;    // % of sparkles in gold, rest white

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
 * Set one grid cell (physical index via serpentine mapping).
 */
void setPixel(uint8_t x, uint8_t y, const CRGB &color) {
  leds[pixXY(x, y)] = color;
}

/**
 * Get one grid cell (mutable, for additive blending).
 */
CRGB &getPixel(uint8_t x, uint8_t y) {
  return leds[pixXY(x, y)];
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
  for (uint16_t i = 0; i < NUM_LEDS; i++) leds[i] = CRGB::Black;
}

// ============================================================================
// PATTERN 1: SATURDAY NIGHT FEVER - 2x2 disco tiles pop in neon, fade out
// ============================================================================

// Saturated neon tile palette: magenta, cyan, yellow, electric blue, lime
const CRGB NEON_TILES[5] = {
  CRGB(255, 0, 255),    // magenta
  CRGB(0, 255, 255),    // cyan
  CRGB(255, 255, 0),    // yellow
  CRGB(30, 90, 255),    // electric blue
  CRGB(120, 255, 40),   // lime
};

struct FeverState {
  unsigned long lastPopMs;
};
FeverState fever;

void feverReset() {
  clearAll();
  fever.lastPopMs = millis();
}

void feverUpdate(unsigned long now, float dt) {
  // Smooth fade-out of everything on the floor
  fadeToBlackBy(leds, NUM_LEDS, FEVER_FADE_PER_FRAME);

  // Pop new tiles on a randomized cadence
  if (now - fever.lastPopMs >= randomRange(FEVER_POP_MIN_MS, FEVER_POP_MAX_MS)) {
    fever.lastPopMs = now;
    uint8_t count = randomRange(FEVER_TILES_PER_POP_MIN, FEVER_TILES_PER_POP_MAX);
    for (uint8_t i = 0; i < count; i++) {
      // The 8x8 grid is a 4x4 grid of 2x2 tiles
      uint8_t tx = esp_random() % (GRID_W / 2);
      uint8_t ty = esp_random() % (GRID_H / 2);
      const CRGB &color = NEON_TILES[esp_random() % 5];
      for (uint8_t dy = 0; dy < 2; dy++) {
        for (uint8_t dx = 0; dx < 2; dx++) {
          setPixel(tx * 2 + dx, ty * 2 + dy, color);
        }
      }
    }
  }
}

// ============================================================================
// PATTERN 2: CONCENTRIC BASS RIPPLES - square rings pulse from the center
// ============================================================================

// Vaporwave palette for the ripple color cycling
CRGBPalette16 vaporwave = CRGBPalette16(
  CRGB(255, 20, 147),   // hot pink
  CRGB(140, 40, 220),   // violet
  CRGB(20, 120, 255),   // electric blue
  CRGB(20, 220, 220)    // cyan
);

struct RippleState {
  unsigned long lastBeatIdx;     // beat detection cursor
  unsigned long wavefrontStartMs;  // launch time of the current wavefront
};
RippleState ripple;

void rippleReset() {
  ripple.lastBeatIdx = millis() / beatPeriodMs();
  ripple.wavefrontStartMs = millis();
}

void rippleUpdate(unsigned long now, float dt) {
  // Launch a new wavefront from the center on every beat (bass-drop pulse)
  if (beatOccurred(ripple.lastBeatIdx, now)) {
    ripple.wavefrontStartMs = now;
  }

  unsigned long beatMs = beatPeriodMs();
  float wavefront = 3.5f * ((float)(now - ripple.wavefrontStartMs) / (float)beatMs);
  unsigned long beatIdx = now / beatMs;

  for (uint8_t y = 0; y < GRID_H; y++) {
    for (uint8_t x = 0; x < GRID_W; x++) {
      // Chebyshev distance from center (3.5, 3.5) = square rings
      float dx = fabsf((float)x - 3.5f);
      float dy = fabsf((float)y - 3.5f);
      float d = fmaxf(dx, dy);

      float bandDist = fabsf(d - wavefront);
      if (bandDist < RIPPLE_BAND) {
        // Wavefront: bright vaporwave color cycling with the beat
        uint8_t palIdx = (uint8_t)(d * 30 + beatIdx * 47);
        CRGB c = ColorFromPalette(vaporwave, palIdx, 230);
        setPixel(x, y, c);
      } else {
        // Dim trailing rings so the tunnel keeps structure
        uint8_t palIdx = (uint8_t)(d * 20 + beatIdx * 23);
        CRGB c = ColorFromPalette(vaporwave, palIdx, 28);
        setPixel(x, y, c);
      }
    }
  }
}

// ============================================================================
// PATTERN 3: SPECTRUM ANALYZER - 8 noise-driven EQ columns + peak dots
// ============================================================================

struct SpectrumState {
  uint16_t noiseOffset;  // advancing noise coordinate
};
SpectrumState spectrum;

void spectrumReset() {
  spectrum.noiseOffset = esp_random() % 65535;
}

void spectrumUpdate(unsigned long now, float dt) {
  spectrum.noiseOffset += EQ_NOISE_STEP;

  for (uint8_t x = 0; x < GRID_W; x++) {
    // Perlin noise gives each column an independent, smooth "music" signal
    uint8_t n = inoise8((uint16_t)(x * EQ_COL_SPACING + spectrum.noiseOffset), 137, 42);
    uint8_t height = 1 + (n * (GRID_H - 1)) / 255;  // 1..GRID_H rows

    uint8_t top = (uint8_t)(GRID_H - height);  // topmost lit row (bars grow from bottom)

    for (uint8_t y = 0; y < GRID_H; y++) {
      if (y >= top) {
        // Green at the base -> yellow mid -> red at the top of the bar
        uint8_t frac = (uint8_t)((GRID_H - 1 - y) * 255 / (GRID_H - 1));
        CRGB c;
        if (frac < 128) {
          c = CRGB(0, frac * 2, 0);            // green -> yellow
        } else {
          c = CRGB((frac - 128) * 2, 255 - (frac - 128) * 2, 0);  // yellow -> red
        }
        setPixel(x, y, c);
      } else {
        setPixel(x, y, CRGB::Black);
      }
    }

    // White falling-peak dot at the top of each column
    setPixel(x, top, CRGB::White);
  }
}

// ============================================================================
// PATTERN 4: DISCO BALL SPOTLIGHT - rotating cross beam, pastel trail
// ============================================================================

struct BallState {
  float angleDeg;
};
BallState ball;

void ballReset() {
  ball.angleDeg = (float)randomRange(0, 359);
  clearAll();
}

void ballUpdate(unsigned long now, float dt) {
  // Fade the existing trail layer (shimmering decay)
  fadeToBlackBy(leds, NUM_LEDS, BALL_TRAIL_FADE);

  ball.angleDeg += BALL_ROTATE_DEG_PER_SEC * dt;
  if (ball.angleDeg >= 360.0f) ball.angleDeg -= 360.0f;

  float rad = ball.angleDeg * (float)M_PI / 180.0f;

  // Rotating cross: BALL_SPEAKES spokes 90 degrees apart from the center
  for (uint8_t s = 0; s < BALL_SPEAKES; s++) {
    float a = rad + s * (360.0f / BALL_SPEAKES) * (float)M_PI / 180.0f;
    for (uint8_t r = 1; r <= 5; r++) {
      int px = (int)roundf(3.5f + cosf(a) * (float)r);
      int py = (int)roundf(3.5f + sinf(a) * (float)r);
      if (px < 0 || px >= GRID_W || py < 0 || py >= GRID_H) continue;

      // Bright core near the center, desaturated pastel further out
      uint8_t bright = (uint8_t)(255 - r * 24);
      uint8_t pastel = (uint8_t)(90 + r * 28);  // wash toward white with distance
      CRGB c(pastel, bright, (uint8_t)((bright + pastel) / 2));
      CRGB &cell = getPixel((uint8_t)px, (uint8_t)py);
      // Additive blend so the beam builds up on its own trail
      cell += c;
    }
  }
}

// ============================================================================
// PATTERN 5: STROBE & CORNER FLASH - alternating quadrant bursts
// ============================================================================

struct CornerState {
  unsigned long lastHitMs;
  uint8_t activeGroup;  // 0: TL+BR (white), 1: TR+BL (purple/blue)
};
CornerState corner;

/**
 * Quadrant group: 0 = top-left + bottom-right, 1 = top-right + bottom-left.
 */
uint8_t quadrantGroup(uint8_t x, uint8_t y) {
  bool tl = (x < GRID_W / 2) && (y < GRID_H / 2);
  bool br = (x >= GRID_W / 2) && (y >= GRID_H / 2);
  return (tl || br) ? 0 : 1;
}

void cornerReset() {
  corner.lastHitMs = millis();
  corner.activeGroup = 0;
}

void cornerUpdate(unsigned long now, float dt) {
  // Swap groups on a rapid cadence - club-drop energy
  if (now - corner.lastHitMs >= CORNER_HIT_MS) {
    corner.lastHitMs = now;
    corner.activeGroup ^= 1;
  }

  // Brightness decays linearly from the hit; the idle group stays as embers
  unsigned long elapsed = now - corner.lastHitMs;
  uint8_t burst = 255;
  if (elapsed < CORNER_FLASH_MS) {
    burst = (uint8_t)(255UL - (elapsed * 255UL) / CORNER_FLASH_MS);
  } else {
    burst = 0;
  }

  for (uint8_t y = 0; y < GRID_H; y++) {
    for (uint8_t x = 0; x < GRID_W; x++) {
      uint8_t group = quadrantGroup(x, y);
      if (group == corner.activeGroup) {
        // Group 0: sharp white bursts. Group 1: deep purple/blue bursts.
        CRGB burstColor = (corner.activeGroup == 0)
          ? CRGB(burst, burst, burst)
          : CRGB((burst * 130) / 255, (burst * 20) / 255, burst);
        // Embers keep a faint floor glow
        uint8_t ember = 14;
        CRGB emberColor = (corner.activeGroup == 0)
          ? CRGB(ember, ember, ember)
          : CRGB((ember * 130) / 255, (ember * 20) / 255, ember);
        setPixel(x, y, burst > ember ? burstColor : emberColor);
      } else {
        setPixel(x, y, CRGB(6, 2, 12));  // dark violet embers on the idle side
      }
    }
  }
}

// ============================================================================
// PATTERN 6: PAC-MAN / RETRO ARCADE CHASER - neon train on a spiral path
// ============================================================================

// The spiral path: outer perimeter first, then ring by ring inward.
// Built once at startup; indexes are physical LED indices (serpentine-mapped).
uint16_t spiralPath[NUM_LEDS];
uint16_t spiralLength = 0;

/**
 * Build the inward-spiraling path: each ring walks its perimeter
 * clockwise (top row left->right, right edge down, bottom row right->left,
 * left edge up), then the next ring inward.
 */
void buildSpiralPath() {
  spiralLength = 0;
  for (uint8_t r = 0; r < GRID_H / 2; r++) {
    uint8_t x0 = r, x1 = GRID_W - 1 - r;
    uint8_t y0 = r, y1 = GRID_H - 1 - r;

    // Top edge: x0 -> x1 at y0
    for (uint8_t x = x0; x <= x1; x++) spiralPath[spiralLength++] = pixXY(x, y0);
    // Right edge: y0+1 -> y1 at x1
    for (uint8_t y = y0 + 1; y <= y1; y++) spiralPath[spiralLength++] = pixXY(x1, y);
    // Bottom edge: x1-1 -> x0 at y1 (includes the bottom-left corner)
    for (uint8_t x = x1 - 1; ; x--) {
      spiralPath[spiralLength++] = pixXY(x, y1);
      if (x == x0) break;
    }
    // Left edge: y1-1 -> y0+1 at x0
    for (uint8_t y = y1 - 1; y > y0; y--) spiralPath[spiralLength++] = pixXY(x0, y);
  }
}

struct PacmanState {
  float headPos;       // fractional position along the spiral path
  unsigned long burstUntilMs;
};
PacmanState pacman;

void pacmanReset() {
  pacman.headPos = 0.0f;
  pacman.burstUntilMs = 0;
}

void pacmanUpdate(unsigned long now, float dt) {
  pacman.headPos += PACMAN_CELLS_PER_SEC * dt;
  uint16_t head = (uint16_t)fabsf(pacman.headPos);
  if (head >= spiralLength) {
    pacman.headPos -= (float)spiralLength;  // loop the chase
    head = (uint16_t)fabsf(pacman.headPos);
  }

  // Center burst: when the head reaches the innermost 2x2, flash it white
  if (head >= spiralLength - 4) {
    pacman.burstUntilMs = now + 220;
  }
  if (now < pacman.burstUntilMs) {
    // Blast the center 2x2 white
    for (uint8_t y = GRID_H / 2 - 1; y <= GRID_H / 2; y++) {
      for (uint8_t x = GRID_W / 2 - 1; x <= GRID_W / 2; x++) {
        setPixel(x, y, CRGB::White);
      }
    }
  }

  // Bright arcade head; trail fades toward deep red behind it
  const CRGB headColor(255, 220, 0);   // pac-yellow
  const CRGB tailColor(255, 30, 90);   // neon red

  for (uint8_t k = 0; k <= PACMAN_TRAIL_LEN; k++) {
    int16_t idx = (int16_t)head - (int16_t)k;
    if (idx < 0) idx += (int16_t)spiralLength;
    uint16_t frac = (uint16_t)(k * 255 / (PACMAN_TRAIL_LEN + 1));
    CRGB c = blend(headColor, tailColor, frac);
    // Trail brightness falls off behind the head
    c %= (uint8_t)(255 - k * (200 / (PACMAN_TRAIL_LEN + 1)));
    leds[spiralPath[idx]] = c;
  }
}

// ============================================================================
// PATTERN 7: LAVA PLASMA - 2D Perlin plasma, warm club palette
// ============================================================================

struct PlasmaState {
  uint16_t noiseZ;  // drifting noise z coordinate
};
PlasmaState plasma;

void plasmaReset() {
  plasma.noiseZ = esp_random() % 65535;
}

/**
 * Warm club palette: deep violet -> hot pink -> fiery orange.
 */
CRGB warmLerp(float t) {
  if (t < 0.0f) t = 0.0f;
  if (t > 1.0f) t = 1.0f;
  const CRGB violet(110, 20, 190);
  const CRGB pink(255, 40, 160);
  const CRGB orange(255, 140, 20);
  if (t < 0.5f) return blend(violet, pink, t * 2.0f);
  return blend(pink, orange, (t - 0.5f) * 2.0f);
}

void plasmaUpdate(unsigned long now, float dt) {
  plasma.noiseZ += (uint16_t)(PLASMA_Z_PER_SEC * dt);

  for (uint8_t y = 0; y < GRID_H; y++) {
    for (uint8_t x = 0; x < GRID_W; x++) {
      // 2D Perlin noise sampled at a slow-drifting z => fluid morphing blobs
      uint8_t n = inoise8((uint16_t)(x * PLASMA_COL_SCALE),
                          (uint16_t)(y * PLASMA_COL_SCALE),
                          plasma.noiseZ);
      setPixel(x, y, warmLerp((float)n / 255.0f));
    }
  }
}

// ============================================================================
// PATTERN 8: STARLIGHT SPARKLE FLOOR - midnight base + camera-flash glitter
// ============================================================================

struct StarlightState {
  CRGB sparkle[NUM_LEDS];  // fading glitter layer (zero-initialized)
};
StarlightState starlight;

void starlightReset() {
  for (uint16_t i = 0; i < NUM_LEDS; i++) starlight.sparkle[i] = CRGB::Black;
}

void starlightUpdate(unsigned long now, float dt) {
  // Glitter layer fades like camera flashes
  fadeToBlackBy(starlight.sparkle, NUM_LEDS, STARLIGHT_FADE);

  // Add fresh sparkles: crisp white, occasional gold
  for (uint8_t i = 0; i < SPARKLES_PER_FRAME; i++) {
    uint16_t idx = esp_random() % NUM_LEDS;
    if ((esp_random() % 100) < GOLD_SPARKLE_PERCENT) {
      starlight.sparkle[idx] = CRGB(255, 200, 60);  // gold
    } else {
      starlight.sparkle[idx] = CRGB::White;
    }
  }

  // Composite: deep midnight-blue base + additive sparkle layer
  const CRGB midnight(3, 5, 28);
  for (uint16_t i = 0; i < NUM_LEDS; i++) {
    leds[i] = midnight + starlight.sparkle[i];  // CHS saturating add
  }
}

// ============================================================================
// PATTERN SCHEDULER
// ============================================================================

enum PatternId {
  SATURDAY_FEVER,
  BASS_RIPPLES,
  SPECTRUM,
  DISCO_BALL,
  CORNER_STROBE,
  PACMAN_CHASER,
  LAVA_PLASMA,
  STARLIGHT,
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
  { SATURDAY_FEVER, "saturday_night_fever", feverReset,     feverUpdate },
  { BASS_RIPPLES,   "bass_ripples",         rippleReset,    rippleUpdate },
  { SPECTRUM,       "spectrum_analyzer",    spectrumReset,  spectrumUpdate },
  { DISCO_BALL,     "disco_ball",           ballReset,      ballUpdate },
  { CORNER_STROBE,  "corner_strobe",        cornerReset,    cornerUpdate },
  { PACMAN_CHASER,  "pacman_chaser",        pacmanReset,    pacmanUpdate },
  { LAVA_PLASMA,    "lava_plasma",          plasmaReset,    plasmaUpdate },
  { STARLIGHT,      "starlight_sparkle",    starlightReset, starlightUpdate },
};

PatternId currentPattern = SATURDAY_FEVER;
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
      setPixel(x, y, CRGB::White);
    }
    FastLED.show();
    delay(SELFTEST_ROW_MS);  // Blocking delay OK in self-test
  }

  clearAll();
  FastLED.show();
  DEBUG_PRINTLN("Self-test complete!");
  DEBUG_PRINTLN("Dancefloor starting...\n");
}

// ============================================================================
// ARDUINO SETUP & LOOP
// ============================================================================

unsigned long lastFrameMs = 0;

void setup() {
  // Always init USB CDC serial (needed for the WiFi/IP status line)
  Serial.begin(115200);
#if DEBUG_LOG
  delay(1000);  // Brief delay for serial initialization
  DEBUG_PRINTLN("\n\n=== RGB Dancefloor ===");
#endif

  FastLED.addLeds<WS2812B, DATA_PIN, GRB>(leds, NUM_LEDS);
  FastLED.setBrightness(GLOBAL_BRIGHTNESS);
  FastLED.clear(true);

  // Wi-Fi + OTA: connect (capped wait so boot never hangs), then expose
  // the ArduinoOTA port for wireless firmware updates. The first flash
  // must be over USB; later updates can use:
  //   pio run -t upload --upload-port 192.168.68.61
  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  {
    unsigned long wifiStart = millis();
    while (WiFi.status() != WL_CONNECTED && millis() - wifiStart < 15000) {
      delay(250);
    }
  }
  if (WiFi.status() == WL_CONNECTED) {
    Serial.printf("WiFi connected, IP: %s\n", WiFi.localIP().toString().c_str());
  } else {
    Serial.println("WiFi not connected (check wifi_secrets.h)");
  }

  ArduinoOTA.setHostname(OTA_HOSTNAME);
  ArduinoOTA.onStart([]() { FastLED.clear(true); });
  ArduinoOTA.begin();

  buildSpiralPath();
  runSelfTest();

  // Kick off the first pattern
  patternEndMs = 0;  // force an immediate switch on the first frame
  lastFrameMs = millis();
}

void loop() {
  ArduinoOTA.handle();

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
  FastLED.show();

  // No delay() - fully non-blocking!
}