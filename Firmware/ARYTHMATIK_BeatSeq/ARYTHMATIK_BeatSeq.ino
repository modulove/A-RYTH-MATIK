#include "LGT8F_Compat.h"  // Nano + LGT8F328P from one .hex (chip setup, EEPROM) - must be the first include
#include "src/libmodulove/arythmatik.h"
#include "ModuleSetup.h"  // encoder direction and panel orientation (button held at power-on)
#include <avr/pgmspace.h>
#include <util/atomic.h>
#include <FastGPIO.h>

/*
 * BeatSeq - a drum sequencer with accents for the A-RYTH-MATIK (beta b1; "BeatSeq" is a working name)
 * Inspired by the Beat module of SignalFunctionSet for VCV Rack. No code from it is used.
 *
 * Copyright 2026 Modulove. MIT license (LICENSE in the repository root).
 *
 * 3 voices x 16 steps x 8 patterns. Each step of each voice is off, hit or accent.
 *
 * Outputs (triggers, 10 ms, but at most half a step):
 *   OUT1 BD   OUT2 SD   OUT3 HH   OUT4 BD accent   OUT5 SD accent   OUT6 HH accent
 *   An accented step fires the voice and its accent output together.
 *   The LEDs follow the outputs (at least 25 ms).
 *
 * Clock: one step per CLK pulse, or the internal clock (30..300 BPM, 4 steps per beat).
 *   AUTO: a clock edge within the last 2 s = external clock, else internal. INT / EXT force one.
 *   Swing delays every 2nd step (50..75 %), with both clocks.
 * RST: back to step 1 and to the start of the chain. External clock: the next clock plays step 1;
 *   a reset up to 5 ms after a clock edge (and within half a clock period) counts for that edge.
 *   Internal clock: step 1 plays at once and the clock period starts over.
 *
 * Timing: a clock edge (pin-change interrupt) or the internal clock (Timer1 compare) plays the
 * step right there and switches all outputs in one write. A delayed swing step is played by
 * Timer1 as well. Timer2 (0.5 ms tick) ends the triggers. The display never touches the timing.
 *
 * Patterns: a switch to another pattern takes effect at the end of the playing pattern. Chain: a
 * list of up to 16 pattern numbers (an empty slot ends it), played one after another. While the
 * chain is on, the display follows the playing pattern.
 *
 * Encoder (EncoderButton), edit view:
 *   turn          cursor along the 16 steps of the voice row
 *   click         step: off > hit > accent > off
 *   press + turn  next / previous voice row; one more row down opens the menu
 *   hold 0.7 s    menu
 * Menu: turn = choose, click = edit (turn = value, click = done) or do it, press + turn = quick
 *   change, hold = back, 10 s untouched = back. Items: Pattern, Length, Chain, Edit chain, Tempo,
 *   Clock, Swing, Run, Copy to, Clear, Save now, Exit.
 * Chain editor: turn = slot, click or press + turn = pattern number (- = end), hold = back.
 *
 * Everything is saved 3 s after the last edit (patterns, chain and settings, 130 bytes from
 * address 0; ModuleSetup keeps address 1000). On an LGT8F (an EEPROM write stops that chip for
 * ~46 ms) only while no output is high and, with an external clock, only in a gap of 55 ms or
 * more before the next clock edge.
 *
 * Start screen "BeatSeq / beta b1" for 1.5 s; the clock, RST and the outputs already run.
 */

// Output o (0..5) is on board pin PinOutN; the upside-down panel swaps OUT1-3 and OUT4-6 (and
// their LEDs) in writeOutputs() / writeLeds(), see ModuleSetup.h. CLK / RST bits: setup().
typedef FastGPIO::Pin<5> PinOut1;
typedef FastGPIO::Pin<6> PinOut2;
typedef FastGPIO::Pin<7> PinOut3;
typedef FastGPIO::Pin<8> PinOut4;
typedef FastGPIO::Pin<9> PinOut5;
typedef FastGPIO::Pin<10> PinOut6;
typedef FastGPIO::Pin<14> PinLed1;
typedef FastGPIO::Pin<15> PinLed2;
typedef FastGPIO::Pin<16> PinLed3;
typedef FastGPIO::Pin<0> PinLed4;  // LED4/LED5 share D0/D1 with the serial port (not used here)
typedef FastGPIO::Pin<1> PinLed5;
typedef FastGPIO::Pin<17> PinLed6;
typedef FastGPIO::Pin<4> PinClkLed;

using namespace modulove;
using namespace arythmatik;

#define MIN_BPM 30
#define MAX_BPM 300
#define DEFAULT_BPM 120
#define EXT_TIMEOUT_US 2000000UL  // external clock = a CLK rising edge within the last 2 s
#define RESET_WINDOW_US 5000UL    // a reset this soon after a clock edge counts for that edge
#define SAVE_DELAY_MS 3000        // an EEPROM write stalls an LGT8F ~46 ms: save once, later
#define SAVE_GAP_US 55000UL       // LGT8F + external clock: save only this far from the next edge

#define N_PAT 8
#define N_STEP 16
#define CHAIN_MAX 16

// User interface timing (ms).
#define REFRESH_MS 20      // at most 50 display frames per second
#define INTRO_MS 1500      // start screen
#define LONG_PRESS_MS 700  // hold: menu / back
#define CLICK_MS 100       // clicks within this time count together (n clicks = n cycles)
#define IDLE_MS 10000      // menu untouched this long: back to the edit view
#define POPUP_MS 1200      // value box after a quick change
#define TOAST_MS 1200      // message at the bottom

