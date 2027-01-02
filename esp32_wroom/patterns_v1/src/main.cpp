/**
 * Patterns v1 - ESP32-WROOM-32 + WS2812B-64 (8x8 LED matrix)
 *
 * A playful collection of light patterns for the 8x8 matrix — pure fun,
 * no music sync needed. Each pattern runs for a randomized duration, then
 * the scheduler picks a different one. All timing is non-blocking.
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
 * Patterns:
 * 1. GAME_OF_LIFE:  Conway's Game of Life, color by cell age, auto re-seed
 * 2. BOUNCING_BALL: DVD-style bouncing dot with a fading trail
 * 3. MATRIX_RAIN:   falling code-rain columns with trails
 * 4. FIREWORKS:     random expanding bursts that bloom and fade
 * 5. SINE_SCANNER:  a bright sine wave sweeping the floor in rainbow
 * 6. RANDOM_WALK:   a drunk pixel wandering, leaving a fading trail
 * 7. HUE_ROTATION:  the whole grid slowly cycling through the spectrum
 * 8. SPIRAL_ARMS:   rotating spiral arms around the center
 */

#include <Arduino.h>
#include <esp_random.h>
#include <FastLED.h>
#include <math.h>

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

// Global brightness cap (0-255). Keep moderate: 64 LEDs at full white
// draw ~4A from a 5V supply.
const uint8_t GLOBAL_BRIGHTNESS = 100;

// Frame rate of the pattern engine
const uint16_t FRAME_INTERVAL_MS = 20;  // ~50 fps

// Pattern scheduling: each pattern runs this long before switching
const uint16_t PATTERN_MIN_MS = 5000;
const uint16_t PATTERN_MAX_MS = 12000;

// -- Pattern 1: Game of Life --------------------------------------------------
const uint16_t GOL_STEP_MS = 350;        // generations per step
const uint8_t GOL_INITIAL_DENSITY = 40;  // % of cells seeded alive
const uint16_t GOL_STAGNATION_STEPS = 6; // re-seed after this many identical gens

// -- Pattern 2: Bouncing Ball --------------------------------------------------
const float BALL_SPEED_CELLS_PER_SEC = 6.0f;
const uint8_t BALL_TRAIL_FADE = 30;  // fadeToBlackBy per frame

// -- Pattern 3: Matrix Rain ----------------------------------------------------
const float RAIN_SPEED_MIN = 3.0f;   // rows per second
const float RAIN_SPEED_MAX = 8.0f;
const uint8_t RAIN_TRAIL_FADE = 25;
const uint8_t RAIN_DENSITY_PERCENT = 70;  // % of columns with active drops

// -- Pattern 4: Fireworks ------------------------------------------------------
const uint16_t FIREWORK_INTERVAL_MIN_MS = 500;
const uint16_t FIREWORK_INTERVAL_MAX_MS = 1400;
const uint8_t FIREWORK_MAX_ACTIVE = 3;
const float FIREWORK_EXPAND_CELLS_PER_SEC = 7.0f;
const uint8_t FIREWORK_TRAIL_FADE = 35;

// -- Pattern 5: Sine Scanner ---------------------------------------------------
const float SCANNER_SPEED_HZ = 0.8f;   // sweeps per second
const uint8_t SCANNER_WIDTH = 2;       // bright column width (cells)

// -- Pattern 6: Random Walk ----------------------------------------------------
const uint16_t WALK_STEP_MS = 180;    // steps per second
const uint8_t WALK_TRAIL_FADE = 22;

// -- Pattern 7: Hue Rotation ---------------------------------------------------
const float HUE_ROTATE_DEG_PER_SEC = 40.0f;

// -- Pattern 8: Spiral Arms ----------------------------------------------------
const float SPIRAL_ROTATE_DEG_PER_SEC = 70.0f;
const uint8_t SPIRAL_ARM_COUNT = 3;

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

// Defined below; forward-declared for pattern resets
uint16_t randomRange(uint16_t min, uint16_t max);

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
 * Set one grid cell.
 */
void setPixel(uint8_t x, uint8_t y, const CRGB &color) {
  leds[pixXY(x, y)] = color;
}

/**
 * Additively add color scaled by brightness (0.0-1.0), saturating.
 */
void addPixel(uint8_t x, uint8_t y, const CRGB &color, float brightness) {
  if (brightness <= 0.0f || x >= GRID_W || y >= GRID_H) return;
  uint8_t v = (uint8_t)(brightness * 255.0f);
  leds[pixXY(x, y)] += CRGB(
    (color.r * v) / 255,
    (color.g * v) / 255,
    (color.b * v) / 255);
}

