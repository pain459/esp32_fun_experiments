// =============================================================================
//  ESP32-PET — non-blocking desk-pet firmware (ESP32-S3)
//  Finite state machine driven entirely by millis(); no long delay() calls.
//
//  States: IDLE / WANT_PLAY / SAD / ANGRY / HAPPY / SLEEP / WAKING.
//  Face = emoji-style expressions drawn with crisp geometric primitives
//  (rounded rects, thick arcs, slanted masks) on a pure black background,
//  with a consistent large eye footprint across every emotion.
//  Audio = non-blocking LEDC tone sequencer (Sound).
// =============================================================================

#include <Arduino.h>
// NOTE: u8g2's font renderer defines macro 'drawLine' — undefine it here so our
// own drawLine() helper resolves to the member function.
#include <U8g2lib.h>
#include <math.h>
#include "Sound.h"
#include "Brain.h"

// =============================================================================
//  CONFIG — pins, display, and all timing constants (tune here)
// =============================================================================
// ---- Hardware pins (40-pin ESP32-S3 board) ----
#define PIN_TOUCH_PET    4     // TTP223B SIG (HIGH = touched)
#define PIN_TOUCH_FEED   5
#define PIN_TOUCH_PLAY   6
#define PIN_BUZZER      10     // passive buzzer (LEDC tone)
#define PIN_OLED_SDA     8     // SSD1306 I2C
#define PIN_OLED_SCL     9
#define OLED_I2C_ADDR   0x3C   // 0x3D on some modules

// ---- Display geometry / eye footprint (128x64 SSD1306) ----
// Same footprint + spacing across EVERY emotion so the face stays cohesive.
// Sized per the expression guide (~20x28, radius 6) for "large" eyes.
#define SCREEN_W       128
#define SCREEN_H        64
#define EYE_W           20     // eye width  (vertically elongated => H > W)
#define EYE_H           28     // eye height
#define EYE_R            6     // eye corner radius
#define EYE_CY          26     // eye vertical centre
#define EYE_LX          47     // left  eye centre x
#define EYE_RX          81     // right eye centre x
#define MOUTH_CX        64     // mouth centre x
#define MOUTH_Y         50     // mouth vertical position

// ---- Expression geometry ----
#define BROW_SLANT         6   // sad/angry brow slant depth
#define ANGRY_SHAKE_PX     2   // angry/rage horizontal shake amplitude
#define RAGE_SHAKE_PX      2   // rage rapid shake amplitude
#define SURPRISE_SCALE     20  // surprised eye scale-up percent
#define HAPPY_BOUNCE_PX    2   // happy organic-smile vertical bounce amplitude

// ---- State-machine timing (ms) ----
#define SLEEP_TIMEOUT_MS     180000  // inactivity -> SLEEP (3 min, hard fallback)
#define WANT_PLAY_HOLD_MS      8000  // WANT_PLAY ignored this long -> SAD
#define SAD_HOLD_MS            8000  // SAD ignored this long -> DISAPPOINTED
#define DISAPPOINTED_HOLD_MS   8000  // DISAPPOINTED ignored -> ANGRY
#define ANGRY_HOLD_MS          8000  // ANGRY ignored -> RAGE
#define RAGE_HOLD_MS           8000  // RAGE ignored -> SLEEP (gives up)
#define HAPPY_ENTER_MS        400   // organic smile mask slides in (ease) on hold
#define HAPPY_EXIT_MS         350    // smile mask slides back out (ease)
#define HAPPY_SETTLE_MS      HAPPY_EXIT_MS                    // slide-back window in IDLE
#define HAPPY_COZY_MS        1100   // slow cozy bounce period while held
#define WAKE_STIR_MS         250   // deep sleep -> stirring
#define WAKE_HEAVY_MS        450   // stirring -> heavy eyelids
#define WAKE_BLINK_MS        300   // heavy eyelids -> groggy blink -> full awake
#define WAKE_BLINK_HOLD_MS    80   // crisp blink hold at 2px
#define WAKING_DURATION_MS  (WAKE_STIR_MS + WAKE_HEAVY_MS + WAKE_BLINK_MS)
#define SLEEP_DROOP_MS         600   // smooth entry: half-closed -> heavy blink -> sink
#define SLEEP_BREATH_MS       4000   // one full breathing cycle (sine, ~4s)
#define SLEEP_BREATH_LIFT_PX      2  // face lift on inhale (1-2px)
#define SLEEP_LID_DROP_PX         5  // sleeping lids rest BELOW the awake centre line
#define SLEEP_LID_SAG_PX          2  // lid bow depth (heavy downward rest)
#define SLEEP_MICRO_MIN_MS     8000  // random micro-movement scheduling range
#define SLEEP_MICRO_MAX_MS    15000
#define REM_TWITCH_MS          200   // tiny eye-twitch flutter duration (150-250)
#define SLEEP_SHIFT_PX            3  // cozy head-shift drift distance (2-3px)
#define SLEEP_SHIFT_HOLD_MS    2000  // head-shift hold at the offset
#define SLEEP_SHIFT_EASE_MS     600  // head-shift ease in/out duration
#define DREAM_FLICKER_MS      1000   // happy dream flicker duration (~1s)
#define ZZZ_CYCLE_MS           900   // stagger phase between the three zzz chars
#define ZZZ_RISE_MS           4000   // lifetime of one zzz character

// ---- Animation timing (ms) ----
#define BLINK_MIN_MS          2500  // blink scheduling range
#define BLINK_MAX_MS          6000
#define BLINK_DURATION_MS      140  // how long eyes stay squashed
#define SAD_BLINK_MS          3000  // slow blink while sad
#define LOOK_MIN_MS           1500  // idle eye-shift scheduling range
#define LOOK_MAX_MS           4000
#define LOOK_STEP_PX             1  // px/frame the gaze eases toward target
#define HAPPY_SOUND_COOLDOWN_MS 800  // min gap between happy tones (anti-spam)