// Internal clock = Timer1 in CTC mode, one compare match per step: prescaler 256 = 16 us ticks.
#define T1_TICK_US (256UL * 1000000UL / F_CPU)
#define T1_BEAT (F_CPU / 256UL * 15UL)  // ticks of a 16th note at 1 BPM, 4 steps per beat

// Timer2 = trigger length: a CTC tick of 0.5 ms that runs while an output or an LED is on.
#if F_CPU / 2000UL / 64 <= 256
#define T2_PRESCALER 64UL
#define T2_CS_BITS (_BV(CS22))
#elif F_CPU / 2000UL / 128 <= 256
#define T2_PRESCALER 128UL
#define T2_CS_BITS (_BV(CS22) | _BV(CS20))
#else
#error "F_CPU not supported for the Timer2 trigger tick"
#endif
#define T2_OCR (F_CPU / 2000UL / T2_PRESCALER - 1)  // 124 at 16 MHz
#define TRIG_TICKS 20                               // 10 ms
#define LED_TICKS 50                                // an LED stays on at least 25 ms

// Types first: the Arduino IDE puts its generated prototypes above the first function.
enum : uint8_t { SRC_AUTO, SRC_INT, SRC_EXT, SRC_COUNT };
enum : uint8_t { UI_GRID, UI_MENU, UI_EDIT, UI_ASK, UI_CHAIN };
enum : uint8_t { A_COPY, A_CLEAR };
enum : uint8_t { M_PAT, M_LEN, M_CHAIN, M_CHAINEDIT, M_TEMPO, M_CLOCK, M_SWING, M_RUN, M_COPY, M_CLEAR, M_SAVE, M_EXIT, M_COUNT };
enum : uint8_t { T_NONE, T_SAVED, T_COPIED, T_CLEARED, T_RESET, T_NOCHAIN, T_FOLLOW };
#define ACTIONS ((1 << M_CHAINEDIT) | (1 << M_COPY) | (1 << M_CLEAR) | (1 << M_SAVE) | (1 << M_EXIT))
#define MENU_ROWS 6

// Everything that is saved, as one block (EEPROM.put = one page swap on the LGT8F).
struct Store {
  char magic[4];                 // "BSQ1"
  uint8_t pat[N_PAT][3][4];      // pattern, voice: 16 steps x 2 bits (0 off, 1 hit, 2 accent)
  uint8_t len[N_PAT];            // pattern length 1..16
  uint8_t chain[CHAIN_MAX];      // pattern numbers 1..8, 0 = end of the chain
  uint16_t bpm;                  // internal tempo
  uint8_t src;                   // SRC_AUTO / SRC_INT / SRC_EXT
  uint8_t swing;                 // 50..75 (%)
  uint8_t chainOn;               // 0 / 1
  uint8_t selPat;                // pattern shown and edited, 0..7
};

const char MENU_NAMES[M_COUNT][11] PROGMEM = {
  "Pattern", "Length", "Chain", "Edit chain", "Tempo", "Clock", "Swing", "Run", "Copy to", "Clear", "Save now", "Exit"
};
const char SRC_NAMES[SRC_COUNT][5] PROGMEM = { "AUTO", "INT", "EXT" };
const char LABELS[3][3] PROGMEM = { "BD", "SD", "HH" };

// First-start patterns, 16 steps: . off, x hit, X accent.
#define EXAMPLES 6
const char EX_STEPS[EXAMPLES][3][17] PROGMEM = {
  { "X...x...x...x...", "....x.......X...", "X.x.X.x.X.x.X.x." },  // 1 basic 4/4
  { "x.x.......xx....", "....X..x.x..X..x", "x.x.x.x.x.x.x.x." },  // 2 breakbeat
  { "X.....x.........", "........X.......", "x.x.x.x.x.x.x.x." },  // 3 half-time
  { "X...x...x...x...", "....x.......x...", "..X...X...X...X." },  // 4 four on the floor
  { "X.......X.......", "........x.x.xxXX", "x.x.x.x........." },  // 5 fill
  { "X..x..x.", "....x...", "x.x.x.x." },                       // 6 tresillo, 8 steps
};
const uint8_t EX_LEN[EXAMPLES] PROGMEM = { 16, 16, 16, 16, 16, 8 };

Arythmatik hw;
uint8_t ms;  // module setup: MS_ENC, MS_PANEL (ModuleSetup.h)

Store st;  // the working copy of everything saved (loaded in setup())
bool dirty = false;

// Shared between the interrupts and the main loop.
volatile bool extClock = false;     // a CLK rising edge came within the last 2 s
volatile uint32_t extPeriodUs = 0;  // time between the last two CLK edges, 0 = not known yet
volatile uint32_t lastClkUs;        // last CLK rising edge
volatile uint16_t t1Long, t1Short;  // Timer1 TOP: the period before a swung (odd) step / before an even one
volatile uint8_t swingQ = 0;        // swing delay of an odd step in 1/256 of a step (0 = off)
volatile uint8_t trigLen = TRIG_TICKS;
volatile bool running = true;       // internal clock runs (Run in the menu)
volatile bool swPend = false;       // external clock: a delayed step waits for Timer1
volatile uint8_t outMask;           // outputs high, bit 0 = OUT1
volatile uint8_t ledHold;           // LEDs kept on for their minimum time
volatile uint8_t nextStep;          // the step the next clock plays
volatile uint8_t playPat;           // pattern that plays
volatile uint8_t selPat;            // pattern shown and edited (with the chain on it follows playPat)
volatile uint8_t chainPos = 0xFF;   // chain slot that plays, 0xFF = not started
volatile uint8_t chainLen;          // slots before the first empty one
volatile uint8_t playedStep;        // the step that played last
volatile uint8_t playedPat;         // ... and its pattern
volatile uint8_t stepCount;         // +1 per step played (the display follows it)

