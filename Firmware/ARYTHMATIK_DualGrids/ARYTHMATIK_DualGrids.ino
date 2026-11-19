/*
 * Arythmatik: Dual Grids — FAST variant, full-screen 16x8 EDM map
 *
 * Feature-matched with the U8x8 variant; differences are display-only:
 *
 *   - Adafruit_GFX + Adafruit_SSD1306 (pixel-precise drawing). Eats
 *     ~1 KB SRAM for the framebuffer but renders crisper cursor shapes
 *     than U8x8 tiles. Probability screen is a true centered overlay
 *     drawn on top of the grid (BLACK fill + WHITE border + text).
 *   - Runtime panel rotation (OLED 0/180 menu item) — libModulove's
 *     Arythmatik wrapper handles pin-pair swap. U8x8 variant has this
 *     as compile-time only.
 *
 * Gestures (same as U8x8):
 *   Encoder turn        - move active cursor Y (with acceleration)
 *   Encoder press+turn  - move active cursor X (with acceleration)
 *   Single click        - swap active grid (G1 <-> G2) in PLAY,
 *                          advance item in MENU/PROB
 *   Double click        - toggle CURSOR ANCHOR (both cursors lock and
 *                          move together; wrap at screen edges so the
 *                          relative offset is preserved)
 *   Triple click        - open PROBABILITY overlay (per-voice 0..7 hit
 *                          rate for both grids)
 *   Long press          - enter / exit CONFIG menu (saves to EEPROM)
 *
 * Grid is 16 x 8 = 128 cells filling the screen edge-to-edge. Bilinear
 * interpolation between 4 EDM corner patterns. Each cell weights the
 * corners by 2D distance; per-grid fill (0..7) sets threshold; per-voice
 * probability (0..7) gates fire AFTER the bilinear decides yes.
 *
 * ISR-fire architecture (preserved): triggers go out of PCINT0_vect the
 * moment a clock edge arrives, so OLED blocking doesn't touch trigger
 * timing. Smooth even at fast clocks.
 */

#include <Arduino.h>
#include <Wire.h>
#include <EEPROM.h>
#include <arythmatik.h>

using namespace modulove;

Arythmatik am;

// --- Constants --------------------------------------------------------------
const uint8_t NUM_STEPS = 32;
const uint8_t GRID_W = 16;
const uint8_t GRID_H = 8;
const uint8_t MAX_DIV = 8;
const uint8_t MAX_FILL = 7;
const uint8_t MAX_PROB = 7;

const unsigned long TRIGGER_LENGTH_MS = 2;
const uint8_t OLED_CLOCK_DIV = 8;
const unsigned long MIN_REFRESH_INTERVAL_MS = 20;
const unsigned long CONFIG_SAVE_DELAY_MS = 3000;

// Split-screen layout: left half = G1 view, right half = G2 view,
// divided by a 1 px vertical line at x=63. Each half packs the full
// 16 × 8 grid into ~62 × 60 px using 4 px horizontal cell spacing
// (8 px vertical). Cursor shrinks to 3 × 3 so it doesn't bleed into
// neighbouring cells.
const int SPLIT_DIVIDER_X    = 63;
const int SPLIT_SPACING_X    = 4;
const int SPLIT_SPACING_Y    = 8;
const int SPLIT_START_Y      = 4;
const int SPLIT_START_X_LEFT = 1;
const int SPLIT_START_X_RIGHT = 65;

// --- Sequencer state (shared with ISR) --------------------------------------
enum RstMode : uint8_t {
    RST_MODE_RESET     = 0,
    RST_MODE_CLK_G2    = 1,
    RST_MODE_RAND_G1   = 2,
    RST_MODE_RAND_G2   = 3,
    RST_MODE_RAND_BOTH = 4,
    RST_MODE_COUNT     = 5
};

enum OutputMode : uint8_t {
    OUTPUT_MODE_TRIG  = 0,
    OUTPUT_MODE_GATE  = 1,
    OUTPUT_MODE_FLIP  = 2,
    OUTPUT_MODE_COUNT = 3
};

volatile uint8_t rstMode    = RST_MODE_RESET;
volatile uint8_t outputMode = OUTPUT_MODE_TRIG;

volatile uint8_t g1_div = 1, g2_div = 1;
volatile uint8_t g1_fill = 4, g2_fill = 4;
volatile uint8_t g1_prob[3] = {7, 7, 7};
volatile uint8_t g2_prob[3] = {7, 7, 7};

volatile uint8_t g1_clkCount = 0, g2_clkCount = 0;
volatile uint8_t g1_step = 0, g2_step = 0;
volatile uint8_t oledClockCounter = 0;
volatile uint8_t seqLength = 32;
volatile bool displayDirty = true;

