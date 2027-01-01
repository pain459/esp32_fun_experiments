#pragma once
#include <Arduino.h>
#include <Preferences.h>

// =============================================================================
//  Offline on-device "brain" for esp32_pet — 100% local, no Wi-Fi/HTTP/LLM.
//  Internal drives (energy/affection/boredom/curiosity/mood), a utility-based
//  decision engine with random jitter, and NVS habit learning (Preferences).
//  Everything is millis()-driven and non-blocking. Touch gestures route
//  through BrainEvent; placeholder events exist for future sensors
//  (accelerometer / audio) to plug into the same logic.
// =============================================================================
class Brain {
public:
    // ---- Internal drives (continuous, 0.0 .. 100.0) ----
    float energy    = 100.0f;   // drains awake, recharges in SLEEP
    float affection = 60.0f;    // grows with petting, decays when ignored
    float boredom   = 0.0f;     // rises in IDLE, drops on interaction
    float curiosity = 0.0f;     // spikes on quick taps / waking, decays
    float annoyance = 0.0f;     // rises on rapid pokes / repeated low-energy wakes
    float mood      = 50.0f;    // derived: balances affection/energy/boredom

    // ---- Learned habits (persisted in NVS across reboots) ----
    float    playReward       = 0.0f;  // petting after WANT_PLAY raises it;
                                       // ignoring WANT_PLAY lowers it
    uint32_t interactionCount = 0;     // total valid touches -> more affectionate

    // ---- Events: all touch gestures route through ONE entry point ----
    enum BrainEvent {
        EVENT_SINGLE_TAP,
        EVENT_DOUBLE_TAP,
        EVENT_TRIPLE_TAP,
        EVENT_HOLD_START,
        EVENT_HOLD_END,
        EVENT_WAKE,
        // Placeholders for future sensors (accelerometer / audio):
        EVENT_SLIDE,
        EVENT_SHAKE,
        EVENT_LIFT,
        EVENT_CLAP,
    };

    // ---- Autonomous decision outcomes (utility-scored) ----
    enum Autonomy {
        AUTO_NONE,
        AUTO_SLEEP,       // energy exhausted
        AUTO_WANT_PLAY,   // bored + energetic (playReward adjusts eagerness)
        AUTO_SAD,         // neglected: low affection + high boredom
        AUTO_ANGRY,       // annoyed: rapid pokes / repeated low-energy wakes
        AUTO_CURIOUS,     // curiosity spiked on its own
    };

    void begin();                          // load habits from NVS
    void tick(uint32_t nowMs, bool asleep);// advance drives + periodic save (5 min)
    void applyEvent(BrainEvent e);         // drive deltas + habit updates
    Autonomy decide();                     // score candidates + jitter (~every 2 s)
    void rewardForPlay();                  // petted shortly after WANT_PLAY
    void penalizeIgnoredPlay();            // WANT_PLAY ignored
    void save();                           // persist habits to NVS

    // Behaviour modifiers grown from interactionCount.
    float smileEaseMs() const;             // smile eases in FASTER as bond grows
    float affectionMultiplier() const;     // petting teaches MORE as bond grows

private:
    Preferences _prefs;
    uint32_t _lastTickMs   = 0;
    uint32_t _lastSaveMs   = 0;
    uint8_t  _lowEnergyWakes = 0;          // wakes while nearly exhausted
    static void clampDrive(float& v);
};
