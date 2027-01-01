#include "Sound.h"
#include <esp32-hal-ledc.h>

static constexpr uint16_t NOTE_C4 = 262, NOTE_D4 = 294, NOTE_E4 = 329, NOTE_F4 = 349,
    NOTE_G4 = 392, NOTE_A4 = 440, NOTE_B4 = 494, NOTE_C5 = 523, NOTE_D5 = 587,
    NOTE_E5 = 659, NOTE_G5 = 784, NOTE_C6 = 1047;

// --- Melody tables (hz, ms) ------------------------------------------------
static const ToneStep SEQ_PLAYFUL[] = {   // rising "come play!"
    {NOTE_C5, 60}, {NOTE_E5, 60}, {NOTE_G5, 90},
};
static const ToneStep SEQ_SIGH[] = {      // soft descending sigh (SAD)
    {NOTE_G4, 130}, {NOTE_E4, 130}, {NOTE_C4, 200},
};
static const ToneStep SEQ_GRUMPY[] = {    // low double-beep (ANGRY)
    {NOTE_C4, 110}, {0, 60}, {NOTE_C4, 110},
};
static const ToneStep SEQ_HAPPY[] = {     // gentle cute trill
    {NOTE_E5, 55}, {NOTE_D5, 55}, {NOTE_C5, 80},
};
static const ToneStep SEQ_WAKE[] = {      // soft rising wake-up
    {NOTE_C5, 70}, {NOTE_E5, 90},
};
static const ToneStep SEQ_BOOP[] = {      // short soft poke blip (single tap)
    {NOTE_E5, 45},
};
static const ToneStep SEQ_DOUBLE[] = {    // cheerful rising double-chirp
    {NOTE_C5, 55}, {NOTE_G5, 70},
};

Sound::Sound(uint8_t pin) : _pin(pin), _seq(nullptr), _noteCount(0), _idx(0),
                            _noteStartMs(0) {}

void Sound::begin() {
    ledcAttach(_pin, 2000, 8); // ~1 kHz-capable base, 8-bit PWM
}

void Sound::play(const ToneStep* seq, size_t n) {
    _seq = seq;
    _noteCount = n;
    _idx = 0;
    _noteStartMs = millis();
    tone(_seq[0].hz);
}

void Sound::tick(uint32_t nowMs) {
    if (_noteCount == 0) return;
    const ToneStep& s = _seq[_idx];
    uint32_t dur = s.ms ? s.ms : 100;
    if (nowMs - _noteStartMs >= dur) {
        ++_idx;
        _noteStartMs = nowMs;
        if (_idx >= _noteCount) { _noteCount = 0; silence(); return; }
        tone(_seq[_idx].hz);
    }
}

void Sound::tone(uint16_t hz) {
    if (hz == 0) { silence(); return; }
    ledcWriteTone(_pin, hz);
}

void Sound::silence() { ledcWrite(_pin, 0); }

void Sound::stop() { _noteCount = 0; _seq = nullptr; silence(); }

void Sound::playfulChirp() { play(SEQ_PLAYFUL, 3); }
void Sound::sigh()         { play(SEQ_SIGH, 3); }
void Sound::grumpyBuzz()   { play(SEQ_GRUMPY, 3); }
void Sound::happyTone()    { play(SEQ_HAPPY, 3); }
void Sound::wakeChirp()    { play(SEQ_WAKE, 2); }
void Sound::boop()         { play(SEQ_BOOP, 1); }
void Sound::doubleChirp()  { play(SEQ_DOUBLE, 2); }