// Interrupt-only state (the PCINT, Timer1 and Timer2 interrupts never interrupt each other).
uint8_t outTicks[6];  // Timer2 ticks until each trigger ends
uint8_t ledTicks[6];  // Timer2 ticks until each LED may go off
uint8_t pinsPrev;     // PINB at the last pin change
uint8_t clkBit, rstBit;

// User interface (main loop only).
uint8_t ui = UI_GRID;
uint8_t curV, curS;  // cursor: voice row, step
uint8_t menuItem = M_PAT, menuTop = 0;
uint8_t chainCur;
uint8_t askKind, askArg;
uint8_t toastKind = T_NONE;
bool popOn = false, menuGuard = false, introOn = true, redraw = true;
bool held = false, heldTurned = false, longDone = false;
uint16_t popMs, toastMs, pressMs, lastTurnMs, changedAt, introMs;

static inline uint16_t ms16() {
  return (uint16_t)millis();
}
static inline uint16_t since(uint16_t t) {
  return ms16() - t;
}

static inline uint8_t getStep(uint8_t p, uint8_t v, uint8_t s) {
  return (st.pat[p][v][s >> 2] >> ((s & 3) << 1)) & 3;
}
static void setStep(uint8_t p, uint8_t v, uint8_t s, uint8_t x) {
  uint8_t sh = (s & 3) << 1;
  uint8_t &b = st.pat[p][v][s >> 2];
  b = (b & ~(3 << sh)) | (x << sh);
}

// ---------- outputs and clock (interrupt side) ----------

// Six outputs and six LEDs, bit 0 = OUT1. FastGPIO writes are single sbi/cbi instructions: fast,
// and safe next to the main loop. The upside-down panel swaps the two halves.
static inline uint8_t panelMap(uint8_t g) {
  return (ms & MS_PANEL) ? ((g << 3) | (g >> 3)) & 0x3F : g;
}
static inline void writeOutputs(uint8_t g) {
  g = panelMap(g);
  PinOut1::setOutputValue(g & 0x01);
  PinOut2::setOutputValue(g & 0x02);
  PinOut3::setOutputValue(g & 0x04);
  PinOut4::setOutputValue(g & 0x08);
  PinOut5::setOutputValue(g & 0x10);
  PinOut6::setOutputValue(g & 0x20);
}
static inline void writeLeds(uint8_t g) {
  g = panelMap(g);
  PinLed1::setOutputValue(g & 0x01);
  PinLed2::setOutputValue(g & 0x02);
  PinLed3::setOutputValue(g & 0x04);
  PinLed4::setOutputValue(g & 0x08);
  PinLed5::setOutputValue(g & 0x10);
  PinLed6::setOutputValue(g & 0x20);
}

// The outputs of one step, all in one write. A trigger that fires again while it is still high
// stays high and gets its full length again.
static void fire(uint8_t bits) {
  if (!bits) return;
  uint8_t t = trigLen, bit = 1;
  for (uint8_t ch = 0; ch < 6; ch++, bit <<= 1) {
    if (bits & bit) {
      outTicks[ch] = t;
      ledTicks[ch] = LED_TICKS;
    }
  }
  uint8_t m = outMask | bits;
  outMask = m;
  writeOutputs(m);
  uint8_t l = ledHold | bits;
  ledHold = l;
  writeLeds(m | l);
  TCNT2 = 0;  // the tick starts in phase with this step
  TIFR2 = _BV(OCF2A);
  TIMSK2 = _BV(OCIE2A);
}

// The pattern that plays from step 1 on: the next chain slot, or the selected pattern.
static void startPattern() {
  uint8_t n = chainLen;
  if (st.chainOn && n) {
    uint8_t c = chainPos + 1;  // 0xFF + 1 = slot 0
    if (c >= n) c = 0;
    chainPos = c;
    uint8_t p = st.chain[c] - 1;
    playPat = p;
    selPat = p;
  } else {
    playPat = selPat;
  }
}

static inline bool intActive() {
  return st.src == SRC_INT || (st.src == SRC_AUTO && !extClock);
}

// Play the next step: outputs first, then the bookkeeping.
static void playStep() {
  uint8_t s = nextStep;
  if (s >= st.len[playPat]) s = 0;  // the pattern got shorter
  if (s == 0) startPattern();
  uint8_t p = playPat, bits = 0;
  for (uint8_t v = 0; v < 3; v++) {
    uint8_t x = getStep(p, v, s);
    if (x) bits |= (1 << v) | ((x & 2) ? (8 << v) : 0);
  }
  fire(bits);
  playedStep = s;
  playedPat = p;
  stepCount++;
  if (intActive()) PinClkLed::setOutputValue((s & 3) == 0);  // internal clock: CLK LED = the beat
  if (++s >= st.len[p]) s = 0;
  nextStep = s;
}

// The internal period that starts now: long before an odd step (the swung one), short before an even one.
static inline void armTimer() {
  OCR1A = (nextStep & 1) ? t1Long : t1Short;
}

// Back to step 1 and to the start of the chain. jack = the RST input (else the menu).
static void onReset(bool jack) {
  uint32_t now = micros();
  swPend = false;
  nextStep = 0;
  chainPos = 0xFF;
  if (intActive()) {
    if (running) {  // step 1 at once and the clock period starts over
      TCNT1 = 0;
      TIFR1 = _BV(OCF1A);
      playStep();
      armTimer();
    }
  } else if (jack && extPeriodUs && now - lastClkUs < RESET_WINDOW_US
             && now - lastClkUs < (extPeriodUs >> 1)) {
    playStep();  // the clock edge just before was meant as step 1: it plays step 1 now
  }
}

