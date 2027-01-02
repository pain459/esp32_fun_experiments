/**
 * Patterns v2 - ESP32-WROOM-32 + WS2812B-64 (8x8 LED matrix)
 *
 * Nostalgia logo parade: classic 8-bit pixel-art logos displayed one after
 * another on the 8x8 matrix in random order, with fade transitions.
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
 * Sprites (each 8x8, '.' = off, digits = palette colors):
 *   1. PAC-MAN        (yellow)
 *   2. SPACE INVADER  (green)
 *   3. MUSHROOM 1-UP  (red/white/tan)
 *   4. POKE BALL      (red/black/white)
 *   5. CREEPER FACE   (green/black)
 *   6. TRIFORCE       (gold)
 *   7. HEART          (red)
 *   8. STAR           (yellow)
 *   9. RING           (gold)
 *  10. TETRIS T       (purple)
 *
 * Key Techniques:
 * - Sprites stored as flash string arrays (8 chars per row) with a per-logo
 *   palette; '.' clears, digits index the palette.
 * - Random order: next logo is always a different random pick (esp_random).
 * - Fade transitions: hold, fade out, swap — no hard cuts.
 * - Fully non-blocking millis() timing; row-sweep startup self-test.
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

// Global brightness cap (0-255). User preference: 2 — barely-there ambient
// glow, "supposed to be enjoyed".
const uint8_t GLOBAL_BRIGHTNESS = 2;

// Display timing: how long each logo is held, and the fade-out length
const uint16_t LOGO_HOLD_MS = 3500;
const uint16_t LOGO_FADE_MS = 450;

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
 * Clear the whole buffer.
 */
void clearAll() {
  for (uint16_t i = 0; i < NUM_LEDS; i++) leds[i] = CRGB::Black;
}

// ============================================================================
// NOSTALGIA SPRITES - 8x8 pixel art, '.' = off, digits = palette index
// ============================================================================

struct Logo {
  const char *name;
  const char *rows[8];   // 8 strings of 8 chars each
  CRGB palette[9];       // palette[0] = '1', palette[8] = '9'
};

const Logo LOGOS[] = {
  { "pacman", {
      "..1111..",
      ".111111.",
      "1111111.",
      "111111..",
      "111111..",
      "1111111.",
      ".111111.",
      "..1111..",
    }, { CRGB(255, 255, 0) } },

  { "space_invader", {
      "..1..1..",
      "...11...",
      "..1111..",
      ".11..11.",
      "11111111",
      "1.1111.1",
      "1.1..1.1",
      "..1..1..",
    }, { CRGB(0, 255, 0) } },

  { "mushroom", {
      "..1111..",
      ".112211.",
      "11111111",
      "11111111",
      "...33...",
      "...33...",
      "...33...",
      "........",
    }, { CRGB(255, 0, 0), CRGB(255, 255, 255), CRGB(255, 128, 0) } },

  { "pokeball", {
      "..1111..",
      ".111111.",
      "11111111",
      "22211222",
      "33333333",
      "33333333",
      ".333333.",
      "..3333..",
    }, { CRGB(255, 0, 0), CRGB(0, 0, 0), CRGB(255, 255, 255) } },

  { "creeper", {
      "11111111",
      "12211221",
      "12211221",
      "11122111",
      "11222211",
      "11211211",
      "11211211",
      "11111111",
    }, { CRGB(0, 255, 0), CRGB(0, 0, 0) } },

  { "triforce", {
      "........",
      "........",
      "...11...",
      "..1111..",
      ".11..11.",
      "11111111",
      "........",
      "........",
    }, { CRGB(255, 215, 0) } },

  { "heart", {
      "........",
      ".11..11.",
      "11111111",
      "11111111",
      ".111111.",
      "..1111..",
      "...11...",
      "........",
    }, { CRGB(255, 0, 0) } },

  { "star", {
      "........",
      "...11...",
      "..1111..",
      ".111111.",
      "11111111",
      ".11..11.",
      "1.1..1.1",
      "1......1",
    }, { CRGB(255, 255, 0) } },

  { "ring", {
      "........",
      "..1111..",
      ".11..11.",
      "11....11",
      "11....11",
      ".11..11.",
      "..1111..",
      "........",
    }, { CRGB(255, 215, 0) } },

  { "tetris_t", {
      "........",
      "........",
      ".1111...",
      "..11....",
      "..11....",
      "........",
      "........",
      "........",
    }, { CRGB(170, 0, 255) } },
};

const uint8_t NUM_LOGOS = sizeof(LOGOS) / sizeof(LOGOS[0]);

// ============================================================================
// LOGO RENDERER
// ============================================================================

