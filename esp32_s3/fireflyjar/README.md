# Fireflies in a Jar - ESP32-S3 Interactive Light Project

A beautiful, non-blocking Arduino/ESP32-S3 firmware that simulates fireflies using LED channels with analog capacitor fade-out effects.

## Hardware Requirements

- **Microcontroller:** ESP32-S3 (DevKitC / WROOM-1)
- **LED Channels:** 10 independent channels
- **GPIO Pins:** 4, 5, 6, 7, 15, 16, 17, 18, 8, 9
- **Per Channel Circuit:**
  - GPIO → Resistor (220Ω–470Ω) → Parallel [LED (+) and Electrolytic Capacitor (+) 220µF–1000µF] → Common GND

## Key Features

✨ **Analog Capacitor Fade-Out:** Uses High-Z (input) state instead of driving LOW, allowing capacitors to discharge naturally through LEDs for smooth fade effects

🔥 **Independent Firefly Scheduling:** Each channel runs its own state machine with randomized timings

💫 **Double-Blink Effect:** 20% chance of natural double-flash behavior

🌊 **Swarm Burst Events:** Every 20–45 seconds, 3–6 fireflies light up in a staggered ripple

🔧 **Startup Self-Test:** Sequential chase across all LEDs to verify hardware

⚡ **Fully Non-Blocking:** No `delay()` calls in main loop - uses `millis()` for timing

## Circuit Topology

```
GPIO Pin ──┬── Resistor (220-470Ω) ──┬── LED (+) ──┐
           │                          │             │
           └── Capacitor (+) 220-1000µF ───────────┴── GND
```

**Critical:** The capacitor is in parallel with the LED. When the GPIO switches to High-Z (INPUT mode), the capacitor discharges forward through the LED, creating a natural fade-out effect.

## Electrical Principle

### Two-State Electrical Cycle

1. **CHARGE/FLASH:** `pinMode(pin, OUTPUT); digitalWrite(pin, HIGH);`
   - Pin drives HIGH, capacitor charges, LED lights up

2. **DISCHARGE/FADE:** `pinMode(pin, INPUT);` (High-Z state)
   - Pin becomes high-impedance, capacitor discharges through LED only
   - **NEVER** drive pin LOW - this would drain the capacitor backward into the ESP32!

## Installation

### Using PlatformIO (Recommended)

1. Install [PlatformIO](https://platformio.org/) for VS Code or CLI
2. Clone this repository
3. Open the `fireflyjar` folder in PlatformIO
4. Connect your ESP32-S3 and upload:
   ```bash
   pio run --target upload
   ```

### Using Arduino IDE

1. Install [ESP32 board support](https://docs.espressif.com/projects/arduino-esp32/en/latest/installing.html)
2. Open `main.cpp` in Arduino IDE (rename to `main.ino` if needed)
3. Select board: "ESP32-S3 Dev Module"
4. Upload

## Configuration

All tunable constants are at the top of `main.cpp`:

```cpp
// Pulse duration: 120-350 ms
const uint16_t CHARGE_MIN_MS = 120;
const uint16_t CHARGE_MAX_MS = 350;

// Idle rest: 1.5-6 seconds
const uint16_t IDLE_MIN_MS = 1500;
const uint16_t IDLE_MAX_MS = 6000;

// Double-blink: 20% probability, 250-400ms gap
const uint8_t DOUBLE_BLINK_PROBABILITY = 20;

// Swarm bursts: every 20-45 seconds, 3-6 fireflies
const uint16_t SWARM_INTERVAL_MIN_MS = 20000;
const uint16_t SWARM_INTERVAL_MAX_MS = 45000;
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
- Idle periods: 1.5–6 seconds
- Flash duration: 120–350 ms
- 20% chance of double-blink (quick second pulse 250–400 ms after first)

### Swarm Bursts
- Trigger every 20–45 seconds
- 3–10 fireflies light up in staggered ripple (150–300 ms apart)
- Returns to independent behavior after burst

### Startup Self-Test
- Sequential chase across all 10 LEDs
- 200 ms charge per LED
- Visual confirmation that all channels and capacitors work

## Hardware Entropy

Uses `esp_random()` for true hardware-based randomness instead of floating ADC pins.

## Notes

- The fade-out effect depends on capacitor value and LED characteristics
- Larger capacitors (1000µF) = longer fade times
- Smaller resistors = brighter LEDs but higher current draw
- Adjust component values based on your desired aesthetic

## License

Open source - use it, modify it, share it!

## Troubleshooting

**LEDs don't fade, just turn off:**
- Check capacitor polarity (must be forward-biased)
- Verify capacitor value (try 470µF–1000µF)
- Ensure pin is set to INPUT (High-Z), not OUTPUT LOW

**Random behavior seems too regular:**
- Hardware entropy should provide good randomness
- Try increasing IDLE_MIN_MS for more variation

**Swarm bursts not triggering:**
- Check DEBUG_LOG output
- Verify millis() isn't overflowing (happens after ~50 days)