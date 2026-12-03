#include "LGT8F_Compat.h"  // Nano + LGT8F328P from one .hex (chip setup, EEPROM) - must be the first include
#include "ModuleSetup.h"  // encoder direction and panel orientation, saved for the whole module
#include "src/libmodulove/arythmatik.h"
#include <avr/pgmspace.h>
#include <util/atomic.h>
#include <FastGPIO.h>

/*
 * xRoads - two events and a fate that may swap them (inspired by Geodesics Fate). beta b2.
 *
 * Two fixed 16-step gate patterns stand in for the two event inputs (the A-RYTH-MATIK has no CV
 * inputs). On every clock a roll of fate decides whether the two events swap places: the chance
 * is FREE WILL, shifted by CHOICES DEPTH (chance = FREE WILL + CHOICES DEPTH / 4, 0..100 %).
 *
 * Timing: the roll, the routing and the outputs all happen in the pin-change interrupt, right on
 * the clock edge; Timer2 ends the 20 ms gates. The display shows the latest step (it skips steps
 * when the clock is faster than the display).
 *
 * Outputs (20 ms gates from the clock edge):
 *   OUT1 / OUT2  event 1 / event 2 after fate (swapped when fate altered the step)
 *   OUT3 / OUT4  pattern A / pattern B as they are (before fate)
 *   OUT5         every clock
 *   OUT6         fate altered (the events were swapped on this step)
 * CLK in: one step per rising edge.
 * RST in: step 0 at once (it plays as a clock does) and the statistics start over. A clock edge
 *         up to 5 ms after the reset is that same step, so reset + clock together = step 0 and
 *         the next clock = step 1.
 *
 * Encoder:
 *   turn          select FREE WILL or CHOICES DEPTH; while editing: change it (turn fast = bigger steps)
 *   click         edit the selected parameter / done
 *   press + turn  change the selected parameter in steps of 10
 *   double click  clear the statistics (a click within 3 s brings them back)
 *   hold 0.75 s   force fate: every step is altered while the button stays down
 *   8 s untouched the selection goes away
 * Settings are saved 3 s after the last change.
 *
 * Telemetry: with TELEMETRY defined the module streams its state over USB serial (115200 baud) for
 * the web dashboard and takes SET commands. The serial port uses D0/D1 = the LED4/LED5 pins, so
 * those two LEDs stay off in such a build.
 */

// Configuration flags
//#define ENCODER_REVERSED
//#define ROTATE_PANEL
//#define TELEMETRY
// Both flags only give the start values until a module setup is saved (ModuleSetup.h: hold the
// button while switching on).

// The CI builds the reversed .hex with -DENCODER_REVERSED (REVERSE_ENCODER is accepted too).
#if defined(REVERSE_ENCODER) && !defined(ENCODER_REVERSED)
#define ENCODER_REVERSED
#endif

// Physical pins of the panel the normal way up. An upside-down panel (module setup) is handled in
// writeOutputs() and onInputChange(): OUT1-3 / LED1-3 <-> OUT4-6 / LED4-6, CLK <-> RST.
#define OUT1_PIN 5
#define OUT2_PIN 6
#define OUT3_PIN 7
#define OUT4_PIN 8
#define OUT5_PIN 9
#define OUT6_PIN 10
#define LED1_PIN 14
#define LED2_PIN 15
#define LED3_PIN 16
#define LED4_PIN 0  // LED4/LED5 share D0/D1 with the serial port
#define LED5_PIN 1
#define LED6_PIN 17
typedef FastGPIO::Pin<OUT1_PIN> PinOut1;
typedef FastGPIO::Pin<OUT2_PIN> PinOut2;
typedef FastGPIO::Pin<OUT3_PIN> PinOut3;
typedef FastGPIO::Pin<OUT4_PIN> PinOut4;
typedef FastGPIO::Pin<OUT5_PIN> PinOut5;
typedef FastGPIO::Pin<OUT6_PIN> PinOut6;
typedef FastGPIO::Pin<LED1_PIN> PinLed1;
typedef FastGPIO::Pin<LED2_PIN> PinLed2;
typedef FastGPIO::Pin<LED3_PIN> PinLed3;
typedef FastGPIO::Pin<LED4_PIN> PinLed4;
typedef FastGPIO::Pin<LED5_PIN> PinLed5;
typedef FastGPIO::Pin<LED6_PIN> PinLed6;
typedef FastGPIO::Pin<4> PinClkLed;

// With TELEMETRY the serial port owns D0/D1: the LEDs on those pins are left alone.
#ifdef TELEMETRY
#define LED_FREE(pin) ((pin) > 1)
#else
#define LED_FREE(pin) true
#endif

using namespace modulove;
using namespace arythmatik;

// 16-step gate patterns standing in for the event 1 / event 2 inputs (step 0 = the top bit).
#define PATTERN_A 0b1010101010101010
#define PATTERN_B 0b1001001000100010
#define STEPS 16