/**
 * Scale one channel while preserving its ratio to the pixel's dominant
 * channel. Linear scaling truncates weak channels to 0 at low brightness,
 * shifting hues (yellow -> orange, white -> grey). A sqrt gamma lift keeps
 * the hue pure even when GLOBAL_BRIGHTNESS is tiny.
 */
uint8_t hueScale(uint8_t channel, float brightness) {
  if (brightness <= 0.0f) return 0;
  float norm = (float)channel / 255.0f;
  float lifted = sqrtf(norm);            // gamma 0.5: boosts weak channels
  float out = lifted * brightness;       // final 0..1 scale
  return (uint8_t)(out * 255.0f);
}

/**
 * Render one logo at the given brightness (0.0-1.0). '.' cells stay dark.
 * Uses hue-preserving gamma scaling so colors stay vivid at low brightness.
 */
void renderLogo(const Logo &logo, float brightness) {
  if (brightness <= 0.0f) return;
  for (uint8_t y = 0; y < GRID_H; y++) {
    for (uint8_t x = 0; x < GRID_W; x++) {
      char c = logo.rows[y][x];
      if (c == '.') continue;
      uint8_t idx = (uint8_t)(c - '1');
      if (idx >= 9) continue;
      const CRGB &color = logo.palette[idx];
      leds[pixXY(x, y)] += CRGB(
        hueScale(color.r, brightness),
        hueScale(color.g, brightness),
        hueScale(color.b, brightness));
    }
  }
}

// ============================================================================
// DISPLAY ENGINE - hold, fade out, swap to a different random logo
// ============================================================================

enum DisplayPhase { HOLDING, FADING_OUT };

struct ParadeState {
  uint8_t current;
  DisplayPhase phase;
  unsigned long phaseStartMs;
};
ParadeState parade;

/**
 * Generate random number in range [min, max] using hardware entropy.
 */
uint16_t randomRange(uint16_t min, uint16_t max) {
  if (max <= min) return min;
  uint32_t range = max - min + 1;
  return min + (esp_random() % range);
}

void paradeReset() {
  parade.current = esp_random() % NUM_LOGOS;
  parade.phase = HOLDING;
  parade.phaseStartMs = millis();
  DEBUG_PRINTLN("Logo: ");
  DEBUG_PRINTLN(LOGOS[parade.current].name);
}

void paradeUpdate(unsigned long now) {
  unsigned long elapsed = now - parade.phaseStartMs;

  switch (parade.phase) {
    case HOLDING:
      renderLogo(LOGOS[parade.current], 1.0f);
      if (elapsed >= LOGO_HOLD_MS) {
        parade.phase = FADING_OUT;
        parade.phaseStartMs = now;
      }
      break;

    case FADING_OUT: {
      float b = 1.0f - (float)elapsed / (float)LOGO_FADE_MS;
      if (b <= 0.0f) {
        // Swap to a different random logo and hold it
        uint8_t next;
        do {
          next = esp_random() % NUM_LOGOS;
        } while (next == parade.current);
        parade.current = next;
        parade.phase = HOLDING;
        parade.phaseStartMs = now;
        DEBUG_PRINTLN("Logo: ");
        DEBUG_PRINTLN(LOGOS[parade.current].name);
      } else {
        renderLogo(LOGOS[parade.current], b);
      }
      break;
    }
  }
}

// ============================================================================
// STARTUP SELF-TEST
// ============================================================================

/**
 * Row-by-row white sweep to verify all 64 LEDs and the data line.
 */
void runSelfTest() {
  DEBUG_PRINTLN("Patterns v2 - Starting Self-Test");
  DEBUG_PRINTLN("Sweeping all 64 LEDs row by row...");

  for (uint8_t y = 0; y < GRID_H; y++) {
    for (uint8_t x = 0; x < GRID_W; x++) {
      leds[pixXY(x, y)] = CRGB::White;
    }
    FastLED.show();
    delay(SELFTEST_ROW_MS);  // Blocking delay OK in self-test
  }

  clearAll();
  FastLED.show();
  DEBUG_PRINTLN("Self-test complete!");
  DEBUG_PRINTLN("Logo parade starting...\n");
}

// ============================================================================
// ARDUINO SETUP & LOOP
// ============================================================================

void setup() {
#if DEBUG_LOG
  Serial.begin(115200);
  delay(1000);
  DEBUG_PRINTLN("\n\n=== Patterns v2 - Nostalgia Parade ===");
#endif

  FastLED.addLeds<WS2812B, DATA_PIN, GRB>(leds, NUM_LEDS);
  FastLED.setBrightness(GLOBAL_BRIGHTNESS);
  FastLED.clear(true);

  runSelfTest();
  paradeReset();
}

void loop() {
  clearAll();
  paradeUpdate(millis());
  FastLED.show();

  // No delay() - fully non-blocking!
}