/**
 * HSV -> RGB conversion (hue 0-255, sat/val 0-255).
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
 * Set one grid cell from HSV.
 */
void setPixelHsv(uint8_t x, uint8_t y, uint8_t h, uint8_t s, uint8_t v) {
  CRGB c;
  hsv2rgb(h, s, v, c);
  setPixel(x, y, c);
}

/**
 * Clear the whole buffer.
 */
void clearAll() {
  for (uint16_t i = 0; i < NUM_LEDS; i++) leds[i] = CRGB::Black;
}

// ============================================================================
// PATTERN 1: GAME OF LIFE - Conway, color by age, auto re-seed
// ============================================================================

struct LifeState {
  uint8_t grid[GRID_W][GRID_H];   // 0 = dead, >0 = alive (age)
  unsigned long lastStepMs;
  uint16_t stagnantSteps;
};
LifeState life;

void lifeReset() {
  // Random soup
  for (uint8_t y = 0; y < GRID_H; y++) {
    for (uint8_t x = 0; x < GRID_W; x++) {
      life.grid[x][y] = ((esp_random() % 100) < GOL_INITIAL_DENSITY) ? 1 : 0;
    }
  }
  life.lastStepMs = millis();
  life.stagnantSteps = 0;
}

void lifeUpdate(unsigned long now, float dt) {
  if (now - life.lastStepMs < GOL_STEP_MS) return;
  life.lastStepMs = now;

  // Compute next generation (toroidal wrap)
  uint8_t next[GRID_W][GRID_H];
  uint8_t changed = 0;
  for (uint8_t y = 0; y < GRID_H; y++) {
    for (uint8_t x = 0; x < GRID_W; x++) {
      uint8_t n = 0;
      for (int8_t dy = -1; dy <= 1; dy++) {
        for (int8_t dx = -1; dx <= 1; dx++) {
          if (dx == 0 && dy == 0) continue;
          uint8_t nx = (x + dx + GRID_W) % GRID_W;
          uint8_t ny = (y + dy + GRID_H) % GRID_H;
          if (life.grid[nx][ny]) n++;
        }
      }
      uint8_t alive = life.grid[x][y] ? 1 : 0;
      if (alive && (n == 2 || n == 3)) next[x][y] = min(255, life.grid[x][y] + 1);
      else if (!alive && n == 3) next[x][y] = 1;
      else next[x][y] = 0;
      if (next[x][y] != life.grid[x][y]) changed++;
    }
  }
  memcpy(life.grid, next, sizeof(next));

  // Stagnation: fully still or dead -> fresh soup
  if (changed == 0) {
    if (++life.stagnantSteps >= GOL_STAGNATION_STEPS) {
      life.stagnantSteps = 0;
      for (uint8_t y = 0; y < GRID_H; y++) {
        for (uint8_t x = 0; x < GRID_W; x++) {
          life.grid[x][y] = ((esp_random() % 100) < GOL_INITIAL_DENSITY) ? 1 : 0;
        }
      }
    }
  } else {
    life.stagnantSteps = 0;
  }

  // Render: young cells green, mature yellow, ancient white-hot
  for (uint8_t y = 0; y < GRID_H; y++) {
    for (uint8_t x = 0; x < GRID_W; x++) {
      uint8_t age = life.grid[x][y];
      if (!age) { setPixel(x, y, CRGB::Black); continue; }
      CRGB c;
      if (age == 1) c = CRGB(0, 220, 40);
      else if (age < 5) c = CRGB(220, 220, 0);
      else c = CRGB(255, 255, 220);
      setPixel(x, y, c);
    }
  }
}

// ============================================================================
// PATTERN 2: BOUNCING BALL - DVD-style dot with fading trail
// ============================================================================

struct BallState {
  float x, y;        // position in cells
  float vx, vy;      // velocity (cells/sec)
  CRGB color;
};
BallState ball;

void ballReset() {
  ball.x = (float)randomRange(1, GRID_W - 2);
  ball.y = (float)randomRange(1, GRID_H - 2);
  float angle = (float)(esp_random() % 360) * (float)M_PI / 180.0f;
  ball.vx = cosf(angle) * BALL_SPEED_CELLS_PER_SEC;
  ball.vy = sinf(angle) * BALL_SPEED_CELLS_PER_SEC;
  hsv2rgb((uint8_t)(esp_random() & 0xFF), 255, 255, ball.color);
  clearAll();
}

