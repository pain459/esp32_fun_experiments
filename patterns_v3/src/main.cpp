/**
 * Patterns v3 - ESP32-WROOM-32 + WS2812B-64 (8x8 LED matrix)
 *
 * Ambient 8-bit nostalgia & generative art display: multi-frame animated
 * pixel-art sprites mixed with procedural ambient effects, rotated in
 * shuffled-bag order with smooth fade transitions. Calm, crafted, alive —
 * at a barely-there brightness.
 *
 * Hardware: WS2812B-64 panel (8x8 matrix, 64 addressable LEDs)
 * Data GPIO: 27 (configurable below)
 *
 * Wiring:
 *   GPIO 27 -> 300-500 Ohm resistor -> DATA IN of the matrix
 *   Matrix 5V -> 5V supply (4A+ recommended for full white)
 *   Matrix GND -> supply GND (common ground with ESP32)
 *   Optional: 470-1000 uF capacitor across the 5V/GND rails near the matrix.
 *
 * Content library (14 entries in the shuffle bag):
 *  1. pacman         sprite, 3-frame chomp + sway
 *  2. ghost           sprite, 2-frame skirt wiggle + eye shift
 *  3. space_invader   sprite, 2-frame march + sway
 *  4. coin            sprite, 4-frame spin illusion
 *  5. heart           sprite, 2-frame lub-dub + breathing glow
 *  6. campfire        sprite, 4-frame flicker
 *  7. rain_cloud      sprite, 2-frame falling rain
 *  8. mushroom        sprite, static + vertical bounce
 *  9. pokeball        sprite, 2-frame button blink
 * 10. creeper         sprite, 2-frame eye blink
 * 11. triforce        sprite, static + traveling shimmer
 * 12. tetris_drop     sprite, T-piece drops row-by-row
 * 13. fireflies       procedural, warm-gold twinkles
 * 14. aurora          procedural, slow plasma field
 */

#include <Arduino.h>
#include <esp_random.h>
#include <FastLED.h>

// ============================================================================
// CONFIGURATION - Tunable Constants
// ============================================================================

#define DATA_PIN 27

const uint8_t GRID_W = 8;
const uint8_t GRID_H = 8;
const bool SERPENTINE_LAYOUT = true;

// Global brightness cap (0-255). Barely-there ambient glow.
const uint8_t GLOBAL_BRIGHTNESS = 2;

// Render loop cadence (~60 FPS). Gives FastLED temporal dithering time to work.
const uint16_t FRAME_INTERVAL_MS = 16;

// Default fade timing (per-pattern overrides live in PATTERNS[])
const uint16_t LOGO_FADE_IN_MS = 500;
const uint16_t LOGO_FADE_OUT_MS = 500;

// Max animation frames per sprite
const uint8_t MAX_FRAMES = 4;

// Startup self-test: per-row sweep timing
const uint16_t SELFTEST_ROW_MS = 45;

// -- Optional capacitive-touch interaction (GPIO 4 = touch pin T5) ----------
// Tap: skip to the next pattern. Long press: toggle brightness 2 <-> 12.
#define ENABLE_TOUCH_SKIP 0
#if ENABLE_TOUCH_SKIP
  #define TOUCH_PIN 4
  const uint16_t TOUCH_THRESHOLD = 60;      // touchRead rises on touch
  const uint16_t LONG_PRESS_MS = 800;       // hold this long = toggle
  const uint8_t NIGHT_BRIGHTNESS = 2;
  const uint8_t DAY_BRIGHTNESS = 12;
#endif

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
 * Serpentine panels alternate row direction (odd rows reversed).
 */
uint16_t pixXY(uint8_t x, uint8_t y) {
  if (SERPENTINE_LAYOUT && (y & 1)) {
    return (uint16_t)(y * GRID_W + (GRID_W - 1 - x));
  }
  return (uint16_t)(y * GRID_W + x);
}

void clearAll() {
  fill_solid(leds, NUM_LEDS, CRGB::Black);
}

/**
 * Set one grid cell (bounds-checked).
 */
void setPixel(uint8_t x, uint8_t y, const CRGB &color) {
  if (x >= GRID_W || y >= GRID_H) return;
  leds[pixXY(x, y)] = color;
}