// ---- Touch gesture classification (ms) ----
#define TOUCH_DEBOUNCE_MS      30   // 25-40ms debounce on the raw pad lines
#define TAP_MAX_MS            300   // press released under this = a tap
#define TAP_WINDOW_MS         350   // wait this long for a follow-up tap
#define LONG_HOLD_MS          500   // held this long = petting (head rub)
#define CURIOUS_DURATION_MS   600   // single-tap curious/surprised look
#define EXCITED_DURATION_MS   1200  // double-tap giddy reaction
#define GRUMPY_HOLD_MS        1500  // triple-tap grumpy hold before calming
#define EXCITED_HOP_PX            3  // double-tap hop height (2-3px)

// ---- Offline brain (utility decision engine) ----
#define BRAIN_TICK_MS          2000  // utility scoring cadence while awake
#define THINKING_MS            500   // THINKING micro-animation (400-600ms)

// =============================================================================
//  State machine
// =============================================================================
enum PetState {
    IDLE,          // awake default
    WANT_PLAY,     // attention seeking
    SAD,           // neglected (outer droop)
    DISAPPOINTED,  // heavier neglect (half-closed lids)
    ANGRY,         // grumpy (inner furrow)
    RAGE,          // steep furrow + shake
    HAPPY,         // petting response (hold-driven)
    SLEEP,         // dozing
    WAKING,        // waking (surprised)
    CURIOUS,       // single tap: quick curious/surprised look
    EXCITED,       // double tap: giddy double-hop
    THINKING,      // brain decided on its own: pensive micro-animation
};

PetState   state          = IDLE;
uint32_t   stateEnterMs   = 0;   // when the current state was entered
uint32_t   lastInteractMs = 0;   // last touch (drives SLEEP inactivity)
uint32_t   happySoundMs   = 0;   // last happy tone (cooldown)
uint32_t   settleUntilMs  = 0;   // contented settle window after HAPPY
uint8_t    ignoreCount    = 0;   // consecutive ignored attention prompts
bool       gestureAnger   = false; // ANGRY came from a triple tap (calms to IDLE)
PetState   pendingState   = IDLE; // state the brain enters after THINKING
uint32_t   nextBrainMs    = 0;   // next utility-scoring tick
Brain      brain;                // offline on-device brain (drives + decisions)

// Blink / gaze / zzz animation state
uint32_t   nextBlinkMs    = 0;
uint32_t   blinkUntilMs   = 0;
int8_t     gazeDx = 0, gazeDy = 0;
int8_t     gazeTargetX = 0, gazeTargetY = 0;
uint32_t   nextLookMs     = 0;

// Sleep micro-movement state (twitch / head shift / dream flicker)
uint32_t   sleepMicroNextMs = 0;   // when the next micro-movement fires
uint32_t   sleepMicroStartMs = 0;  // when the active micro-movement began
uint8_t    sleepMicroKind   = 0;   // 0=none 1=REM twitch 2=head shift 3=dream flicker
int8_t     sleepMicroDir    = 1;   // head-shift direction
bool       sleepMicroArmed  = false;

Sound      sound(PIN_BUZZER);
U8G2_SSD1306_128X64_NONAME_F_HW_I2C oled(U8G2_R0, U8X8_PIN_NONE, PIN_OLED_SCL, PIN_OLED_SDA);

// ---- helpers ---------------------------------------------------------------
static uint32_t randRange(uint32_t lo, uint32_t hi) {
    return lo + (millis() % (hi - lo + 1));
}
static void enterState(PetState s, uint32_t now) {
    state = s;
    stateEnterMs = now;
}

// Ease-in/ease-out (smoothstep-style) for t in 0..1 — used for organic transitions.
static float easeInOut(float t) {
    if (t <= 0) return 0;
    if (t >= 1) return 1;
    return t < 0.5f ? 2 * t * t : 1 - pow(-2 * t + 2, 2) / 2;
}

// =============================================================================
//  Touch gesture classifier — non-blocking, millis()-driven
// =============================================================================
// All TTP223 pads act as ONE sensor: any pad HIGH = touched. The classifier
// debounces (25-40ms), then distinguishes:
//   - Single Tap:     press released < TAP_MAX_MS, no follow-up within TAP_WINDOW_MS.
//   - Double Tap:     two quick taps within the tap window.
//   - Triple Tap:     3+ taps within the window (rapid poke).
//   - Long Hold:      held continuously >= LONG_HOLD_MS (petting / head rub).
enum GestureKind {
    G_NONE,
    G_WAKE,         // any press while SLEEP -> wake immediately (no tap window)
    G_SINGLE,       // quick poke
    G_DOUBLE,       // playful pat
    G_TRIPLE,       // rapid poke (annoying)
    G_HOLD_START,   // finger settled into a long hold (petting)
    G_HOLD_END,     // finger lifted off the pad
};

struct GestureState {
    bool     raw      = false;   // last raw reading
    bool     stable   = false;   // debounced state
    uint32_t rawEdgeMs = 0;      // when the raw line last changed
    uint32_t pressStartMs = 0;   // when the current press began
    uint32_t releaseMs  = 0;     // when the last tap released (window start)
    uint8_t  tapCount = 0;       // taps counted in the current burst
    bool     pending  = false;   // awaiting the disambiguation window
    bool     holdActive = false; // a long hold is currently firing
};
GestureState gest;

static bool anyPadDown() {
    return digitalRead(PIN_TOUCH_PET) == HIGH ||
           digitalRead(PIN_TOUCH_FEED) == HIGH ||
           digitalRead(PIN_TOUCH_PLAY) == HIGH;
}

