/**
 * Fireflies in a Jar - ESP32-S3 Interactive Light Project
 * 
 * Hardware: 6 independent LED channels with capacitor fade-out
 * GPIOs: 4, 5, 6, 7, 15, 16
 * 
 * Circuit: GPIO -> Resistor (220-470Ω) -> [LED + Capacitor in parallel] -> GND
 * 
 * Key Technique: Two-state electrical cycle
 * - CHARGE: pinMode(pin, OUTPUT); digitalWrite(pin, HIGH);
 * - FADE: pinMode(pin, INPUT); // High-Z state, capacitor discharges through LED
 * 
 * CRITICAL: Never drive pin LOW to turn off - drains capacitor backward into ESP32!
 */

#include <Arduino.h>
#include <esp_random.h>

// ============================================================================
// CONFIGURATION - Tunable Constants
// ============================================================================

// LED pin assignments (safe GPIOs for ESP32-WROOM-32)
// Right side: 23, 22, 21, 19, 18, 17, 16, 4
// Left side: 32, 33
const uint8_t LED_PINS[10] = {23, 22, 21, 19, 18, 17, 16, 4, 32, 33};
const uint8_t NUM_LEDS = 10;

// Pulse/charge duration range (milliseconds)
const uint16_t CHARGE_MIN_MS = 150;
const uint16_t CHARGE_MAX_MS = 400;
const uint8_t CHARGE_VARIATION_PERCENT = 15;  // Randomize ±15% to mask RC differences

// Idle rest duration between flashes (milliseconds)
const uint16_t IDLE_MIN_MS = 2000;
const uint16_t IDLE_MAX_MS = 6000;
const uint8_t IDLE_VARIATION_PERCENT = 20;  // Randomize ±20%

// Double-blink probability and timing
const uint8_t DOUBLE_BLINK_PROBABILITY = 10;  // percentage (0-100)
const uint16_t DOUBLE_BLINK_GAP_MIN_MS = 300;
const uint16_t DOUBLE_BLINK_GAP_MAX_MS = 500;

// Swarm burst event timing
const uint16_t SWARM_INTERVAL_MIN_MS = 40000;  // 40 seconds
const uint16_t SWARM_INTERVAL_MAX_MS = 50000;  // 50 seconds
const uint8_t SWARM_MIN_FIREFLIES = 2;
const uint8_t SWARM_MAX_FIREFLIES = 10;  // Updated for 10 LEDs
const uint16_t SWARM_STAGGER_MIN_MS = 200;
const uint16_t SWARM_STAGGER_MAX_MS = 400;

// Startup self-test timing
const uint16_t SELFTEST_CHARGE_MS = 200;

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
// STATE MACHINE DEFINITIONS
// ============================================================================

enum FireflyState {
  IDLE,              // Waiting for next flash
  CHARGING,          // Pin HIGH, capacitor charging, LED on
  DOUBLE_FLASH_GAP,  // Waiting before second flash in double-blink
  SWARM_WAIT         // Waiting for stagger delay in swarm burst
};

struct Firefly {
  uint8_t pin;
  FireflyState state;
  unsigned long stateStartTime;
  unsigned long chargeDuration;
  unsigned long idleDuration;
  bool willDoubleBlink;
  unsigned long doubleBlinkGap;
};

// Global firefly array
Firefly fireflies[NUM_LEDS];

// Swarm burst state
bool swarmActive = false;
unsigned long swarmStartTime = 0;
unsigned long nextSwarmTime = 0;
uint8_t swarmFireflies[10];  // indices of fireflies in this burst (max 10)
uint8_t swarmCount = 0;
unsigned long swarmStaggerDelays[10];

// ============================================================================
// UTILITY FUNCTIONS
// ============================================================================

/**
 * Generate random number in range [min, max] using hardware entropy
 */
uint16_t randomRange(uint16_t min, uint16_t max) {
  if (max <= min) return min;
  uint32_t range = max - min + 1;
  return min + (esp_random() % range);
}

/**
 * Apply random variation to a base value to mask RC constant differences
 * Adds ±variation_percent to the value
 */
uint16_t varyTiming(uint16_t baseValue, uint8_t variationPercent) {
  if (variationPercent == 0) return baseValue;
  
  int32_t variation = (baseValue * variationPercent) / 100;
  int32_t randomOffset = (esp_random() % (2 * variation + 1)) - variation;
  int32_t result = baseValue + randomOffset;
  
  // Clamp to reasonable bounds
  if (result < 10) result = 10;  // Minimum 10ms
  if (result > 65535) result = 65535;
  
  return (uint16_t)result;
}

/**
 * Set pin to CHARGE state (OUTPUT, HIGH)
 */
void setPinCharge(uint8_t pin) {
  pinMode(pin, OUTPUT);
  digitalWrite(pin, HIGH);
}

