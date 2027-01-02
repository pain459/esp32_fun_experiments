/**
 * Patterns v2 - ESP32-WROOM-32 + WS2812B-64 (8x8 LED matrix)
 *
 * Nostalgia logo parade: classic 8-bit pixel-art logos displayed one after
 * another on the 8x8 matrix in shuffled bag order, with smooth fade-in /
 * fade-out transitions and subtle 2-frame animations.
 *
 * Hardware: WS2812B-64 panel (8x8 matrix, 64 addressable LEDs)
 * Data GPIO: 27 (configurable below)
 *
 * Circuit:
 *   GPIO 27 -> 300-500 Ohm resistor -> DATA IN of the matrix
 *   Matrix 5V -> 5V supply (4A+ recommended for full white)
 *   Matrix GND -> supply GND (common ground with ESP32)
 *   Optional: 470-1000 uF capacitor across the 5V/GND rails near the matrix.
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

// Display timing
const uint16_t LOGO_FADE_IN_MS  = 500;
const uint16_t LOGO_HOLD_MS     = 3500;
const uint16_t LOGO_FADE_OUT_MS = 500;

// Idle animation toggle speed during HOLDING (ms per frame)
const uint16_t ANIM_FRAME_MS = 450;

// Startup self-test: per-row sweep timing
const uint16_t SELFTEST_ROW_MS = 45;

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

uint16_t pixXY(uint8_t x, uint8_t y) {
  if (SERPENTINE_LAYOUT && (y & 1)) {
    return (uint16_t)(y * GRID_W + (GRID_W - 1 - x));
  }
  return (uint16_t)(y * GRID_W + x);
}

void clearAll() {
  fill_solid(leds, NUM_LEDS, CRGB::Black);
}

// ============================================================================
// NOSTALGIA SPRITES - 8x8 pixel art, '.' = off, '1'..'4' = palette index
// Each logo supports an optional second animation frame (frameB).
// Set hasAnim = false if frameA is static.
// ============================================================================

struct Logo {
  const char *name;
  bool hasAnim;
  const char *frameA[8];
  const char *frameB[8];
  CRGB palette[4]; // palette[0] = '1' .. palette[3] = '4'
};

const Logo LOGOS[] = {
  { "pacman", true, {
      "..1111..",
      ".111111.",
      "1111111.",
      "111111..",
      "111111..",
      "1111111.",
      ".111111.",
      "..1111..",
    }, {
      "..1111..",
      ".111111.",
      "11111111",
      "11111111",
      "11111111",
      "11111111",
      ".111111.",
      "..1111..",
    }, { CRGB(255, 255, 0) } },

  { "space_invader", true, {
      "..1..1..",
      "...11...",
      "..1111..",
      ".11..11.",
      "11111111",
      "1.1111.1",
      "1.1..1.1",
      "..1..1..",
    }, {
      "..1..1..",
      "1..11..1",
      "1.1111.1",
      "111..111",
      ".111111.",
      "..1111..",
      ".1....1.",
      "1......1",
    }, { CRGB(0, 255, 0) } },

  { "mushroom", false, {
      "..1111..",
      ".112211.",
      "11111111",
      "11111111",
      "...33...",
      "...33...",
      "...33...",
      "........",
    }, {}, { CRGB(255, 0, 0), CRGB(255, 255, 255), CRGB(255, 128, 0) } },

  { "pokeball", true, {
      "..1111..",
      ".111111.",
      "11111111",
      "22211222",
      "33333333",
      "33333333",
      ".333333.",
      "..3333..",
    }, {
      "..1111..",
      ".111111.",
      "11111111",
      "22244222",
      "33333333",
      "33333333",
      ".333333.",
      "..3333..",
    }, { CRGB(255, 0, 0), CRGB(0, 0, 0), CRGB(255, 255, 255), CRGB(255, 60, 60) } },

  { "creeper", false, {
      "11111111",
      "12211221",
      "12211221",
      "11122111",
      "11222211",
      "11211211",
      "11211211",
      "11111111",
    }, {}, { CRGB(0, 255, 0), CRGB(0, 0, 0) } },

  { "triforce", false, {
      "........",
      "........",
      "...11...",
      "..1111..",
      ".11..11.",
      "11111111",
      "........",
      "........",
    }, {}, { CRGB(255, 215, 0) } },

  { "heart", true, {
      "........",
      ".11..11.",
      "11111111",
      "11111111",
      ".111111.",
      "..1111..",
      "...11...",
      "........",
    }, {
      "........",
      "........",
      "..1..1..",
      ".111111.",
      "..1111..",
      "...11...",
      "........",
      "........",
    }, { CRGB(255, 0, 0) } },

  { "star", true, {
      "........",
      "...11...",
      "..1111..",
      ".111111.",
      "11111111",
      ".11..11.",
      "1.1..1.1",
      "1......1",
    }, {
      "...22...",
      "...11...",
      "..1111..",
      "21111112",
      "11111111",
      ".11..11.",
      "1.1..1.1",
      "........",
    }, { CRGB(255, 255, 0), CRGB(255, 255, 200) } },

  { "ring", true, {
      "........",
      "..1111..",
      ".11..11.",
      "11....11",
      "11....11",
      ".11..11.",
      "..1111..",
      "........",
    }, {
      "........",
      "...11...",
      "..1..1..",
      "..1..1..",
      "..1..1..",
      "..1..1..",
      "...11...",
      "........",
    }, { CRGB(255, 215, 0) } },

  { "tetris_t", false, {
      "........",
      "........",
      "..1111..",
      "...11...",
      "...11...",
      "........",
      "........",
      "........",
    }, {}, { CRGB(170, 0, 255) } },
};

const uint8_t NUM_LOGOS = sizeof(LOGOS) / sizeof(LOGOS[0]);

// ============================================================================
// SHUFFLE BAG - Guarantees every logo plays once before any repeats
// ============================================================================

uint8_t deck[NUM_LOGOS];
uint8_t deckIdx = NUM_LOGOS;

void shuffleDeck(int16_t avoidFirst) {
  for (uint8_t i = 0; i < NUM_LOGOS; i++) {
    deck[i] = i;
  }
  for (uint8_t i = NUM_LOGOS - 1; i > 0; i--) {
    uint8_t j = esp_random() % (i + 1);
    uint8_t tmp = deck[i];
    deck[i] = deck[j];
    deck[j] = tmp;
  }
  // Prevent the end of one cycle from matching the start of the next
  if (avoidFirst >= 0 && deck[0] == (uint8_t)avoidFirst && NUM_LOGOS > 1) {
    uint8_t swapIdx = 1 + (esp_random() % (NUM_LOGOS - 1));
    uint8_t tmp = deck[0];
    deck[0] = deck[swapIdx];
    deck[swapIdx] = tmp;
  }
  deckIdx = 0;
}

uint8_t drawNextLogo(int16_t current) {
  if (deckIdx >= NUM_LOGOS) {
    shuffleDeck(current);
  }
  return deck[deckIdx++];
}

// ============================================================================
// LOGO RENDERER
// ============================================================================

/**
 * Hue-preserving gamma scale so colors stay vivid even at GLOBAL_BRIGHTNESS = 2.
 */