// Classify gestures; returns at most ONE event per call (non-blocking).
GestureKind tickGesture(uint32_t now) {
    GestureKind g = G_NONE;

    // Debounce the combined pad line.
    bool raw = anyPadDown();
    if (raw != gest.raw) { gest.raw = raw; gest.rawEdgeMs = now; }
    if (now - gest.rawEdgeMs < TOUCH_DEBOUNCE_MS) return G_NONE;  // still bouncing

    if (raw != gest.stable) {
        gest.stable = raw;
        if (raw) {
            // ---- Press edge ----
            gest.pressStartMs = now;
            if (state == SLEEP) {
                // Wake IMMEDIATELY on any press — don't wait for the tap window.
                gest.pending = false;
                gest.tapCount = 0;
                g = G_WAKE;
            }
        } else {
            // ---- Release edge ----
            uint32_t held = now - gest.pressStartMs;
            if (gest.holdActive) {
                gest.holdActive = false;
                g = G_HOLD_END;                 // finger lifted off a petting hold
            } else if (held < TAP_MAX_MS) {
                gest.tapCount++;                // count the completed tap
                gest.pending   = true;          // (re)arm the disambiguation window
                gest.releaseMs = now;
            }
            // held >= TAP_MAX_MS but < LONG_HOLD_MS: an in-between press —
            // not a tap, not a hold; leave the burst alone.
        }
    }

    // Long hold fires WHILE the finger is still down (never waits for a window).
    if (gest.stable && !gest.holdActive &&
        now - gest.pressStartMs >= LONG_HOLD_MS) {
        gest.holdActive = true;
        gest.pending = false;
        gest.tapCount = 0;
        g = G_HOLD_START;
    }

    // Classify the tap burst once the follow-up window expires.
    if (gest.pending && now - gest.releaseMs >= TAP_WINDOW_MS) {
        gest.pending = false;
        if (gest.tapCount >= 3)  g = G_TRIPLE;
        else if (gest.tapCount == 2) g = G_DOUBLE;
        else if (gest.tapCount == 1) g = G_SINGLE;
        gest.tapCount = 0;
    }
    return g;
}

// =============================================================================
//  Gesture handling — ALL touch gestures route through ONE brain entry point
// =============================================================================
// onBrainEvent: feeds the brain (drives + NVS habits) and applies the reflex
// state transition + audio. Future sensors (EVENT_SLIDE/SHAKE/LIFT/CLAP) will
// plug into the same function.
void onBrainEvent(Brain::BrainEvent event, uint32_t now) {
    brain.applyEvent(event);        // drives + habits update first
    lastInteractMs = now;           // every valid gesture resets the sleep timer
    nextBrainMs    = now;           // let the brain re-decide right after this

    switch (event) {
    case Brain::EVENT_WAKE:         // press while asleep -> smooth wake
        enterState(WAKING, now);
        sound.wakeChirp();
        break;

    case Brain::EVENT_SINGLE_TAP:   // quick poke -> curious/surprised look
        if (state == SLEEP || state == WAKING) break;  // already waking
        if (state == WANT_PLAY) brain.rewardForPlay(); // petted after asking
        enterState(CURIOUS, now);
        sound.boop();               // short soft "boop"
        ignoreCount = 0;
        break;

    case Brain::EVENT_DOUBLE_TAP:   // playful pat -> excited giddy reaction
        if (state == WANT_PLAY) brain.rewardForPlay();
        enterState(EXCITED, now);
        sound.doubleChirp();        // cheerful rising double-chirp
        ignoreCount = 0;
        break;

    case Brain::EVENT_TRIPLE_TAP:   // rapid poke -> grumpy (annoying)
        gestureAnger = true;        // calms to IDLE after GRUMPY_HOLD_MS
        enterState(ANGRY, now);
        sound.grumpyBuzz();         // short low grumpy double-buzz
        break;

    case Brain::EVENT_HOLD_START:   // petting -> deeply happy WHILE held
        if (state == WANT_PLAY) brain.rewardForPlay();
        enterState(HAPPY, now);
        if (now - happySoundMs >= HAPPY_SOUND_COOLDOWN_MS) {
            happySoundMs = now;
            sound.happyTone();      // once on entry — never spammed
        }
        break;

    case Brain::EVENT_HOLD_END:     // release -> slide the smile back to IDLE
        enterState(IDLE, now);
        settleUntilMs = now + HAPPY_SETTLE_MS;
        break;

    default: break;                 // EVENT_SLIDE/SHAKE/LIFT/CLAP: future sensors
    }
}

void onGesture(GestureKind g, uint32_t now) {
    switch (g) {
    case G_WAKE:       onBrainEvent(Brain::EVENT_WAKE, now); break;
    case G_SINGLE:     onBrainEvent(Brain::EVENT_SINGLE_TAP, now); break;
    case G_DOUBLE:     onBrainEvent(Brain::EVENT_DOUBLE_TAP, now); break;
    case G_TRIPLE:     onBrainEvent(Brain::EVENT_TRIPLE_TAP, now); break;
    case G_HOLD_START: onBrainEvent(Brain::EVENT_HOLD_START, now); break;
    case G_HOLD_END:   onBrainEvent(Brain::EVENT_HOLD_END, now);   break;
    default: break;
    }
}

// =============================================================================
//  State machine update — all transitions millis()-based, non-blocking
// =============================================================================
// Utility-based "thinking": every BRAIN_TICK_MS while awake, score candidate
// states; if a winner emerges, play the THINKING micro-animation, then enter
// the winning expression. Replaces rigid random WANT_PLAY timing.
void brainThink(uint32_t now) {
    if ((int32_t)(now - nextBrainMs) < 0) return;
    nextBrainMs = now + BRAIN_TICK_MS;

    Brain::Autonomy a = brain.decide();
    PetState target;
    switch (a) {
    case Brain::AUTO_SLEEP:      target = SLEEP;     break;
    case Brain::AUTO_WANT_PLAY:  target = WANT_PLAY; break;
    case Brain::AUTO_SAD:        target = SAD;       break;
    case Brain::AUTO_ANGRY:      target = ANGRY;     break;
    case Brain::AUTO_CURIOUS:    target = CURIOUS;   break;
    default: return;                    // AUTO_NONE: stay put
    }
    if (target == state) return;
    pendingState = target;
    enterState(THINKING, now);
}