#define RESET_WINDOW_US 5000UL  // a CLK edge this soon after RST is the reset's step
#define INTRO_MS 1500           // start screen
#define FLASH_MS 140            // a step stays lit on the display at least this long
#define IDLE_MS 8000            // no encoder action for 8 s: the selection goes away
#define UNDO_MS 3000            // "STATS CLEARED": a click within 3 s brings them back
#define SAVE_DELAY_MS 3000      // an EEPROM write stalls an LGT8F ~46 ms: save once, later
#define LONG_PRESS_MS 750
#define DCLICK_MS 220           // multi-click interval (double click = clear the statistics)
#define HOLD_BAR_MS 150         // the hold bar appears after this

// Timer2 = gate length: a CTC tick of 0.5 ms that runs while a gate is high (as in Fungi).
#define T2_TICK_HZ 2000UL
#if F_CPU / T2_TICK_HZ <= 256
#define T2_PRESCALER 1UL
#define T2_CS_BITS (_BV(CS20))
#elif F_CPU / T2_TICK_HZ / 8 <= 256
#define T2_PRESCALER 8UL
#define T2_CS_BITS (_BV(CS21))
#elif F_CPU / T2_TICK_HZ / 32 <= 256
#define T2_PRESCALER 32UL
#define T2_CS_BITS (_BV(CS21) | _BV(CS20))
#elif F_CPU / T2_TICK_HZ / 64 <= 256
#define T2_PRESCALER 64UL
#define T2_CS_BITS (_BV(CS22))
#elif F_CPU / T2_TICK_HZ / 128 <= 256
#define T2_PRESCALER 128UL
#define T2_CS_BITS (_BV(CS22) | _BV(CS20))
#else
#error "F_CPU too high for the Timer2 gate tick"
#endif
#define T2_OCR (F_CPU / T2_TICK_HZ / T2_PRESCALER - 1)  // 249 at 16 and 32 MHz
#define GATE_TICKS 40                                   // 20 ms, as the concept version

// Display layout
#define CY 28        // circle centres
#define CX1 25
#define CX2 103
#define CR 10
#define RIBBON_X 58  // pattern ribbon: 16 columns of 4 px
#define ROW_FW 45    // parameter rows
#define ROW_CD 55
#define POPUP_Y 40   // value box (rises from the bottom edge)
#define POPUP_H 24
#define POPUP_STEP 8 // px per frame of its slide

// Types first: the Arduino IDE puts its generated prototypes above the first function.
// Settings, saved in EEPROM as one block (EEPROM.put = one page swap on the LGT8F).
struct FateSettings {
  char magic[4];     // "FAT1"
  int8_t freeWill;   // 0..100 %
  int8_t depth;      // CHOICES DEPTH, -100..100 %
};

enum : uint8_t { UI_PLAY, UI_SELECT, UI_EDIT };  // no highlight / item highlighted / value box open
enum : uint8_t { P_FREEWILL, P_DEPTH, P_COUNT };
enum : uint8_t { MSG_NONE, MSG_CLEARED, MSG_RESTORED };

Arythmatik hw;

FateSettings settings = { { 'F', 'A', 'T', '1' }, 50, 0 };
bool settingsDirty = false;
uint32_t settingsChangedAt;

// Shared between the interrupts and the main loop.
volatile uint16_t fateThr = 128;   // a step is altered when its roll (0..255) is below this (0..256)
volatile bool forceFate = false;   // hold: every step is altered
volatile uint8_t gateMask;         // outputs high right now, bit 0 = OUT1
volatile uint8_t stepSeq;          // +1 per step played
volatile uint8_t lastStep;         // the step played last, 0..15
volatile uint8_t lastBits;         // its outputs, bit 0 = OUT1 .. bit 5 = OUT6
volatile uint32_t clockCount;      // steps since RST / clearing the statistics
volatile uint32_t alterCount;      // ... of them altered

// Interrupt-only state (the PCINT and Timer2 interrupts never interrupt each other).
uint8_t gateTicks[6];  // Timer2 ticks until each output's gate ends
uint8_t pinsPrev;      // PINB at the last pin change
uint8_t nextStep;      // the step the next clock plays
uint32_t resetUs;      // last RST rising edge
bool resetWindow;      // the next CLK edge may still belong to the last reset
uint32_t fateRng;      // xorshift32 for the rolls

// Display / UI (main loop only).
uint8_t uiMode = UI_PLAY;
uint8_t focus = P_FREEWILL;
uint8_t popupHide = POPUP_H;  // px of the value box below the screen edge (POPUP_H = closed)
uint8_t msg = MSG_NONE;
uint32_t msgUntil;
uint32_t undoClocks, undoAlters;  // the statistics before they were cleared
bool introOn = true;
bool redraw = true;
bool pressTurned;                 // the button went down and the encoder turned since
uint32_t introUntil;
uint32_t lastTurnMs;
uint8_t shownSeq;                 // the step the display shows (stepSeq when it was latched)
uint8_t shownStep = 0xFF;         // 0xFF = nothing played yet
uint8_t shownBits;
uint32_t shownAt;                 // when it was latched (the flash and the ripple run from here)

// ---------- outputs and steps (interrupt side) ----------

uint8_t ms;  // module setup: MS_ENC, MS_PANEL (ModuleSetup.h); set once in setup()