volatile int8_t g1_x = 0, g1_y = 0;
volatile int8_t g2_x = GRID_W - 1, g2_y = GRID_H - 1;

volatile unsigned long triggerTimers[arythmatik::OUTPUT_COUNT] = {0};
volatile uint16_t gateLengths[arythmatik::OUTPUT_COUNT] = {0};
volatile uint8_t flipStates = 0;

volatile uint16_t clockPeriodMs = 100;
volatile unsigned long lastTickMs = 0;

volatile bool randomizeG1Pending = false;
volatile bool randomizeG2Pending = false;

// In-ISR PRNG for probability gating, separate from loop()'s random().
volatile uint8_t lfsr = 0xA3;
static inline uint8_t fastRandISR() {
    uint8_t x = lfsr;
    x ^= x << 7;
    x ^= x >> 5;
    x ^= x << 3;
    lfsr = x;
    return x;
}

bool cursorsAnchored = false;

// --- UI state (loop only) ---------------------------------------------------
enum UIState {
    STATE_PLAY_G1,
    STATE_PLAY_G2,
    STATE_MENU,
    STATE_PROB
};
UIState currentState = STATE_PLAY_G1;
UIState prevPlayState = STATE_PLAY_G1;

enum MenuParam {
    MENU_ROTATE,
    MENU_REVERSE_ENC,
    MENU_G1_DIV,
    MENU_G1_FILL,
    MENU_G2_DIV,
    MENU_G2_FILL,
    MENU_LENGTH,
    MENU_RST_MODE,
    MENU_OUTPUT_MODE,
    MENU_RESET_NOW,
    MENU_COUNT
};
MenuParam menuParam = MENU_ROTATE;

uint8_t menuViewStart = 0;
const uint8_t MENU_VISIBLE_ROWS = 8;

uint8_t probParam = 0;
const uint8_t PROB_PARAM_COUNT = 6;

volatile bool singleClickFlag = false;
volatile bool doubleClickFlag = false;
volatile bool tripleClickFlag = false;
volatile bool encoderLongPressFlag = false;
int pendingTicks = 0;
int pendingPressedTicks = 0;

unsigned long lastDrawMs = 0;

bool configDirty = false;
unsigned long configDirtyMs = 0;
static inline void markConfigDirty() {
    configDirty = true;
    configDirtyMs = millis();
}

// --- EDM corner patterns (32 steps) -----------------------------------------
const uint8_t PROGMEM cornerPatterns[4][NUM_STEPS] = {
    // NW - House
    { 0b001, 0b000, 0b100, 0b000, 0b011, 0b000, 0b100, 0b000,
      0b001, 0b000, 0b100, 0b000, 0b011, 0b000, 0b100, 0b000,
      0b001, 0b000, 0b100, 0b000, 0b011, 0b000, 0b100, 0b000,
      0b001, 0b000, 0b100, 0b010, 0b011, 0b000, 0b100, 0b101 },
    // NE - Techno
    { 0b101, 0b100, 0b100, 0b100, 0b111, 0b100, 0b100, 0b100,
      0b101, 0b100, 0b100, 0b100, 0b111, 0b100, 0b100, 0b100,
      0b101, 0b100, 0b100, 0b100, 0b111, 0b100, 0b100, 0b100,
      0b101, 0b100, 0b100, 0b100, 0b111, 0b100, 0b110, 0b111 },
    // SW - D&B / Breaks
    { 0b001, 0b000, 0b100, 0b000, 0b110, 0b000, 0b101, 0b000,
      0b100, 0b000, 0b101, 0b000, 0b110, 0b000, 0b100, 0b010,
      0b001, 0b100, 0b100, 0b000, 0b110, 0b000, 0b100, 0b000,
      0b101, 0b100, 0b001, 0b000, 0b110, 0b000, 0b100, 0b100 },
    // SE - Trap / Half-time
    { 0b101, 0b100, 0b100, 0b100, 0b100, 0b100, 0b100, 0b100,
      0b110, 0b100, 0b100, 0b100, 0b100, 0b100, 0b100, 0b101,
      0b101, 0b100, 0b100, 0b100, 0b100, 0b100, 0b100, 0b100,
      0b110, 0b100, 0b100, 0b100, 0b101, 0b100, 0b101, 0b111 }
};

// --- Forward decls ----------------------------------------------------------
static void onClockInput();
static void onResetInput();
static void onEncoderClick(EncoderButton& eb);
static void onEncoderTurn(EncoderButton& eb);
static void onEncoderPressedTurn(EncoderButton& eb);
static void onEncoderLongPress(EncoderButton& eb);

static inline void advanceG1_ISR();
static inline void advanceG2_ISR();
static inline void fireGrid_ISR(uint8_t baseOut, int8_t x, int8_t y, uint8_t step,
                                uint8_t fill, const volatile uint8_t* prob);