void updateStateMachine(uint32_t now) {
    switch (state) {
    case IDLE:
        // Hard inactivity fallback -> SLEEP (energy-driven sleep is primary).
        if (now - lastInteractMs >= SLEEP_TIMEOUT_MS) {
            brain.save();               // persist habits before sleeping
            enterState(SLEEP, now);
        } else {
            brainThink(now);            // utility scoring -> THINKING -> winner
        }
        break;

    case WANT_PLAY:
        // Ignored past the hold timeout -> SAD (play a sigh on entry) and the
        // pet learns its play requests get ignored (playReward drops).
        if (now - stateEnterMs >= WANT_PLAY_HOLD_MS) {
            ignoreCount++;
            brain.penalizeIgnoredPlay();
            enterState(SAD, now);
            sound.sigh();
        }
        break;

    case SAD:
        // Still ignored -> deeper neglect (DISAPPOINTED).
        if (now - stateEnterMs >= SAD_HOLD_MS) {
            ignoreCount++;
            enterState(DISAPPOINTED, now);
        }
        break;

    case DISAPPOINTED:
        // Still ignored -> ANGRY (grumpy double-beep on entry).
        if (now - stateEnterMs >= DISAPPOINTED_HOLD_MS) {
            ignoreCount++;
            gestureAnger = false;         // ladder anger (escalates to RAGE)
            enterState(ANGRY, now);
            sound.grumpyBuzz();
        }
        break;

    case ANGRY:
        if (gestureAnger) {
            // Triple-tap grump: calm back to IDLE after GRUMPY_HOLD_MS.
            if (now - stateEnterMs >= GRUMPY_HOLD_MS) {
                gestureAnger = false;
                enterState(IDLE, now);
            }
        } else if (now - stateEnterMs >= ANGRY_HOLD_MS) {
            // Still ignored -> escalate to RAGE.
            ignoreCount++;
            enterState(RAGE, now);
        }
        break;

    case RAGE:
        // Finally ignored -> give up and drift to SLEEP.
        if (now - stateEnterMs >= RAGE_HOLD_MS) {
            enterState(SLEEP, now);
        }
        break;

    case HAPPY:
        // HOLD-DRIVEN: the smile lives while the finger stays on the pad.
        // Safety net: if the hold somehow ended without a release edge,
        // slide back to IDLE with the contented settle.
        if (!gest.holdActive) {
            enterState(IDLE, now);
            settleUntilMs = now + HAPPY_SETTLE_MS;
        }
        break;

    case CURIOUS:
        // Quick-poke curious look is brief, then back to IDLE.
        if (now - stateEnterMs >= CURIOUS_DURATION_MS) {
            enterState(IDLE, now);
        }
        break;

    case EXCITED:
        // Giddy double-hop reaction, then settle back to IDLE.
        if (now - stateEnterMs >= EXCITED_DURATION_MS) {
            enterState(IDLE, now);
        }
        break;

    case THINKING:
        // Pensive micro-animation finished -> smoothly enter the winning
        // expression the brain decided on (with its entry sound).
        if (now - stateEnterMs >= THINKING_MS) {
            enterState(pendingState, now);
            if (pendingState == WANT_PLAY) sound.playfulChirp();
            else if (pendingState == SAD)  sound.sigh();
            else if (pendingState == ANGRY) { gestureAnger = false; sound.grumpyBuzz(); }
            if (pendingState == SLEEP) brain.save();
        }
        break;

    case SLEEP:
        // Silent + no WANT_PLAY. Touch handled by onInteraction -> WAKING.
        break;

    case WAKING:
        // Eyes finished opening -> brief HAPPY (it was petted to wake).
        if (now - stateEnterMs >= WAKING_DURATION_MS) {
            enterState(HAPPY, now);
        }
        break;
    }
}

// =============================================================================
//  Face primitives — geometric, crisp, consistent eye footprint
// =============================================================================
// Rounded-rectangle eye fill at (cx,cy) with size (w,h). openness 0..1 scales
// height; ~0 -> flat eyelid line. Used as the base for every expression.
void drawRoundedEye(int cx, int cy, int w, int h, float openness) {
    int hh = (int)(h * openness);
    if (hh <= 1) { oled.setDrawColor(1); oled.drawBox(cx - w / 2, cy, w, 2); return; }
    int r = min(EYE_R, min(w, hh) / 2);
    int x = cx - w / 2, y = cy - hh / 2;
    oled.setDrawColor(1);
    oled.drawBox(x + r, y,     w - 2 * r, hh);
    oled.drawBox(x,     y + r, w,         hh - 2 * r);
    oled.drawDisc(x + r,     y + r,     r);
    oled.drawDisc(x + w - r, y + r,     r);
    oled.drawDisc(x + r,     y + hh - r, r);
    oled.drawDisc(x + w - r, y + hh - r, r);
}

// Black masks (drawn over the white eye to slice eyelids — the guide's trick).
void maskTri(int x0, int y0, int x1, int y1, int x2, int y2) {
    oled.setDrawColor(0);
    oled.drawTriangle(x0, y0, x1, y1, x2, y2);
    oled.setDrawColor(1);
}
void maskBox(int x, int y, int w, int h) {
    oled.setDrawColor(0);
    oled.drawBox(x, y, w, h);
    oled.setDrawColor(1);
}

// Sleeping closed lid: a thick (2px) rounded capsule arc at the FULL eye width,
// bowed gently downward (resting lid) — or curled up (dream flicker). The curve
// is a shallow parabola: sag > 0 bows the middle DOWN (deep-sleep rest); sag < 0
// lifts the middle (hint of a sleep-smile). Smooth, animatable, no bitmaps.
void drawSleepLid(int cx, int cy, int sag) {
    oled.setDrawColor(1);
    const int half = EYE_W / 2;
    for (int i = -half; i <= half; ++i) {
        float n = (float)i / (float)half;                 // -1..1
        int y = cy + (int)(sag * (1.0f - n * n));         // parabola, max at centre
        oled.drawVLine(cx + i, y, 2);
    }
}

// Organic smile mask: a black filled circle (slightly wider than the eye) centred
// horizontally on the eye, sliding UP from below the bottom edge to carve the
// lower ~40% into a soft smiling crescent. prog 0..1 (eased). The full white
// rounded-rect eye stays underneath — only the bottom is pushed away.
void drawHappySmileMask(int cx, int cy, float prog) {
    if (prog <= 0) return;
    const int R = (int)(EYE_W * 0.65f);            // slightly wider than the eye
    const int eB = cy + EYE_H / 2;                 // eye bottom edge
    const int circleY = eB + R - (int)(easeInOut(prog) * 0.4f * EYE_H);
    oled.setDrawColor(0);
    oled.drawDisc(cx, circleY, R);
    oled.setDrawColor(1);
}