// Six outputs and their LEDs, bit 0 = OUT1. FastGPIO writes are single sbi/cbi instructions:
// fast, and safe next to the main loop. Upside-down panel: OUT1-3 <-> OUT4-6 with their LEDs.
static inline void writeOutputs(uint8_t g) {
  if (ms & MS_PANEL) g = ((g & 0x07) << 3) | ((g >> 3) & 0x07);
  PinOut1::setOutputValue(g & 0x01);
  if (LED_FREE(LED1_PIN)) PinLed1::setOutputValue(g & 0x01);
  PinOut2::setOutputValue(g & 0x02);
  if (LED_FREE(LED2_PIN)) PinLed2::setOutputValue(g & 0x02);
  PinOut3::setOutputValue(g & 0x04);
  if (LED_FREE(LED3_PIN)) PinLed3::setOutputValue(g & 0x04);
  PinOut4::setOutputValue(g & 0x08);
  if (LED_FREE(LED4_PIN)) PinLed4::setOutputValue(g & 0x08);
  PinOut5::setOutputValue(g & 0x10);
  if (LED_FREE(LED5_PIN)) PinLed5::setOutputValue(g & 0x10);
  PinOut6::setOutputValue(g & 0x20);
  if (LED_FREE(LED6_PIN)) PinLed6::setOutputValue(g & 0x20);
}

// The gates of one step: high now, each one ends 20 ms later (Timer2). A gate that fires again
// while it is still high stays high and ends 20 ms after the last step.
static void fireGates(uint8_t bits) {
  uint8_t was = gateMask;
  uint8_t bit = 1;
  for (uint8_t ch = 0; ch < 6; ch++, bit <<= 1) {
    if (bits & bit) gateTicks[ch] = GATE_TICKS;
  }
  uint8_t m = was | bits;
  gateMask = m;
  writeOutputs(m);
  if (!was) {  // the tick starts in phase with this step
    TCNT2 = 0;
    TIFR2 = _BV(OCF2A);
    TIMSK2 = _BV(OCIE2A);
  }
}

// xorshift32: shifts and XORs only, cheap enough for the interrupt.
static uint8_t fateRoll() {
  uint32_t x = fateRng;
  x ^= x << 13;
  x ^= x >> 17;
  x ^= x << 5;
  fateRng = x;
  return (uint8_t)(x >> 24);
}

// One step: the two patterns, the roll of fate, the outputs.
static void playStep(uint8_t s) {
  uint16_t m = 0x8000 >> s;
  bool a = PATTERN_A & m;
  bool b = PATTERN_B & m;
  bool alter = fateRoll() < fateThr;
  if (forceFate) alter = true;
  uint8_t bits = 0x10;               // OUT5: every clock
  if (alter ? b : a) bits |= 0x01;   // OUT1: event 1 after fate
  if (alter ? a : b) bits |= 0x02;   // OUT2: event 2 after fate
  if (a) bits |= 0x04;               // OUT3 / OUT4: the patterns as they are
  if (b) bits |= 0x08;
  if (alter) bits |= 0x20;           // OUT6: fate altered
  fireGates(bits);
  lastStep = s;
  lastBits = bits;
  stepSeq++;
  clockCount++;
  if (alter) alterCount++;
}

static void onReset() {
  clockCount = 0;
  alterCount = 0;
  playStep(0);
  nextStep = 1;
  resetUs = micros();
  resetWindow = true;
}

static void onClock() {
  if (resetWindow) {
    resetWindow = false;
    if (micros() - resetUs < RESET_WINDOW_US) return;  // reset + clock together: this edge is step 0
  }
  uint8_t s = nextStep;
  playStep(s);
  nextStep = (s + 1) & (STEPS - 1);
}

// libmodulove's ISR(PCINT0_vect) calls this on every pin change of CLK or RST.
void onInputChange() {
  uint8_t pins = PINB;
  uint8_t rose = pins & ~pinsPrev;
  uint8_t changed = pins ^ pinsPrev;
  pinsPrev = pins;
  uint8_t clkBit = (ms & MS_PANEL) ? _BV(3) : _BV(5);  // CLK in D13 = PB5 (turned panel: D11 = PB3)
  uint8_t rstBit = (ms & MS_PANEL) ? _BV(5) : _BV(3);
  if (changed & clkBit) PinClkLed::setOutputValue(pins & clkBit);  // CLK LED mirrors CLK in
  if (rose & rstBit) onReset();  // reset first: a clock edge in the same interrupt is its step
  if (rose & clkBit) onClock();
}

// End of the 20 ms gates. The tick stops when no gate is left.
ISR(TIMER2_COMPA_vect) {
  uint8_t m = gateMask, ended = 0;
  uint8_t bit = 1;
  for (uint8_t ch = 0; ch < 6; ch++, bit <<= 1) {
    if (!(m & bit)) continue;
    if (gateTicks[ch] && --gateTicks[ch]) continue;
    ended |= bit;
  }
  if (ended) {
    m &= ~ended;
    gateMask = m;
    writeOutputs(m);
  }
  if (!m) TIMSK2 = 0;
}