/**
 * Set pin to FADE state (INPUT, High-Z)
 * Capacitor discharges forward through LED
 */
void setPinFade(uint8_t pin) {
  pinMode(pin, INPUT);  // High-Z state - no pull-up/down
}

/**
 * Initialize firefly with random initial state
 */
void initFirefly(uint8_t index) {
  fireflies[index].pin = LED_PINS[index];
  fireflies[index].state = IDLE;
  fireflies[index].stateStartTime = millis();
  
  // Apply variation to mask RC constant differences from mixed components
  uint16_t baseCharge = randomRange(CHARGE_MIN_MS, CHARGE_MAX_MS);
  fireflies[index].chargeDuration = varyTiming(baseCharge, CHARGE_VARIATION_PERCENT);
  
  uint16_t baseIdle = randomRange(IDLE_MIN_MS, IDLE_MAX_MS);
  fireflies[index].idleDuration = varyTiming(baseIdle, IDLE_VARIATION_PERCENT);
  
  fireflies[index].willDoubleBlink = (esp_random() % 100) < DOUBLE_BLINK_PROBABILITY;
  fireflies[index].doubleBlinkGap = randomRange(DOUBLE_BLINK_GAP_MIN_MS, DOUBLE_BLINK_GAP_MAX_MS);
  
  // Start in High-Z state
  setPinFade(fireflies[index].pin);
}

/**
 * Schedule next swarm burst
 */
void scheduleNextSwarm() {
  nextSwarmTime = millis() + randomRange(SWARM_INTERVAL_MIN_MS, SWARM_INTERVAL_MAX_MS);
}

// ============================================================================
// STARTUP SELF-TEST
// ============================================================================

/**
 * Sequential chase across all LEDs to verify hardware
 */
void runSelfTest() {
  DEBUG_PRINTLN("Fireflies in a Jar - Starting Self-Test");
  DEBUG_PRINTLN("Testing all 6 channels...");
  
  for (uint8_t i = 0; i < NUM_LEDS; i++) {
    DEBUG_PRINT("Charging LED ");
    DEBUG_PRINT(LED_PINS[i]);
    DEBUG_PRINTLN("...");
    
    // Charge this LED
    setPinCharge(LED_PINS[i]);
    delay(SELFTEST_CHARGE_MS);  // Blocking delay OK in self-test
    
    // Fade this LED
    setPinFade(LED_PINS[i]);
    
    // Brief pause between LEDs
    delay(50);
  }
  
  DEBUG_PRINTLN("Self-test complete!");
  DEBUG_PRINTLN("Starting random firefly mode...\n");
}

// ============================================================================
// SWARM BURST LOGIC
// ============================================================================

/**
 * Start a swarm burst event
 */
void startSwarmBurst() {
  DEBUG_PRINTLN("Swarm burst triggered!");
  
  swarmActive = true;
  swarmStartTime = millis();
  
  // Select random subset of fireflies (3-6)
  swarmCount = randomRange(SWARM_MIN_FIREFLIES, SWARM_MAX_FIREFLIES);
  
  // Simple selection: take first N fireflies (could randomize indices if desired)
  for (uint8_t i = 0; i < swarmCount; i++) {
    swarmFireflies[i] = i;
    swarmStaggerDelays[i] = i * randomRange(SWARM_STAGGER_MIN_MS, SWARM_STAGGER_MAX_MS);
  }
  
  // Reset fireflies in swarm to waiting state
  for (uint8_t i = 0; i < swarmCount; i++) {
    uint8_t idx = swarmFireflies[i];
    fireflies[idx].state = SWARM_WAIT;
    fireflies[idx].stateStartTime = swarmStartTime + swarmStaggerDelays[i];
    fireflies[idx].chargeDuration = randomRange(CHARGE_MIN_MS, CHARGE_MAX_MS);
    
    // Ensure pin is in fade state until its stagger time
    setPinFade(fireflies[idx].pin);
  }
}

/**
 * Update swarm burst state machine
 */
void updateSwarmBurst() {
  if (!swarmActive) return;
  
  unsigned long now = millis();
  
  // Check each firefly in the swarm
  bool allDone = true;
  for (uint8_t i = 0; i < swarmCount; i++) {
    uint8_t idx = swarmFireflies[i];
    Firefly &fly = fireflies[idx];
    
    // If this firefly is waiting for its stagger time
    if (fly.state == SWARM_WAIT) {
      if (now >= fly.stateStartTime) {
        // Time to start charging!
        fly.state = CHARGING;
        setPinCharge(fly.pin);
        allDone = false;
      } else {
        allDone = false;
        continue;
      }
    }
    
    // If this firefly is in CHARGING state, check if it's done
    if (fly.state == CHARGING) {
      unsigned long chargeElapsed = now - fly.stateStartTime;
      
      // Still charging? Not done yet
      if (chargeElapsed < fly.chargeDuration) {
        allDone = false;
        continue;
      }
      
      // Charging complete - fade the pin and move to IDLE
      setPinFade(fly.pin);
      fly.state = IDLE;
      fly.stateStartTime = now;
      fly.idleDuration = randomRange(IDLE_MIN_MS, IDLE_MAX_MS);
      fly.willDoubleBlink = (esp_random() % 100) < DOUBLE_BLINK_PROBABILITY;
    }
  }
  
  if (allDone) {
    DEBUG_PRINTLN("Swarm burst complete");
    swarmActive = false;
    scheduleNextSwarm();
  }
}