// Smooth smile mouth (∪): middle lowest, corners curve up. Natural, not blobby.
void drawSmileMouth(int cx, int cy) {
    oled.setDrawColor(1);
    const float R = 9.0f, aMax = 0.7f;
    const int steps = 36;
    for (int i = -steps; i <= steps; ++i) {
        float a = aMax * (float)i / (float)steps;
        int x = cx + (int)(R * sinf(a));
        int y = cy - (int)(R * (1.0f - cosf(a)));  // middle lowest -> smile
        oled.drawVLine(x, y, 2);
    }
}

// Smooth frown mouth (∩): middle highest, corners curve down.
void drawFrownMouth(int cx, int cy) {
    oled.setDrawColor(1);
    const float R = 9.0f, aMax = 0.7f;
    const int steps = 36;
    for (int i = -steps; i <= steps; ++i) {
        float a = aMax * (float)i / (float)steps;
        int x = cx + (int)(R * sinf(a));
        int y = cy + (int)(R * (1.0f - cosf(a)));  // middle highest -> frown
        oled.drawVLine(x, y, 2);
    }
}

// =============================================================================
//  Face rendering — per-state emoji expression, same eye footprint
// =============================================================================
// Forward declarations (mouth/zzz helpers defined below).
void drawMouthWiggle(uint32_t now);
void drawMouthGrumpy(uint32_t now);
void drawMouthRage(uint32_t now);
void drawZzz(uint32_t now);

