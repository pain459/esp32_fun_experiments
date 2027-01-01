#include "Brain.h"

// =============================================================================
//  Drive rates & decision tuning (per second / threshold) — the tuning surface.
// =============================================================================
static constexpr float    ENERGY_DRAIN_PS     = 0.25f;  // awake drain (~5 min 100->25)
static constexpr float    ENERGY_RECHARGE_PS  = 2.0f;   // sleep recharge
static constexpr float    BOREDOM_RISE_PS     = 0.5f;   // idle boredom rise (~2 min to 60)
static constexpr float    AFFECTION_DECAY_PS  = 0.02f;  // slow decay when ignored
static constexpr float    CURIOSITY_DECAY_PS  = 0.5f;   // smooth curiosity decay
static constexpr float    ANNOYANCE_DECAY_PS  = 1.0f;   // annoyance cools quickly
static constexpr uint32_t SAVE_INTERVAL_MS    = 300000; // NVS write every 5 min
static constexpr float    DECIDE_THRESHOLD    = 55.0f;  // score needed to act
static constexpr float    JITTER_SCALE        = 6.0f;   // organic randomness

// Event drive deltas.
static constexpr float    AFFECTION_HOLD      = 8.0f;   // long-hold petting
static constexpr float    AFFECTION_DOUBLE    = 4.0f;   // playful pat
static constexpr float    AFFECTION_SINGLE    = 2.0f;   // gentle poke
static constexpr float    CURIOSITY_TAP_SPIKE = 25.0f;  // quick-tap spike
static constexpr float    CURIOSITY_WAKE      = 15.0f;
static constexpr float    ANNOYANCE_TRIPLE    = 40.0f;  // rapid poke
static constexpr float    PLAY_REWARD_GAIN    = 10.0f;
static constexpr float    PLAY_REWARD_LOSS    = 5.0f;

static float jitter() {
    // Small signed random for organic (non-rigid) decisions: -1..1.
    return ((float)(rand() & 0xFF) / 255.0f - 0.5f) * 2.0f;
}

void Brain::clampDrive(float& v) {
    if (v < 0.0f) v = 0.0f;
    if (v > 100.0f) v = 100.0f;
}

void Brain::begin() {
    _prefs.begin("esp32pet", false);
    playReward       = _prefs.getFloat("playReward", playReward);
    interactionCount = _prefs.getUInt("interactCnt", interactionCount);
    _lastTickMs = millis();
    _lastSaveMs = _lastTickMs;
}

void Brain::tick(uint32_t nowMs, bool asleep) {
    float dt = (float)(nowMs - _lastTickMs) / 1000.0f;
    _lastTickMs = nowMs;
    if (dt <= 0.0f) dt = 0.0f;
    if (dt > 2.0f)  dt = 2.0f;   // cap after long sleeps of the loop

    // Energy: drains awake, recharges asleep.
    energy += (asleep ? ENERGY_RECHARGE_PS : -ENERGY_DRAIN_PS) * dt;

    // Boredom rises while bored-idle (handled by caller context: rises always
    // when awake; interaction drops it via applyEvent).
    if (!asleep) boredom += BOREDOM_RISE_PS * dt;

    // Slow decay of affection / curiosity / annoyance.
    affection  -= AFFECTION_DECAY_PS * dt;
    curiosity  -= CURIOSITY_DECAY_PS * dt;
    annoyance  -= ANNOYANCE_DECAY_PS * dt;

    clampDrive(energy); clampDrive(affection); clampDrive(boredom);
    clampDrive(curiosity); clampDrive(annoyance);

    // Derived mood: cheerful (+) vs sad/grumpy (-) balance.
    mood = affection * 0.5f + energy * 0.3f - boredom * 0.2f;

    // Periodic NVS persistence — never on every tick.
    if (nowMs - _lastSaveMs >= SAVE_INTERVAL_MS) { save(); _lastSaveMs = nowMs; }
}

