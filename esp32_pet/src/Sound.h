#pragma once
#include <Arduino.h>

// One melody step: frequency in Hz (0 = rest) and duration in ms.
struct ToneStep { uint16_t hz; uint16_t ms; };

// Passive-buzzer sound effects via LEDC (ESP32 Arduino core 3.x hal).
// All playback is non-blocking: a melody table is stepped from tick().
class Sound {
public:
    explicit Sound(uint8_t pin);
    void begin();
    void tick(uint32_t nowMs);   // advances any playing melody; call every loop
    bool playing() const { return _noteCount > 0; }
    void stop();

    void playfulChirp();         // rising "come play!" (WANT_PLAY)
    void sigh();                  // soft downward sigh (entering SAD)
    void grumpyBuzz();            // low double-beep (entering ANGRY)
    void happyTone();            // gentle cute trill (HAPPY)
    void wakeChirp();            // soft rising wake-up (WAKING)
    void boop();                 // short soft poke blip (single tap / CURIOUS)
    void doubleChirp();          // cheerful rising double-chirp (double tap)

private:
    uint8_t        _pin;
    const ToneStep* _seq;
    size_t         _noteCount;
    size_t         _idx;
    uint32_t       _noteStartMs;

    void play(const ToneStep* seq, size_t n);
    void tone(uint16_t hz);
    void silence();
};