void renderFace(uint32_t now) {
    oled.clearBuffer();

    bool    blinking  = (now < blinkUntilMs);   // within a blink window
    float   openness  = 1.0f;
    float   topMask   = 0.0f;     // fraction of eye TOP masked (groggy lids)
    float   smileMask = 0.0f;     // organic smile bottom-carve prog (0..1)
    int     dx = gazeDx, dy = gazeDy;
    int     shakeX    = 0;
    int     eyeScalePct = 100;   // 100 = normal; >100 = surprised (scaled up)
    int     sighDip   = 0;       // disappointed heavy-sigh dip
    int     wakeEyePx = -1;      // >=0: override eye height in px (WAKING stirring)
    bool    sleepLids  = false;  // draw bowed resting sleep-lids instead of eyes
    int     lidSag     = SLEEP_LID_SAG_PX;   // sleep lid bow (sag >0 down, <0 dream curl)
    int     lidFlutter = 0;      // REM twitch 1px flutter on the closed lids
    bool    sleepExhale = false; // breath phase: exhale -> sighing oval mouth
    bool    showZ     = false;

    switch (state) {
    case IDLE:
        // Contented settle: slide the organic smile back out + flatten mouth.
        if (now < settleUntilMs) {
            float remain = (float)(settleUntilMs - now) / (float)HAPPY_SETTLE_MS;
            smileMask = easeInOut(remain);   // 1 -> 0 as the settle completes
        } else if (blinking) {
            openness = 0.08f;   // normal blink: squash to a thin line
        }
        break;

    case WANT_PLAY:
        // Eager/curious: eyes rise in a smooth bounce; wiggly mouth.
        if (blinking) openness = 0.08f;
        dy -= (int)(2.0f * (sinf(now * 2 * PI / 300.0f) * 0.5f + 0.5f));
        break;

    case SAD:
        // Neglected: outer-top droop masks + slow blink + downward gaze.
        dy += 2;
        if ((int32_t)(now - nextBlinkMs) >= 0) {   // slow sad blink
            blinkUntilMs = now + BLINK_DURATION_MS;
            nextBlinkMs  = now + SAD_BLINK_MS;
        }
        if (blinking) openness = 0.15f;
        break;

    case DISAPPOINTED: {
        // Heavy half-closed lids (top mask) + eyes lowered + slow sigh dip.
        dy += 2;
        float cyc = sinf(now * 2 * PI / 3000.0f) * 0.5f + 0.5f;  // slow 0..1
        sighDip = (int)(2.0f * cyc);
        break;
    }

    case ANGRY:
        // Grumpy: inner furrow masks + small horizontal shudder.
        shakeX = (((now / 60) % 2) != 0) ? ANGRY_SHAKE_PX : -ANGRY_SHAKE_PX;
        break;

    case RAGE:
        // Rage: steep furrow masks + rapid horizontal shake.
        shakeX = (((now / 45) % 2) != 0) ? RAGE_SHAKE_PX : -RAGE_SHAKE_PX;
        break;

    case HAPPY: {
        // Petting (hold-driven): organic smile via the cheek-push circle, eased
        // in (faster as interactionCount grows), then a GENTLE SLOW cozy
        // bounce while held.
        uint32_t t = now - stateEnterMs;
        float enterMs = brain.smileEaseMs();
        smileMask = (t >= (uint32_t)enterMs) ? 1.0f
                                          : easeInOut((float)t / enterMs);
        dy -= (int)(HAPPY_BOUNCE_PX * (sinf(now * 2 * PI / (float)HAPPY_COZY_MS) * 0.5f + 0.5f));
        break;
    }

    case CURIOUS: {
        // Quick poke: eyes widen slightly and glance UP toward the touch sensor.
        eyeScalePct = 112;
        dy = -2;
        if (blinking) openness = 0.08f;
        break;
    }

    case EXCITED: {
        // Playful pat: organic smile eyes + a quick DOUBLE-hop vertical bounce.
        smileMask = 1.0f;
        uint32_t t = now - stateEnterMs;
        float hop = 0.0f;
        if (t < 250)                    hop = sinf((float)t * PI / 250.0f);               // hop 1
        else if (t >= 350 && t < 600)   hop = sinf((float)(t - 350) * PI / 250.0f);       // hop 2
        dy -= (int)(EXCITED_HOP_PX * hop);
        break;
    }

    case THINKING: {
        // Brain deliberating on its own: eyes keep the same footprint, shifted
        // slightly UP-RIGHT with a subtle narrow squint (thin ~22% top mask).
        // Thinking dots + side-shifted dash mouth are drawn below.
        dx = 2; dy = -1;
        topMask = 0.22f;
        break;
    }

    case SLEEP: {
        uint32_t t = now - stateEnterMs;
        dx = 0; dy = 0;
        // Arm micro-movement scheduling on entry (fires every 8-15 s).
        if (!sleepMicroArmed) {
            sleepMicroArmed   = true;
            sleepMicroKind    = 0;
            sleepMicroNextMs  = now + randRange(SLEEP_MICRO_MIN_MS, SLEEP_MICRO_MAX_MS);
        }

        if (t < SLEEP_DROOP_MS) {
            // Smooth entry: half-closed -> heavy blink (2px hold) -> sink into
            // the closed sleeping curve. No zzz yet — it starts after settling.
            uint32_t half = SLEEP_DROOP_MS / 2;
            if (t < half) {
                openness = 1.0f - easeInOut((float)t / (float)half);
            } else {
                openness = 2.0f / (float)EYE_H;   // heavy blink: 2px line
                dy += (int)(2.0f * easeInOut((float)(t - half) / (float)half));  // sink
            }
            break;
        }

        // ---- Deep sleep: breathing + micro-movements + closed lids ----
        sleepLids = true;
        showZ    = true;

        // Rhythmic breathing (~4 s sine): inhale lifts the face 1-2px and
        // relaxes; exhale settles back down.
        float breath = sinf((float)(t - SLEEP_DROOP_MS) * 2 * PI / (float)SLEEP_BREATH_MS);
        dy -= (int)(SLEEP_BREATH_LIFT_PX * (breath * 0.5f + 0.5f));  // 0..LIFT up
        sleepExhale = (breath <= 0.0f);   // exhale -> tiny sighing oval mouth

        // Natural micro-movements so it never feels frozen (eyes stay closed).
        if (sleepMicroKind == 0 && (int32_t)(now - sleepMicroNextMs) >= 0) {
            sleepMicroKind    = 1 + (uint8_t)(rand() % 3);
            sleepMicroStartMs = now;
            sleepMicroDir     = (rand() % 2) ? 1 : -1;
        }
        if (sleepMicroKind != 0) {
            uint32_t mt = now - sleepMicroStartMs;
            switch (sleepMicroKind) {
            case 1: {   // REM twitch: quick 1px vertical flutter on the lids.
                if (mt < REM_TWITCH_MS) {
                    lidFlutter = ((mt / 40) % 2) ? 1 : -1;
                } else {
                    sleepMicroKind   = 0;
                    sleepMicroNextMs = now + randRange(SLEEP_MICRO_MIN_MS, SLEEP_MICRO_MAX_MS);
                }
                break;
            }
            case 2: {   // Cozy head shift: ease 2-3px aside, hold, ease back.
                int off = 0;
                uint32_t total = 2 * SLEEP_SHIFT_EASE_MS + SLEEP_SHIFT_HOLD_MS;
                if (mt < SLEEP_SHIFT_EASE_MS) {
                    off = (int)(SLEEP_SHIFT_PX * easeInOut((float)mt / (float)SLEEP_SHIFT_EASE_MS));
                } else if (mt < SLEEP_SHIFT_EASE_MS + SLEEP_SHIFT_HOLD_MS) {
                    off = SLEEP_SHIFT_PX;
                } else if (mt < total) {
                    off = (int)(SLEEP_SHIFT_PX * easeInOut(1.0f -
                          (float)(mt - SLEEP_SHIFT_EASE_MS - SLEEP_SHIFT_HOLD_MS) /
                          (float)SLEEP_SHIFT_EASE_MS));
                } else {
                    sleepMicroKind   = 0;
                    sleepMicroNextMs = now + randRange(SLEEP_MICRO_MIN_MS, SLEEP_MICRO_MAX_MS);
                }
                dx += sleepMicroDir * off;
                break;
            }
            default: {  // Happy dream flicker: curl lids upward (sleep smile).
                if (mt < DREAM_FLICKER_MS) {
                    lidSag = -SLEEP_LID_SAG_PX;   // curl up, hint of a smile
                } else {
                    sleepMicroKind   = 0;
                    sleepMicroNextMs = now + randRange(SLEEP_MICRO_MIN_MS, SLEEP_MICRO_MAX_MS);
                }
                break;
            }
            }
        }
        break;
    }

    case WAKING: {
        // Multi-stage organic wake, all eased + millis-based:
        //   (1) stir -> (2) heavy eyelids -> (3) groggy blink -> full awake.
        uint32_t t = now - stateEnterMs;
        dx = 0;
        if (t < WAKE_STIR_MS) {
            // (1) Stirring: nudge the flat closed eye lines up 2px, expand 2->4px.
            float p = easeInOut((float)t / (float)WAKE_STIR_MS);
            wakeEyePx = 2 + (int)(p * 2);
            dy = -2;
        } else if (t < WAKE_STIR_MS + WAKE_HEAVY_MS) {
            // (2) Heavy eyelids: grow toward full while masking the top 45%.
            float p = easeInOut((float)(t - WAKE_STIR_MS) / (float)WAKE_HEAVY_MS);
            openness = (4.0f + p * ((float)EYE_H - 4.0f)) / (float)EYE_H;
            topMask = 0.45f;
            dy = -2;
        } else {
            // (3) Groggy blink -> full awake: one crisp blink (2px, hold 80ms),
            //     then open to full tall rounded-rect eyes, top mask removed.
            uint32_t bt = t - WAKE_STIR_MS - WAKE_HEAVY_MS;
            if (bt < WAKE_BLINK_HOLD_MS) {
                openness = 2.0f / (float)EYE_H;   // 2px closed line
            } else {
                openness = easeInOut((float)(bt - WAKE_BLINK_HOLD_MS) /
                                     (float)(WAKE_BLINK_MS - WAKE_BLINK_HOLD_MS));
            }
            topMask = 0.0f;
            dy = 0;
        }
        break;
    }
    }

    // Apply shake / sigh offsets to the whole face.
    dx += shakeX;
    dy += sighDip;

    // ---- Eyes (consistent footprint; masks carve the expression) ----
    const int lxC = EYE_LX + dx;
    const int rxC = EYE_RX + dx;
    const int cyE = EYE_CY + dy;
    const int w = EYE_W * eyeScalePct / 100;
    const int h = EYE_H * eyeScalePct / 100;
    const int eLl = lxC - w / 2, eRl = lxC + w / 2;   // left eye edges
    const int eLr = rxC - w / 2, eRr = rxC + w / 2;   // right eye edges
    const int eT  = cyE - h / 2;                       // eye top

    if (sleepLids) {
        // Expressive sleeping lids: thick bowed capsules (same width/spacing as
        // awake eyes), resting BELOW the awake centre line. Breath lifts them;
        // REM twitch flutters them 1px; dream flicker curls them up.
        const int lidY = cyE + SLEEP_LID_DROP_PX + lidFlutter;
        drawSleepLid(lxC, lidY, lidSag);
        drawSleepLid(rxC, lidY, lidSag);
    } else if (wakeEyePx >= 0) {
        // WAKING stirring: flat closed eye lines at a custom pixel height.
        oled.setDrawColor(1);
        oled.drawBox(lxC - EYE_W / 2, cyE, EYE_W, wakeEyePx);
        oled.drawBox(rxC - EYE_W / 2, cyE, EYE_W, wakeEyePx);
    } else if (state == HAPPY || state == EXCITED || (state == IDLE && smileMask > 0.0f)) {
        // Organic smile: FULL white rounded-rect eyes + black cheek-push circle
        // sliding up from below to carve a soft smiling crescent.
        drawRoundedEye(lxC, cyE, w, h, openness);
        drawRoundedEye(rxC, cyE, w, h, openness);
        drawHappySmileMask(lxC, cyE, smileMask);
        drawHappySmileMask(rxC, cyE, smileMask);
    } else {
        drawRoundedEye(lxC, cyE, w, h, openness);
        drawRoundedEye(rxC, cyE, w, h, openness);

        // Groggy heavy-lid top mask (WAKING stage 2).
        if (topMask > 0.0f) {
            int maskH = (int)(h * topMask);
            maskBox(eLl, eT, w, maskH);
            maskBox(eLr, eT, w, maskH);
        }

        const int mw = w / 2;                                    // mask width
        const int mh = (state == RAGE) ? h / 2 : BROW_SLANT + 4;  // mask height

        if (state == SAD) {
            // Outer-top corner masks (\ /): droop at the OUTER edges.
            maskTri(eLl, eT,  eLl + mw, eT,  eLl, eT + mh);
            maskTri(eRr, eT,  eRr - mw, eT,  eRr, eT + mh);
        } else if (state == ANGRY || state == RAGE) {
            // Inner-top corner masks (/ \): plunge toward the centre (nose).
            maskTri(eRl, eT,  eRl - mw, eT,  eRl, eT + mh);
            maskTri(eLr, eT,  eLr + mw, eT,  eLr, eT + mh);
        } else if (state == DISAPPOINTED) {
            // Top ~45% flatly masked (heavy half-closed lids).
            int maskH = (int)(h * 0.45f);
            maskBox(eLl, eT, w, maskH);
            maskBox(eLr, eT, w, maskH);
        }
    }

    // ---- Mouth ----
    bool organicSmile = (state == HAPPY || state == EXCITED) || (state == IDLE && smileMask > 0.3f);
    if (organicSmile) {
        drawSmileMouth(MOUTH_CX, MOUTH_Y);                 // small upward smile (u)
    } else if (state == WANT_PLAY) {
        drawMouthWiggle(now);                              // eager wiggly mouth
    } else if (state == SAD) {
        drawFrownMouth(MOUTH_CX, MOUTH_Y);                 // downward frown (inv)
    } else if (state == DISAPPOINTED) {
        oled.setDrawColor(1); oled.drawBox(MOUTH_CX - 3, MOUTH_Y + 3, 6, 2); // tiny flat, lowered
    } else if (state == ANGRY) {
        drawMouthGrumpy(now);                              // tight grumpy
    } else if (state == RAGE) {
        drawMouthRage(now);                                // gritting teeth
    } else if (state == WAKING) {
        oled.setDrawColor(1); oled.drawCircle(MOUTH_CX, MOUTH_Y, 3); // hollow circle (o)
    } else if (state == THINKING) {
        oled.setDrawColor(1); oled.drawBox(MOUTH_CX + 5, MOUTH_Y, 8, 2); // tiny dash shifted aside
    } else if (state == SLEEP) {
        // Breath-synced sleeping mouth: moves with the face (dy). Inhale = tiny
        // relaxed dot; exhale = tiny soft hollow oval (quiet sigh/snore). During
        // a dream flicker the lids are curled up -> gently curve the mouth up.
        const int my = MOUTH_Y + dy;
        oled.setDrawColor(1);
        if (lidSag < 0) {
            drawSmileMouth(MOUTH_CX, my);                    // happy dream flicker
        } else if (sleepExhale) {
            oled.drawEllipse(MOUTH_CX - 3, my, 6, 4);        // tiny hollow oval (sigh)
        } else {
            oled.drawBox(MOUTH_CX - 2, my + 2, 4, 2);        // tiny relaxed dot/dash
        }
    } else {
        oled.setDrawColor(1); oled.drawBox(MOUTH_CX - 5, MOUTH_Y, 10, 2);    // dash
    }

    // ---- Thinking dots: staggered (-> • • -> • • •) near the top corner ----
    if (state == THINKING) {
        uint32_t tt = now - stateEnterMs;
        oled.setDrawColor(1);
        for (int i = 0; i < 3; ++i)
            if (tt >= (uint32_t)i * 160) oled.drawBox(4 + i * 5, 4, 2, 2);
    }

    // ---- Sleeping zzz: floating z/Z drifting up + outward, continuous loop ----
    if (showZ) drawZzz(now);

    oled.sendBuffer();
}