void Brain::applyEvent(BrainEvent e) {
    const float am = affectionMultiplier();
    switch (e) {
    case EVENT_SINGLE_TAP:
        affection += AFFECTION_SINGLE * am;
        curiosity += CURIOSITY_TAP_SPIKE;
        boredom   -= 10.0f;
        interactionCount++;
        break;
    case EVENT_DOUBLE_TAP:
        affection += AFFECTION_DOUBLE * am;
        boredom   -= 20.0f;
        interactionCount++;
        break;
    case EVENT_TRIPLE_TAP:
        annoyance += ANNOYANCE_TRIPLE;
        affection -= 5.0f;
        boredom   -= 5.0f;
        interactionCount++;
        break;
    case EVENT_HOLD_START:
        affection += AFFECTION_HOLD * am;
        boredom   -= 30.0f;
        curiosity += 5.0f;
        interactionCount++;
        break;
    case EVENT_HOLD_END:
        // Nothing extra — the hold already rewarded on entry.
        break;
    case EVENT_WAKE:
        curiosity += CURIOSITY_WAKE;
        if (energy < 15.0f) _lowEnergyWakes++;   // woken while exhausted
        break;
    // Future sensors (placeholders — plug into the same brain logic later):
    case EVENT_SLIDE:
    case EVENT_SHAKE:
    case EVENT_LIFT:
    case EVENT_CLAP:
    default:
        break;   // TODO: accelerometer / audio mappings
    }
    clampDrive(affection); clampDrive(boredom);
    clampDrive(curiosity); clampDrive(annoyance);
}

Brain::Autonomy Brain::decide() {
    // Utility scoring + small random jitter so the pet feels organic,
    // never rigidly timed.
    float sSleep = (energy < 25.0f) ? (25.0f - energy) * 4.0f + 30.0f : 0.0f;
    float sPlay  = boredom
                 + (energy > 40.0f ? 20.0f : 0.0f)
                 + playReward * 0.5f
                 + jitter() * JITTER_SCALE;
    float sSad   = (affection < 30.0f ? (30.0f - affection) * 2.0f : 0.0f)
                 + (boredom > 50.0f ? boredom - 50.0f : 0.0f)
                 + jitter() * JITTER_SCALE;
    float sAngry = annoyance
                 + (energy < 15.0f && _lowEnergyWakes >= 2 ? 40.0f : 0.0f)
                 + jitter() * JITTER_SCALE;
    float sCurious = (curiosity > 60.0f) ? curiosity - 50.0f : 0.0f;

    float best = DECIDE_THRESHOLD;
    Autonomy winner = AUTO_NONE;
    if (sSleep   > best) { best = sSleep;   winner = AUTO_SLEEP; }
    if (sPlay    > best) { best = sPlay;    winner = AUTO_WANT_PLAY; }
    if (sSad     > best) { best = sSad;     winner = AUTO_SAD; }
    if (sAngry   > best) { best = sAngry;   winner = AUTO_ANGRY; }
    if (sCurious > best) { best = sCurious; winner = AUTO_CURIOUS; }
    return winner;
}

void Brain::rewardForPlay()    { playReward += PLAY_REWARD_GAIN; if (playReward > 30.0f) playReward = 30.0f; }
void Brain::penalizeIgnoredPlay() { playReward -= PLAY_REWARD_LOSS; if (playReward < -30.0f) playReward = -30.0f; }

float Brain::smileEaseMs() const {
    // interactionCount makes the pet quicker to smile (floor 200ms).
    float ms = 400.0f - (float)interactionCount * 5.0f;
    return ms < 200.0f ? 200.0f : ms;
}

float Brain::affectionMultiplier() const {
    // interactionCount makes the pet more affectionate (cap +50%).
    uint32_t n = interactionCount < 100 ? interactionCount : 100;
    return 1.0f + (float)n * 0.005f;
}

void Brain::save() {
    _prefs.putFloat("playReward", playReward);
    _prefs.putUInt("interactCnt", interactionCount);
}