static void onClock() {
  if (st.src == SRC_INT) return;
  if (swPend) {  // the clock came faster than expected: the delayed step goes first
    swPend = false;
    playStep();
  }
  bool wasExt = extClock;
  extClock = true;
  bool later = false;
  uint8_t sq = swingQ;
  if (sq && (nextStep & 1) && extPeriodUs) {  // swing: Timer1 plays this step a little later
    uint32_t t = ((extPeriodUs / T1_TICK_US) * sq) >> 8;
    if (t >= 4 && t < 60000UL) {
      TCNT1 = 0;
      OCR1A = t - 1;
      TIFR1 = _BV(OCF1A);
      swPend = true;
      later = true;
    }
  }
  if (!later) playStep();  // outputs first, then the time
  uint32_t now = micros();
  if (wasExt) extPeriodUs = now - lastClkUs;
  lastClkUs = now;
}

// libmodulove's ISR(PCINT0_vect) calls this on every pin change of CLK or RST.
void onInputChange() {
  uint8_t pins = PINB;
  uint8_t rose = pins & ~pinsPrev;
  uint8_t fell = pinsPrev & ~pins;
  pinsPrev = pins;
  if ((rose | fell) & clkBit) PinClkLed::setOutputValue(pins & clkBit);  // CLK LED mirrors CLK in
  if (rose & rstBit) onReset(true);  // reset first: a clock edge in the same interrupt plays step 1
  if (rose & clkBit) onClock();
}

// Internal clock: one compare match per step. Timer1 always runs; it only plays while there is no
// external clock. After a delayed swing step it is back on its internal period.
ISR(TIMER1_COMPA_vect) {
  if (swPend) {
    swPend = false;
    OCR1A = t1Long;
    playStep();
    return;
  }
  if (st.src == SRC_EXT) return;
  if (extClock) {
    if (micros() - lastClkUs < EXT_TIMEOUT_US) return;
    extClock = false;  // no CLK edge for 2 s: the internal clock takes over from the current step
    extPeriodUs = 0;
  }
  if (!running) return;
  playStep();
  armTimer();
}

// End of the triggers and of the LEDs' minimum time. The tick stops when nothing is left.
ISR(TIMER2_COMPA_vect) {
  uint8_t m = outMask, l = ledHold, bit = 1;
  for (uint8_t ch = 0; ch < 6; ch++, bit <<= 1) {
    if ((m & bit) && !--outTicks[ch]) m &= ~bit;
    if ((l & bit) && !--ledTicks[ch]) l &= ~bit;
  }
  if (m != outMask) {
    outMask = m;
    writeOutputs(m);
  }
  ledHold = l;
  writeLeds(m | l);
  if (!(m | l)) TIMSK2 = 0;
}

// Start Timer1 (internal clock), Timer2 (trigger ends) and the CLK/RST handler.
static void startClock() {
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    TCCR1A = 0;  // Arduino set Timer1 up for PWM on D9/D10; BeatSeq doesn't use analogWrite()
    TCCR1B = 0;
    TCNT1 = 0;
    OCR1A = t1Short;
    TIFR1 = _BV(OCF1A);
    TIMSK1 = _BV(OCIE1A);
    TCCR1B = _BV(WGM12) | _BV(CS12);  // CTC, TOP = OCR1A, prescaler 256
    TIMSK2 = 0;  // Timer2: CTC tick, its interrupt is on only while an output or LED is on
    TCCR2A = _BV(WGM21);
    TCCR2B = T2_CS_BITS;
    OCR2A = T2_OCR;
    TCNT2 = 0;
    pinsPrev = PINB;
    hw.AttachClockHandler(onInputChange);  // libmodulove calls it on every CLK/RST pin change
  }
}

// ---------- settings -> clock (main loop) ----------

static void calcChainLen() {
  uint8_t n = 0;
  while (n < CHAIN_MAX && st.chain[n]) n++;
  chainLen = n;
}

// Trigger length: 10 ms, but at most half the time between two steps (with swing: half of the
// shortest gap). Called on every loop pass.
static void updateTrigLen() {
  uint32_t p;
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    p = extClock ? extPeriodUs : (uint32_t)t1Short * T1_TICK_US;
    if (extClock && swingQ) p >>= 1;
  }
  uint8_t t = TRIG_TICKS;
  if (p) {
    uint32_t lim = p / 1000;  // half a step in 0.5 ms ticks
    if (lim < 1) lim = 1;
    if (t > lim) t = lim;
  }
  trigLen = t;
}

// Tempo and swing for the interrupts.
static void applyClock() {
  uint32_t base = T1_BEAT / st.bpm;  // one step
  uint8_t sw = st.swing;
  uint16_t lng = base * sw / 50, shrt = 2 * base - lng;  // a pair of steps, split sw : 100 - sw
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    t1Long = lng - 1;
    t1Short = shrt - 1;
    swingQ = (sw - 50) * 256 / 50;
    if (st.src == SRC_INT) extClock = false;
  }
  updateTrigLen();
}

// ---------- settings: EEPROM ----------
static void loadDefaults() {
  memset(&st, 0, sizeof st);
  memcpy_P(st.magic, PSTR("BSQ1"), 4);
  for (uint8_t p = 0; p < N_PAT; p++) {
    st.len[p] = (p < EXAMPLES) ? pgm_read_byte(&EX_LEN[p]) : N_STEP;
    if (p >= EXAMPLES) continue;
    for (uint8_t v = 0; v < 3; v++) {
      for (uint8_t s = 0; s < N_STEP; s++) {
        char c = pgm_read_byte(&EX_STEPS[p][v][s]);
        setStep(p, v, s, c == 'X' ? 2 : c == 'x' ? 1 : 0);
      }
    }
  }
  st.chain[0] = st.chain[1] = st.chain[2] = 1;  // three bars of the basic pattern, then the fill
  st.chain[3] = 5;
  st.bpm = DEFAULT_BPM;
  st.swing = 50;
}