static inline void fireTrigger_ISR(uint8_t ch, uint8_t step);
static inline uint8_t evaluateMap(int8_t x, int8_t y, uint8_t step, uint8_t fill);
static inline bool probHit_ISR(uint8_t prob);

void handleEncoder();
void clearExpiredTriggers();
void resetSequencer();
void updateDisplay();
void drawGridMap();
void drawMenu();
void drawProbOverlay();
void loadConfig();
void saveConfig();

// --- EEPROM persistence -----------------------------------------------------
static const uint8_t EEPROM_MAGIC = 0xA5;
// v4: added cursorsAnchored + probability arrays. v1..v3 saves invalidated.
static const uint8_t EEPROM_VERSION = 4;
static const int EEPROM_ADDR = 0;

struct PersistentConfig {
    uint8_t magic;
    uint8_t version;
    uint8_t rotatePanel;
    uint8_t reverseEncoder;
    uint8_t g1_div;
    uint8_t g2_div;
    uint8_t g1_fill;
    uint8_t g2_fill;
    uint8_t seqLength;
    uint8_t rstMode;
    uint8_t outputMode;
    uint8_t cursorsAnchored;
    uint8_t g1_prob[3];
    uint8_t g2_prob[3];
    int8_t  g1_x, g1_y, g2_x, g2_y;
};

void loadConfig() {
    PersistentConfig cfg;
    EEPROM.get(EEPROM_ADDR, cfg);
    if (cfg.magic != EEPROM_MAGIC || cfg.version != EEPROM_VERSION) return;

    am.config.RotatePanel    = cfg.rotatePanel    != 0;
    am.config.ReverseEncoder = cfg.reverseEncoder != 0;
    cursorsAnchored          = cfg.cursorsAnchored != 0;
    g1_div     = constrain((int)cfg.g1_div,    1, MAX_DIV);
    g2_div     = constrain((int)cfg.g2_div,    1, MAX_DIV);
    g1_fill    = constrain((int)cfg.g1_fill,   0, MAX_FILL);
    g2_fill    = constrain((int)cfg.g2_fill,   0, MAX_FILL);
    seqLength  = (cfg.seqLength == 16 || cfg.seqLength == 32) ? cfg.seqLength : 32;
    rstMode    = (cfg.rstMode    < RST_MODE_COUNT)    ? cfg.rstMode    : RST_MODE_RESET;
    outputMode = (cfg.outputMode < OUTPUT_MODE_COUNT) ? cfg.outputMode : OUTPUT_MODE_TRIG;
    for (uint8_t i = 0; i < 3; i++) {
        g1_prob[i] = constrain((int)cfg.g1_prob[i], 0, MAX_PROB);
        g2_prob[i] = constrain((int)cfg.g2_prob[i], 0, MAX_PROB);
    }
    g1_x = constrain((int)cfg.g1_x, 0, GRID_W - 1);
    g1_y = constrain((int)cfg.g1_y, 0, GRID_H - 1);
    g2_x = constrain((int)cfg.g2_x, 0, GRID_W - 1);
    g2_y = constrain((int)cfg.g2_y, 0, GRID_H - 1);
}

void saveConfig() {
    PersistentConfig cfg;
    cfg.magic           = EEPROM_MAGIC;
    cfg.version         = EEPROM_VERSION;
    cfg.rotatePanel     = am.config.RotatePanel    ? 1 : 0;
    cfg.reverseEncoder  = am.config.ReverseEncoder ? 1 : 0;
    cfg.cursorsAnchored = cursorsAnchored          ? 1 : 0;
    cfg.g1_div          = g1_div;
    cfg.g2_div          = g2_div;
    cfg.g1_fill         = g1_fill;
    cfg.g2_fill         = g2_fill;
    cfg.seqLength       = seqLength;
    cfg.rstMode         = rstMode;
    cfg.outputMode      = outputMode;
    for (uint8_t i = 0; i < 3; i++) {
        cfg.g1_prob[i] = g1_prob[i];
        cfg.g2_prob[i] = g2_prob[i];
    }
    cfg.g1_x = g1_x;
    cfg.g1_y = g1_y;
    cfg.g2_x = g2_x;
    cfg.g2_y = g2_y;
    EEPROM.put(EEPROM_ADDR, cfg);
}

// --- ISR handlers -----------------------------------------------------------
void onClockInput() {
    static uint8_t prevClk = LOW;
    uint8_t clkNow = digitalRead(am.config.RotatePanel ? CLK_PIN_ROTATED : CLK_PIN);
    if (clkNow == HIGH && prevClk == LOW) {
        unsigned long now = millis();
        if (lastTickMs != 0) {
            unsigned long delta = now - lastTickMs;
            if (delta > 0 && delta < 2000) {
                clockPeriodMs = (uint16_t)(((uint32_t)clockPeriodMs * 3 + delta) >> 2);
            }
        }
        lastTickMs = now;

        advanceG1_ISR();
        if (rstMode == RST_MODE_RESET) advanceG2_ISR();
        if (++oledClockCounter >= OLED_CLOCK_DIV) {
            oledClockCounter = 0;
            displayDirty = true;
        }
    }
    prevClk = clkNow;
}

