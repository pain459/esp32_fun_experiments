# Fireflies in a Jar - ESP32-WROOM-32 Version

A beautiful, non-blocking Arduino/ESP32 firmware that simulates fireflies using LED channels with analog capacitor fade-out effects.

**This version is configured for ESP32-WROOM-32 (30-pin DevKit)**

## Hardware Requirements

- **Microcontroller:** ESP32-WROOM-32 (30-pin DevKit)
- **LED Channels:** 10 independent channels
- **GPIO Pins:** 23, 22, 21, 19, 18, 17, 16, 4, 32, 33
- **Per Channel Circuit:**
  - GPIO → Resistor (220Ω–470Ω) → Parallel [LED (+) and Electrolytic Capacitor (+) 100µF–220µF] → Common GND

## GPIO Pin Layout

### Right Side of Board (8 pins)
- **GPIO 23** - LED Channel 1
- **GPIO 22** - LED Channel 2
- **GPIO 21** - LED Channel 3
- **GPIO 19** - LED Channel 4
- **GPIO 18** - LED Channel 5
- **GPIO 17** - LED Channel 6 (labeled TX2 on some boards)
- **GPIO 16** - LED Channel 7 (labeled RX2 on some boards)
- **GPIO 4** - LED Channel 8

### Left Side of Board (2 pins)
- **GPIO 32** - LED Channel 9
- **GPIO 33** - LED Channel 10

## Key Features

✨ **Analog Capacitor Fade-Out:** Uses High-Z (input) state instead of driving LOW, allowing capacitors to discharge naturally through LEDs for smooth fade effects

🔥 **Independent Firefly Scheduling:** Each channel runs its own state machine with randomized timings

💫 **Double-Blink Effect:** 10% chance of natural double-flash behavior

🌊 **Swarm Burst Events:** Every 40–50 seconds, 2–10 fireflies light up in a staggered ripple

🎲 **Randomized Timing Variation:** ±15% variation on flash duration, ±20% on idle period to mask RC constant differences

🔧 **Startup Self-Test:** Sequential chase across all 10 LEDs to verify hardware

⚡ **Fully Non-Blocking:** No `delay()` calls in main loop - uses `millis()` for timing

## Circuit Topology

```
GPIO Pin ──┬── Resistor (220-470Ω) ──┬── LED (+) ──┐
           │                          │             │
           └── Capacitor (+) 100-220µF ───────────┴── GND
```

**Critical:** The capacitor is in parallel with the LED. When the GPIO switches to High-Z (INPUT mode), the capacitor discharges forward through the LED, creating a natural fade-out effect.

## Installation

### Using PlatformIO (Recommended)

1. Install [PlatformIO](https://platformio.org/) for VS Code or CLI
2. Clone this repository
3. Open the `fireflyjar_wroom` folder in PlatformIO
4. Connect your ESP32-WROOM-32 and upload:
   ```bash
   pio run --target upload
   ```

### Using Arduino IDE

1. Install [ESP32 board support](https://docs.espressif.com/projects/arduino-esp32/en/latest/installing.html)
2. Open `src/main.cpp` in Arduino IDE (rename to `main.ino` if needed)
3. Select board: "ESP32 Dev Module"
4. Upload

## Configuration

All tunable constants are at the top of `src/main.cpp`:

```cpp
// Pulse duration: 150-400 ms with ±15% variation
const uint16_t CHARGE_MIN_MS = 150;
const uint16_t CHARGE_MAX_MS = 400;
const uint8_t CHARGE_VARIATION_PERCENT = 15;

// Idle rest: 2-6 seconds with ±20% variation
const uint16_t IDLE_MIN_MS = 2000;
const uint16_t IDLE_MAX_MS = 6000;
const uint8_t IDLE_VARIATION_PERCENT = 20;

// Double-blink: 10% probability, 300-500ms gap
const uint8_t DOUBLE_BLINK_PROBABILITY = 10;

// Swarm bursts: every 40-50 seconds, 2-10 fireflies
const uint16_t SWARM_INTERVAL_MIN_MS = 40000;
const uint16_t SWARM_INTERVAL_MAX_MS = 50000;
```

## Debug Mode

Enable debug output by changing:
```cpp
#define DEBUG_LOG 1
```

Then open Serial Monitor at 115200 baud to see state transitions and swarm events.

## Behavior

### Individual Fireflies
- Each LED operates independently with randomized timing
- Idle periods: 2–6 seconds (with ±20% variation)
- Flash duration: 150–400 ms (with ±15% variation)
- 10% chance of double-blink (quick second pulse 300–500 ms after first)

### Swarm Bursts
- Trigger every 40–50 seconds
- 2–10 fireflies light up in staggered ripple (200–400 ms apart)
- Returns to independent behavior after burst

### Startup Self-Test
- Sequential chase across all 10 LEDs
- 200 ms charge per LED
- Visual confirmation that all channels and capacitors work

## Hardware Entropy

Uses `esp_random()` for true hardware-based randomness instead of floating ADC pins.

## Notes

- The fade-out effect depends on capacitor value and LED characteristics
- Larger capacitors (220µF) = longer fade times
- Smaller resistors = brighter LEDs but higher current draw
- Adjust component values based on your desired aesthetic
- Randomized timing variation helps mask differences in RC time constants across channels

## Differences from ESP32-S3 Version

This ESP32-WROOM-32 version uses different GPIO pins:
- **ESP32-S3:** GPIOs 4, 5, 6, 7, 15, 16, 17, 18, 8, 9
- **ESP32-WROOM-32:** GPIOs 23, 22, 21, 19, 18, 17, 16, 4, 32, 33

The firmware logic is identical, only the pin assignments differ.

## License

Open source - use it, modify it, share it!

## Troubleshooting

**LEDs don't fade, just turn off:**
- Check capacitor polarity (must be forward-biased)
- Verify capacitor value (try 100µF–220µF)
- Ensure pin is set to INPUT (High-Z), not OUTPUT LOW

**Random behavior seems too regular:**
- Hardware entropy should provide good randomness
- Try increasing IDLE_MIN_MS for more variation

**Swarm bursts not triggering:**
- Check DEBUG_LOG output
- Verify millis() isn't overflowing (happens after ~50 days)

**GPIO 17/16 not working:**
- These are UART2 pins (TX2/RX2) on some boards
- Ensure serial monitor isn't using these pins
- Try disconnecting from serial monitor if issues persist