static void loadSettings() {
  EEPROM.get(0, st);
  if (memcmp_P(st.magic, PSTR("BSQ1"), 4) != 0) {
    loadDefaults();
  } else {
    for (uint8_t p = 0; p < N_PAT; p++) st.len[p] = constrain(st.len[p], 1, N_STEP);
    for (uint8_t i = 0; i < CHAIN_MAX; i++) {
      if (st.chain[i] > N_PAT) st.chain[i] = 0;
    }
    st.bpm = constrain(st.bpm, MIN_BPM, MAX_BPM);
    if (st.src >= SRC_COUNT) st.src = SRC_AUTO;
    st.swing = constrain(st.swing, 50, 75);
    st.chainOn &= 1;
    st.selPat &= N_PAT - 1;
  }
  selPat = playPat = st.selPat;
  calcChainLen();
}

static void saveSettings() {
  st.selPat = selPat;
  EEPROM.put(0, st);  // one block (an LGT8F stalls ~46 ms per EEPROM write)
  dirty = false;
}

static void changed() {
  dirty = true;
  changedAt = ms16();
}

// May the (delayed) save happen now? On an LGT8F the write freezes the chip for ~46 ms: not
// while an output is high (it would get longer) and, with an external clock, only if the next
// clock edge is at least 55 ms away (an edge in the freeze would come late or get lost).
static bool saveGap() {
  if (!IS_LGT) return true;
  bool ext;
  uint8_t busy;
  uint32_t last, period;
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    ext = extClock;
    busy = outMask;
    last = lastClkUs;
    period = extPeriodUs;
  }
  if (busy) return false;
  if (!ext) return true;
  return period > micros() - last + SAVE_GAP_US;
}

// ---------- user interface (main loop) ----------

// Acceleration from the turning speed (detents per second): x2, x4, x8.
static int16_t accel(int16_t d) {
  uint16_t dt = since(lastTurnMs);
  lastTurnMs = ms16();
  uint16_t n = (d < 0) ? -d : d;
  if (n > 1000) n = 1000;
  uint16_t m = n * 10;
  uint8_t k = (m + n >= dt) ? 8 : (2 * m >= dt) ? 4 : (4 * m >= dt) ? 2 : 1;
  return d * k;
}

static void toast(uint8_t t) {
  toastKind = t;
  toastMs = ms16();
  redraw = true;
}

static void setUi(uint8_t u) {
  ui = u;
  popOn = false;
  redraw = true;
}

static uint8_t stepChoice(uint8_t v, int16_t d, uint8_t n) {
  if (d > 0 && v + 1 < n) return v + 1;
  if (d < 0 && v > 0) return v - 1;
  return v;
}

// Menu item values.
static void itemText(uint8_t i, char *b) {
  uint16_t v = 0;
  b[0] = 0;
  switch (i) {
    case M_PAT:
      if (st.chainOn) {
        strcpy_P(b, PSTR("chain"));
        return;
      }
      v = selPat + 1;
      break;
    case M_LEN: v = st.len[selPat]; break;
    case M_CHAIN: strcpy_P(b, st.chainOn ? PSTR("on") : PSTR("off")); return;
    case M_TEMPO: v = st.bpm; break;
    case M_CLOCK: strcpy_P(b, SRC_NAMES[st.src]); return;
    case M_SWING: v = st.swing; break;
    case M_RUN: strcpy_P(b, running ? PSTR("on") : PSTR("off")); return;
    default: return;
  }
  utoa(v, b, 10);
  if (i == M_SWING) strcat_P(b, PSTR("%"));
  if (i == M_TEMPO) strcat_P(b, PSTR(" BPM"));
}

static void changeItem(uint8_t i, int16_t d) {
  switch (i) {
    case M_PAT:
      if (st.chainOn) return;  // the chain decides
      selPat = constrain((int16_t)selPat + d, 0, N_PAT - 1);
      break;
    case M_LEN: st.len[selPat] = constrain((int16_t)st.len[selPat] + d, 1, N_STEP); break;
    case M_CHAIN: {
      uint8_t on = (d > 0);
      if (on != st.chainOn) {
        st.chainOn = on;
        chainPos = 0xFF;  // the chain starts at the end of the playing pattern
        if (on && !chainLen) toast(T_NOCHAIN);
      }
      break;
    }
    case M_TEMPO: st.bpm = constrain((int16_t)st.bpm + accel(d), MIN_BPM, MAX_BPM); break;
    case M_CLOCK: st.src = stepChoice(st.src, d, SRC_COUNT); break;
    case M_SWING: st.swing = constrain((int16_t)st.swing + d, 50, 75); break;
    case M_RUN: {
      bool on = (d > 0);
      if (on != running) {
        running = on;
        if (on) {  // start from step 1
          ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
            onReset(false);
          }
        }
      }
      return;  // (not saved)
    }
    default: return;
  }
  applyClock();
  changed();
}

static void doAsk() {
  uint8_t p = selPat;
  if (askKind == A_COPY) {
    if (!askArg) return;
    uint8_t q = askArg - 1;
    memcpy(st.pat[q], st.pat[p], sizeof st.pat[0]);
    st.len[q] = st.len[p];
    toast(T_COPIED);
  } else if (askArg == 1) {
    memset(st.pat[p], 0, sizeof st.pat[0]);
    toast(T_CLEARED);
  } else if (askArg == 2) {  // everything back to the first-start state
    ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
      loadDefaults();
      selPat = playPat = 0;
      calcChainLen();
    }
    applyClock();
    toast(T_RESET);
  } else {
    return;
  }
  changed();
}