// Eager wiggly mouth (WANT_PLAY).
void drawMouthWiggle(uint32_t now) {
    oled.setDrawColor(1);
    int phase = (now / 90) % 4;
    int x = MOUTH_CX - 6;
    for (int i = 0; i < 5; ++i) {
        int dy = ((i + phase) % 2) ? 2 : -2;
        oled.drawPixel(x, MOUTH_Y + dy);
        x += 3;
    }
}

// Tight grumpy zig-zag mouth (ANGRY).
void drawMouthGrumpy(uint32_t now) {
    oled.setDrawColor(1);
    int phase = (now / 120) % 2;
    int x = MOUTH_CX - 6;
    for (int i = 0; i < 5; ++i) {
        int dy = ((i + phase) % 2) ? 1 : -1;
        oled.drawPixel(x, MOUTH_Y + dy);
        x += 3;
    }
}

// Gritting-teeth mouth (RAGE): wide hollow rounded box with vertical teeth.
void drawMouthRage(uint32_t now) {
    oled.setDrawColor(1);
    const int bw = 18, bh = 7;
    const int bx = MOUTH_CX - bw / 2, by = MOUTH_Y - bh / 2;
    oled.drawFrame(bx, by, bw, bh);
    for (int i = 1; i < 4; ++i) oled.drawVLine(bx + i * bw / 4, by + 1, bh - 2);
}

