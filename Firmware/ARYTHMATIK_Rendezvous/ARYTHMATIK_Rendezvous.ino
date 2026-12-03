#include "LGT8F_Compat.h"  // Nano + LGT8F328P from one .hex (chip setup, EEPROM) - must be the first include
#include "ModuleSetup.h"  // encoder direction and panel orientation, saved for the whole module
#include "src/libmodulove/arythmatik.h"
#include <avr/pgmspace.h>
#include <util/atomic.h>
#include <FastGPIO.h>

/*
 * Rendezvous - a relativistic dual clock (after the Twin Paradox module of Geodesics). beta b2.
 *
 * Two twins share one master beat, but each completes its cycle in its own number of beats: the
 * reference twin in DurRef beats, the traveler in DurTrav beats. They meet when both cycles
 * start on the same beat (every LCM(DurRef, DurTrav) beats). On every beat two rolls:
 *   TravP  chance that the traveler travels: it picks a new cycle length (2..8 beats, never the
 *          one it has)
 *   SwapP  chance that the twins swap identities (the other one travels from then on)
 * Each twin's cycle position is the beat number since RST counted in its cycle length, so a new
 * length takes effect at once.
 *
 * Timing: the beats, the rolls and the outputs happen in interrupts: on the CLK edge (pin-change
 * interrupt) or on the internal clock (Timer1 compare match). Timer2 ends the 15 ms triggers.
 * The display shows the latest beat (it skips beats when the clock is faster than the display).
 *
 * Outputs (15 ms triggers on the beat):
 *   OUT1 / OUT2  twin 1 / twin 2 starts its cycle
 *   OUT3         MEET: both start on this beat
 *   OUT4         SYNC: every beat
 *   OUT5         TRAVEL: the traveler took a new cycle length on this beat
 *   OUT6         SWAP: the twins swapped identities on this beat
 * Clock source (Src): AUTO = the CLK input while a clock comes (a rising edge within 2 s), the
 *   internal clock (BPM) otherwise; INT = internal clock only, CLK is ignored; EXT = CLK only.
 * RST in: beat 0 at once (both twins start: MEET) and the internal clock starts over. A clock edge
 *         up to 5 ms after the reset is that same beat, so reset + clock together = beat 0 and
 *         the next clock = beat 1.
 *
 * Encoder:
 *   turn          select a parameter; while editing: change it (turn fast = bigger steps)
 *   click         edit the selected parameter / done
 *   press + turn  big steps: BPM by 10, durations through 1 2 3 4 6 8 12 16, chances by 10 %
 *   double click  twins home: on the next beat both start again (beat 0), no swap, the traveler
 *                 back at DurTrav
 *   hold 0.75 s   next chaos level for TravP / SwapP: 0/0, 25/10, 50/25, 75/50 % (a click
 *                 within 3 s brings the old values back)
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
// Both flags only give the start values until a module setup is saved (ModuleSetup.h: hold the
// button while switching on).
//#define TELEMETRY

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

#define MIN_BPM 40
#define MAX_BPM 240
#define DUR_MAX 16              // DurRef / DurTrav 1..16 beats
#define TRAV_MIN 2              // a travel picks 2..8 beats
#define TRAV_MAX 8
#define EXT_TIMEOUT_US 2000000UL  // external clock = a CLK rising edge within the last 2 s
#define RESET_WINDOW_US 5000UL    // a CLK edge this soon after RST is the reset's beat
#define INTRO_MS 1500             // start screen
#define FLASH_MS 150              // an event is shown inverted this long ...
#define GLOW_MS 450               // ... and framed until this
#define IDLE_MS 8000              // no encoder action for 8 s: the selection goes away
#define UNDO_MS 3000              // a chaos level can be undone with a click this long
#define HOME_MS 1500
#define SAVE_DELAY_MS 3000        // an EEPROM write stalls an LGT8F ~46 ms: save once, later
#define LONG_PRESS_MS 750
#define DCLICK_MS 220             // multi-click interval (double click = twins home)
#define HOLD_BAR_MS 150           // the hold bar appears after this

// Internal clock = Timer1 in CTC mode, one compare match per beat (60 s / BPM).
// The prescaler is chosen from F_CPU so the slowest tempo fits 16 bits (16 MHz Nano, 32 MHz LGT).
#if (F_CPU / 256UL * 60UL / MIN_BPM) <= 65536UL
#define T1_DIV 256UL
#define T1_CS _BV(CS12)
#else
#define T1_DIV 1024UL
#define T1_CS (_BV(CS12) | _BV(CS10))
#endif
#define T1_BEAT_TICKS_1BPM (F_CPU / T1_DIV * 60UL)  // Timer1 counts per beat at 1 BPM

// Timer2 = trigger length: a CTC tick of 0.5 ms that runs while a trigger is high (as in Fungi).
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
#error "F_CPU too high for the Timer2 trigger tick"
#endif
#define T2_OCR (F_CPU / T2_TICK_HZ / T2_PRESCALER - 1)  // 249 at 16 and 32 MHz
#define TRIG_TICKS 30                                   // 15 ms, as the concept version
#define CH_CLKLED 6                                     // trigger channel 6 = CLK LED (internal beats)

// Display layout
#define STRIP_X 13   // the twins' cycle strips
#define STRIP_W 88
#define ROW_T1 10
#define ROW_T2 19
#define ROW_EV 28    // events
#define GRID_Y 40    // parameter grid: 3 rows of 8 px
#define POPUP_Y 38   // value box (rises from the bottom edge)
#define POPUP_H 26
#define POPUP_STEP 9 // px per frame of its slide

// Types first: the Arduino IDE puts its generated prototypes above the first function.
// Settings, saved in EEPROM as one block (EEPROM.put = one page swap on the LGT8F).
struct TwinSettings {
  char magic[4];    // "TWP1"
  uint8_t bpm;      // internal tempo, MIN_BPM..MAX_BPM
  uint8_t durRef;   // 1..16 beats
  uint8_t durTrav;  // 1..16 beats
  uint8_t travP;    // 0..100 % per beat
  uint8_t swapP;    // 0..100 % per beat
  uint8_t src;      // SRC_AUTO / SRC_INT / SRC_EXT
};

enum : uint8_t { SRC_AUTO, SRC_INT, SRC_EXT, SRC_COUNT };
enum : uint8_t { UI_PLAY, UI_SELECT, UI_EDIT };  // no highlight / item highlighted / value box open
// Parameters in the order of the grid (left column, right column, row by row).
enum : uint8_t { P_BPM, P_SRC, P_REF, P_TRAV, P_TRAVP, P_SWAPP, P_COUNT };
enum : uint8_t { MSG_NONE, MSG_HOME, MSG_CHAOS, MSG_RESTORED };

Arythmatik hw;

TwinSettings settings = { { 'T', 'W', 'P', '1' }, 120, 4, 5, 13, 6, SRC_AUTO };
bool settingsDirty = false;
uint32_t settingsChangedAt;

// Chaos levels (TravP, SwapP), the button modes of the MOD1 version.
const uint8_t CHAOS[4][2] PROGMEM = { { 0, 0 }, { 25, 10 }, { 50, 25 }, { 75, 50 } };
// Press + turn on DurRef / DurTrav goes through these.
const uint8_t DUR_STEPS[8] PROGMEM = { 1, 2, 3, 4, 6, 8, 12, 16 };
// The parameters: label in the grid, name in the value box.
const char PARAM_LABELS[P_COUNT][8] PROGMEM = { "BPM", "Src", "DurRef", "DurTrav", "TravP", "SwapP" };
const char PARAM_NAMES[P_COUNT][15] PROGMEM = { "TEMPO", "CLOCK SOURCE", "REFERENCE TIME", "TRAVELER TIME",
                                                "TRAVEL CHANCE", "SWAP CHANCE" };

// Shared between the interrupts and the main loop.
volatile uint8_t durRefV = 4;      // the reference cycle (DurRef)
volatile uint8_t durTravV = 5;     // DurTrav: where the traveler comes home to
volatile uint8_t curTrav = 5;      // the traveler's cycle now
volatile bool swapped = false;     // identities swapped: twin 1 is the traveler
volatile uint16_t travThr, swapThr;  // a roll (0..255) below this travels / swaps (0..256)
volatile uint8_t srcV = SRC_AUTO;
volatile bool homePending = false; // double click: the next beat is beat 0 at home
volatile bool extClock = false;    // a CLK rising edge came within the last 2 s
volatile uint32_t extPeriodUs = 0; // time between the last two CLK edges, 0 = not known yet
volatile uint32_t beatCount;       // beats since RST (the next beat has this number)
volatile uint8_t beatSeq;          // +1 per beat
volatile uint8_t lastBits;         // outputs of the last beat, bit 0 = OUT1
volatile uint8_t trigMask;         // triggers high right now, bit 0 = OUT1, bit 6 = CLK LED

// Interrupt-only state (the PCINT, Timer1 and Timer2 interrupts never interrupt each other).
uint8_t phaseOf[DUR_MAX];  // beat number mod d for d = 1..16 (index d - 1)
uint8_t trigTicks[7];      // Timer2 ticks until each trigger ends
uint8_t pinsPrev;          // PINB at the last pin change
uint32_t lastClkUs;        // last CLK rising edge
uint32_t resetUs;          // last RST rising edge
bool resetWindow;          // the next CLK edge may still belong to the last reset
uint32_t twinRng;          // xorshift32 for the rolls

// Display / UI (main loop only).
uint8_t uiMode = UI_PLAY;
uint8_t focus = P_BPM;
uint8_t popupHide = POPUP_H;  // px of the value box below the screen edge (POPUP_H = closed)
uint8_t msg = MSG_NONE;
uint8_t chaosLevel;           // the level the last hold set
uint8_t undoTravP, undoSwapP; // TravP / SwapP before it
uint32_t msgUntil;
bool introOn = true;
bool redraw = true;
bool pressTurned;             // the button went down and the encoder turned since
uint32_t introUntil;
uint32_t lastTurnMs;
uint8_t shownSeq;             // beatSeq of the beat the display shows
uint32_t beatAt, meetAt, travAt, swapAt;  // when the display saw these events
bool seenMeet, seenTrav, seenSwap;        // ... at least once

// ---------- outputs and beats (interrupt side) ----------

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

// The triggers of one beat: high now, each one ends 15 ms later (Timer2). A trigger that fires
// again while it is still high stays high and ends 15 ms after the last beat. Bit 6 = CLK LED.
static void fireTriggers(uint8_t bits) {
  uint8_t was = trigMask;
  uint8_t bit = 1;
  for (uint8_t ch = 0; ch < 7; ch++, bit <<= 1) {
    if (bits & bit) trigTicks[ch] = TRIG_TICKS;
  }
  uint8_t m = was | bits;
  trigMask = m;
  writeOutputs(m);
  if (bits & _BV(CH_CLKLED)) PinClkLed::setOutputValueHigh();
  if (!was) {  // the tick starts in phase with this beat
    TCNT2 = 0;
    TIFR2 = _BV(OCF2A);
    TIMSK2 = _BV(OCIE2A);
  }
}

// xorshift32: shifts and XORs only, cheap enough for the interrupt.
static uint8_t twinRoll() {
  uint32_t x = twinRng;
  x ^= x << 13;
  x ^= x >> 17;
  x ^= x << 5;
  twinRng = x;
  return (uint8_t)(x >> 24);
}

// A travel: a new cycle length 2..8, never the one the traveler has (8 x 8 bit multiply only).
static uint8_t travelTo(uint8_t cur) {
  uint8_t r = twinRoll();
  if (cur >= TRAV_MIN && cur <= TRAV_MAX) {
    uint8_t v = TRAV_MIN + (((uint16_t)r * (TRAV_MAX - TRAV_MIN)) >> 8);  // one of the 6 others
    return (v >= cur) ? v + 1 : v;
  }
  return TRAV_MIN + (((uint16_t)r * (TRAV_MAX - TRAV_MIN + 1)) >> 8);
}

// The internal clock drives the beats right now (the CLK LED then shows them).
static inline bool internalDrives() {
  uint8_t s = srcV;
  return s == SRC_INT || (s == SRC_AUTO && !extClock);
}

// One beat: the rolls, the twins' cycle positions, the triggers.
static void playBeat() {
  uint8_t bits = 0x08;  // OUT4 SYNC: every beat
  if (homePending) {    // twins home: beat 0, no swap, the traveler at DurTrav, no rolls
    homePending = false;
    for (uint8_t i = 0; i < DUR_MAX; i++) phaseOf[i] = 0;
    beatCount = 0;
    swapped = false;
    curTrav = durTravV;
  } else {
    if (twinRoll() < travThr) {
      curTrav = travelTo(curTrav);
      bits |= 0x10;  // OUT5 TRAVEL
    }
    if (twinRoll() < swapThr) {
      swapped = !swapped;
      bits |= 0x20;  // OUT6 SWAP
    }
  }
  uint8_t ref = durRefV, trav = curTrav;
  bool sw = swapped;
  bool start1 = phaseOf[(sw ? trav : ref) - 1] == 0;
  bool start2 = phaseOf[(sw ? ref : trav) - 1] == 0;
  if (start1) bits |= 0x01;               // OUT1 twin 1
  if (start2) bits |= 0x02;               // OUT2 twin 2
  if (start1 && start2) bits |= 0x04;     // OUT3 MEET
  if (internalDrives()) bits |= _BV(CH_CLKLED);
  fireTriggers(bits);
  for (uint8_t i = 0; i < DUR_MAX; i++) {  // next beat number mod 1..16
    uint8_t p = phaseOf[i] + 1;
    phaseOf[i] = (p > i) ? 0 : p;
  }
  beatCount++;
  lastBits = bits;
  beatSeq++;
}

static void onReset() {
  for (uint8_t i = 0; i < DUR_MAX; i++) phaseOf[i] = 0;
  beatCount = 0;
  playBeat();
  resetUs = micros();
  resetWindow = true;
  TCNT1 = 0;  // the internal clock starts over: its next beat comes one full period after the reset
  TIFR1 = _BV(OCF1A);
}

static void onClock() {
  uint32_t now = micros();
  if (extClock) extPeriodUs = now - lastClkUs;
  lastClkUs = now;
  extClock = true;
  if (srcV == SRC_INT) return;  // CLK is ignored (but still seen)
  if (resetWindow) {
    resetWindow = false;
    if (now - resetUs < RESET_WINDOW_US) return;  // reset + clock together: this edge is beat 0
  }
  playBeat();
}

// libmodulove's ISR(PCINT0_vect) calls this on every pin change of CLK or RST.
void onInputChange() {
  uint8_t pins = PINB;
  uint8_t rose = pins & ~pinsPrev;
  uint8_t changed = pins ^ pinsPrev;
  pinsPrev = pins;
  uint8_t clkBit = (ms & MS_PANEL) ? _BV(3) : _BV(5);  // CLK in D13 = PB5 (turned panel: D11 = PB3)
  uint8_t rstBit = (ms & MS_PANEL) ? _BV(5) : _BV(3);
  if ((changed & clkBit) && srcV != SRC_INT) PinClkLed::setOutputValue(pins & clkBit);  // CLK LED mirrors CLK in
  if (rose & rstBit) onReset();  // reset first: a clock edge in the same interrupt is its beat
  if (rose & clkBit) onClock();
}

// Internal clock: one compare match per beat. Timer1 always runs; it plays beats only while the
// internal clock drives them.
ISR(TIMER1_COMPA_vect) {
  uint32_t now = micros();
  if (resetWindow && now - resetUs >= RESET_WINDOW_US) resetWindow = false;
  if (extClock && now - lastClkUs >= EXT_TIMEOUT_US) {
    extClock = false;  // no CLK edge for 2 s: in AUTO the internal clock takes over
    extPeriodUs = 0;
    if (!(trigMask & _BV(CH_CLKLED))) PinClkLed::setOutputLow();
  }
  if (!internalDrives()) return;
  playBeat();
}

// End of the 15 ms triggers. The tick stops when no trigger is left.
ISR(TIMER2_COMPA_vect) {
  uint8_t m = trigMask, ended = 0;
  uint8_t bit = 1;
  for (uint8_t ch = 0; ch < 7; ch++, bit <<= 1) {
    if (!(m & bit)) continue;
    if (trigTicks[ch] && --trigTicks[ch]) continue;
    ended |= bit;
  }
  if (ended) {
    m &= ~ended;
    trigMask = m;
    writeOutputs(m);
    if (ended & _BV(CH_CLKLED)) PinClkLed::setOutputLow();
  }
  if (!m) TIMSK2 = 0;
}

static uint16_t tempoTop(uint8_t bpm) {
  return (uint16_t)(T1_BEAT_TICKS_1BPM / bpm - 1);
}

// Start Timer1 (internal clock), Timer2 (trigger ends) and the CLK/RST handler.
static void startClock() {
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    TCCR1A = 0;  // Arduino set Timer1 up for PWM on D9/D10; Rendezvous doesn't use analogWrite()
    TCCR1B = 0;
    TCNT1 = 0;
    OCR1A = tempoTop(settings.bpm);
    TIFR1 = _BV(OCF1A);
    TIMSK1 = _BV(OCIE1A);
    TCCR1B = _BV(WGM12) | T1_CS;  // CTC, TOP = OCR1A
    TIMSK2 = 0;  // Timer2: CTC tick, its interrupt is on only while a trigger is high
    TCCR2A = _BV(WGM21);
    TCCR2B = T2_CS_BITS;
    OCR2A = T2_OCR;
    TCNT2 = 0;
    pinsPrev = PINB;
    hw.AttachClockHandler(onInputChange);  // libmodulove calls it on every CLK/RST pin change
  }
}

// ---------- settings -> interrupt side (main loop) ----------

static uint16_t chanceThreshold(uint8_t pc) {
  return (uint16_t)pc * 256 / 100;  // 0..256 (256 = every beat)
}

static void applyTempo() {
  uint16_t top = tempoTop(settings.bpm);
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    OCR1A = top;
    if (TCNT1 > top) TCNT1 = 0;  // past the new TOP it would count up to 0xFFFF first
  }
}

static void applyChances() {
  uint16_t t = chanceThreshold(settings.travP), s = chanceThreshold(settings.swapP);
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    travThr = t;
    swapThr = s;
  }
}

static void applySource() {
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    srcV = settings.src;
    TCNT1 = 0;  // the internal clock starts its beat from here (no burst of beats)
    TIFR1 = _BV(OCF1A);
  }
}

static void applyAll() {
  durRefV = settings.durRef;
  durTravV = settings.durTrav;
  curTrav = settings.durTrav;
  applyChances();
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    srcV = settings.src;
  }
}

// ---------- settings ----------
void loadSettings() {
  TwinSettings st;
  EEPROM.get(0, st);
  if (st.magic[0] != 'T' || st.magic[1] != 'W' || st.magic[2] != 'P' || st.magic[3] != '1') return;
  if (st.bpm >= MIN_BPM && st.bpm <= MAX_BPM) settings.bpm = st.bpm;
  if (st.durRef >= 1 && st.durRef <= DUR_MAX) settings.durRef = st.durRef;
  if (st.durTrav >= 1 && st.durTrav <= DUR_MAX) settings.durTrav = st.durTrav;
  if (st.travP <= 100) settings.travP = st.travP;
  if (st.swapP <= 100) settings.swapP = st.swapP;
  if (st.src < SRC_COUNT) settings.src = st.src;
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

static uint8_t paramValue(uint8_t p) {
  switch (p) {
    case P_BPM: return settings.bpm;
    case P_SRC: return settings.src;
    case P_REF: return settings.durRef;
    case P_TRAV: return settings.durTrav;
    case P_TRAVP: return settings.travP;
    default: return settings.swapP;
  }
}

static uint8_t paramMin(uint8_t p) {
  return (p == P_BPM) ? MIN_BPM : (p == P_REF || p == P_TRAV) ? 1 : 0;
}

static uint8_t paramMax(uint8_t p) {
  return (p == P_BPM) ? MAX_BPM : (p == P_SRC) ? SRC_COUNT - 1 : (p == P_REF || p == P_TRAV) ? DUR_MAX : 100;
}

static void setParam(uint8_t p, int16_t v) {
  if (p == P_SRC) {  // the source goes round
    while (v < 0) v += SRC_COUNT;
    settings.src = v % SRC_COUNT;
    applySource();
    settingsChanged();
    return;
  }
  v = constrain(v, (int16_t)paramMin(p), (int16_t)paramMax(p));
  switch (p) {
    case P_BPM:
      settings.bpm = v;
      applyTempo();
      break;
    case P_REF:
      settings.durRef = v;
      durRefV = v;
      break;
    case P_TRAV:
      settings.durTrav = v;
      durTravV = v;
      curTrav = v;  // the traveler takes the new length at once (as the concept version)
      break;
    case P_TRAVP:
      settings.travP = v;
      applyChances();
      break;
    default:
      settings.swapP = v;
      applyChances();
      break;
  }
  settingsChanged();
}

// Multiples of 10 below x.
static int16_t floor10(int16_t x) {
  return x / 10 * 10;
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

// Turn: select (no value box) or change the value (value box). Turning fast on BPM, TravP and
// SwapP = steps of 2 or 5.
void onTurn(EncoderButton &eb) {
  int16_t inc = encoderInc(eb);
  if (inc == 0) return;
  uiAction();
  uint32_t now = millis();
  uint32_t dt = now - lastTurnMs;
  lastTurnMs = now;
  if (uiMode == UI_EDIT) {
    int8_t mult = 1;
    if (focus == P_BPM || focus == P_TRAVP || focus == P_SWAPP) {
      uint16_t perDetent = (dt > 1000 ? 1000 : dt) / (inc > 0 ? inc : -inc);
      mult = (perDetent < 60) ? 5 : (perDetent < 150) ? 2 : 1;
    } else if (focus == P_SRC) {
      inc = (inc > 0) ? 1 : -1;
    }
    setParam(focus, (int16_t)paramValue(focus) + inc * mult);
  } else if (uiMode == UI_PLAY) {
    uiMode = UI_SELECT;  // the first detent only shows the selection
  } else {
    int16_t f = (int16_t)focus + inc;
    focus = constrain(f, 0, P_COUNT - 1);
  }
}

// Press + turn: big steps, the value box shows it.
void onPressTurn(EncoderButton &eb) {
  int16_t inc = encoderInc(eb);
  pressTurned = true;
  if (inc == 0) return;
  uiAction();
  uiMode = UI_EDIT;
  int16_t v = paramValue(focus);
  int8_t dir = (inc > 0) ? 1 : -1;
  uint8_t n = (inc > 0) ? inc : -inc;
  while (n--) {
    if (focus == P_REF || focus == P_TRAV) {  // through 1 2 3 4 6 8 12 16
      uint8_t i = 0;
      while (i < 7 && pgm_read_byte(&DUR_STEPS[i]) < v) i++;  // first step >= v
      if (dir > 0) {
        if (pgm_read_byte(&DUR_STEPS[i]) == v && i < 7) i++;
      } else {
        i = (i > 0) ? i - 1 : 0;
      }
      v = pgm_read_byte(&DUR_STEPS[i]);
    } else if (focus == P_SRC) {
      v += dir;
    } else {
      v = (dir > 0) ? floor10(v) + 10 : floor10(v + 9) - 10;  // to the next multiple of 10
    }
  }
  setParam(focus, v);
  lastTurnMs = 0;  // the next plain turn starts slow
}

void onPressed(EncoderButton &) {
  pressTurned = false;  // the hold bar starts
  redraw = true;
}

// Click: undo a chaos level that is still on the display; otherwise edit on / off.
void onClick(EncoderButton &) {
  uiAction();
  if (msg == MSG_CHAOS) {
    settings.travP = undoTravP;
    settings.swapP = undoSwapP;
    applyChances();
    settingsChanged();
    msg = MSG_RESTORED;
    msgUntil = millis() + 1000;
    return;
  }
  uiMode = (uiMode == UI_EDIT) ? UI_SELECT : UI_EDIT;
}

// Double click: twins home on the next beat.
void onDoubleClick(EncoderButton &) {
  uiAction();
  homePending = true;
  msg = MSG_HOME;
  msgUntil = millis() + HOME_MS;
}

// The chaos level a hold sets: the next one above the level at or below the current TravP.
static uint8_t nextChaosLevel() {
  uint8_t level = 0;
  while (level < 3 && settings.travP >= pgm_read_byte(&CHAOS[level + 1][0])) level++;
  return (level + 1) & 3;
}

// Hold: next chaos level (TravP / SwapP), undo with a click while the message shows.
void onLongPress(EncoderButton &) {
  uiAction();
  if (msg != MSG_CHAOS) {  // (holding again while it shows keeps the first undo values)
    undoTravP = settings.travP;
    undoSwapP = settings.swapP;
  }
  uint8_t level = nextChaosLevel();
  chaosLevel = level;
  settings.travP = pgm_read_byte(&CHAOS[level][0]);
  settings.swapP = pgm_read_byte(&CHAOS[level][1]);
  applyChances();
  settingsChanged();
  msg = MSG_CHAOS;
  msgUntil = millis() + UNDO_MS;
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

// Number right-aligned at xr (size 1 or 2).
static void printNumRight(int16_t xr, int16_t y, uint16_t v, uint8_t size) {
  char buf[6];
  utoa(v, buf, 10);
  hw.display.setTextSize(size);
  hw.display.setCursor(xr - (int16_t)strlen(buf) * 6 * size, y);
  hw.display.print(buf);
  hw.display.setTextSize(1);
}

static uint8_t gcd8(uint8_t a, uint8_t b) {
  while (b) {
    uint8_t t = b;
    b = a % b;
    a = t;
  }
  return a;
}

// Event badge: inverted right after the event, framed a little longer, then gone.
static void drawBadge(int16_t x, int16_t y, int16_t w, const __FlashStringHelper *s, bool seen, uint32_t at) {
  if (!seen) return;
  uint32_t age = millis() - at;
  if (age >= GLOW_MS) return;
  Adafruit_SSD1306 &d = hw.display;
  if (age < FLASH_MS) {
    d.fillRect(x, y - 1, w, 9, WHITE);
    d.setTextColor(BLACK);
  } else {
    d.drawRect(x, y - 1, w, 9, WHITE);
  }
  printAt(x + 2, y, s);
  d.setTextColor(WHITE);
}

// One twin: its number, the traveler mark, the cycle as d segments (the beat that played filled).
static void drawTwin(uint8_t twin, int16_t y, uint8_t dur, int16_t phase) {
  Adafruit_SSD1306 &d = hw.display;
  d.setCursor(0, y);
  d.print(twin + 1);
  int16_t seg = STRIP_W / dur;
  for (uint8_t i = 0; i < dur; i++) {
    int16_t x = STRIP_X + i * seg;
    if (i == phase) d.fillRect(x, y, seg - 1, 7, WHITE);
    else if (seg > 3) d.drawRect(x, y, seg - 1, 7, WHITE);
    else d.drawFastHLine(x, y + 6, seg - 1, WHITE);
  }
  printNumRight(127, y, dur, 1);
}

static const __FlashStringHelper *srcName(uint8_t s) {
  return (s == SRC_INT) ? F("INT") : (s == SRC_EXT) ? F("EXT") : F("AUTO");
}

// Grid labels and value box names (tables in flash: a switch would put its table in RAM).
static const __FlashStringHelper *paramLabel(uint8_t p) {
  return (const __FlashStringHelper *)PARAM_LABELS[p];
}

static const __FlashStringHelper *paramName(uint8_t p) {
  return (const __FlashStringHelper *)PARAM_NAMES[p];
}

// The incoming tempo, 0 = not known yet.
static uint16_t extBpm() {
  uint32_t p;
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    p = extPeriodUs;
  }
  if (!p) return 0;
  uint32_t b = (60000000UL + p / 2) / p;
  return (b > 999) ? 999 : b;
}

// One cell of the parameter grid: label left, value right, inverted when selected.
static void drawCell(uint8_t p, bool ext) {
  Adafruit_SSD1306 &d = hw.display;
  int16_t x = (p & 1) ? 65 : 0;
  int16_t y = GRID_Y + (p >> 1) * 8;
  if (uiMode != UI_PLAY && focus == p) {
    d.fillRect(x, y - 1, 63, 9, WHITE);
    d.setTextColor(BLACK);
  }
  int16_t xr = x + 61;
  if (p == P_BPM && ext) {  // the external clock drives: its tempo
    printAt(x + 1, y, F("EXT"));
    uint16_t b = extBpm();
    if (b) printNumRight(xr, y, b, 1);
    else printAt(xr - 18, y, F("---"));
  } else {
    printAt(x + 1, y, paramLabel(p));
    if (p == P_SRC) {
      const __FlashStringHelper *s = srcName(settings.src);
      printAt(xr - (settings.src == SRC_AUTO ? 24 : 18), y, s);
    } else if (p == P_TRAVP || p == P_SWAPP) {
      printNumRight(xr - 6, y, paramValue(p), 1);
      printAt(xr - 6, y, F("%"));
    } else {
      printNumRight(xr, y, paramValue(p), 1);
    }
  }
  d.setTextColor(WHITE);
}

// Value box: name, a hint, the value, a bar (or the three sources). Rises from the bottom edge.
static void drawPopup(bool ext) {
  Adafruit_SSD1306 &d = hw.display;
  int16_t y = POPUP_Y + popupHide;
  d.fillRect(0, y, 128, POPUP_H, BLACK);
  d.drawFastHLine(0, y, 128, WHITE);
  d.drawFastVLine(0, y, POPUP_H, WHITE);
  d.drawFastVLine(127, y, POPUP_H, WHITE);
  printAt(4, y + 2, paramName(focus));
  d.setCursor(4, y + 10);
  uint8_t v = paramValue(focus);
  switch (focus) {
    case P_BPM: d.print(ext ? F("ext clock on") : F("beats/minute")); break;
    case P_SRC: {
      uint8_t s = srcV;
      d.print(ext ? F("now: CLK input") : (s == SRC_EXT) ? F("now: no clock!") : F("now: internal"));
      for (uint8_t i = 0; i < SRC_COUNT; i++) {  // AUTO INT EXT, the chosen one inverted
        int16_t x = 4 + i * 42;
        if (i == v) {
          d.fillRect(x - 2, y + 17, 36, 9, WHITE);
          d.setTextColor(BLACK);
        }
        printAt(x + (i == SRC_AUTO ? 4 : 7), y + 18, srcName(i));
        d.setTextColor(WHITE);
      }
      return;
    }
    case P_TRAV: {
      uint8_t c = curTrav;
      if (c != v) {
        d.print(F("now "));
        d.print(c);
        d.print(F(" (travel)"));
      } else {
        d.print(F("beats / cycle"));
      }
      break;
    }
    case P_REF: d.print(F("beats / cycle")); break;
    default: d.print(F("% per beat")); break;
  }
  printNumRight(124, y + 2, v, 2);
  uint8_t lo = paramMin(focus), hi = paramMax(focus);
  d.drawRect(4, y + 19, 120, 6, WHITE);
  d.fillRect(5, y + 20, (uint16_t)(v - lo) * 118 / (hi - lo), 4, WHITE);
}

static void drawIntro() {
  Adafruit_SSD1306 &d = hw.display;
  d.setTextSize(2);
  printAt(4, 12, F("RENDEZVOUS"));
  d.setTextSize(1);
  for (uint8_t i = 0; i < 4; i++) d.drawRect(24 + i * 20, 40, 19, 5, WHITE);  // 4 beats
  for (uint8_t i = 0; i < 5; i++) d.drawRect(24 + i * 16, 47, 15, 5, WHITE);  // 5 beats
  d.fillRect(24, 40, 19, 5, WHITE);
  d.fillRect(24, 47, 15, 5, WHITE);
  printAt(43, 56, F("beta b2"));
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
  uint32_t beats;
  uint8_t ref, trav, src;
  bool sw, ext;
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    beats = beatCount;
    ref = durRefV;
    trav = curTrav;
    sw = swapped;
    src = srcV;
    ext = extClock;
  }
  bool extDrives = src != SRC_INT && ext;
  uint32_t now = millis();

  // Header: title, beat number, clock source, beat dot.
  printAt(0, 0, F("RENDEZVOUS"));
  printNumRight(99, 0, beats % 10000, 1);
  if (src == SRC_EXT && !ext) {  // EXT without a clock: blinks
    if ((now / 400) & 1) {
      d.fillRect(102, 0, 20, 8, WHITE);
      d.setTextColor(BLACK);
    }
    printAt(104, 0, F("EXT"));
    d.setTextColor(WHITE);
  } else {
    printAt(104, 0, extDrives ? F("EXT") : F("INT"));
  }
  if (beats && now - beatAt < FLASH_MS) d.fillCircle(125, 3, 2, WHITE);
  else d.drawCircle(125, 3, 2, WHITE);

  // The twins: cycle strips (the beat that played), the traveler marked with a triangle that
  // slides over when they swap.
  uint8_t d1 = sw ? trav : ref, d2 = sw ? ref : trav;
  int16_t p1 = -1, p2 = -1;
  if (beats) {
    p1 = (beats - 1) % d1;
    p2 = (beats - 1) % d2;
  }
  drawTwin(0, ROW_T1, d1, p1);
  drawTwin(1, ROW_T2, d2, p2);
  int16_t ty = sw ? ROW_T1 : ROW_T2;
  if (seenSwap && now - swapAt < FLASH_MS) {  // slide from the other row
    int16_t from = sw ? ROW_T2 : ROW_T1;
    ty = from + (int32_t)(ty - from) * (int32_t)(now - swapAt) / FLASH_MS;
  }
  d.fillTriangle(7, ty, 7, ty + 6, 10, ty + 3, WHITE);

  // Events: MEET (or the beats until the next meeting), TRAVEL, SWAP.
  if (seenMeet && now - meetAt < GLOW_MS) {
    drawBadge(0, ROW_EV, 28, F("MEET"), true, meetAt);
    uint8_t g = gcd8(d1, d2);
    d.setCursor(32, ROW_EV);
    d.print(F("/"));
    d.print((uint16_t)d1 / g * d2);
  } else {
    uint16_t lcm = (uint16_t)d1 / gcd8(d1, d2) * d2;
    uint16_t k = beats % lcm;  // the next beat's place in the common cycle
    printAt(0, ROW_EV, F("meet in"));
    d.setCursor(45, ROW_EV);
    d.print(k ? lcm - k + 1 : 1);
  }
  drawBadge(72, ROW_EV, 27, F("TRAV"), seenTrav, travAt);
  drawBadge(101, ROW_EV, 27, F("SWAP"), seenSwap, swapAt);

  d.drawFastHLine(0, GRID_Y - 3, 128, WHITE);
  for (uint8_t p = 0; p < P_COUNT; p++) drawCell(p, extDrives);
  if (popupHide < POPUP_H) drawPopup(extDrives);

  if (msg != MSG_NONE) {  // message over the title
    d.fillRect(0, 0, 128, 18, WHITE);
    d.setTextColor(BLACK);
    if (msg == MSG_HOME) {
      printAt(34, 1, F("TWINS HOME"));
      printAt(19, 10, F("on the next beat"));
    } else if (msg == MSG_CHAOS) {
      printAt(10, 1, F("CHAOS "));
      d.print(chaosLevel);
      d.print(F(": "));
      d.print(settings.travP);
      d.print(F("% / "));
      d.print(settings.swapP);
      d.print('%');
      printAt(28, 10, F("click = undo"));
    } else {
      printAt(16, 5, F("CHANCES RESTORED"));
    }
    d.setTextColor(WHITE);
  }
  // Hold bar along the bottom edge: says what holding does and fills up to it.
  if (hw.eb.isPressed() && !pressTurned) {
    uint32_t t = hw.eb.currentDuration();
    if (t >= HOLD_BAR_MS && t < LONG_PRESS_MS) {
      uint8_t level = nextChaosLevel();
      d.fillRect(16, 51, 96, 11, BLACK);
      d.drawRect(16, 51, 96, 11, WHITE);
      printAt(20, 53, F("CHAOS "));
      d.print(level);
      d.print(F(": "));
      d.print(pgm_read_byte(&CHAOS[level][0]));
      d.print('/');
      d.print(pgm_read_byte(&CHAOS[level][1]));
      d.print('%');
      d.fillRect(0, 62, t * 128 / LONG_PRESS_MS, 2, WHITE);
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

// Protocol of the concept version (tp / sp 0..255 as the web dashboard expects):
//   out: HELLO twinparadox arythmatik 0.2
//        STATE bpm=N dr=N dt=N tp=N sp=N cs=A|I|E ea=0|1 b=N mi=N swp=0|1 t1d=N t2d=N
//        EV beat | EV meet | EV travel | EV swap | OK <ack> | ERR <msg>
//   in:  HELLO? | PING | START | STOP | SET bpm <40..240> | SET dr <1..16> | SET dt <1..16>
//        SET tp <0..255> | SET sp <0..255> | SET cs AUTO|INT|EXT
#define STATE_INTERVAL_MS 100
char serialBuf[32];
uint8_t serialIdx;
bool telemetryOn = true;
uint32_t lastStateMs;
uint8_t telemetrySeq;

static void serialHello() {
  Port.println(F("HELLO twinparadox arythmatik 0.2"));
}

static uint8_t rawChance(uint8_t pc) {
  return ((uint16_t)pc * 255 + 50) / 100;
}

static void handleSet(char *args) {
  char *sp = strchr(args, ' ');
  if (!sp) {
    Port.println(F("ERR badset"));
    return;
  }
  *sp = 0;
  const char *val = sp + 1;
  int16_t v = atoi(val);
  uint8_t p;
  if (strcmp_P(args, PSTR("bpm")) == 0) p = P_BPM;
  else if (strcmp_P(args, PSTR("dr")) == 0) p = P_REF;
  else if (strcmp_P(args, PSTR("dt")) == 0) p = P_TRAV;
  else if (strcmp_P(args, PSTR("tp")) == 0) p = P_TRAVP;
  else if (strcmp_P(args, PSTR("sp")) == 0) p = P_SWAPP;
  else if (strcmp_P(args, PSTR("cs")) == 0) p = P_SRC;
  else {
    Port.println(F("ERR unknownparam"));
    return;
  }
  if (p == P_TRAVP || p == P_SWAPP) v = ((int16_t)constrain(v, 0, 255) * 100 + 127) / 255;
  if (p == P_SRC) {
    char c = val[0] | 0x20;  // lower case
    v = (c == 'i') ? SRC_INT : (c == 'e') ? SRC_EXT : SRC_AUTO;
  }
  setParam(p, v);
  Port.print(F("OK "));
  Port.print(args);
  Port.print('=');
  Port.println((p == P_TRAVP || p == P_SWAPP) ? rawChance(paramValue(p)) : paramValue(p));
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
  uint8_t seq, bits, ref, trav, src;
  uint32_t beats;
  bool sw, ext;
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    seq = beatSeq;
    bits = lastBits;
    beats = beatCount;
    ref = durRefV;
    trav = curTrav;
    sw = swapped;
    src = srcV;
    ext = extClock;
  }
  if (seq != telemetrySeq) {  // one EV line per beat the loop saw (beats it missed are not repeated)
    telemetrySeq = seq;
    Port.println(F("EV beat"));
    if (bits & 0x04) Port.println(F("EV meet"));
    if (bits & 0x10) Port.println(F("EV travel"));
    if (bits & 0x20) Port.println(F("EV swap"));
  }
  uint32_t now = millis();
  if (now - lastStateMs < STATE_INTERVAL_MS) return;
  lastStateMs = now;
  uint8_t d1 = sw ? trav : ref, d2 = sw ? ref : trav;
  uint16_t lcm = (uint16_t)d1 / gcd8(d1, d2) * d2;
  uint16_t k = beats % lcm;
  Port.print(F("STATE bpm="));
  Port.print(settings.bpm);
  Port.print(F(" dr="));
  Port.print(settings.durRef);
  Port.print(F(" dt="));
  Port.print(settings.durTrav);
  Port.print(F(" tp="));
  Port.print(rawChance(settings.travP));
  Port.print(F(" sp="));
  Port.print(rawChance(settings.swapP));
  Port.print(F(" cs="));
  Port.print(src == SRC_AUTO ? 'A' : src == SRC_INT ? 'I' : 'E');
  Port.print(F(" ea="));
  Port.print((src != SRC_INT && ext) ? 1 : 0);
  Port.print(F(" b="));
  Port.print(beats);
  Port.print(F(" mi="));
  Port.print(k ? lcm - k + 1 : 1);
  Port.print(F(" swp="));
  Port.print(sw ? 1 : 0);
  Port.print(F(" t1d="));
  Port.print(d1);
  Port.print(F(" t2d="));
  Port.println(d2);
}
#endif

void setup() {
  // Encoder direction and panel orientation (setup screen with the button held at power-on).
  ms = moduleSetup(hw.display);
  hw.config.RotatePanel = ms & MS_PANEL;  // libmodulove turns the display; the pins are set here

  loadSettings();
  applyAll();

  i2cGuardBegin();  // a stuck display bus can no longer freeze the module
  hw.Init();

  // Outputs and LEDs as outputs. Rendezvous sets them itself (FastGPIO): libmodulove's rotated
  // pin table has OUT4 on D1 instead of D5.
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

  // libmodulove's encoder (D2/D3, switch D12); Rendezvous creates no second one on the same pins.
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
  twinRng = seed ? seed : 0x2545F491UL;  // xorshift must not start at 0
  startClock();  // clock, reset and the internal clock run from here on (also during the start screen)
  introUntil = millis() + INTRO_MS;
}

// The time at + ms has passed since the last frame (a frame is due).
static bool crossed(uint32_t at, uint16_t ms, uint32_t lastDraw, uint32_t now) {
  return lastDraw - at < ms && now - at >= ms;
}

void loop() {
  static uint32_t lastDrawMs;
  static bool shownExtDrives;

  hw.eb.update();
  uint32_t now = millis();

  if (introOn && (int32_t)(now - introUntil) >= 0) {
    introOn = false;
    redraw = true;
  }

  // The latest beat for the display (beats the display could not keep up with are skipped).
  uint8_t seq, bits;
  bool extDrives;
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    seq = beatSeq;
    bits = lastBits;
    extDrives = srcV != SRC_INT && extClock;
  }
  if (seq != shownSeq) {
    shownSeq = seq;
    beatAt = now;
    if (bits & 0x04) {
      meetAt = now;
      seenMeet = true;
    }
    if (bits & 0x10) {
      travAt = now;
      seenTrav = true;
    }
    if (bits & 0x20) {
      swapAt = now;
      seenSwap = true;
    }
    redraw = true;
  }
  if (extDrives != shownExtDrives) {
    shownExtDrives = extDrives;
    redraw = true;
  }
  // Events: inverted, then framed, then gone; a frame at each change. The traveler mark slides
  // after a swap.
  if (crossed(beatAt, FLASH_MS, lastDrawMs, now)) redraw = true;
  if (seenMeet && (crossed(meetAt, FLASH_MS, lastDrawMs, now) || crossed(meetAt, GLOW_MS, lastDrawMs, now))) redraw = true;
  if (seenTrav && (crossed(travAt, FLASH_MS, lastDrawMs, now) || crossed(travAt, GLOW_MS, lastDrawMs, now))) redraw = true;
  if (seenSwap && (now - swapAt < FLASH_MS || crossed(swapAt, FLASH_MS, lastDrawMs, now) || crossed(swapAt, GLOW_MS, lastDrawMs, now))) {
    redraw = true;
  }
  if (msg != MSG_NONE && (int32_t)(now - msgUntil) >= 0) {
    msg = MSG_NONE;
    redraw = true;
  }
  // Value box slides in / out.
  uint8_t target = (uiMode == UI_EDIT) ? 0 : POPUP_H;
  if (popupHide != target) redraw = true;
  if (hw.eb.isPressed() && !pressTurned) redraw = true;  // hold bar

  // Save when no trigger is high (the LGT8F's ~46 ms stall would make it longer), at the latest 2 s later.
  if (settingsDirty && now - settingsChangedAt >= SAVE_DELAY_MS
      && (!trigMask || now - settingsChangedAt >= SAVE_DELAY_MS + 2000)) {
    saveSettings();
  }

#ifdef TELEMETRY
  telemetry();
#endif

  if (redraw || now - lastDrawMs >= 400) {  // (400 ms: the EXT blink and the incoming tempo)
    if (popupHide > target) popupHide = (popupHide - target > POPUP_STEP) ? popupHide - POPUP_STEP : target;
    else if (popupHide < target) popupHide = (target - popupHide > POPUP_STEP) ? popupHide + POPUP_STEP : target;
    redraw = false;
    lastDrawMs = now;
    if (!drawScreen()) redraw = true;  // display bus guard skipped it: try again
  }
}