static void menuAction(uint8_t i) {
  switch (i) {
    case M_CHAINEDIT: setUi(UI_CHAIN); break;
    case M_COPY:
    case M_CLEAR:
      askKind = (i == M_COPY) ? A_COPY : A_CLEAR;
      askArg = 0;
      setUi(UI_ASK);
      break;
    case M_SAVE:
      saveSettings();
      setUi(UI_GRID);
      toast(T_SAVED);
      break;
    default: setUi(UI_GRID);
  }
}

static void uiTurn(int16_t d, bool pressed) {
  if (introOn) introOn = false;  // an encoder action ends the start screen (and does its job)
  redraw = true;
  switch (ui) {
    case UI_GRID:
      if (pressed) {
        if (d > 0) {
          if (curV < 2) {
            curV++;
          } else {
            menuGuard = true;  // the button is still down: no quick change until it is released
            setUi(UI_MENU);
          }
        } else if (curV) {
          curV--;
        }
      } else {
        curS = (curS + N_STEP + d % N_STEP) & (N_STEP - 1);
      }
      break;
    case UI_MENU:
      if (pressed) {
        if (!((ACTIONS >> menuItem) & 1) && !menuGuard) {  // quick change, value box for a moment
          changeItem(menuItem, d);
          popOn = true;
          popMs = ms16();
        }
      } else {
        popOn = false;
        int8_t m = (int8_t)menuItem + (d > 0 ? 1 : -1);
        menuItem = constrain(m, 0, M_COUNT - 1);
        if (menuItem < menuTop) menuTop = menuItem;
        if (menuItem >= menuTop + MENU_ROWS) menuTop = menuItem - MENU_ROWS + 1;
      }
      break;
    case UI_EDIT: changeItem(menuItem, d); break;
    case UI_ASK: askArg = constrain((int16_t)askArg + d, 0, askKind == A_COPY ? N_PAT : 2); break;
    case UI_CHAIN:
      if (pressed) {
        st.chain[chainCur] = (st.chain[chainCur] + 9 + (d > 0 ? 1 : -1)) % 9;
        calcChainLen();
        changed();
      } else {
        chainCur = (chainCur + CHAIN_MAX + d % CHAIN_MAX) & (CHAIN_MAX - 1);
      }
      break;
  }
}

static void uiClick(uint8_t n) {
  if (introOn) introOn = false;
  redraw = true;
  switch (ui) {
    case UI_GRID:
      setStep(selPat, curV, curS, (getStep(selPat, curV, curS) + n) % 3);
      changed();
      break;
    case UI_MENU:
      if ((ACTIONS >> menuItem) & 1) menuAction(menuItem);
      else setUi(UI_EDIT);
      break;
    case UI_EDIT: setUi(UI_MENU); break;
    case UI_ASK:
      doAsk();
      setUi(askArg ? UI_GRID : UI_MENU);
      break;
    case UI_CHAIN:
      st.chain[chainCur] = (st.chain[chainCur] + 1) % 9;
      calcChainLen();
      changed();
      break;
  }
}

static void uiLongPress() {
  if (introOn) introOn = false;
  setUi(ui == UI_GRID ? UI_MENU : (ui == UI_MENU ? UI_GRID : UI_MENU));  // (edit, ask, chain: to the list)
}

static int16_t detents(EncoderButton &eb) {
  int16_t inc = eb.increment();
  if (!(ms & MS_ENC)) inc = -inc;  // hw.eb counts the other way round than a normal encoder
  return inc;
}

void onTurn(EncoderButton &eb) {
  uiTurn(detents(eb), false);
}

void onPressedTurn(EncoderButton &eb) {
  heldTurned = true;
  uiTurn(detents(eb), true);
}

void onClick(EncoderButton &eb) {
  uiClick(eb.clickCount());
}

void onPressed(EncoderButton &) {
  held = true;
  heldTurned = false;
  longDone = false;
  pressMs = ms16();
}

void onReleased(EncoderButton &) {  // (also after press + turn)
  held = false;
  menuGuard = false;
  redraw = true;
}

void onIdle(EncoderButton &) {
  if (ui != UI_GRID) setUi(UI_GRID);
}

// ---------- display ----------
#define GX 16   // grid left edge: a step is 5 px wide on a 7 px pitch
#define GY 10   // top of the first voice row; the rows are 13 px apart and 11 px high
#define BAR_Y 50

static void drawBox(int16_t x, int16_t y, int16_t w, int16_t h) {
  hw.display.fillRect(x, y, w, h, BLACK);
  hw.display.drawRect(x, y, w, h, WHITE);
}

// Text at the right edge.
static void printRight(int16_t xr, int16_t y, const char *s) {
  hw.display.setCursor(xr - 6 * strlen(s), y);
  hw.display.print(s);
}

// Header: pattern (and the queued one, or the chain position), length, tempo or EXT.
static void drawHeader() {
  Adafruit_SSD1306 &d = hw.display;
  char b[8];
  d.setCursor(0, 0);
  d.print('P');
  if (!st.chainOn && playPat != selPat) {  // a switch waits for the end of the pattern
    d.print(playPat + 1);
    d.print('>');
  }
  d.print(selPat + 1);
  if (st.chainOn) {
    d.print(F(" C"));
    d.print(chainPos == 0xFF ? 0 : chainPos + 1);
    d.print('/');
    d.print(chainLen);
  }
  d.setCursor(78, 0);
  d.print('L');
  d.print(st.len[selPat]);
  if (!intActive()) strcpy_P(b, PSTR("EXT"));
  else if (!running) strcpy_P(b, PSTR("STOP"));
  else utoa(st.bpm, b, 10);
  printRight(128, 0, b);
}