// Start Timer2 (gate ends) and the CLK/RST handler.
static void startClock() {
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    TIMSK2 = 0;  // Timer2: CTC tick, its interrupt is on only while a gate is high
    TCCR2A = _BV(WGM21);
    TCCR2B = T2_CS_BITS;
    OCR2A = T2_OCR;
    TCNT2 = 0;
    pinsPrev = PINB;
    hw.AttachClockHandler(onInputChange);  // libmodulove calls it on every CLK/RST pin change
  }
}

// ---------- fate (main loop) ----------

// The chance of fate in 1/256: FREE WILL + CHOICES DEPTH / 4, 0..256 (256 = always).
static uint16_t fateThreshold() {
  int16_t t = (int16_t)settings.freeWill * 256 / 100 + (int16_t)settings.depth * 64 / 100;
  return constrain(t, 0, 256);
}

static uint8_t fatePercent() {
  return (fateThreshold() * 100 + 128) >> 8;
}

static void applyFate() {
  uint16_t t = fateThreshold();
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    fateThr = t;
  }
}

// Altered steps in % of the steps since RST / clearing, -1 = no step yet.
static int8_t alteredPercent() {
  uint32_t c, a;
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    c = clockCount;
    a = alterCount;
  }
  if (!c) return -1;
  while (c > 0xFFFFFFUL) {  // a * 100 must not overflow
    c >>= 1;
    a >>= 1;
  }
  return (a * 100 + c / 2) / c;
}

// ---------- settings ----------
void loadSettings() {
  FateSettings st;
  EEPROM.get(0, st);
  if (st.magic[0] != 'F' || st.magic[1] != 'A' || st.magic[2] != 'T' || st.magic[3] != '1') return;
  if (st.freeWill >= 0 && st.freeWill <= 100) settings.freeWill = st.freeWill;
  if (st.depth >= -100 && st.depth <= 100) settings.depth = st.depth;
}

void saveSettings() {
  EEPROM.put(0, settings);  // one block (an LGT8F stalls ~46 ms per EEPROM write)
  settingsDirty = false;
}

void settingsChanged() {
  settingsDirty = true;
  settingsChangedAt = millis();
}

// ---------- encoder ----------

static int8_t paramValue(uint8_t p) {
  return (p == P_FREEWILL) ? settings.freeWill : settings.depth;
}

static void setParam(uint8_t p, int16_t v) {
  if (p == P_FREEWILL) {
    settings.freeWill = constrain(v, 0, 100);
  } else {
    settings.depth = constrain(v, -100, 100);
  }
  applyFate();
  settingsChanged();
}

// Multiples of 10 below / above x (also for negative x).
static int16_t floor10(int16_t x) {
  return (x >= 0) ? x / 10 * 10 : -((-x + 9) / 10 * 10);
}

static int16_t encoderInc(EncoderButton &eb) {
  int16_t inc = eb.increment();
  if (!(ms & MS_ENC)) inc = -inc;  // hw.eb counts the other way round than a normal encoder
  return inc;
}

// An encoder or button action: the start screen ends, the display follows.
static void uiAction() {
  introOn = false;
  redraw = true;
}

// Turn: select (no value box) or change the value (value box). Turning fast = steps of 2 or 5.
void onTurn(EncoderButton &eb) {
  int16_t inc = encoderInc(eb);
  if (inc == 0) return;
  uiAction();
  uint32_t now = millis();
  uint32_t dt = now - lastTurnMs;
  lastTurnMs = now;
  if (uiMode == UI_EDIT) {
    uint16_t perDetent = (dt > 1000 ? 1000 : dt) / (inc > 0 ? inc : -inc);
    int8_t mult = (perDetent < 60) ? 5 : (perDetent < 150) ? 2 : 1;
    setParam(focus, paramValue(focus) + inc * mult);
  } else if (uiMode == UI_PLAY) {
    uiMode = UI_SELECT;  // the first detent only shows the selection
  } else {
    focus = (inc > 0) ? P_DEPTH : P_FREEWILL;  // two rows: turn right = down
  }
}

// Press + turn: steps of 10 (to the next multiple of 10), the value box shows it.
void onPressTurn(EncoderButton &eb) {
  int16_t inc = encoderInc(eb);
  pressTurned = true;
  if (inc == 0) return;
  uiAction();
  uiMode = UI_EDIT;
  int16_t v = paramValue(focus);
  for (; inc > 0; inc--) v = floor10(v) + 10;
  for (; inc < 0; inc++) v = -floor10(-v) - 10;
  setParam(focus, v);
  lastTurnMs = 0;  // the next plain turn starts slow
}

void onPressed(EncoderButton &) {
  pressTurned = false;  // the hold bar starts
  redraw = true;
}

// Click: undo a clearing that is still on the display; otherwise edit on / off.
void onClick(EncoderButton &) {
  uiAction();
  if (msg == MSG_CLEARED) {
    ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
      clockCount += undoClocks;  // steps played since the clearing stay counted
      alterCount += undoAlters;
    }
    msg = MSG_RESTORED;
    msgUntil = millis() + 1000;
    return;
  }
  uiMode = (uiMode == UI_EDIT) ? UI_SELECT : UI_EDIT;
}