// Floating staggered zzz: three z characters emerge one after another from the
// top-right corner of the sleeping face. They GROW (small z -> medium z -> big
// Z) as they rise along a gentle diagonal path with a subtle left-right sinus
// sway (drifting smoke), evenly phase-staggered for a continuous flowing rhythm,
// and vanish smoothly near the top edge. Pure millis() animation, looping.
void drawZzz(uint32_t now) {
    oled.setDrawColor(1);
    const uint32_t cycle = 3 * ZZZ_RISE_MS;   // full three-character trail loop
    for (int i = 0; i < 3; ++i) {
        // Evenly staggered births (ZZZ_CYCLE_MS apart), wrapping forever.
        uint32_t phase = ((uint32_t)now + (uint32_t)(i * ZZZ_CYCLE_MS)) % cycle;
        float prog = (float)phase / (float)ZZZ_RISE_MS;   // 0..1 over one life
        if (prog > 0.88f) continue;                       // smooth vanish near top
        // Gentle diagonal upward path + subtle sideways sway.
        int x = 94 + (int)(12.0f * prog) + (int)(2.0f * sinf(prog * 3.0f * PI));
        int y = 34 - (int)(28.0f * prog);
        // Grow with the rise: small z -> medium z -> big Z.
        if (prog < 0.34f)      { oled.setFont(u8g2_font_4x6_tf);  oled.drawStr(x, y, "z"); }
        else if (prog < 0.67f) { oled.setFont(u8g2_font_6x10_tf); oled.drawStr(x, y, "z"); }
        else                   { oled.setFont(u8g2_font_9x15B_tf); oled.drawStr(x, y, "Z"); }
    }
    oled.setFont(u8g2_font_6x10_tf);   // restore default font
}

// =============================================================================
//  Blink + gaze animation scheduling
// =============================================================================
void updateAnimation(uint32_t now) {
    bool awake = (state != SLEEP);   // blink/gaze only while awake-ish

    // Schedule blinks while awake (SAD/THINKING/WAKING handle their own eyes).
    if (awake && state != SAD && state != WAKING && state != THINKING
        && (int32_t)(now - nextBlinkMs) >= 0) {
        blinkUntilMs = now + BLINK_DURATION_MS;
        nextBlinkMs  = now + randRange(BLINK_MIN_MS, BLINK_MAX_MS);
    }

    // Idle gaze shifts only in IDLE (feels alive); ease toward target.
    if (state == IDLE) {
        if ((int32_t)(now - nextLookMs) >= 0) {
            gazeTargetX = (int8_t)((now / 5) % 7) - 3;
            gazeTargetY = (int8_t)((now / 9) % 5) - 2;
            nextLookMs  = now + randRange(LOOK_MIN_MS, LOOK_MAX_MS);
        }
        if (gazeDx < gazeTargetX) gazeDx += LOOK_STEP_PX; else if (gazeDx > gazeTargetX) gazeDx -= LOOK_STEP_PX;
        if (gazeDy < gazeTargetY) gazeDy += LOOK_STEP_PX; else if (gazeDy > gazeTargetY) gazeDy -= LOOK_STEP_PX;
    } else if (state == HAPPY || state == IDLE) {
        if (gazeDx < 0) gazeDx++; else if (gazeDx > 0) gazeDx--;
        if (gazeDy < 0) gazeDy++; else if (gazeDy > 0) gazeDy--;
    }
}

// =============================================================================
//  setup / loop
// =============================================================================
void setup() {
    Serial.begin(115200);
    pinMode(PIN_TOUCH_PET,  INPUT);
    pinMode(PIN_TOUCH_FEED, INPUT);
    pinMode(PIN_TOUCH_PLAY, INPUT);

    sound.begin();
    brain.begin();                     // load learned habits from NVS
    oled.begin();
    oled.setI2CAddress(OLED_I2C_ADDR * 2); // u8g2 8-bit shift convention
    oled.clearBuffer();
    oled.sendBuffer();

    uint32_t now = millis();
    lastInteractMs = now;
    stateEnterMs   = now;
    nextBrainMs    = now + BRAIN_TICK_MS;
    nextBlinkMs    = now + randRange(BLINK_MIN_MS, BLINK_MAX_MS);
    nextLookMs     = now + randRange(LOOK_MIN_MS, LOOK_MAX_MS);
    Serial.println("ESP32-Pet booted");
}

void loop() {
    const uint32_t now = millis();

    // 0. Brain: advance drives (energy/boredom/...) + periodic NVS save.
    brain.tick(now, state == SLEEP);

    // 1. Touch gestures -> brain event -> state transitions.
    GestureKind g = tickGesture(now);
    if (g != G_NONE) onGesture(g, now);

    // 2. State machine + animation.
    updateStateMachine(now);
    updateAnimation(now);

    // 3. Non-blocking audio + face.
    sound.tick(now);
    renderFace(now);
}