// 3 voices x 16 steps: a dot = off, a small square = hit, a tall block = accent (outlined past
// the pattern's length). The cursor inverts its cell; the playing step has a bar underneath.
static void drawGrid() {
  Adafruit_SSD1306 &d = hw.display;
  uint8_t len = st.len[selPat];
  for (uint8_t v = 0; v < 3; v++) {
    int16_t y = GY + 13 * v;
    bool onRow = (curV == v);
    if (onRow) d.fillRect(0, y - 1, 14, 13, WHITE);
    d.setTextColor(onRow ? BLACK : WHITE);
    d.setCursor(1, y + 2);
    d.print((const __FlashStringHelper *)LABELS[v]);
    d.setTextColor(WHITE);
    for (uint8_t s = 0; s < N_STEP; s++) {
      int16_t x = GX + 7 * s;
      uint8_t k = getStep(selPat, v, s);
      bool on = s < len;
      if (k == 0) {
        if (on) d.drawPixel(x + 2, y + 5, WHITE);
      } else {
        int16_t yy = (k == 1) ? y + 3 : y, h = (k == 1) ? 5 : 11;
        if (on) d.fillRect(x, yy, 5, h, WHITE);
        else d.drawRect(x, yy, 5, h, WHITE);
      }
      if (onRow && s == curS) d.fillRect(x - 1, y - 1, 7, 13, SSD1306_INVERSE);
    }
  }
  for (uint8_t s = 0; s < N_STEP; s += 4) d.drawFastVLine(GX + 7 * s + 2, 54, 2, WHITE);  // beats
  if (playedPat == selPat) d.fillRect(GX + 7 * playedStep, BAR_Y, 5, 3, WHITE);
}

static const __FlashStringHelper *toastText(uint8_t t) {
  switch (t) {
    case T_SAVED: return F("saved");
    case T_COPIED: return F("copied");
    case T_CLEARED: return F("cleared");
    case T_RESET: return F("first-start state");
    default: return F("chain is empty");
  }
}

// The bottom line: a message, else what the cursor is on.
static void drawFooter() {
  Adafruit_SSD1306 &d = hw.display;
  d.setCursor(0, 57);
  if (toastKind != T_NONE) {
    const __FlashStringHelper *s = toastText(toastKind);
    int16_t w = 6 * strlen_P((const char *)s) + 6;
    d.fillRect(64 - w / 2, 56, w, 8, WHITE);
    d.setTextColor(BLACK);
    d.setCursor(64 - w / 2 + 3, 57);
    d.print(s);
    d.setTextColor(WHITE);
    return;
  }
  uint8_t k = getStep(selPat, curV, curS);
  d.print((const __FlashStringHelper *)LABELS[curV]);
  d.print(' ');
  d.print(curS + 1);
  d.print(' ');
  d.print(k == 0 ? F("off") : k == 1 ? F("hit") : F("accent"));
}

// A value box: title and value (big when it fits).
static void drawValueBox(const char *title, const char *value) {
  Adafruit_SSD1306 &d = hw.display;
  drawBox(4, 9, 120, 42);
  d.setCursor(8, 13);
  d.print(title);
  bool big = strlen(value) * 12 <= 112;
  d.setTextSize(big ? 2 : 1);
  d.setCursor(8, big ? 27 : 31);
  d.print(value);
  d.setTextSize(1);
}

static void drawMenu() {
  Adafruit_SSD1306 &d = hw.display;
  d.fillRect(0, 0, 128, 9, WHITE);
  d.setTextColor(BLACK);
  d.setCursor(2, 1);
  d.print(F("BEATSEQ"));
  d.setCursor(86, 1);
  d.print(F("beta b1"));
  d.setTextColor(WHITE);
  for (uint8_t r = 0; r < MENU_ROWS; r++) {
    uint8_t i = menuTop + r;
    if (i >= M_COUNT) break;
    int16_t y = 11 + 9 * r;
    bool sel = (i == menuItem);
    if (sel) {
      d.fillRect(0, y - 1, 123, 9, WHITE);
      d.setTextColor(BLACK);
    }
    char b[11];
    strcpy_P(b, MENU_NAMES[i]);
    d.setCursor(3, y);
    d.print(b);
    itemText(i, b);
    printRight(120, y, b);
    d.setTextColor(WHITE);
  }
  d.drawFastVLine(126, 10, 54, WHITE);  // scroll bar
  int16_t th = 54 * MENU_ROWS / M_COUNT;
  d.fillRect(125, 10 + (54 - th) * menuTop / (M_COUNT - MENU_ROWS), 3, th, WHITE);
}

// Menu: the value box of the item (editing, or after a quick change), or the Copy / Clear question.
static void drawBoxes() {
  char t[19], b[18];
  if (ui == UI_ASK) {
    strcpy_P(t, askKind == A_COPY ? PSTR("Copy to pattern") : PSTR("Clear"));
    if (askKind == A_COPY) {
      if (askArg) utoa(askArg, b, 10);
      else strcpy_P(b, PSTR("cancel"));
    } else {
      strcpy_P(b, askArg == 0 ? PSTR("no") : askArg == 1 ? PSTR("pattern") : PSTR("reset all"));
    }
  } else {
    strcpy_P(t, MENU_NAMES[menuItem]);
    if (ui == UI_EDIT) strcat_P(t, PSTR(": edit"));
    itemText(menuItem, b);
  }
  drawValueBox(t, b);
  if (ui == UI_ASK) {
    hw.display.setCursor(8, 42);
    hw.display.print(F("turn, then click"));
  }
}