void onResetInput() {
    static uint8_t prevRst = LOW;
    uint8_t rstNow = digitalRead(am.config.RotatePanel ? RST_PIN_ROTATED : RST_PIN);
    if (rstNow == HIGH && prevRst == LOW) {
        switch (rstMode) {
            case RST_MODE_CLK_G2:
                advanceG2_ISR();
                if (++oledClockCounter >= OLED_CLOCK_DIV) {
                    oledClockCounter = 0;
                    displayDirty = true;
                }
                break;
            case RST_MODE_RAND_G1:
                randomizeG1Pending = true;
                break;
            case RST_MODE_RAND_G2:
                randomizeG2Pending = true;
                break;
            case RST_MODE_RAND_BOTH:
                randomizeG1Pending = true;
                randomizeG2Pending = true;
                break;
            case RST_MODE_RESET:
            default:
                g1_step = 0;
                g2_step = 0;
                g1_clkCount = 0;
                g2_clkCount = 0;
                oledClockCounter = 0;
                displayDirty = true;
                break;
        }
    }
    prevRst = rstNow;
}

// --- Encoder callbacks ------------------------------------------------------
void onEncoderClick(EncoderButton& eb) {
    switch (eb.clickCount()) {
        case 1:  singleClickFlag = true; break;
        case 2:  doubleClickFlag = true; break;
        case 3:  tripleClickFlag = true; break;
        default: break;
    }
}

static unsigned long lastTurnYMs = 0;
static unsigned long lastTurnXMs = 0;

void onEncoderTurn(EncoderButton& eb) {
    int inc = eb.increment();
    unsigned long now = millis();
    unsigned long delta = now - lastTurnYMs;
    lastTurnYMs = now;
    if      (delta < 25) inc *= 4;
    else if (delta < 70) inc *= 2;
    if (am.config.ReverseEncoder) inc = -inc;
    pendingTicks += inc;
}

void onEncoderPressedTurn(EncoderButton& eb) {
    int inc = eb.increment();
    unsigned long now = millis();
    unsigned long delta = now - lastTurnXMs;
    lastTurnXMs = now;
    if      (delta < 25) inc *= 4;
    else if (delta < 70) inc *= 2;
    if (am.config.ReverseEncoder) inc = -inc;
    pendingPressedTicks += inc;
}

void onEncoderLongPress(EncoderButton& eb) { encoderLongPressFlag = true; }

// --- ISR helpers ------------------------------------------------------------
static inline void advanceG1_ISR() {
    if (++g1_clkCount >= g1_div) {
        g1_clkCount = 0;
        fireGrid_ISR(0, g1_x, g1_y, g1_step, g1_fill, g1_prob);
        g1_step = (g1_step + 1) % seqLength;
    }
}

static inline void advanceG2_ISR() {
    if (++g2_clkCount >= g2_div) {
        g2_clkCount = 0;
        fireGrid_ISR(3, g2_x, g2_y, g2_step, g2_fill, g2_prob);
        g2_step = (g2_step + 1) % seqLength;
    }
}

static inline bool probHit_ISR(uint8_t prob) {
    if (prob >= MAX_PROB) return true;
    if (prob == 0)        return false;
    return (fastRandISR() & 0x07) < prob;
}

static inline void fireGrid_ISR(uint8_t baseOut, int8_t x, int8_t y, uint8_t step,
                                uint8_t fill, const volatile uint8_t* prob) {
    uint8_t t = evaluateMap(x, y, step, fill);
    if ((t & 0b001) && probHit_ISR(prob[0])) fireTrigger_ISR(baseOut + 0, step);
    if ((t & 0b010) && probHit_ISR(prob[1])) fireTrigger_ISR(baseOut + 1, step);
    if ((t & 0b100) && probHit_ISR(prob[2])) fireTrigger_ISR(baseOut + 2, step);
}

static inline void fireTrigger_ISR(uint8_t ch, uint8_t step) {
    if (outputMode == OUTPUT_MODE_FLIP) {
        uint8_t bit = 1 << ch;
        flipStates ^= bit;
        if (flipStates & bit) am.outputs[ch].High();
        else                  am.outputs[ch].Low();
        return;
    }
    am.outputs[ch].High();
    unsigned long t = millis();
    if (t == 0) t = 1;
    triggerTimers[ch] = t;

    if (outputMode == OUTPUT_MODE_GATE) {
        uint8_t voice = ch % 3;
        uint8_t pct = (voice == 0) ? 80 : (voice == 1 ? 50 : 30);
        uint16_t base = ((uint32_t)clockPeriodMs * pct) / 100;
        int16_t variation = (step & 1) ? -(int16_t)(base / 20) : (int16_t)(base / 20);
        int32_t len = (int32_t)base + variation;
        if (len < 3)   len = 3;
        if (len > 800) len = 800;
        gateLengths[ch] = (uint16_t)len;
    } else {
        gateLengths[ch] = TRIGGER_LENGTH_MS;
    }
}