void ballUpdate(unsigned long now, float dt) {
  fadeToBlackBy(leds, NUM_LEDS, BALL_TRAIL_FADE);

  ball.x += ball.vx * dt;
  ball.y += ball.vy * dt;
  if (ball.x < 0.0f) { ball.x = 0.0f; ball.vx = -ball.vx; }
  if (ball.x > GRID_W - 1.0f) { ball.x = GRID_W - 1.0f; ball.vx = -ball.vx; }
  if (ball.y < 0.0f) { ball.y = 0.0f; ball.vy = -ball.vy; }
  if (ball.y > GRID_H - 1.0f) { ball.y = GRID_H - 1.0f; ball.vy = -ball.vy; }

  // Bright head + soft halo
  uint8_t ix = (uint8_t)roundf(ball.x);
  uint8_t iy = (uint8_t)roundf(ball.y);
  addPixel(ix, iy, ball.color, 1.0f);
  addPixel(ix, iy, CRGB::White, 0.5f);  // whitened core
}

// ============================================================================
// PATTERN 3: MATRIX RAIN - falling columns with trails
// ============================================================================

struct RainColState {
  float y;       // head position (can be negative = above grid)
  float speed;   // rows/sec
  bool active;
};
struct RainState {
  RainColState cols[GRID_W];
};
RainState rain;

void rainReset() {
  for (uint8_t x = 0; x < GRID_W; x++) {
    rain.cols[x].active = ((esp_random() % 100) < RAIN_DENSITY_PERCENT);
    rain.cols[x].y = -(float)randomRange(0, GRID_H);
    rain.cols[x].speed = RAIN_SPEED_MIN + (RAIN_SPEED_MAX - RAIN_SPEED_MIN)
                         * ((esp_random() % 1000) / 1000.0f);
  }
}

void rainUpdate(unsigned long now, float dt) {
  fadeToBlackBy(leds, NUM_LEDS, RAIN_TRAIL_FADE);

  for (uint8_t x = 0; x < GRID_W; x++) {
    if (!rain.cols[x].active) continue;
    rain.cols[x].y += rain.cols[x].speed * dt;
    if (rain.cols[x].y > (float)(GRID_H - 1)) {
      // Respawn above with new speed; occasionally deactivate
      rain.cols[x].y = -(float)randomRange(0, 6);
      rain.cols[x].speed = RAIN_SPEED_MIN + (RAIN_SPEED_MAX - RAIN_SPEED_MIN)
                           * ((esp_random() % 1000) / 1000.0f);
      rain.cols[x].active = ((esp_random() % 100) < RAIN_DENSITY_PERCENT);
      continue;
    }
    // Head bright green-white, trail fades behind (Matrix code-rain look)
    int headY = (int)rain.cols[x].y;
    for (int ty = 0; ty < 4; ty++) {
      int y = headY - ty;
      if (y < 0 || y >= GRID_H) continue;
      float b = 1.0f - (float)ty * 0.28f;
      CRGB c = (ty == 0) ? CRGB(200, 255, 200) : CRGB(0, 200, 40);
      addPixel((uint8_t)x, (uint8_t)y, c, b);
    }
  }
}

// ============================================================================
// PATTERN 4: FIREWORKS - expanding bursts that bloom and fade
// ============================================================================

struct Burst {
  float cx, cy;      // center
  float radius;      // current radius (cells)
  bool active;
  CRGB color;
};
struct FireworkState {
  Burst bursts[FIREWORK_MAX_ACTIVE];
  unsigned long nextSpawnMs;
};
FireworkState fireworks;

void fireworksReset() {
  for (uint8_t i = 0; i < FIREWORK_MAX_ACTIVE; i++) fireworks.bursts[i].active = false;
  fireworks.nextSpawnMs = millis() + randomRange(FIREWORK_INTERVAL_MIN_MS, FIREWORK_INTERVAL_MAX_MS);
}