// The chain: 16 slots, 2 rows of 8. The cursor slot is framed twice, the slot that plays is inverted,
// slots after the end are small.
static void drawChain() {
  Adafruit_SSD1306 &d = hw.display;
  d.fillRect(0, 0, 128, 9, WHITE);
  d.setTextColor(BLACK);
  d.setCursor(2, 1);
  d.print(F("CHAIN"));
  d.setCursor(80, 1);
  d.print(st.chainOn ? F("on") : F("off"));
  d.setTextColor(WHITE);
  for (uint8_t i = 0; i < CHAIN_MAX; i++) {
    int16_t x = 16 * (i & 7), y = 12 + 22 * (i >> 3);
    uint8_t v = st.chain[i];
    bool play = st.chainOn && i == chainPos;
    if (play) d.fillRect(x + 1, y, 14, 20, WHITE);
    else d.drawRect(x + 1, y, 14, 20, WHITE);
    if (i == chainCur) d.drawRect(x, y - 1, 16, 22, WHITE);
    d.setTextColor(play ? BLACK : WHITE);
    bool big = i < chainLen;
    d.setTextSize(big ? 2 : 1);
    d.setCursor(x + (big ? 3 : 6), y + (big ? 3 : 6));
    if (v) d.print(v);
    else d.print('-');
    d.setTextSize(1);
    d.setTextColor(WHITE);
  }
  d.setCursor(0, 57);
  d.print(F("click: set  hold: back"));
}

static void drawIntro() {
  Adafruit_SSD1306 &d = hw.display;
  d.setTextSize(2);
  d.setCursor(22, 14);
  d.print(F("BeatSeq"));
  d.setTextSize(1);
  d.setCursor(43, 36);
  d.print(F("beta b1"));
  d.setCursor(22, 52);
  d.print(F("A-RYTH-MATIK"));
}

// Draw the current state and send it. False = not shown (display bus guard: try again).
static bool drawScreen() {
  Adafruit_SSD1306 &d = hw.display;
  d.clearDisplay();
  d.setTextSize(1);
  d.setTextColor(WHITE);
  d.setTextWrap(false);
  if (introOn) {
    drawIntro();
  } else if (ui == UI_GRID) {
    drawHeader();
    drawGrid();
    drawFooter();
  } else if (ui == UI_CHAIN) {
    drawChain();
  } else {
    drawMenu();
    if (ui != UI_MENU || popOn) drawBoxes();
  }
  return i2cGuardShow(d);
}

void setup() {
  // Encoder direction and panel orientation (setup screen with the button held at power-on).
  ms = moduleSetup(hw.display);
  hw.config.RotatePanel = ms & MS_PANEL;  // libmodulove turns the display and swaps CLK/RST
  clkBit = (ms & MS_PANEL) ? _BV(3) : _BV(5);  // CLK in D13 = PB5 (turned panel: D11 = PB3)
  rstBit = (ms & MS_PANEL) ? _BV(5) : _BV(3);

  loadSettings();
  applyClock();  // (Timer1 is not running yet: only its values are set)

  i2cGuardBegin();  // a stuck display bus can no longer freeze the module
  hw.Init();

  // Outputs and LEDs as outputs. BeatSeq writes them itself (FastGPIO) and maps the panel itself.
  PinOut1::setOutputLow();
  PinOut2::setOutputLow();
  PinOut3::setOutputLow();
  PinOut4::setOutputLow();
  PinOut5::setOutputLow();
  PinOut6::setOutputLow();
  PinLed1::setOutputLow();
  PinLed2::setOutputLow();
  PinLed3::setOutputLow();
  PinLed4::setOutputLow();
  PinLed5::setOutputLow();
  PinLed6::setOutputLow();
  PinClkLed::setOutputLow();

  // libmodulove's encoder (D2/D3, switch D12); the long press is timed here (no turning).
  hw.eb.setDebounceInterval(5);
  hw.eb.setMultiClickInterval(CLICK_MS);
  hw.eb.setLongClickDuration(LONG_PRESS_MS - 50);  // a release after the long press is no click
  hw.eb.setIdleTimeout(IDLE_MS);
  hw.eb.setEncoderHandler(onTurn);
  hw.eb.setEncoderPressedHandler(onPressedTurn);
  hw.eb.setClickHandler(onClick);
  hw.eb.setPressedHandler(onPressed);
  hw.eb.setReleasedHandler(onReleased);
  hw.eb.setEncoderReleasedHandler(onReleased);
  hw.eb.setIdleHandler(onIdle);

  startClock();  // clock, reset and the outputs run from here on (also during the start screen)
  introMs = ms16();
}

void loop() {
  static uint16_t lastDrawMs;
  static uint8_t drawnSteps;
  static bool drawnExt;

  hw.eb.update();
  if (held && !heldTurned && !longDone && since(pressMs) >= LONG_PRESS_MS) {
    longDone = true;
    uiLongPress();
  }
  if (introOn && since(introMs) >= INTRO_MS) {
    introOn = false;
    redraw = true;
  }

  updateTrigLen();
  if (popOn && since(popMs) >= POPUP_MS) {
    popOn = false;
    redraw = true;
  }
  if (toastKind != T_NONE && since(toastMs) >= TOAST_MS) {
    toastKind = T_NONE;
    redraw = true;
  }
  uint8_t s = stepCount;
  bool ext = extClock;
  if (s != drawnSteps || ext != drawnExt) {  // the playhead moved, the clock source changed
    drawnSteps = s;
    drawnExt = ext;
    redraw = true;
  }

  if (dirty && since(changedAt) >= SAVE_DELAY_MS && saveGap()) saveSettings();

  if (redraw && since(lastDrawMs) >= REFRESH_MS) {
    redraw = false;
    lastDrawMs = ms16();
    if (!drawScreen()) redraw = true;  // display bus guard skipped it: try again
  }
}