// Double click: clear the statistics (undo: click while the message shows).
void onDoubleClick(EncoderButton &) {
  uiAction();
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    undoClocks = clockCount;
    undoAlters = alterCount;
    clockCount = 0;
    alterCount = 0;
  }
  msg = MSG_CLEARED;
  msgUntil = millis() + UNDO_MS;
}

// Hold: force fate until the button is released (the loop ends it).
void onLongPress(EncoderButton &) {
  uiAction();
  forceFate = true;
}

void onIdle(EncoderButton &) {
  uiMode = UI_PLAY;
  redraw = true;
}

// ---------- display ----------

static void printAt(int16_t x, int16_t y, const __FlashStringHelper *s) {
  hw.display.setCursor(x, y);
  hw.display.print(s);
}

// Number with an optional + sign, right-aligned at xr (size 1 or 2).
static void printNumRight(int16_t xr, int16_t y, int16_t v, bool sign, uint8_t size) {
  char buf[6];
  uint8_t n = 0;
  if (v < 0) {
    buf[n++] = '-';
    v = -v;
  } else if (sign && v > 0) {
    buf[n++] = '+';
  }
  itoa(v, buf + n, 10);
  hw.display.setTextSize(size);
  hw.display.setCursor(xr - (int16_t)strlen(buf) * 6 * size, y);
  hw.display.print(buf);
  hw.display.setTextSize(1);
}

// Top right: the two patterns, 16 columns, the step that played inverted; below the altered
// steps in % (or the chance of fate while a value is edited, or FORCED while held).
static void drawRibbon(bool editing) {
  Adafruit_SSD1306 &d = hw.display;
  for (uint8_t s = 0; s < STEPS; s++) {
    int16_t x = RIBBON_X + 4 * s;
    uint16_t m = 0x8000 >> s;
    if (PATTERN_A & m) d.fillRect(x, 1, 3, 2, WHITE); else d.drawPixel(x + 1, 2, WHITE);
    if (PATTERN_B & m) d.fillRect(x, 4, 3, 2, WHITE); else d.drawPixel(x + 1, 4, WHITE);
  }
  if (shownStep < STEPS) d.fillRect(RIBBON_X + 4 * shownStep - 1, 0, 5, 7, INVERSE);
  if (forceFate) {
    d.fillRect(RIBBON_X - 2, 8, 40, 8, WHITE);
    d.setTextColor(BLACK);
    printAt(RIBBON_X + 1, 8, F("FORCED"));
    d.setTextColor(WHITE);
    return;
  }
  if (editing) {
    printAt(RIBBON_X, 8, F("fate"));
    printNumRight(RIBBON_X + 54, 8, fatePercent(), false, 1);
    printAt(RIBBON_X + 54, 8, F("%"));
    return;
  }
  bool flash = (shownBits & 0x20) && millis() - shownAt < FLASH_MS;
  if (flash) {
    d.fillRect(RIBBON_X - 2, 7, 21, 9, WHITE);
    d.setTextColor(BLACK);
  }
  printAt(RIBBON_X + 1, 8, F("ALT"));
  d.setTextColor(WHITE);
  int8_t pc = alteredPercent();
  if (pc < 0) {
    printAt(RIBBON_X + 42, 8, F("--%"));
  } else {
    printNumRight(RIBBON_X + 54, 8, pc, false, 1);
    printAt(RIBBON_X + 54, 8, F("%"));
  }
}

// The two events: filled while their gate is lit, a ripple runs out after the step. Between
// them an X when fate altered the routing, two lines (straight through) while a plain step is lit.
static void drawEvents() {
  Adafruit_SSD1306 &d = hw.display;
  uint32_t age = millis() - shownAt;
  bool lit = shownStep < STEPS && age < FLASH_MS;
  uint8_t ripple = (age < FLASH_MS) ? 1 + age * 3 / FLASH_MS : 0;  // 1..3 px
  const int16_t cx[2] = { CX1, CX2 };
  for (uint8_t e = 0; e < 2; e++) {
    d.drawCircle(cx[e], CY, CR, WHITE);
    if (lit && (shownBits & (1 << e))) {
      d.fillCircle(cx[e], CY, CR - 2, WHITE);
      d.drawCircle(cx[e], CY, CR + ripple, WHITE);
    }
    if (shownStep < STEPS && (shownBits & (4 << e))) d.fillRect(cx[e] - 1, CY + CR + 2, 2, 2, WHITE);  // raw pattern
  }
  printAt(1, CY - 3, F("E1"));
  printAt(116, CY - 3, F("E2"));
  const int16_t x0 = CX1 + CR + 5, x1 = CX2 - CR - 5;
  if (shownBits & 0x20) {
    d.drawLine(x0, CY - 7, x1, CY + 7, WHITE);
    d.drawLine(x0, CY + 7, x1, CY - 7, WHITE);
    if (lit) {  // bold while lit
      d.drawLine(x0, CY - 6, x1, CY + 8, WHITE);
      d.drawLine(x0, CY + 8, x1, CY - 6, WHITE);
    }
  } else if (lit) {
    d.drawFastHLine(x0 + 2, CY - 3, x1 - x0 - 3, WHITE);
    d.drawFastHLine(x0 + 2, CY + 3, x1 - x0 - 3, WHITE);
  }
}