void fireworksUpdate(unsigned long now, float dt) {
  fadeToBlackBy(leds, NUM_LEDS, FIREWORK_TRAIL_FADE);

  // Spawn new bursts on a randomized cadence
  if (now >= fireworks.nextSpawnMs) {
    fireworks.nextSpawnMs = now + randomRange(FIREWORK_INTERVAL_MIN_MS, FIREWORK_INTERVAL_MAX_MS);
    for (uint8_t i = 0; i < FIREWORK_MAX_ACTIVE; i++) {
      if (!fireworks.bursts[i].active) {
        fireworks.bursts[i].active = true;
        fireworks.bursts[i].cx = (float)randomRange(0, GRID_W - 1);
        fireworks.bursts[i].cy = (float)randomRange(0, GRID_H - 1);
        fireworks.bursts[i].radius = 0.0f;
        hsv2rgb((uint8_t)(esp_random() & 0xFF), 255, 255, fireworks.bursts[i].color);
        break;
      }
    }
  }

  // Expand and render active bursts as rings
  for (uint8_t i = 0; i < FIREWORK_MAX_ACTIVE; i++) {
    Burst &b = fireworks.bursts[i];
    if (!b.active) continue;
    b.radius += FIREWORK_EXPAND_CELLS_PER_SEC * dt;
    if (b.radius > (float)(GRID_W + 2)) { b.active = false; continue; }

    // Ring: cells at Chebyshev distance ~= radius from center
    int r = (int)roundf(b.radius);
    if (r < 1) continue;
    float fade = 1.0f - (b.radius / (float)(GRID_W + 2));
    for (int8_t dx = -r; dx <= r; dx++) {
      for (int8_t dy = -r; dy <= r; dy++) {
        int8_t adx = dx < 0 ? -dx : dx;
        int8_t ady = dy < 0 ? -dy : dy;
        int8_t cheb = adx > ady ? adx : ady;
        if (cheb != r) continue;  // ring perimeter only
        int px = (int)b.cx + dx;
        int py = (int)b.cy + dy;
        if (px < 0 || px >= GRID_W || py < 0 || py >= GRID_H) continue;
        addPixel((uint8_t)px, (uint8_t)py, b.color, fade);
      }
    }
  }
}

// ============================================================================
// PATTERN 5: SINE SCANNER - bright wave sweeping the floor in rainbow
// ============================================================================

struct ScannerState {
  float phase;  // radians
};
ScannerState scanner;

void scannerReset() {
  scanner.phase = 0.0f;
}

void scannerUpdate(unsigned long now, float dt) {
  scanner.phase += (float)M_PI * 2.0f * SCANNER_SPEED_HZ * dt;

  for (uint8_t y = 0; y < GRID_H; y++) {
    for (uint8_t x = 0; x < GRID_W; x++) {
      // Rainbow by column + time; brightness = moving sine band
      float wave = sinf((float)x * 0.9f - scanner.phase);
      float b = (wave > (1.0f - SCANNER_WIDTH * 0.5f)) ? 1.0f : 0.08f;
      uint8_t hue = (uint8_t)((x * 32 + (uint16_t)(scanner.phase * 20)) & 0xFF);
      setPixelHsv(x, y, hue, 230, (uint8_t)(b * 255.0f));
    }
  }
}

// ============================================================================
// PATTERN 6: RANDOM WALK - a drunk pixel wandering with a fading trail
// ============================================================================

struct WalkState {
  uint8_t x, y;
  unsigned long lastStepMs;
};
WalkState walker;

void walkerReset() {
  walker.x = GRID_W / 2;
  walker.y = GRID_H / 2;
  walker.lastStepMs = millis();
  clearAll();
}

void walkerUpdate(unsigned long now, float dt) {
  fadeToBlackBy(leds, NUM_LEDS, WALK_TRAIL_FADE);

  if (now - walker.lastStepMs >= WALK_STEP_MS) {
    walker.lastStepMs = now;
    // Random step in one of 4 directions (bounce at edges)
    uint8_t dir = esp_random() & 3;
    int8_t dx = 0, dy = 0;
    if (dir == 0) dx = 1;
    else if (dir == 1) dx = -1;
    else if (dir == 2) dy = 1;
    else dy = -1;
    int nx = (int)walker.x + dx;
    int ny = (int)walker.y + dy;
    if (nx >= 0 && nx < GRID_W) walker.x = (uint8_t)nx;
    if (ny >= 0 && ny < GRID_H) walker.y = (uint8_t)ny;
  }

  // Warm ember head + fading tail (trail lives in the faded buffer)
  addPixel(walker.x, walker.y, CRGB(255, 120, 20), 1.0f);
  addPixel(walker.x, walker.y, CRGB::White, 0.6f);
}

// ============================================================================
// PATTERN 7: HUE ROTATION - whole grid cycling through the spectrum
// ============================================================================

struct HueState {
  float offset;  // hue degrees
};
HueState hueRot;

void hueReset() {
  hueRot.offset = 0.0f;
}

void hueUpdate(unsigned long now, float dt) {
  hueRot.offset += HUE_ROTATE_DEG_PER_SEC * dt;
  if (hueRot.offset > 360.0f) hueRot.offset -= 360.0f;

  for (uint8_t y = 0; y < GRID_H; y++) {
    for (uint8_t x = 0; x < GRID_W; x++) {
      uint8_t hue = (uint8_t)(((float)x + (float)y) * 16.0f + hueRot.offset);
      setPixelHsv(x, y, hue, 235, 220);
    }
  }
}