static inline uint8_t evaluateMap(int8_t x, int8_t y, uint8_t step, uint8_t fill) {
    uint8_t nx = x;
    uint8_t ny = y;
    uint8_t mx = (GRID_W - 1) - x;
    uint8_t my = (GRID_H - 1) - y;

    uint16_t w_nw = (uint16_t)mx * my;
    uint16_t w_ne = (uint16_t)nx * my;
    uint16_t w_sw = (uint16_t)mx * ny;
    uint16_t w_se = (uint16_t)nx * ny;
    uint16_t max_w = (uint16_t)(GRID_W - 1) * (GRID_H - 1);

    uint8_t p_nw = pgm_read_byte(&cornerPatterns[0][step]);
    uint8_t p_ne = pgm_read_byte(&cornerPatterns[1][step]);
    uint8_t p_sw = pgm_read_byte(&cornerPatterns[2][step]);
    uint8_t p_se = pgm_read_byte(&cornerPatterns[3][step]);

    uint16_t threshold = ((uint32_t)max_w * (8 - fill)) >> 3;
    if (threshold == 0) threshold = 1;

    uint8_t result = 0;
    for (uint8_t bit = 0; bit < 3; bit++) {
        uint8_t mask = 1 << bit;
        uint16_t sum = ((p_nw & mask) ? w_nw : 0)
                     + ((p_ne & mask) ? w_ne : 0)
                     + ((p_sw & mask) ? w_sw : 0)
                     + ((p_se & mask) ? w_se : 0);
        if (sum >= threshold) result |= mask;
    }
    return result;
}

// --- Setup ------------------------------------------------------------------
void setup() {
    am.config.RotatePanel = false;
    loadConfig();
    am.Init();

    Wire.setClock(400000);

    am.AttachClockHandler(onClockInput);
    am.AttachResetHandler(onResetInput);

    am.eb.setClickHandler(onEncoderClick);
    am.eb.setEncoderHandler(onEncoderTurn);
    am.eb.setEncoderPressedHandler(onEncoderPressedTurn);
    am.eb.setLongPressHandler(onEncoderLongPress);

    am.display.setTextSize(1);
    am.display.setTextColor(SSD1306_WHITE);

    uint16_t seed = analogRead(A7);
    randomSeed(seed);
    lfsr = (uint8_t)(seed ^ (seed >> 8));
    if (lfsr == 0) lfsr = 0xA3;
}

// --- Loop -------------------------------------------------------------------
void loop() {
    am.ProcessInputs();
    handleEncoder();
    clearExpiredTriggers();

    bool doG1, doG2;
    noInterrupts();
    doG1 = randomizeG1Pending; randomizeG1Pending = false;
    doG2 = randomizeG2Pending; randomizeG2Pending = false;
    interrupts();
    if (doG1) {
        g1_x = random(0, GRID_W);
        g1_y = random(0, GRID_H);
        displayDirty = true;
    }
    if (doG2) {
        g2_x = random(0, GRID_W);
        g2_y = random(0, GRID_H);
        displayDirty = true;
    }

    if (displayDirty && (millis() - lastDrawMs >= MIN_REFRESH_INTERVAL_MS)) {
        updateDisplay();
        displayDirty = false;
        lastDrawMs = millis();
    }

    if (configDirty && (millis() - configDirtyMs) >= CONFIG_SAVE_DELAY_MS) {
        saveConfig();
        configDirty = false;
    }
}

// --- Trigger expiry ---------------------------------------------------------
void clearExpiredTriggers() {
    if (outputMode == OUTPUT_MODE_FLIP) return;
    unsigned long now = millis();
    for (uint8_t i = 0; i < arythmatik::OUTPUT_COUNT; i++) {
        unsigned long t;
        uint16_t len;
        noInterrupts();
        t   = triggerTimers[i];
        len = gateLengths[i];
        interrupts();
        if (t == 0 || (now - t) < len) continue;

        noInterrupts();
        if (triggerTimers[i] == t) {
            triggerTimers[i] = 0;
            interrupts();
            am.outputs[i].Low();
        } else {
            interrupts();
        }
    }
}

// --- Reset ------------------------------------------------------------------
void resetSequencer() {
    noInterrupts();
    g1_step = 0;
    g2_step = 0;
    g1_clkCount = 0;
    g2_clkCount = 0;
    oledClockCounter = 0;
    displayDirty = true;
    interrupts();
}