// A value bar: bipolar bars fill from the centre.
static void drawBar(int16_t x, int16_t y, int16_t w, int16_t h, int8_t v, bool bipolar) {
  Adafruit_SSD1306 &d = hw.display;
  d.drawRect(x, y, w, h, WHITE);
  int16_t inner = w - 2;
  if (!bipolar) {
    d.fillRect(x + 1, y + 1, (int32_t)inner * v / 100, h - 2, WHITE);
    return;
  }
  int16_t c = x + w / 2;
  int16_t f = (int32_t)(inner / 2) * v / 100;
  if (f >= 0) d.fillRect(c, y + 1, f, h - 2, WHITE);
  else d.fillRect(c + f, y + 1, -f, h - 2, WHITE);
  d.drawFastVLine(c, y - 1, h + 2, WHITE);
}

static void drawParamRow(uint8_t p, int16_t y) {
  Adafruit_SSD1306 &d = hw.display;
  bool sel = uiMode != UI_PLAY && focus == p;
  if (sel) {
    d.fillRect(0, y - 1, 14, 9, WHITE);
    d.setTextColor(BLACK);
  }
  printAt(1, y, p == P_FREEWILL ? F("FW") : F("CD"));
  d.setTextColor(WHITE);
  int8_t v = paramValue(p);
  drawBar(17, y, 80, 7, v, p == P_DEPTH);
  printNumRight(122, y, v, p == P_DEPTH, 1);
  printAt(122, y, F("%"));
}

// Value box: name, value, bar. Rises from the bottom edge (popupHide px are still below it).
static void drawPopup() {
  Adafruit_SSD1306 &d = hw.display;
  int16_t y = POPUP_Y + popupHide;
  d.fillRect(0, y, 128, POPUP_H, BLACK);
  d.drawFastHLine(0, y, 128, WHITE);
  d.drawFastVLine(0, y, POPUP_H, WHITE);
  d.drawFastVLine(127, y, POPUP_H, WHITE);
  printAt(4, y + 2, focus == P_FREEWILL ? F("FREE WILL") : F("CHOICES DEPTH"));
  int8_t v = paramValue(focus);
  printNumRight(52, y + 10, v, focus == P_DEPTH, 2);
  printAt(53, y + 17, F("%"));
  drawBar(62, y + 13, 61, 7, v, focus == P_DEPTH);
}

static void drawIntro() {
  Adafruit_SSD1306 &d = hw.display;
  d.setTextSize(3);
  printAt(10, 6, F("xRoads"));
  d.setTextSize(1);
  d.drawCircle(46, 42, 6, WHITE);
  d.fillCircle(82, 42, 6, WHITE);
  d.drawLine(55, 37, 73, 47, WHITE);
  d.drawLine(55, 47, 73, 37, WHITE);
  printAt(43, 55, F("beta b2"));
}

// Draw the screen and send it. False = not shown (try again).
static bool drawScreen() {
  Adafruit_SSD1306 &d = hw.display;
  d.clearDisplay();
  d.setTextSize(1);
  d.setTextColor(WHITE);
  d.setTextWrap(false);
  if (introOn) {
    drawIntro();
    return i2cGuardShow(d);
  }
  bool editing = uiMode == UI_EDIT;
  d.setTextSize(1, 2);  // tall title, ends before the pattern ribbon (x 58)
  printAt(0, 0, F("xRoads"));
  d.setTextSize(1);
  drawRibbon(editing);
  drawEvents();
  drawParamRow(P_FREEWILL, ROW_FW);
  drawParamRow(P_DEPTH, ROW_CD);
  if (popupHide < POPUP_H) drawPopup();
  if (msg != MSG_NONE) {  // message over the title
    d.fillRect(0, 0, 128, 17, WHITE);
    d.setTextColor(BLACK);
    if (msg == MSG_CLEARED) {
      printAt(25, 1, F("STATS CLEARED"));
      printAt(22, 9, F("click = undo"));
    } else {
      printAt(22, 5, F("STATS RESTORED"));
    }
    d.setTextColor(WHITE);
  }
  // Hold bar along the bottom edge: says what holding does and fills up to it.
  if (hw.eb.isPressed() && !pressTurned && !forceFate) {
    uint32_t t = hw.eb.currentDuration();
    if (t >= HOLD_BAR_MS) {
      d.fillRect(30, 51, 68, 11, BLACK);
      d.drawRect(30, 51, 68, 11, WHITE);
      printAt(35, 53, F("FORCE FATE"));
      d.fillRect(0, 62, (t >= LONG_PRESS_MS) ? 128 : t * 128 / LONG_PRESS_MS, 2, WHITE);
    }
  }
  return i2cGuardShow(d);
}