// ============================================================================
// PATTERN 8: SPIRAL ARMS - rotating spiral arms around the center
// ============================================================================

struct SpiralState {
  float angleDeg;
};
SpiralState spiral;

void spiralReset() {
  spiral.angleDeg = 0.0f;
}

void spiralUpdate(unsigned long now, float dt) {
  spiral.angleDeg += SPIRAL_ROTATE_DEG_PER_SEC * dt;
  if (spiral.angleDeg > 360.0f) spiral.angleDeg -= 360.0f;

  for (uint8_t y = 0; y < GRID_H; y++) {
    for (uint8_t x = 0; x < GRID_W; x++) {
      float dx = (float)x - 3.5f;
      float dy = (float)y - 3.5f;
      float dist = sqrtf(dx * dx + dy * dy);
      if (dist < 0.5f) { setPixel(x, y, CRGB::Black); continue; }
      float cellAngle = atan2f(dy, dx) * 180.0f / (float)M_PI;
      if (cellAngle < 0.0f) cellAngle += 360.0f;

      // Arm phase: angle advances with radius (spiral) and with time (rotation)
      float armPhase = fmodf(cellAngle - spiral.angleDeg - dist * 40.0f,
                             360.0f / SPIRAL_ARM_COUNT);
      if (armPhase < 0.0f) armPhase += 360.0f / SPIRAL_ARM_COUNT;
      float armWidth = 360.0f / SPIRAL_ARM_COUNT * 0.35f;
      float b = (armPhase < armWidth) ? (1.0f - armPhase / armWidth) * 0.9f : 0.0f;

      if (b > 0.0f) {
        uint8_t hue = (uint8_t)((int)(dist * 30 + spiral.angleDeg) & 0xFF);
        setPixelHsv(x, y, hue, 230, (uint8_t)(b * 255.0f));
      } else {
        setPixel(x, y, CRGB::Black);
      }
    }
  }
}

// ============================================================================
// PATTERN SCHEDULER
// ============================================================================

enum PatternId {
  GAME_OF_LIFE,
  BOUNCING_BALL,
  MATRIX_RAIN,
  FIREWORKS,
  SINE_SCANNER,
  RANDOM_WALK,
  HUE_ROTATION,
  SPIRAL_ARMS,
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
  { GAME_OF_LIFE,  "game_of_life",  lifeReset,    lifeUpdate },
  { BOUNCING_BALL, "bouncing_ball", ballReset,    ballUpdate },
  { MATRIX_RAIN,   "matrix_rain",   rainReset,    rainUpdate },
  { FIREWORKS,     "fireworks",     fireworksReset, fireworksUpdate },
  { SINE_SCANNER,  "sine_scanner",  scannerReset, scannerUpdate },
  { RANDOM_WALK,   "random_walk",   walkerReset,  walkerUpdate },
  { HUE_ROTATION,  "hue_rotation",  hueReset,     hueUpdate },
  { SPIRAL_ARMS,   "spiral_arms",   spiralReset,  spiralUpdate },
};

PatternId currentPattern = GAME_OF_LIFE;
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

/**
 * Generate random number in range [min, max] using hardware entropy.
 */
uint16_t randomRange(uint16_t min, uint16_t max) {
  if (max <= min) return min;
  uint32_t range = max - min + 1;
  return min + (esp_random() % range);
}

// ============================================================================
// STARTUP SELF-TEST
// ============================================================================

/**
 * Row-by-row white sweep to verify all 64 LEDs and the data line.
 */
void runSelfTest() {
  DEBUG_PRINTLN("Patterns v1 - Starting Self-Test");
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
  DEBUG_PRINTLN("Patterns starting...\n");
}

// ============================================================================
// ARDUINO SETUP & LOOP
// ============================================================================

unsigned long lastFrameMs = 0;

void setup() {
#if DEBUG_LOG
  Serial.begin(115200);
  delay(1000);
  DEBUG_PRINTLN("\n\n=== Patterns v1 ===");
#endif

  FastLED.addLeds<WS2812B, DATA_PIN, GRB>(leds, NUM_LEDS);
  FastLED.setBrightness(GLOBAL_BRIGHTNESS);
  FastLED.clear(true);

  runSelfTest();

  patternEndMs = 0;  // force an immediate switch on the first frame
  lastFrameMs = millis();
}

void loop() {
  unsigned long now = millis();

  // Frame-rate limiter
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