uint8_t hueScale(uint8_t channel, float brightness) {
  if (brightness <= 0.0f || channel == 0) return 0;
  float norm = (float)channel / 255.0f;
  float lifted = sqrtf(norm);
  float out = lifted * brightness;
  return (uint8_t)(out * 255.0f + 0.5f);
}

/**
 * Smoothstep easing curve for cleaner low-brightness fades.
 */
float smoothStep(float t) {
  if (t <= 0.0f) return 0.0f;
  if (t >= 1.0f) return 1.0f;
  return t * t * (3.0f - 2.0f * t);
}

void renderLogo(const Logo &logo, float brightness, bool useAltFrame) {
  if (brightness <= 0.0f) return;
  const char * const *rows = (logo.hasAnim && useAltFrame) ? logo.frameB : logo.frameA;

  for (uint8_t y = 0; y < GRID_H; y++) {
    for (uint8_t x = 0; x < GRID_W; x++) {
      char c = rows[y][x];
      if (c == '.') continue;
      uint8_t idx = (uint8_t)(c - '1');
      if (idx >= 4) continue;
      const CRGB &color = logo.palette[idx];
      leds[pixXY(x, y)] = CRGB(
        hueScale(color.r, brightness),
        hueScale(color.g, brightness),
        hueScale(color.b, brightness));
    }
  }
}

// ============================================================================
// DISPLAY ENGINE - fade in, animated hold, fade out, draw next from bag
// ============================================================================

enum DisplayPhase { FADING_IN, HOLDING, FADING_OUT };

struct ParadeState {
  uint8_t current;
  DisplayPhase phase;
  unsigned long phaseStartMs;
};
ParadeState parade;

void startLogo(uint8_t logoIdx, unsigned long now) {
  parade.current = logoIdx;
  parade.phase = FADING_IN;
  parade.phaseStartMs = now;
  DEBUG_PRINT("Logo: ");
  DEBUG_PRINTLN(LOGOS[parade.current].name);
}

void paradeReset() {
  startLogo(drawNextLogo(-1), millis());
}

void paradeUpdate(unsigned long now) {
  unsigned long elapsed = now - parade.phaseStartMs;

  switch (parade.phase) {
    case FADING_IN: {
      float t = (float)elapsed / (float)LOGO_FADE_IN_MS;
      if (t >= 1.0f) {
        parade.phase = HOLDING;
        parade.phaseStartMs = now;
        renderLogo(LOGOS[parade.current], 1.0f, false);
      } else {
        renderLogo(LOGOS[parade.current], smoothStep(t), false);
      }
      break;
    }

    case HOLDING: {
      bool altFrame = ((elapsed / ANIM_FRAME_MS) & 1) != 0;
      renderLogo(LOGOS[parade.current], 1.0f, altFrame);
      if (elapsed >= LOGO_HOLD_MS) {
        parade.phase = FADING_OUT;
        parade.phaseStartMs = now;
      }
      break;
    }

    case FADING_OUT: {
      float t = 1.0f - ((float)elapsed / (float)LOGO_FADE_OUT_MS);
      if (t <= 0.0f) {
        startLogo(drawNextLogo(parade.current), now);
      } else {
        renderLogo(LOGOS[parade.current], smoothStep(t), false);
      }
      break;
    }
  }
}

// ============================================================================
// STARTUP SELF-TEST
// ============================================================================

void runSelfTest() {
  DEBUG_PRINTLN("Patterns v2 - Starting Self-Test");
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
  DEBUG_PRINTLN("\n\n=== Patterns v2 - Nostalgia Parade ===");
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
}