// ---------- telemetry (only with TELEMETRY) ----------
#ifdef TELEMETRY
// A small serial port instead of Arduino's Serial (which takes 157 bytes of RAM): 115200 baud
// 8N1, sending waits for the UART (main loop only: the outputs run in interrupts), receiving
// goes through a 16-byte buffer filled by the RX interrupt.
#define RX_SIZE 16
volatile uint8_t rxBuf[RX_SIZE];
volatile uint8_t rxHead, rxTail;
ISR(USART_RX_vect) {
  uint8_t c = UDR0;
  uint8_t h = (rxHead + 1) & (RX_SIZE - 1);
  if (h != rxTail) {  // (full: the byte is dropped)
    rxBuf[rxHead] = c;
    rxHead = h;
  }
}
class TelemetryPort : public Print {
 public:
  using Print::write;
  void begin() {
    UBRR0 = (F_CPU / 4 / 115200 - 1) / 2;  // double speed: 16 at 16 MHz, 115200 + 2.1 % as Arduino's
    UCSR0A = _BV(U2X0);
    UCSR0C = _BV(UCSZ01) | _BV(UCSZ00);
    UCSR0B = _BV(RXEN0) | _BV(TXEN0) | _BV(RXCIE0);  // takes D0/D1 over from the LEDs
  }
  size_t write(uint8_t c) override {
    while (!(UCSR0A & _BV(UDRE0))) {}
    UDR0 = c;
    return 1;
  }
  bool available() {
    return rxHead != rxTail;
  }
  char read() {
    uint8_t t = rxTail;
    char c = rxBuf[t];
    rxTail = (t + 1) & (RX_SIZE - 1);
    return c;
  }
};
TelemetryPort Port;

// Protocol of the concept version (fw 0..255, dep -128..127, as the web dashboard expects):
//   out: HELLO fate arythmatik 0.2 | STATE step=N fw=N dep=N clk=N alt=N lat=0|1 e1=0|1 e2=0|1
//        EV clock | EV alter | OK <ack> | ERR <msg>
//   in:  HELLO? | PING | START | STOP | SET fw <0..255> | SET dep <-128..127>
#define STATE_INTERVAL_MS 100
char serialBuf[32];
uint8_t serialIdx;
bool telemetryOn = true;
uint32_t lastStateMs;
uint8_t telemetrySeq;

static void serialHello() {
  Port.println(F("HELLO fate arythmatik 0.2"));
}

static int16_t fwRaw() {
  return ((int16_t)settings.freeWill * 255 + 50) / 100;
}

static int16_t depRaw() {
  return (int16_t)settings.depth * 127 / 100;
}

static void handleSet(char *args) {
  char *sp = strchr(args, ' ');
  if (!sp) {
    Port.println(F("ERR badset"));
    return;
  }
  *sp = 0;
  int16_t v = atoi(sp + 1);
  if (strcmp_P(args, PSTR("fw")) == 0) {
    v = constrain(v, 0, 255);
    setParam(P_FREEWILL, (v * 100 + 127) / 255);
    Port.print(F("OK fw="));
    Port.println(fwRaw());
  } else if (strcmp_P(args, PSTR("dep")) == 0) {
    v = constrain(v, -128, 127);
    setParam(P_DEPTH, (v * 100 + (v < 0 ? -63 : 63)) / 127);
    Port.print(F("OK dep="));
    Port.println(depRaw());
  } else {
    Port.println(F("ERR unknownparam"));
  }
  redraw = true;
}

static void handleLine(char *line) {
  if (strncmp_P(line, PSTR("HELLO?"), 6) == 0) serialHello();
  else if (strncmp_P(line, PSTR("PING"), 4) == 0) Port.println(F("OK pong"));
  else if (strncmp_P(line, PSTR("START"), 5) == 0) {
    telemetryOn = true;
    Port.println(F("OK start"));
  } else if (strncmp_P(line, PSTR("STOP"), 4) == 0) {
    telemetryOn = false;
    Port.println(F("OK stop"));
  } else if (strncmp_P(line, PSTR("SET "), 4) == 0) handleSet(line + 4);
  else Port.println(F("ERR unknowncmd"));
}

static void telemetry() {
  while (Port.available()) {
    char c = Port.read();
    if (c == '\n' || c == '\r') {
      if (serialIdx) {
        serialBuf[serialIdx] = 0;
        handleLine(serialBuf);
        serialIdx = 0;
      }
    } else if (serialIdx < sizeof(serialBuf) - 1) {
      serialBuf[serialIdx++] = c;
    }
  }
  if (!telemetryOn) return;
  uint8_t seq, bits, next;
  uint32_t clk, alt;
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    seq = stepSeq;
    bits = lastBits;
    next = nextStep;
    clk = clockCount;
    alt = alterCount;
  }
  if (seq != telemetrySeq) {  // one EV line per step the loop saw (steps it missed are not repeated)
    telemetrySeq = seq;
    Port.println(F("EV clock"));
    if (bits & 0x20) Port.println(F("EV alter"));
  }
  uint32_t now = millis();
  if (now - lastStateMs < STATE_INTERVAL_MS) return;
  lastStateMs = now;
  Port.print(F("STATE step="));
  Port.print(next);
  Port.print(F(" fw="));
  Port.print(fwRaw());
  Port.print(F(" dep="));
  Port.print(depRaw());
  Port.print(F(" clk="));
  Port.print(clk);
  Port.print(F(" alt="));
  Port.print(alt);
  Port.print(F(" lat="));
  Port.print((bits & 0x20) ? 1 : 0);
  Port.print(F(" e1="));
  Port.print((bits & 0x01) ? 1 : 0);
  Port.print(F(" e2="));
  Port.println((bits & 0x02) ? 1 : 0);
}
#endif