// ============================================================================
// FIREFLY STATE MACHINE
// ============================================================================

/**
 * Update individual firefly state machine
 */
void updateFirefly(uint8_t index) {
  Firefly &fly = fireflies[index];
  unsigned long now = millis();
  unsigned long elapsed = now - fly.stateStartTime;
  
  switch (fly.state) {
    case IDLE:
      // Wait for idle duration, then start charging
      if (elapsed >= fly.idleDuration) {
        DEBUG_PRINT("Firefly ");
        DEBUG_PRINT(index);
        DEBUG_PRINT(" (GPIO ");
        DEBUG_PRINT(fly.pin);
        DEBUG_PRINT(") charging\n");
        
        fly.state = CHARGING;
        fly.stateStartTime = now;
        fly.chargeDuration = randomRange(CHARGE_MIN_MS, CHARGE_MAX_MS);
        setPinCharge(fly.pin);
      }
      break;
      
    case CHARGING:
      // After charge duration, fade and decide next state
      if (elapsed >= fly.chargeDuration) {
        DEBUG_PRINT("Firefly ");
        DEBUG_PRINT(index);
        DEBUG_PRINT(" (GPIO ");
        DEBUG_PRINT(fly.pin);
        DEBUG_PRINT(") fading\n");
        
        setPinFade(fly.pin);
        
        // Check for double-blink
        if (fly.willDoubleBlink) {
          fly.state = DOUBLE_FLASH_GAP;
          fly.stateStartTime = now;
          fly.doubleBlinkGap = randomRange(DOUBLE_BLINK_GAP_MIN_MS, DOUBLE_BLINK_GAP_MAX_MS);
          fly.willDoubleBlink = false;  // Reset for next cycle
        } else {
          fly.state = IDLE;
          fly.stateStartTime = now;
          // Apply variation to idle duration
          uint16_t baseIdle = randomRange(IDLE_MIN_MS, IDLE_MAX_MS);
          fly.idleDuration = varyTiming(baseIdle, IDLE_VARIATION_PERCENT);
          fly.willDoubleBlink = (esp_random() % 100) < DOUBLE_BLINK_PROBABILITY;
        }
      }
      break;
      
    case DOUBLE_FLASH_GAP:
      // Wait for gap, then flash again
      if (elapsed >= fly.doubleBlinkGap) {
        DEBUG_PRINT("Firefly ");
        DEBUG_PRINT(index);
        DEBUG_PRINT(" (GPIO ");
        DEBUG_PRINT(fly.pin);
        DEBUG_PRINT(") double-flash\n");
        
        fly.state = CHARGING;
        fly.stateStartTime = now;
        fly.chargeDuration = randomRange(CHARGE_MIN_MS, CHARGE_MAX_MS);
        setPinCharge(fly.pin);
      }
      break;
  }
}

// ============================================================================
// ARDUINO SETUP & LOOP
// ============================================================================

void setup() {
#if DEBUG_LOG
  Serial.begin(115200);
  delay(1000);  // Brief delay for serial initialization
  DEBUG_PRINTLN("\n\n=== Fireflies in a Jar ===");
#endif
  
  // Initialize all fireflies
  for (uint8_t i = 0; i < NUM_LEDS; i++) {
    initFirefly(i);
  }
  
  // Run startup self-test
  runSelfTest();
  
  // Schedule first swarm burst
  scheduleNextSwarm();
}

void loop() {
  unsigned long now = millis();
  
  // Check for swarm burst trigger
  if (!swarmActive && now >= nextSwarmTime) {
    startSwarmBurst();
  }
  
  // Update swarm burst if active
  if (swarmActive) {
    updateSwarmBurst();
  }
  
  // Update all fireflies (skip those in active swarm)
  for (uint8_t i = 0; i < NUM_LEDS; i++) {
    // Skip fireflies that are part of active swarm
    if (swarmActive) {
      bool inSwarm = false;
      for (uint8_t j = 0; j < swarmCount; j++) {
        if (swarmFireflies[j] == i) {
          inSwarm = true;
          break;
        }
      }
      if (inSwarm) continue;
    }
    
    updateFirefly(i);
  }
  
  // No delay() - fully non-blocking!
}