// ============================================================================
// COLOR HELPERS
// ============================================================================

/**
 * Hue-preserving gamma scale: lift each channel with sqrtf() before the
 * final brightness multiply so secondary channels don't get crushed to
 * zero at ultra-low brightness (preserves pure yellows, golds, whites, greens).
 */
uint8_t hueScale(uint8_t channel, float brightness) {
  if (brightness <= 0.0f || channel == 0) return 0;
  float norm = (float)channel / 255.0f;
  float lifted = sqrtf(norm);
  float out = lifted * brightness;
  return (uint8_t)(out * 255.0f + 0.5f);
}

/**
 * Smoothstep easing curve for natural fades at low brightness.
 */
float smoothStep(float t) {
  if (t <= 0.0f) return 0.0f;
  if (t >= 1.0f) return 1.0f;
  return t * t * (3.0f - 2.0f * t);
}

/**
 * HSV -> RGB (hue 0-255, sat/val 0-255).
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

// ============================================================================
// PATTERN DEFINITIONS
// ============================================================================

enum PatternKind { KIND_SPRITE, KIND_PROCEDURAL };
enum TransitionKind { TRANS_CROSSFADE, TRANS_WIPE_H, TRANS_WIPE_V };
enum MotionKind { MOTION_NONE, MOTION_BOB, MOTION_SWAY, MOTION_BOUNCE };
enum SpecialKind { SPECIAL_NONE, SPECIAL_SHIMMER, SPECIAL_TETRIS_DROP };

typedef void (*ProceduralFn)(unsigned long elapsedMs, unsigned long globalMs);

struct PatternDef {
  const char *name;
  uint8_t kind;                          // PatternKind
  uint8_t frameCount;                    // sprites: 1-4
  uint16_t frameMs;                      // animation frame period (0 = static)
  uint16_t holdMs;                       // hold duration for this pattern
  uint8_t transition;                    // TransitionKind
  uint8_t motion;                        // MotionKind
  bool breathe;                           // soft sine breathing glow during hold
  uint8_t special;                       // SpecialKind
  ProceduralFn proc;                     // procedural draw fn (sprites: NULL)
  const char (*frames[MAX_FRAMES])[GRID_W + 1]; // sprite frames ('.' off, '1'-'6' palette)
  CRGB palette[6];
};

// ============================================================================
// CONTENT LIBRARY - 12 animated sprites + 2 procedural effects
// Sprites: '.' = off, '1'..'6' = palette index. frameMs = animation period.
// ============================================================================

// Pac-Man: 3-frame chomp cycle (closed -> half -> wide), horizontal sway
static const char PAC_FRAMES[3][8][9] = {
  { "..1111..", ".111111.", "11111111", "11111111",
    "11111111", "11111111", ".111111.", "..1111.." },
  { "..1111..", ".111111.", "111111..", "11111...",
    "11111...", "111111..", ".111111.", "..1111.." },
  { "..1111..", ".111111.", "11111...", "111.....",
    "111.....", "11111...", ".111111.", "..1111.." },
};

// Arcade Ghost: 2-frame skirt wiggle + eyes shifting left/right
static const char GHOST_FRAMES[2][8][9] = {
  { "..1111..", ".111111.", "13211321", "11111111",
    "11111111", "11111111", "11111111", "1.1..1.1" },
  { "..1111..", ".111111.", "12311231", "11111111",
    "11111111", "11111111", "11111111", ".1.11.1." },
};

// Space Invader: 2-frame arm/leg march
static const char INVADER_FRAMES[2][8][9] = {
  { "..1..1..", "...11...", "..1111..", ".11..11.",
    "11111111", "1.1111.1", "1.1..1.1", "..1..1.." },
  { "..1..1..", "1..11..1", "1.1111.1", "111..111",
    ".111111.", "..1111..", ".1....1.", "1......1" },
};

// Spinning Coin: 4-frame spin illusion (full -> 3/4 -> thin edge -> 3/4)
static const char COIN_FRAMES[4][8][9] = {
  { "..1111..", ".121111.", "12111111", "11111111",
    "11111111", "11111111", ".111111.", "..1111.." },
  { "...11...", "..1211..", ".121111.", ".111111.",
    ".111111.", ".121111.", "..1111..", "...11..." },
  { "...11...", "...11...", "...11...", "...11...",
    "...11...", "...11...", "...11...", "...11..." },
  { "...11...", "..1112..", ".111112.", ".111111.",
    ".111111.", ".111112.", "..1111..", "...11..." },
};

// Beating Heart: 2-frame lub-dub pulse (+ sine breathing glow)
static const char HEART_FRAMES[2][8][9] = {
  { "........", ".11..11.", "11111111", "11111111",
    ".111111.", "..1111..", "...11...", "........" },
  { "........", "........", "..1..1..", ".111111.",
    "..1111..", "...11...", "........", "........" },
};

// Campfire: 4-frame flicker (red/orange/yellow/white embers)
static const char FIRE_FRAMES[4][8][9] = {
  { "....1...", "...121..", "...131..", "..12321.",
    "..12321.", ".1123211", ".1111111", "........" },
  { "...1....", "..121...", "..141...", ".124321.",
    ".123321.", "1123211.", ".111111.", "........" },
  { "....1...", "...121..", "...141..", "..123421",
    "..123321", ".1123211", ".1111111", "........" },
  { "....2...", "...121..", "...141..", "..124321",
    "..123321", ".1123211", ".1111111", "........" },
};

// Rain Cloud: 2-frame falling raindrops
static const char CLOUD_FRAMES[2][8][9] = {
  { "..11.1..", ".111111.", "11111111", ".2....2.",
    "2.......", "...2....", "........", "........" },
  { "..11.1..", ".111111.", "11111111", "......2.",
    "..2.....", ".....2..", ".2......", "........" },
};

// Super Mushroom: static (vertical bounce applied via motion)
static const char MUSH_FRAMES[1][8][9] = {
  { "..1111..", ".112211.", "11111111", "11111111",
    "...33...", "...33...", "...33...", "........" },
};

// Poke Ball: gently blinking center button
static const char BALL_FRAMES[2][8][9] = {
  { "..1111..", ".111111.", "11111111", "22222222",
    "33333333", "33333333", ".333333.", "..3333.." },
  { "..1111..", ".111111.", "11111111", "22244222",
    "33333333", "33333333", ".333333.", "..3333.." },
};

// Creeper Face: occasional eye blink
static const char CREEPER_FRAMES[2][8][9] = {
  { "11111111", "12211221", "12211221", "11122111",
    "11222211", "11211211", "11211211", "11111111" },
  { "11111111", "12211221", "11111111", "11122111",
    "11222211", "11211211", "11211211", "11111111" },
};

// Triforce: static gold (traveling shimmer applied procedurally)
static const char TRIFORCE_FRAMES[1][8][9] = {
  { "........", "........", "...11...", "..1111..",
    ".11..11.", "11111111", "........", "........" },
};

// Tetris T-piece: drops row-by-row (motion applied procedurally)
static const char TETRIS_FRAMES[1][8][9] = {
  { "..1111..", "...11...", "...11...", "........",
    "........", "........", "........", "........" },
};

// -- Pattern table -----------------------------------------------------------

const PatternDef PATTERNS[] = {
  { "pacman", KIND_SPRITE, 3, 180, 4200, TRANS_CROSSFADE, MOTION_SWAY, false, SPECIAL_NONE, nullptr,
    { PAC_FRAMES[0], PAC_FRAMES[1], PAC_FRAMES[2], {} },
    { CRGB(255, 255, 0) } },
  { "ghost", KIND_SPRITE, 2, 420, 3800, TRANS_WIPE_H, MOTION_NONE, false, SPECIAL_NONE, nullptr,
    { GHOST_FRAMES[0], GHOST_FRAMES[1], {}, {} },
    { CRGB(0, 255, 255), CRGB(255, 255, 255), CRGB(255, 0, 0) } },
  { "space_invader", KIND_SPRITE, 2, 350, 3500, TRANS_CROSSFADE, MOTION_SWAY, false, SPECIAL_NONE, nullptr,
    { INVADER_FRAMES[0], INVADER_FRAMES[1], {}, {} },
    { CRGB(0, 255, 0) } },
  { "coin", KIND_SPRITE, 4, 150, 3500, TRANS_WIPE_V, MOTION_NONE, false, SPECIAL_NONE, nullptr,
    { COIN_FRAMES[0], COIN_FRAMES[1], COIN_FRAMES[2], COIN_FRAMES[3] },
    { CRGB(255, 215, 0), CRGB(255, 255, 255) } },
  { "heart", KIND_SPRITE, 2, 550, 4000, TRANS_CROSSFADE, MOTION_NONE, true, SPECIAL_NONE, nullptr,
    { HEART_FRAMES[0], HEART_FRAMES[1], {}, {} },
    { CRGB(255, 0, 0) } },
  { "campfire", KIND_SPRITE, 4, 130, 4500, TRANS_CROSSFADE, MOTION_NONE, false, SPECIAL_NONE, nullptr,
    { FIRE_FRAMES[0], FIRE_FRAMES[1], FIRE_FRAMES[2], FIRE_FRAMES[3] },
    { CRGB(255, 0, 0), CRGB(255, 128, 0), CRGB(255, 255, 0), CRGB(255, 255, 255) } },
  { "rain_cloud", KIND_SPRITE, 2, 220, 3800, TRANS_WIPE_V, MOTION_NONE, false, SPECIAL_NONE, nullptr,
    { CLOUD_FRAMES[0], CLOUD_FRAMES[1], {}, {} },
    { CRGB(200, 235, 255), CRGB(0, 255, 255) } },
  { "mushroom", KIND_SPRITE, 1, 0, 3500, TRANS_CROSSFADE, MOTION_BOUNCE, false, SPECIAL_NONE, nullptr,
    { MUSH_FRAMES[0], {}, {}, {} },
    { CRGB(255, 0, 0), CRGB(255, 255, 255), CRGB(255, 140, 0) } },
  { "pokeball", KIND_SPRITE, 2, 600, 3500, TRANS_WIPE_H, MOTION_NONE, false, SPECIAL_NONE, nullptr,
    { BALL_FRAMES[0], BALL_FRAMES[1], {}, {} },
    { CRGB(255, 0, 0), CRGB(0, 0, 0), CRGB(255, 255, 255), CRGB(255, 255, 0) } },
  { "creeper", KIND_SPRITE, 2, 800, 3500, TRANS_CROSSFADE, MOTION_NONE, false, SPECIAL_NONE, nullptr,
    { CREEPER_FRAMES[0], CREEPER_FRAMES[1], {}, {} },
    { CRGB(0, 255, 0), CRGB(0, 0, 0) } },
  { "triforce", KIND_SPRITE, 1, 0, 4000, TRANS_WIPE_V, MOTION_NONE, false, SPECIAL_SHIMMER, nullptr,
    { TRIFORCE_FRAMES[0], {}, {}, {} },
    { CRGB(255, 215, 0), CRGB(255, 255, 255) } },
  { "tetris_drop", KIND_SPRITE, 1, 0, 4500, TRANS_CROSSFADE, MOTION_NONE, false, SPECIAL_TETRIS_DROP, nullptr,
    { TETRIS_FRAMES[0], {}, {}, {} },
    { CRGB(170, 0, 255) } },
  { "fireflies", KIND_PROCEDURAL, 0, 0, 5000, TRANS_CROSSFADE, MOTION_NONE, false, SPECIAL_NONE, nullptr,
    { {}, {}, {}, {} }, {} },
  { "aurora", KIND_PROCEDURAL, 0, 0, 5000, TRANS_WIPE_V, MOTION_NONE, false, SPECIAL_NONE, nullptr,
    { {}, {}, {}, {} }, {} },
};

const uint8_t NUM_PATTERNS = sizeof(PATTERNS) / sizeof(PATTERNS[0]);

// Forward declarations used by the engine below
void renderPattern(const PatternDef &p, float t, unsigned long now);
uint8_t drawNextLogo(int16_t current);
void firefliesUpdate(unsigned long nowMs, float t);
void auroraUpdate(unsigned long nowMs, float t);

// ============================================================================
// SHUFFLE BAG - Fisher-Yates: every pattern plays once per cycle, in random
// order, with no back-to-back repeats (including across cycle boundaries).
// ============================================================================

uint8_t deck[NUM_PATTERNS];
uint8_t deckIdx = NUM_PATTERNS;

void shuffleDeck(int16_t avoidFirst) {
  for (uint8_t i = 0; i < NUM_PATTERNS; i++) {
    deck[i] = i;
  }
  for (uint8_t i = NUM_PATTERNS - 1; i > 0; i--) {
    uint8_t j = esp_random() % (i + 1);
    uint8_t tmp = deck[i];
    deck[i] = deck[j];
    deck[j] = tmp;
  }
  // Prevent the end of one cycle from matching the start of the next
  if (avoidFirst >= 0 && deck[0] == (uint8_t)avoidFirst && NUM_PATTERNS > 1) {
    uint8_t swapIdx = 1 + (esp_random() % (NUM_PATTERNS - 1));
    uint8_t tmp = deck[0];
    deck[0] = deck[swapIdx];
    deck[swapIdx] = tmp;
  }
  deckIdx = 0;
}

uint8_t drawNextLogo(int16_t current) {
  if (deckIdx >= NUM_PATTERNS) {
    shuffleDeck(current);
  }
  return deck[deckIdx++];
}

// ============================================================================
// SPRITE RENDERER - direct assignment (=) after clearAll(), never +=
// ============================================================================

void renderSprite(const PatternDef &p, uint8_t frameIdx, float brightness,
                  int8_t ox, int8_t oy, float revealX, float revealY) {
  if (brightness <= 0.0f) return;
  const char (*rows)[GRID_W + 1] = p.frames[frameIdx];

  for (uint8_t y = 0; y < GRID_H; y++) {
    for (uint8_t x = 0; x < GRID_W; x++) {
      char c = rows[y][x];
      if (c == '.') continue;
      // Wipe transition clipping (crossfade leaves revealX/revealY at 1.0)
      if ((float)x / (float)GRID_W >= revealX) continue;
      if ((float)y / (float)GRID_H >= revealY) continue;
      // Motion offset with bounds check (sprites can bob/sway/drop)
      int sx = (int)x + (int)ox;
      int sy = (int)y + (int)oy;
      if (sx < 0 || sx >= (int)GRID_W || sy < 0 || sy >= (int)GRID_H) continue;
      uint8_t idx = (uint8_t)(c - '1');
      if (idx >= 6) continue;
      const CRGB &color = p.palette[idx];
      // Hue-preserving gamma scale keeps pure colors at low brightness
      setPixel((uint8_t)sx, (uint8_t)sy, CRGB(
        hueScale(color.r, brightness),
        hueScale(color.g, brightness),
        hueScale(color.b, brightness)));
    }
  }
}

// Triforce shimmer: a white sparkle traveling the triangle's edges
static const uint8_t SHIMMER_PATH[][2] = {
  {0, 5}, {1, 4}, {2, 3}, {3, 2}, {4, 2}, {5, 3}, {6, 4}, {7, 5}
};
const uint8_t SHIMMER_PATH_LEN = sizeof(SHIMMER_PATH) / sizeof(SHIMMER_PATH[0]);

void renderPattern(const PatternDef &p, float t, unsigned long now) {
  if (t <= 0.0f) return;

  if (p.kind == KIND_PROCEDURAL) {
    if (p.proc) p.proc(now, t);
    return;
  }

  // Animation frame index (multi-frame sprites)
  uint8_t frameIdx = 0;
  if (p.frameCount > 1 && p.frameMs > 0) {
    frameIdx = (uint8_t)((now / p.frameMs) % p.frameCount);
  }

  // Motion offsets
  int8_t ox = 0, oy = 0;
  if (p.motion == MOTION_SWAY) {
    ox = ((now / 450) & 1) ? 1 : 0;
  } else if (p.motion == MOTION_BOB || p.motion == MOTION_BOUNCE) {
    oy = ((now / 480) & 1) ? 1 : 0;
  }
  if (p.special == SPECIAL_TETRIS_DROP) {
    // T-piece drops row-by-row, then rests off-screen briefly
    oy = (int8_t)((now / 300) % (GRID_H + 3));
  }

  // Soft sine breathing glow (heart)
  float breathe = p.breathe ? (0.75f + 0.25f * sinf((float)now * 0.0015f)) : 1.0f;
  float brightness = t * breathe;

  // Transition reveal (crossfade keeps both at 1.0)
  float revealX = 1.0f, revealY = 1.0f;
  if (p.transition == TRANS_WIPE_H) revealX = t;
  else if (p.transition == TRANS_WIPE_V) revealY = t;

  renderSprite(p, frameIdx, brightness, ox, oy, revealX, revealY);

  // Traveling shimmer on the Triforce during hold
  if (p.special == SPECIAL_SHIMMER && t >= 1.0f) {
    uint8_t step = (uint8_t)((now / 200) % SHIMMER_PATH_LEN);
    setPixel(SHIMMER_PATH[step][0], SHIMMER_PATH[step][1], CRGB::White);
  }
}

// ============================================================================
// PROCEDURAL EFFECT 1: FLOATING FIREFLIES
// Warm-gold pixels fading gently in and out at random coordinates,
// smooth sine envelopes, slow drift, wrapped at the edges.
// ============================================================================

struct Firefly {
  float x, y;       // anchor position (cells)
  float phase;      // envelope phase
  float speed;      // envelope speed
};
Firefly fireflies[6];
bool firefliesSeeded = false;

void firefliesSeed() {
  for (uint8_t i = 0; i < 6; i++) {
    fireflies[i].x = (float)(esp_random() % GRID_W);
    fireflies[i].y = (float)(esp_random() % GRID_H);
    fireflies[i].phase = (float)(esp_random() % 628) / 100.0f;
    fireflies[i].speed = 0.6f + (float)(esp_random() % 60) / 60.0f;
  }
  firefliesSeeded = true;
}

void firefliesUpdate(unsigned long nowMs, float t) {
  if (!firefliesSeeded) firefliesSeed();
  float seconds = (float)nowMs / 1000.0f;

  for (uint8_t i = 0; i < 6; i++) {
    float env = sinf(seconds * fireflies[i].speed + fireflies[i].phase);
    if (env <= 0.0f) continue;             // dark phase
    env = env * env * t;                    // smooth envelope, scaled by transition

    // Slow drift, wrapped at the grid edges
    int px = (int)(fireflies[i].x + sinf(seconds * 0.3f + fireflies[i].phase * 2.0f) * 1.2f);
    int py = (int)(fireflies[i].y + cosf(seconds * 0.23f + fireflies[i].phase) * 1.2f);
    px = ((px % GRID_W) + GRID_W) % GRID_W;
    py = ((py % GRID_H) + GRID_H) % GRID_H;

    // Warm gold, max-blended so overlapping fireflies don't blow out
    CRGB c = CRGB(
      hueScale(255, env),
      hueScale(190, env),
      hueScale(60, env));
    CRGB &led = leds[pixXY((uint8_t)px, (uint8_t)py)];
    led.r = max(led.r, c.r);
    led.g = max(led.g, c.g);
    led.b = max(led.b, c.b);
  }
}

// ============================================================================
// PROCEDURAL EFFECT 2: SLOW AURORA PLASMA
// Calm shifting blues, teals, and greens from layered sine waves.
// ============================================================================

void auroraUpdate(unsigned long nowMs, float t) {
  float seconds = (float)nowMs / 1000.0f;

  for (uint8_t y = 0; y < GRID_H; y++) {
    for (uint8_t x = 0; x < GRID_W; x++) {
      float v = sinf((float)x * 0.8f + seconds * 0.7f)
              + sinf((float)y * 0.6f - seconds * 0.5f)
              + sinf(((float)x + (float)y) * 0.5f + seconds * 0.3f);
      float n = (v + 3.0f) / 6.0f;                       // normalize to 0..1
      uint8_t hue = (uint8_t)(85 + n * 75);              // green -> teal -> blue
      uint8_t val = (uint8_t)((n * 180.0f + 40.0f) * t);
      CRGB c;
      hsv2rgb(hue, 255, val, c);
      setPixel(x, y, c);
    }
  }
}

// ============================================================================
// DISPLAY ENGINE - FADING_IN -> HOLDING -> FADING_OUT state machine
// ============================================================================

enum DisplayPhase { FADING_IN, HOLDING, FADING_OUT };

struct ParadeState {
  uint8_t current;
  DisplayPhase phase;
  unsigned long phaseStartMs;
};
ParadeState parade;

uint8_t currentBrightness = GLOBAL_BRIGHTNESS;  // touch long-press toggles this

void startLogo(uint8_t logoIdx, unsigned long now) {
  parade.current = logoIdx;
  parade.phase = FADING_IN;
  parade.phaseStartMs = now;
  DEBUG_PRINT("Pattern: ");
  DEBUG_PRINTLN(PATTERNS[parade.current].name);
}

void paradeReset() {
  startLogo(drawNextLogo(-1), millis());
}

void paradeUpdate(unsigned long now) {
  unsigned long elapsed = now - parade.phaseStartMs;
  const PatternDef &p = PATTERNS[parade.current];

  switch (parade.phase) {
    case FADING_IN:
      if (elapsed >= LOGO_FADE_IN_MS) {
        parade.phase = HOLDING;
        parade.phaseStartMs = now;
        renderPattern(p, 1.0f, now);
      } else {
        renderPattern(p, smoothStep((float)elapsed / (float)LOGO_FADE_IN_MS), now);
      }
      break;

    case HOLDING:
      renderPattern(p, 1.0f, now);
      if (elapsed >= p.holdMs) {
        parade.phase = FADING_OUT;
        parade.phaseStartMs = now;
      }
      break;

    case FADING_OUT: {
      float t = smoothStep(1.0f - (float)elapsed / (float)LOGO_FADE_OUT_MS);
      if (elapsed >= LOGO_FADE_OUT_MS) {
        startLogo(drawNextLogo(parade.current), now);
      } else {
        renderPattern(p, t, now);
      }
      break;
    }
  }
}

// ============================================================================
// OPTIONAL TOUCH INTERACTION - tap skips, long press toggles brightness
// ============================================================================

#if ENABLE_TOUCH_SKIP
void pollTouch(unsigned long now) {
  static bool pressed = false;
  static unsigned long pressStartMs = 0;
  static bool longFired = false;

  bool isPressed = touchRead(TOUCH_PIN) > TOUCH_THRESHOLD;
  if (isPressed && !pressed) {
    pressed = true;
    pressStartMs = now;
    longFired = false;
  } else if (pressed) {
    if (!longFired && now - pressStartMs >= LONG_PRESS_MS) {
      longFired = true;
      currentBrightness = (currentBrightness == NIGHT_BRIGHTNESS)
                            ? DAY_BRIGHTNESS : NIGHT_BRIGHTNESS;
      FastLED.setBrightness(currentBrightness);
      DEBUG_PRINTLN("Brightness toggled");
    }
    if (!isPressed) {
      pressed = false;
      if (!longFired) {
        startLogo(drawNextLogo(parade.current), now);  // tap = skip
      }
    }
  }
}
#else
inline void pollTouch(unsigned long now) { (void)now; }
#endif

// ============================================================================
// STARTUP SELF-TEST - gentle RGB row-sweep (verifies every sub-diode)
// ============================================================================

void runSelfTest() {
  DEBUG_PRINTLN("Patterns v3 - Starting Self-Test");
  const CRGB testColors[] = { CRGB::Red, CRGB::Green, CRGB::Blue };

  for (uint8_t c = 0; c < 3; c++) {
    clearAll();
    for (uint8_t y = 0; y < GRID_H; y++) {
      for (uint8_t x = 0; x < GRID_W; x++) {
        leds[pixXY(x, y)] = testColors[c];
      }
      FastLED.show();
      delay(SELFTEST_ROW_MS);
    }
  }

  clearAll();
  FastLED.show();
  DEBUG_PRINTLN("Self-test complete!");
}

// ============================================================================
// ARDUINO SETUP & LOOP
// ============================================================================

unsigned long lastFrameMs = 0;

void setup() {
#if DEBUG_LOG
  Serial.begin(115200);
  delay(1000);
  DEBUG_PRINTLN("\n\n=== Patterns v3 ===");
#endif

  FastLED.addLeds<WS2812B, DATA_PIN, GRB>(leds, NUM_LEDS);
  FastLED.setBrightness(GLOBAL_BRIGHTNESS);
  FastLED.setDither(1);
  FastLED.clear(true);

  runSelfTest();
  paradeReset();
}

void loop() {
  unsigned long now = millis();
  if (now - lastFrameMs >= FRAME_INTERVAL_MS) {
    lastFrameMs = now;
    clearAll();
    paradeUpdate(now);
    FastLED.show();
  }
  pollTouch(now);
}