void setup() {
  // Encoder direction and panel orientation (setup screen with the button held at power-on).
  ms = moduleSetup(hw.display);
  hw.config.RotatePanel = ms & MS_PANEL;  // libmodulove turns the display; the pins are set here

  loadSettings();

  i2cGuardBegin();  // a stuck display bus can no longer freeze the module
  hw.Init();

  // Outputs and LEDs as outputs. xRoads sets them itself (FastGPIO): libmodulove's rotated pin
  // table has OUT4 on D1 instead of D5.
  PinOut1::setOutputLow();
  PinOut2::setOutputLow();
  PinOut3::setOutputLow();
  PinOut4::setOutputLow();
  PinOut5::setOutputLow();
  PinOut6::setOutputLow();
  if (LED_FREE(LED1_PIN)) PinLed1::setOutputLow();
  if (LED_FREE(LED2_PIN)) PinLed2::setOutputLow();
  if (LED_FREE(LED3_PIN)) PinLed3::setOutputLow();
  if (LED_FREE(LED4_PIN)) PinLed4::setOutputLow();
  if (LED_FREE(LED5_PIN)) PinLed5::setOutputLow();
  if (LED_FREE(LED6_PIN)) PinLed6::setOutputLow();
  PinClkLed::setOutputLow();
#ifdef TELEMETRY
  Port.begin();
  serialHello();
#endif

  // libmodulove's encoder (D2/D3, switch D12); xRoads creates no second one on the same pins.
  hw.eb.setDebounceInterval(5);
  hw.eb.setMultiClickInterval(DCLICK_MS);
  hw.eb.setLongClickDuration(LONG_PRESS_MS);
  hw.eb.setIdleTimeout(IDLE_MS);
  hw.eb.setEncoderHandler(onTurn);
  hw.eb.setEncoderPressedHandler(onPressTurn);
  hw.eb.setPressedHandler(onPressed);
  hw.eb.setClickHandler(onClick);
  hw.eb.setDoubleClickHandler(onDoubleClick);
  hw.eb.setLongPressHandler(onLongPress);
  hw.eb.setIdleHandler(onIdle);

  uint32_t seed = chipRandomSeed();
  fateRng = seed ? seed : 0x2545F491UL;  // xorshift must not start at 0
  applyFate();
  startClock();  // clock, reset and the gates run from here on (also during the start screen)
  introUntil = millis() + INTRO_MS;
}

void loop() {
  static uint32_t lastDrawMs;

  hw.eb.update();
  uint32_t now = millis();

  if (forceFate && !hw.eb.isPressed()) {  // hold released: fate goes back to its chance
    forceFate = false;
    redraw = true;
  }
  if (introOn && (int32_t)(now - introUntil) >= 0) {
    introOn = false;
    redraw = true;
  }

  // The latest step for the display (steps the display could not keep up with are skipped).
  uint8_t seq, step, bits;
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    seq = stepSeq;
    step = lastStep;
    bits = lastBits;
  }
  if (seq != shownSeq) {
    shownSeq = seq;
    shownStep = step;
    shownBits = bits;
    shownAt = now;
    redraw = true;
  }
  if (now - shownAt < FLASH_MS + 40) redraw = true;  // flash and ripple, then one frame to clear them
  if (msg != MSG_NONE && (int32_t)(now - msgUntil) >= 0) {
    msg = MSG_NONE;
    redraw = true;
  }
  // Value box slides in / out.
  uint8_t target = (uiMode == UI_EDIT) ? 0 : POPUP_H;
  if (popupHide != target) redraw = true;
  if (hw.eb.isPressed() && !pressTurned && !forceFate) redraw = true;  // hold bar

  // Save when no gate is high (the LGT8F's ~46 ms stall would make it longer), at the latest 2 s later.
  if (settingsDirty && now - settingsChangedAt >= SAVE_DELAY_MS
      && (!gateMask || now - settingsChangedAt >= SAVE_DELAY_MS + 2000)) {
    saveSettings();
  }

#ifdef TELEMETRY
  telemetry();
#endif

  if (redraw || now - lastDrawMs >= 500) {  // (500 ms: the altered % stays fresh)
    if (popupHide > target) popupHide = (popupHide - target > POPUP_STEP) ? popupHide - POPUP_STEP : target;
    else if (popupHide < target) popupHide = (target - popupHide > POPUP_STEP) ? popupHide + POPUP_STEP : target;
    redraw = false;
    lastDrawMs = now;
    if (!drawScreen()) redraw = true;  // display bus guard skipped it: try again
  }
}