// --- Cursor movement (with anchor + wrap) -----------------------------------
static int wrapMod(int v, int m) {
    int r = v % m;
    if (r < 0) r += m;
    return r;
}

static void moveCursors(int xDelta, int yDelta) {
    int8_t* activeX = (currentState == STATE_PLAY_G1) ? &g1_x : &g2_x;
    int8_t* activeY = (currentState == STATE_PLAY_G1) ? &g1_y : &g2_y;
    int8_t* otherX  = (currentState == STATE_PLAY_G1) ? &g2_x : &g1_x;
    int8_t* otherY  = (currentState == STATE_PLAY_G1) ? &g2_y : &g1_y;

    if (cursorsAnchored) {
        int newAX = wrapMod((int)*activeX + xDelta, GRID_W);
        int newAY = wrapMod((int)*activeY + yDelta, GRID_H);
        int newOX = wrapMod((int)*otherX  + xDelta, GRID_W);
        int newOY = wrapMod((int)*otherY  + yDelta, GRID_H);
        if (newAX == *activeX && newAY == *activeY) return;
        *activeX = newAX; *activeY = newAY;
        *otherX  = newOX; *otherY  = newOY;
    } else {
        int newAX = constrain((int)*activeX + xDelta, 0, GRID_W - 1);
        int newAY = constrain((int)*activeY + yDelta, 0, GRID_H - 1);
        if (newAX == *activeX && newAY == *activeY) return;
        *activeX = newAX; *activeY = newAY;
    }
    markConfigDirty();
    displayDirty = true;
}

// --- Click dispatch ---------------------------------------------------------
static void handleSingleClick() {
    if (currentState == STATE_PLAY_G1)       { currentState = STATE_PLAY_G2; displayDirty = true; }
    else if (currentState == STATE_PLAY_G2)  { currentState = STATE_PLAY_G1; displayDirty = true; }
    else if (currentState == STATE_MENU)     { menuParam = (MenuParam)((menuParam + 1) % MENU_COUNT); displayDirty = true; }
    else if (currentState == STATE_PROB)     { probParam = (probParam + 1) % PROB_PARAM_COUNT; displayDirty = true; }
}

static void handleDoubleClick() {
    if (currentState == STATE_PLAY_G1 || currentState == STATE_PLAY_G2) {
        cursorsAnchored = !cursorsAnchored;
        markConfigDirty();
        displayDirty = true;
    }
}

static void handleTripleClick() {
    if (currentState == STATE_PLAY_G1 || currentState == STATE_PLAY_G2) {
        prevPlayState = currentState;
        currentState = STATE_PROB;
        probParam = 0;
        displayDirty = true;
    }
}

// --- Encoder / UI -----------------------------------------------------------
void handleEncoder() {
    if (encoderLongPressFlag) {
        encoderLongPressFlag = false;
        if (currentState == STATE_MENU || currentState == STATE_PROB) {
            saveConfig();
            configDirty = false;
            currentState = prevPlayState;
        } else {
            prevPlayState = currentState;
            currentState = STATE_MENU;
            menuParam = MENU_ROTATE;
            menuViewStart = 0;
        }
        singleClickFlag = doubleClickFlag = tripleClickFlag = false;
        displayDirty = true;
    }

    if (tripleClickFlag) {
        tripleClickFlag = false;
        handleTripleClick();
    } else if (doubleClickFlag) {
        doubleClickFlag = false;
        handleDoubleClick();
    } else if (singleClickFlag) {
        singleClickFlag = false;
        handleSingleClick();
    }

    if (pendingTicks == 0 && pendingPressedTicks == 0) return;
    int yDelta = pendingTicks;
    int xDelta = pendingPressedTicks;
    pendingTicks = 0;
    pendingPressedTicks = 0;

    if (currentState == STATE_MENU) {
        int d = yDelta + xDelta;
        if (d == 0) return;
        switch (menuParam) {
            case MENU_ROTATE:
                am.config.RotatePanel = !am.config.RotatePanel;
                am.display.setRotation(am.config.RotatePanel ? 2 : 0);
                break;
            case MENU_REVERSE_ENC:
                am.config.ReverseEncoder = !am.config.ReverseEncoder;
                break;
            case MENU_G1_DIV:
                g1_div = constrain((int)g1_div + d, 1, MAX_DIV);
                break;
            case MENU_G1_FILL:
                g1_fill = constrain((int)g1_fill + d, 0, MAX_FILL);
                break;
            case MENU_G2_DIV:
                g2_div = constrain((int)g2_div + d, 1, MAX_DIV);
                break;
            case MENU_G2_FILL:
                g2_fill = constrain((int)g2_fill + d, 0, MAX_FILL);
                break;
            case MENU_LENGTH:
                noInterrupts();
                seqLength = (seqLength == 32) ? 16 : 32;
                if (g1_step >= seqLength) g1_step = 0;
                if (g2_step >= seqLength) g2_step = 0;
                interrupts();
                break;
            case MENU_RST_MODE: {
                int nm = (int)rstMode + ((d > 0) ? 1 : -1);
                while (nm < 0) nm += RST_MODE_COUNT;
                while (nm >= RST_MODE_COUNT) nm -= RST_MODE_COUNT;
                rstMode = (uint8_t)nm;
                noInterrupts();
                g1_clkCount = 0;
                g2_clkCount = 0;
                interrupts();
                break;
            }
            case MENU_OUTPUT_MODE: {
                int nm = (int)outputMode + ((d > 0) ? 1 : -1);
                while (nm < 0) nm += OUTPUT_MODE_COUNT;
                while (nm >= OUTPUT_MODE_COUNT) nm -= OUTPUT_MODE_COUNT;
                outputMode = (uint8_t)nm;
                noInterrupts();
                flipStates = 0;
                for (uint8_t i = 0; i < arythmatik::OUTPUT_COUNT; i++) {
                    triggerTimers[i] = 0;
                    gateLengths[i] = TRIGGER_LENGTH_MS;
                }
                interrupts();
                for (uint8_t i = 0; i < arythmatik::OUTPUT_COUNT; i++) {
                    am.outputs[i].Low();
                }
                break;
            }
            case MENU_RESET_NOW:
                resetSequencer();
                break;
            default: break;
        }
        markConfigDirty();
        displayDirty = true;
        return;
    }

    if (currentState == STATE_PROB) {
        int d = yDelta + xDelta;
        if (d == 0) return;
        volatile uint8_t* target = (probParam < 3) ? &g1_prob[probParam]
                                                   : &g2_prob[probParam - 3];
        *target = constrain((int)*target + d, 0, MAX_PROB);
        markConfigDirty();
        displayDirty = true;
        return;
    }

    moveCursors(xDelta, yDelta);
}

// --- Display ----------------------------------------------------------------
void updateDisplay() {
    am.display.clearDisplay();
    switch (currentState) {
        case STATE_MENU:
            drawMenu();
            break;
        case STATE_PROB:
            drawGridMap();      // base layer
            drawProbOverlay();  // centered modal box on top
            break;
        default:
            drawGridMap();
            break;
    }
    am.display.display();
}

// --- Grid rendering --------------------------------------------------------
// Cursor shapes at the new 3 × 3 size.
//   filled   : the active grid's cursor
//   hollow   : the inactive grid's cursor
//   anchored : dotted square (4 corners + centre) for either cursor
//              when both are locked together
static inline void drawCursorFilled(int px, int py) {
    am.display.fillRect(px - 1, py - 1, 3, 3, SSD1306_WHITE);
}
static inline void drawCursorHollow(int px, int py) {
    am.display.drawRect(px - 1, py - 1, 3, 3, SSD1306_WHITE);
}
static inline void drawCursorAnchored(int px, int py) {
    am.display.drawPixel(px - 1, py - 1, SSD1306_WHITE);
    am.display.drawPixel(px + 1, py - 1, SSD1306_WHITE);
    am.display.drawPixel(px,     py,     SSD1306_WHITE);
    am.display.drawPixel(px - 1, py + 1, SSD1306_WHITE);
    am.display.drawPixel(px + 1, py + 1, SSD1306_WHITE);
}

// Draw one half-grid: 16 × 8 dots + its own cursor at the given style.
// startX selects which half the grid lives in.
static void drawHalfGrid(int startX, int cursorX, int cursorY, uint8_t style) {
    for (int y = 0; y < GRID_H; y++) {
        int py = SPLIT_START_Y + y * SPLIT_SPACING_Y;
        for (int x = 0; x < GRID_W; x++) {
            am.display.drawPixel(startX + x * SPLIT_SPACING_X, py, SSD1306_WHITE);
        }
    }
    int cpx = startX  + cursorX * SPLIT_SPACING_X;
    int cpy = SPLIT_START_Y + cursorY * SPLIT_SPACING_Y;
    switch (style) {
        case 0: drawCursorFilled(cpx, cpy);   break;   // active
        case 1: drawCursorHollow(cpx, cpy);   break;   // inactive
        case 2: drawCursorAnchored(cpx, cpy); break;   // anchored (linked)
    }
}

void drawGridMap() {
    // Vertical divider.
    am.display.drawFastVLine(SPLIT_DIVIDER_X, 0, 64, SSD1306_WHITE);

    // Decide cursor style per half. Anchored overrides active/inactive
    // because the user cares more about "they move together" at a glance
    // than which specific one would lead a non-anchored move.
    uint8_t g1Style, g2Style;
    if (cursorsAnchored) {
        g1Style = g2Style = 2;
    } else {
        g1Style = (currentState == STATE_PLAY_G1) ? 0 : 1;
        g2Style = (currentState == STATE_PLAY_G2) ? 0 : 1;
    }

    drawHalfGrid(SPLIT_START_X_LEFT,  g1_x, g1_y, g1Style);
    drawHalfGrid(SPLIT_START_X_RIGHT, g2_x, g2_y, g2Style);
}

// --- Mode labels -----------------------------------------------------------
static const __FlashStringHelper* rstModeLabel() {
    switch (rstMode) {
        case RST_MODE_RESET:     return F("reset");
        case RST_MODE_CLK_G2:    return F("clk-G2");
        case RST_MODE_RAND_G1:   return F("rnd-G1");
        case RST_MODE_RAND_G2:   return F("rnd-G2");
        case RST_MODE_RAND_BOTH: return F("rnd-12");
        default:                 return F("?");
    }
}

static const __FlashStringHelper* outputModeLabel() {
    switch (outputMode) {
        case OUTPUT_MODE_TRIG: return F("trig");
        case OUTPUT_MODE_GATE: return F("gate");
        case OUTPUT_MODE_FLIP: return F("flip");
        default:               return F("?");
    }
}

// --- Menu rendering --------------------------------------------------------
static void drawMenuItem(uint8_t itemIdx, int y) {
    am.display.setCursor(0, y);
    am.display.print(menuParam == itemIdx ? F(">") : F(" "));
    switch (itemIdx) {
        case MENU_ROTATE:
            am.display.print(F("OLED: "));
            am.display.print(am.config.RotatePanel ? F("180") : F("0"));
            break;
        case MENU_REVERSE_ENC:
            am.display.print(F("Enc: "));
            am.display.print(am.config.ReverseEncoder ? F("rev") : F("fwd"));
            break;
        case MENU_G1_DIV:
            am.display.print(F("G1 clk /"));
            am.display.print(g1_div);
            break;
        case MENU_G1_FILL:
            am.display.print(F("G1 fill "));
            am.display.print(g1_fill);
            break;
        case MENU_G2_DIV:
            am.display.print(F("G2 clk /"));
            am.display.print(g2_div);
            break;
        case MENU_G2_FILL:
            am.display.print(F("G2 fill "));
            am.display.print(g2_fill);
            break;
        case MENU_LENGTH:
            am.display.print(F("Length: "));
            am.display.print(seqLength);
            break;
        case MENU_RST_MODE:
            am.display.print(F("RST: "));
            am.display.print(rstModeLabel());
            break;
        case MENU_OUTPUT_MODE:
            am.display.print(F("Out: "));
            am.display.print(outputModeLabel());
            break;
        case MENU_RESET_NOW:
            am.display.print(F("Reset (turn)"));
            break;
    }
}

void drawMenu() {
    if (menuParam < menuViewStart) menuViewStart = menuParam;
    if (menuParam >= menuViewStart + MENU_VISIBLE_ROWS) {
        menuViewStart = menuParam - MENU_VISIBLE_ROWS + 1;
    }
    for (uint8_t row = 0; row < MENU_VISIBLE_ROWS; row++) {
        uint8_t itemIdx = menuViewStart + row;
        if (itemIdx >= MENU_COUNT) break;
        drawMenuItem(itemIdx, row * 8);
    }
}

// --- Probability overlay ---------------------------------------------------
// Real centered overlay: BLACK fill clears the grid behind, WHITE border
// frames the box, text inside renders probability values per voice.
void drawProbOverlay() {
    const int boxX = 14;
    const int boxY = 6;
    const int boxW = 100;
    const int boxH = 52;

    am.display.fillRect(boxX, boxY, boxW, boxH, SSD1306_BLACK);
    am.display.drawRect(boxX, boxY, boxW, boxH, SSD1306_WHITE);

    am.display.setCursor(boxX + 36, boxY + 3);
    am.display.print(F("PROB"));

    am.display.setCursor(boxX + 32, boxY + 14);
    am.display.print(F("G1  G2"));

    const char* voiceLabel[3] = { "BD", "SD", "HH" };
    for (uint8_t v = 0; v < 3; v++) {
        int rowY = boxY + 24 + v * 8;
        am.display.setCursor(boxX + 8, rowY);
        am.display.print(voiceLabel[v]);
        am.display.print(F(":"));
        am.display.setCursor(boxX + 30, rowY);
        am.display.print(probParam == v ? F(">") : F(" "));
        am.display.print(g1_prob[v]);
        am.display.setCursor(boxX + 60, rowY);
        am.display.print(probParam == v + 3 ? F(">") : F(" "));
        am.display.print(g2_prob[v]);
    }
}
