#include "LGT8F_Compat.h"  // Nano + LGT8F328P from one .hex (chip setup, EEPROM) - must be the first include
#include "ModuleSetup.h"   // encoder direction and panel orientation, saved for the whole module
#include "src/libmodulove/arythmatik.h"
#include <avr/pgmspace.h>
#include <util/atomic.h>

/*
 * Zeitmaschine - a master clock with six outputs. beta b1.
 *
 * Inspired by the Count module of SignalFunctionSet for VCV Rack. No code from it.
 *
 * One clock, six outputs. Each output has its own rate (x8 .. /32 of the beat), a mask of 8 steps
 * over one cycle of that rate, a gate length and a mode (CLOCK, RESET, RUN). Swing is global.
 *
 * Timing: everything that touches an output happens in interrupts. Timer1 makes ticks of 1/96
 * beat. With the internal clock a tick is one compare match (the tempo is the tick length, the
 * rounding error is spread over the ticks). With an external clock the CLK edges set the beat:
 * between two edges Timer1 makes the ticks at the speed of the last interval, and an edge makes
 * up for ticks that are still missing (so the outputs are never behind the clock).
 * The display never delays an output.
 *
 * Encoder:
 *   turn          select; while editing: change the value (BPM: turn fast = bigger steps)
 *   click         edit the selected item / done (a step mask: click flips the step, OK = done)
 *   press + turn  coarse: BPM by 10, swing by 5, rates by octaves, a step mask through presets;
 *                 when not editing: jump to the next / previous block (global, OUT1 .. OUT6)
 *   double click  reset: all outputs back to step 1 on the next beat
 *   hold 1 s      start / stop (a bar fills up while you hold)
 *   8 s untouched the selection goes away
 */

// Configuration flags (see ModuleSetup.h)
//#define ENCODER_REVERSED
//#define ROTATE_PANEL

#if defined(REVERSE_ENCODER) && !defined(ENCODER_REVERSED)
#define ENCODER_REVERSED
#endif

using namespace modulove;
using namespace arythmatik;

#define MIN_BPM 20
#define MAX_BPM 300
#define TICKS_PER_BEAT 96
#define INTRO_MS 1500
#define IDLE_MS 8000
#define HOLD_MS 1000            // hold = start / stop
#define HOLD_BAR_MS 200         // the hold bar appears after this
#define DCLICK_MS 220
#define LAMP_MS 80              // a lamp stays on this long after its output fired
#define SAVE_MS 3000            // save 3 s after the last change (an LGT8F write freezes it ~46 ms)
#define EXT_MIN_TICK 1000       // an external clock may not make ticks shorter than this (Timer1 counts)

// Timer1 counts 2 MHz (16 MHz CPU) or 500 kHz (32 MHz): the slowest tick (20 BPM) must fit 16 bits.
#if F_CPU > 16000000UL
#define T1_CS (_BV(CS11) | _BV(CS10))
#define T1_HZ (F_CPU / 64UL)
#define US_TO_T1(us) ((us) / 2UL)
#else
#define T1_CS _BV(CS11)
#define T1_HZ (F_CPU / 8UL)
#define US_TO_T1(us) ((us) * 2UL)
#endif
#define TRIG_COUNTS (T1_HZ / 100UL)  // a trigger is about 10 ms

enum : uint8_t { SRC_AUTO, SRC_INT, SRC_EXT };
enum : uint8_t { RST_RESET, RST_RUN };
enum : uint8_t { M_CLOCK, M_RESET, M_RUN };
enum : uint8_t { UI_PLAY, UI_SELECT, UI_EDIT };
// Items in the order of selection: 5 global ones, then rate, steps, gate, mode of each output.
enum : uint8_t { I_BPM, I_SWING, I_SRC, I_PPQN, I_RST, I_LANE, NITEMS = I_LANE + 24 };
enum : uint8_t { F_RATE, F_STEPS, F_GATE, F_MODE };

struct Lane {
  uint8_t rate;  // index into PERIOD
  uint8_t mask;  // bit s = step s fires
  uint8_t gate;  // 0 = trigger, else index into GATE_PCT
  uint8_t mode;
};
struct Settings {  // saved as one block (EEPROM.put = one page swap on the LGT8F)
  char magic[2];
  uint16_t bpm;
  uint8_t swing;   // 50..75 %
  uint8_t src;
  uint8_t ppqn;    // index into PPQN_T
  uint8_t rstMode;
  Lane lane[6];
};

// Length of a step in ticks (1/96 beat) for the 16 rates: x8 x6 x4 x3 x2 x1 /2 /3 /4 /5 /6 /7 /8 /12 /16 /32.
const uint16_t PERIOD[16] PROGMEM = { 12, 16, 24, 32, 48, 96, 192, 288, 384, 480, 576, 672, 768, 1152, 1536, 3072 };
const char RATE_LBL[16][4] PROGMEM = { "x8", "x6", "x4", "x3", "x2", "x1", "/2", "/3", "/4", "/5", "/6", "/7", "/8", "/12", "/16", "/32" };
const uint8_t RATE_COARSE[9] PROGMEM = { 0, 2, 4, 5, 6, 8, 12, 14, 15 };  // octaves
const uint8_t GATE_PCT[6] PROGMEM = { 0, 10, 25, 50, 75, 90 };
const char GATE_LBL[6][4] PROGMEM = { "TRG", "10%", "25%", "50%", "75%", "90%" };
const char MODE_LBL[3][4] PROGMEM = { "CLK", "RST", "RUN" };
const uint8_t PPQN_T[5] PROGMEM = { 1, 2, 4, 8, 24 };
const uint8_t PRESETS[9] PROGMEM = { 0xFF, 0x55, 0xAA, 0x0F, 0xF0, 0x11, 0x01, 0x49, 0x00 };
const char G_NAME[5][7] PROGMEM = { "TEMPO", "SWING", "CLK IN", "PPQN", "RST" };
const char F_NAME[4][6] PROGMEM = { "RATE", "STEPS", "GATE", "MODE" };

Arythmatik hw;
uint8_t ms;  // module setup (ModuleSetup.h)

Settings settings = { { 'Z', '1' }, 120, 50, SRC_AUTO, 2, RST_RESET,
                      { { 5, 0xFF, 0, M_CLOCK }, { 4, 0xFF, 0, M_CLOCK }, { 2, 0xFF, 0, M_CLOCK },
                        { 6, 0xFF, 0, M_CLOCK }, { 8, 0xFF, 0, M_CLOCK }, { 12, 0xFF, 0, M_CLOCK } } };
bool settingsDirty;
uint32_t settingsChangedAt;

// Shared between the interrupts and the main loop.
volatile bool running = true;
volatile bool pend = true;     // restart (all outputs to step 1) on the next beat
volatile uint8_t gateBits;     // outputs of CLOCK / RESET lanes that are high, bit o = OUT(o+1) of the panel
volatile uint8_t runBits;      // lanes in RUN mode
volatile uint8_t fired;        // lanes that fired since the main loop looked
volatile uint8_t stepped;      // lanes that moved on (fired or not)
volatile uint16_t beatNo;      // beats since the start, 1 = the first
volatile uint32_t pos;         // ticks since the start; the next tick has this number
volatile bool extOn;           // CLK edges come
volatile uint32_t extIv;       // time between the last two CLK edges (us), 0 = not known yet
volatile uint32_t lastClkUs;

// Interrupt-only state (the PCINT and Timer1 interrupts never interrupt each other).
uint16_t cd[6] = { 1, 1, 1, 1, 1, 1 };  // ticks until the lane's next step (1 = on the next tick)
uint16_t gateLeft[6];                   // ticks until the gate ends (0 = low)
uint8_t step[6];                        // the lane's next step
uint8_t beatTick;                       // 0..95, 0 = a beat starts
uint8_t tpe = 24;                       // ticks per CLK edge
uint8_t tickPhase = 24;                 // ticks made since the last CLK edge (tpe = all)
uint16_t tBase, tRem, acc;              // internal tick = tBase (+1 now and then) Timer1 counts
uint16_t extTickLen = 5000;
uint16_t trigTicks = 2;
uint8_t pinsPrev, clkBit, rstBit;

// Display / UI (main loop only).
uint8_t uiMode = UI_PLAY, focus = I_BPM, stepCur;
bool introOn = true, redraw = true, pressTurned;
uint32_t introUntil, lastTurnMs;
uint16_t lampAt[6];

// ---------- outputs (interrupt side) ----------

// Six outputs and their LEDs: board output b = port bit, LED:
//   b0 D5=PD5 A0=PC0   b1 D6=PD6 A1=PC1   b2 D7=PD7 A2=PC2
//   b3 D8=PB0 D0=PD0   b4 D9=PB1 D1=PD1   b5 D10=PB2 A3=PC3
// An upside-down panel turns the outputs by 3 (OUT1-3 <-> OUT4-6). The CLK LED is PD4 (kept).
static void writeOutputs() {
  uint8_t m = gateBits;
  if (running) m |= runBits;
  if (ms & MS_PANEL) m = ((m << 3) | (m >> 3)) & 0x3F;
  PORTD = (PORTD & 0x1C) | ((m & 7) << 5) | ((m >> 3) & 3);
  PORTB = (PORTB & 0xF8) | ((m >> 3) & 7);
  PORTC = (PORTC & 0xF0) | (m & 7) | ((m >> 2) & 8);
}

static inline bool extDrives() {
  uint8_t s = settings.src;
  return s == SRC_EXT || (s == SRC_AUTO && extOn);
}

// A trigger is about 10 ms, but at least one tick.
static void setTrig(uint16_t len) {
  uint16_t t = TRIG_COUNTS / len;
  if (t * len < TRIG_COUNTS) t++;
  trigTicks = t;
}

// Everything back to step 1, beat 1: this tick fires step 1 of every lane.
static void restartLanes() {
  pend = false;
  pos = 0;
  beatTick = 0;
  beatNo = 0;
  uint8_t g = 0, bit = 1;
  for (uint8_t o = 0; o < 6; o++, bit <<= 1) {
    step[o] = 0;
    cd[o] = 1;
    gateLeft[o] = 0;
    if (settings.lane[o].mode == M_RESET) {  // RESET lanes pulse
      g |= bit;
      gateLeft[o] = trigTicks + 1;
      fired |= bit;
    }
  }
  gateBits = g;
}

// A lane's step comes: fire it when its bit is on, plan the next one (swing, gate length).
static void fireStep(uint8_t o, uint8_t bit) {
  Lane &l = settings.lane[o];
  uint8_t s = step[o];
  uint16_t p = pgm_read_word(&PERIOD[l.rate]);
  uint16_t off = p;  // the odd step of a pair comes off ticks after the even one
  if (p <= 48) off = (2 * p * settings.swing + 50) / 100;  // swing on x2 and faster
  uint16_t iv = (s & 1) ? 2 * p - off : off;
  if ((l.mask >> s) & 1) {
    uint16_t len = trigTicks;
    if (l.gate) len = (uint32_t)p * pgm_read_byte(&GATE_PCT[l.gate]) / 100;
    if (len >= iv) len = iv - 1;  // always a gap before the next step
    if (!len) len = 1;
    gateLeft[o] = len;
    gateBits |= bit;
    fired |= bit;
  }
  stepped |= bit;
  step[o] = (s + 1) & 7;
  cd[o] = iv;
}

// One tick of 1/96 beat. Interrupts are off.
static void tick() {
  if (!running) return;
  if (pend && beatTick == 0) restartLanes();
  if (beatTick == 0) {  // CLK LED: a flash on every beat
    beatNo++;
    PORTD |= _BV(4);
  } else if (beatTick == trigTicks) {
    PORTD &= ~_BV(4);
  }
  uint8_t bit = 1;
  for (uint8_t o = 0; o < 6; o++, bit <<= 1) {
    if (gateLeft[o] && !--gateLeft[o]) gateBits &= ~bit;
    if (settings.lane[o].mode == M_CLOCK && !--cd[o]) fireStep(o, bit);
  }
  pos++;
  if (++beatTick == TICKS_PER_BEAT) beatTick = 0;
  writeOutputs();
}

static void doStart() {  // everything starts on beat 1: with the next tick
  if (running) return;
  running = true;
  pend = true;
  beatTick = 0;
  writeOutputs();
}

// All gates and the CLK LED low.
static void endGates() {
  gateBits = 0;
  for (uint8_t o = 0; o < 6; o++) gateLeft[o] = 0;
  PORTD &= ~_BV(4);
  writeOutputs();
}

static void doStop() {
  running = false;
  pend = false;
  endGates();
}

// A CLK rising edge: the beat comes from outside.
static void onClock() {
  uint32_t now = micros();
  uint32_t iv = now - lastClkUs;
  bool was = extOn;
  lastClkUs = now;
  extOn = true;
  if (was && iv < 4000000UL) {  // the tick length of this interval: its length / ticks per edge
    extIv = iv;
    uint32_t c = US_TO_T1(iv) / tpe;
    extTickLen = (c < EXT_MIN_TICK) ? EXT_MIN_TICK : (c > 65535UL) ? 65535 : c;
  } else {  // the first edge: no interval known yet, keep the internal tempo
    extIv = 0;
    extTickLen = tBase;
    tickPhase = tpe;
    if (running && settings.src != SRC_INT) {  // a clock arrives: start on beat 1
      pend = true;
      beatTick = 0;
    }
  }
  if (settings.src == SRC_INT) return;  // CLK is ignored (but still measured)
  setTrig(extTickLen);
  while (tickPhase < tpe) {  // ticks this interval did not get to
    tickPhase++;
    tick();
  }
  tickPhase = 1;
  tick();  // this edge's tick
  TCNT1 = 0;
  OCR1A = extTickLen - 1;
  TIFR1 = _BV(OCF1A);
}

// libmodulove's ISR(PCINT0_vect) calls this on every pin change of CLK or RST.
void onInputChange() {
  uint8_t pins = PINB;
  uint8_t changed = pins ^ pinsPrev;
  pinsPrev = pins;
  if (changed & rstBit) {
    bool high = pins & rstBit;
    if (settings.rstMode == RST_RESET) {
      if (high && running) pend = true;  // back to step 1 on the next beat
    } else if (high) {
      doStart();
    } else {
      doStop();
    }
  }
  if ((changed & clkBit) && (pins & clkBit)) onClock();
}

// Timer1: a tick of the internal clock, or the in-between ticks of an external one.
ISR(TIMER1_COMPA_vect) {
  if (extOn) {
    uint32_t iv = extIv;
    if (micros() - lastClkUs > (iv ? 2 * iv + 500000UL : 4000000UL)) {  // the clock stopped
      extOn = false;
      extIv = 0;
      tickPhase = tpe;
      setTrig(tBase);
      if (settings.src == SRC_EXT) endGates();  // no ticks will end them
    }
  }
  if (extDrives()) {
    OCR1A = extTickLen - 1;
    if (tickPhase < tpe) {
      tickPhase++;
      tick();
    }
    return;
  }
  uint16_t len = tBase;
  acc += tRem;
  if (acc >= TICKS_PER_BEAT) {
    acc -= TICKS_PER_BEAT;
    len++;
  }
  OCR1A = len - 1;
  tick();
}

// ---------- settings -> interrupt side (main loop) ----------

static void applyTempo() {
  uint32_t b = T1_HZ * 60UL / settings.bpm;  // Timer1 counts per beat
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    tBase = b / TICKS_PER_BEAT;
    tRem = b % TICKS_PER_BEAT;
    if (!extDrives()) setTrig(tBase);
  }
}

static void applyPpqn() {
  uint8_t t = TICKS_PER_BEAT / pgm_read_byte(&PPQN_T[settings.ppqn]);
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    tpe = t;
    tickPhase = t;
    extIv = 0;
  }
}

// The lane's place in the cycle from the tick count, so that a change of rate, swing or mode
// keeps it on the beat grid (a pair of steps = 2 periods, the odd step comes `off` after the even).
static void alignLane(uint8_t o) {
  Lane &l = settings.lane[o];
  uint16_t p = pgm_read_word(&PERIOD[l.rate]);
  uint16_t q = 2 * p, off = p;
  if (p <= 48) off = (q * settings.swing + 50) / 100;
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    uint32_t t = pos;
    uint16_t r = t % q;
    uint8_t pair = ((t / q) & 3) * 2;
    if (!r) {
      step[o] = pair;
      cd[o] = 1;
    } else if (r <= off) {
      step[o] = pair + 1;
      cd[o] = off - r + 1;
    } else {
      step[o] = (pair + 2) & 7;
      cd[o] = q - r + 1;
    }
  }
}

static void alignAll() {
  for (uint8_t o = 0; o < 6; o++) alignLane(o);
}

static void applyModes() {
  uint8_t r = 0;
  for (uint8_t o = 0; o < 6; o++)
    if (settings.lane[o].mode == M_RUN) r |= 1 << o;
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    runBits = r;
    writeOutputs();
  }
}

static void applyAll() {
  applyTempo();
  applyPpqn();
  applyModes();
  alignAll();
}

// ---------- settings ----------

static void loadSettings() {
  Settings st;
  EEPROM.get(0, st);
  bool ok = st.magic[0] == 'Z' && st.magic[1] == '1' && st.bpm >= MIN_BPM && st.bpm <= MAX_BPM
            && st.swing >= 50 && st.swing <= 75 && st.src <= SRC_EXT && st.ppqn < 5 && st.rstMode <= RST_RUN;
  for (uint8_t o = 0; o < 6; o++) {
    Lane &l = st.lane[o];
    ok = ok && l.rate < 16 && l.gate < 6 && l.mode <= M_RUN;
  }
  if (ok) settings = st;
}

static void settingsChanged() {
  settingsDirty = true;
  settingsChangedAt = millis();
}

// ---------- items and values ----------

static uint8_t *itemPtr(uint8_t it, uint8_t &lo, uint8_t &hi) {
  lo = 0;
  switch (it) {
    case I_SWING: lo = 50; hi = 75; return &settings.swing;
    case I_SRC: hi = 2; return &settings.src;
    case I_PPQN: hi = 4; return &settings.ppqn;
    case I_RST: hi = 1; return &settings.rstMode;
  }
  Lane &l = settings.lane[(it - I_LANE) >> 2];
  switch ((it - I_LANE) & 3) {
    case F_RATE: hi = 15; return &l.rate;
    case F_STEPS: hi = 255; return &l.mask;
    case F_GATE: hi = 5; return &l.gate;
  }
  hi = 2;
  return &l.mode;
}

static inline bool isSteps() {
  return focus >= I_LANE && ((focus - I_LANE) & 3) == F_STEPS;
}

// Change the selected item by inc (signed). coarse: big steps.
static void change(int16_t inc, bool coarse) {
  uint8_t it = focus;
  if (it == I_BPM) {
    int16_t v = settings.bpm + inc * (coarse ? 10 : 1);
    settings.bpm = constrain(v, MIN_BPM, MAX_BPM);
    applyTempo();
  } else {
    uint8_t lo, hi;
    uint8_t *p = itemPtr(it, lo, hi);
    int16_t v = *p;
    if (coarse && it >= I_LANE && ((it - I_LANE) & 3) == F_RATE) {  // through the octaves
      uint8_t i = 0;
      while (i < 8 && pgm_read_byte(&RATE_COARSE[i]) < v) i++;
      if (inc > 0) {
        if (pgm_read_byte(&RATE_COARSE[i]) == v && i < 8) i++;
      } else if (i) {
        i--;
      }
      v = pgm_read_byte(&RATE_COARSE[i]);
    } else {
      v += inc * ((coarse && it == I_SWING) ? 5 : 1);
      if (hi - lo <= 4 && it != I_SWING) {  // short lists go round
        if (v > hi) v = lo;
        if (v < lo) v = hi;
      }
    }
    *p = constrain(v, (int16_t)lo, (int16_t)hi);
    if (it == I_SWING) alignAll();
    else if (it == I_PPQN) applyPpqn();
    else if (it >= I_LANE) {
      uint8_t f = (it - I_LANE) & 3, o = (it - I_LANE) >> 2;
      if (f == F_MODE) {
        applyModes();
        if (running && *p != M_CLOCK) {
          ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
            gateBits &= ~(1 << o);
            gateLeft[o] = 0;
            writeOutputs();
          }
        }
      }
      if (f == F_RATE || f == F_MODE) alignLane(o);
    }
  }
  settingsChanged();
}

// A step mask through the presets.
static void nextPreset(int8_t dir) {
  uint8_t *m = &settings.lane[(focus - I_LANE) >> 2].mask;
  int8_t i = -1;
  for (uint8_t k = 0; k < 9; k++)
    if (pgm_read_byte(&PRESETS[k]) == *m) i = k;
  i += dir;
  i = (i < 0) ? 8 : (i > 8) ? 0 : i;
  *m = pgm_read_byte(&PRESETS[i]);
  settingsChanged();
}

// ---------- encoder ----------

static int16_t encInc(EncoderButton &eb) {
  int16_t inc = eb.increment();
  if (!(ms & MS_ENC)) inc = -inc;  // hw.eb counts the other way round than a normal encoder
  return inc;
}

static void uiAction() {
  introOn = false;
  redraw = true;
}

void onTurn(EncoderButton &eb) {
  int16_t inc = encInc(eb);
  if (!inc) return;
  uiAction();
  uint32_t now = millis(), dt = now - lastTurnMs;
  lastTurnMs = now;
  if (uiMode == UI_EDIT) {
    if (isSteps()) {
      stepCur = constrain((int16_t)stepCur + (inc > 0 ? 1 : -1), 0, 8);
    } else {
      if (focus == I_BPM) {  // turning fast: steps of 2 and 5
        uint16_t per = (dt > 1000 ? 1000 : dt) / (inc > 0 ? inc : -inc);
        inc *= (per < 60) ? 5 : (per < 150) ? 2 : 1;
      }
      change(inc, false);
    }
  } else if (uiMode == UI_PLAY) {
    uiMode = UI_SELECT;  // the first detent only shows the selection
  } else {
    focus = constrain((int16_t)focus + inc, 0, NITEMS - 1);
  }
}

void onPressTurn(EncoderButton &eb) {
  int16_t inc = encInc(eb);
  pressTurned = true;
  if (!inc) return;
  uiAction();
  if (uiMode == UI_EDIT) {
    if (isSteps()) nextPreset(inc > 0 ? 1 : -1);
    else change(inc, true);
    return;
  }
  uiMode = UI_SELECT;  // to the start of the next / this / previous block: global, OUT1 .. OUT6
  uint8_t f = focus;
  if (inc > 0) {
    focus = (f < I_LANE) ? I_LANE : (f < NITEMS - 4) ? I_LANE + ((f - I_LANE) / 4 + 1) * 4 : f;
  } else if (f >= I_LANE) {
    uint8_t s = I_LANE + ((f - I_LANE) / 4) * 4;
    focus = (f > s) ? s : (s > I_LANE) ? s - 4 : 0;
  } else {
    focus = 0;
  }
}

void onPressed(EncoderButton &) {
  pressTurned = false;  // the hold bar starts
  redraw = true;
}

void onClick(EncoderButton &) {
  uiAction();
  if (uiMode != UI_EDIT) {
    uiMode = UI_EDIT;
    stepCur = 0;
  } else if (!isSteps()) {
    uiMode = UI_SELECT;
  } else if (stepCur == 8) {
    uiMode = UI_SELECT;
  } else {
    settings.lane[(focus - I_LANE) >> 2].mask ^= 1 << stepCur;
    settingsChanged();
  }
}

void onDoubleClick(EncoderButton &) {  // reset: step 1 on the next beat
  uiAction();
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    if (running) pend = true;
  }
}

void onLongPress(EncoderButton &) {  // hold: start / stop
  uiAction();
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    if (running) doStop();
    else doStart();
  }
}

void onIdle(EncoderButton &) {
  uiMode = UI_PLAY;
  redraw = true;
}

// ---------- display ----------

static inline bool sel(uint8_t it) {
  return uiMode != UI_PLAY && focus == it;
}

static inline const __FlashStringHelper *fs(const char *p) {
  return (const __FlashStringHelper *)p;
}

// The measured incoming tempo, 0 = not known yet.
static uint16_t extBpm() {
  uint32_t iv;
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    iv = extIv;
  }
  if (!iv) return 0;
  uint32_t d = iv * pgm_read_byte(&PPQN_T[settings.ppqn]);
  uint32_t b = (60000000UL + d / 2) / d;
  return (b > 999) ? 999 : b;
}

// The value of item it as text (big: the long form for the edit line).
static void printValue(uint8_t it, bool big) {
  Adafruit_SSD1306 &d = hw.display;
  if (it == I_BPM) {
    d.print(settings.bpm);
    return;
  }
  uint8_t lo, hi;
  uint8_t v = *itemPtr(it, lo, hi);
  if (it == I_SWING) {
    d.print(v);
    if (big) d.print('%');  // the status cell has room for "SW50" only
  } else if (it == I_SRC) {
    d.print(v == SRC_AUTO ? F("AUTO") : v == SRC_INT ? F("INT") : F("EXT"));
  } else if (it == I_PPQN) {
    d.print(pgm_read_byte(&PPQN_T[v]));
  } else if (it == I_RST) {
    d.print(v ? (big ? F("RUN/STOP") : F("RUN")) : (big ? F("RESET") : F("RST")));
  } else {
    uint8_t f = (it - I_LANE) & 3;
    d.print(fs(f == F_RATE ? RATE_LBL[v] : f == F_GATE ? GATE_LBL[v] : MODE_LBL[v]));
  }
}

// A small text cell, inverted when selected. Text color is left black when it was.
static void cell(uint8_t it, int16_t x, int16_t y, uint8_t w) {
  Adafruit_SSD1306 &d = hw.display;
  if (sel(it)) {
    d.fillRect(x - 1, y - 1, w + 1, 9, WHITE);
    d.setTextColor(BLACK);
  }
  d.setCursor(x, y);
}

static uint8_t litNow(uint16_t t) {
  uint8_t m = 0, gb = gateBits;
  for (uint8_t o = 0; o < 6; o++) {
    bool on = (settings.lane[o].mode == M_RUN) ? running : ((gb >> o) & 1) || (uint16_t)(t - lampAt[o]) < LAMP_MS;
    if (on) m |= 1 << o;
  }
  return m;
}

static void drawHeader(bool run, bool ext, bool extD, uint16_t beat) {
  Adafruit_SSD1306 &d = hw.display;
  // Tempo, big (the measured one while an external clock drives).
  if (sel(I_BPM)) {
    d.fillRect(0, 0, 37, 16, WHITE);
    d.setTextColor(BLACK);
  }
  uint16_t b = extD ? extBpm() : settings.bpm;
  uint8_t digits = b >= 100 ? 3 : b >= 10 ? 2 : 1;
  d.setTextSize(2);
  d.setCursor(36 - 12 * (b ? digits : 3), 0);
  if (b) d.print(b);
  else d.print(F("---"));
  d.setTextSize(1);
  d.setTextColor(WHITE);
  // Run state: a triangle (running) or a square (stopped); inverted while a reset waits.
  if (run) d.fillTriangle(40, 0, 40, 6, 46, 3, WHITE);
  else d.fillRect(40, 0, 6, 7, WHITE);
  if (pend && run) {
    d.fillRect(48, -1, 20, 9, WHITE);
    d.setTextColor(BLACK);
  }
  d.setCursor(50, 0);
  d.print(run ? F("RUN") : F("STOP"));
  d.setTextColor(WHITE);
  d.setCursor(78, 0);
  d.print(beat % 1000);
  // Source: AUTO shows what it follows now; EXT without a clock blinks.
  uint8_t s = settings.src;
  bool blink = s == SRC_EXT && !ext && ((millis() >> 8) & 1);
  cell(I_SRC, 98, 0, 30);
  if (blink) {
    d.fillRect(97, -1, 31, 9, WHITE);
    d.setTextColor(BLACK);
  }
  d.print(s == SRC_AUTO ? (ext ? F("A-EXT") : F("A-INT")) : s == SRC_INT ? F("INT") : F("EXT"));
  d.setTextColor(WHITE);
  // Swing, input resolution, RST mode.
  cell(I_SWING, 38, 8, 24);
  d.print(F("SW"));
  printValue(I_SWING, false);
  d.setTextColor(WHITE);
  cell(I_PPQN, 64, 8, 18);
  d.print('P');
  printValue(I_PPQN, false);
  d.setTextColor(WHITE);
  cell(I_RST, 85, 8, 42);
  d.print(F("R:"));
  printValue(I_RST, false);
  d.setTextColor(WHITE);
}

// The edit line: name small, the value big. A step mask shows its eight steps and OK.
static void drawEdit() {
  Adafruit_SSD1306 &d = hw.display;
  d.setCursor(0, 4);
  uint8_t f = F_RATE;
  if (focus < I_LANE) {
    d.print(fs(G_NAME[focus]));
  } else {
    f = (focus - I_LANE) & 3;
    d.print(F("OUT"));
    d.print(((focus - I_LANE) >> 2) + 1);
    if (f != F_STEPS) {
      d.print(' ');
      d.print(fs(F_NAME[f]));
    }
  }
  if (f == F_STEPS && focus >= I_LANE) {
    uint8_t m = settings.lane[(focus - I_LANE) >> 2].mask;
    for (uint8_t i = 0; i < 8; i++) {
      int16_t x = 26 + 11 * i;
      if ((m >> i) & 1) d.fillRect(x, 3, 8, 10, WHITE);
      else d.drawRect(x, 3, 8, 10, WHITE);
      if (i == stepCur) d.drawRect(x - 1, 1, 10, 14, WHITE);
    }
    d.setCursor(114, 4);
    d.print(F("OK"));
    if (stepCur == 8) d.drawRect(112, 1, 15, 14, WHITE);
    return;
  }
  d.setCursor(d.getCursorX() + 6, 0);
  d.setTextSize(2);
  printValue(focus, true);
  d.setTextSize(1);
}

// One output: rate, its steps (the one that played has a bar above it), gate, lamp.
static void drawLane(uint8_t o, uint8_t lit) {
  Adafruit_SSD1306 &d = hw.display;
  Lane &l = settings.lane[o];
  uint8_t it = I_LANE + 4 * o;
  int16_t y = 16 + 8 * o;
  bool clk = l.mode == M_CLOCK;
  cell(it + F_RATE, 1, y, 18);
  d.print(fs(clk ? RATE_LBL[l.rate] : MODE_LBL[l.mode]));
  d.setTextColor(WHITE);
  if (clk) {
    uint8_t cur = running ? (step[o] + 7) & 7 : 0;
    for (uint8_t i = 0; i < 8; i++) {
      int16_t x = 21 + 9 * i;
      if ((l.mask >> i) & 1) d.fillRect(x, y + 3, 8, 4, WHITE);
      else d.drawFastHLine(x, y + 5, 8, WHITE);
      if (i == cur) d.drawFastHLine(x, y + 1, 8, WHITE);
    }
    if (sel(it + F_STEPS)) d.drawRect(19, y, 76, 8, WHITE);
    cell(it + F_GATE, 97, y, 18);
    d.print(fs(GATE_LBL[l.gate]));
    d.setTextColor(WHITE);
  } else {
    d.setCursor(21, y);
    d.print(l.mode == M_RESET ? F("start / reset") : F("high = running"));
  }
  if ((lit >> o) & 1) d.fillRect(115, y + 1, 13, 6, WHITE);
  else d.drawRect(115, y + 1, 13, 6, WHITE);
  if (sel(it + F_MODE)) d.drawRect(113, y - 1, 15, 9, WHITE);
}

static void drawIntro() {
  Adafruit_SSD1306 &d = hw.display;
  d.setTextSize(2);
  d.setCursor(40, 6);
  d.print(F("Zeit"));
  d.setCursor(16, 24);
  d.print(F("maschine"));
  d.setTextSize(1);
  d.setCursor(46, 50);
  d.print(F("beta b1"));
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
  uint16_t beat;
  bool run, ext;
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    beat = beatNo;
    run = running;
    ext = extOn;
  }
  bool extD = extDrives();
  if (uiMode == UI_EDIT) drawEdit();
  else drawHeader(run, ext, extD, beat);
  uint8_t lit = litNow(millis());
  for (uint8_t o = 0; o < 6; o++) drawLane(o, lit);
  if (hw.eb.isPressed() && !pressTurned) {  // hold bar: start / stop
    uint32_t t = hw.eb.currentDuration();
    if (t >= HOLD_BAR_MS && t < HOLD_MS) {
      d.fillRect(14, 24, 100, 16, BLACK);
      d.drawRect(14, 24, 100, 16, WHITE);
      d.setCursor(22, 28);
      d.print(run ? F("hold to STOP") : F("hold to START"));
      d.fillRect(16, 36, t * 96 / HOLD_MS, 2, WHITE);
    }
  }
  return i2cGuardShow(d);
}

// ---------- setup and loop ----------

void setup() {
  // Encoder direction and panel orientation (setup screen with the button held at power-on).
  ms = moduleSetup(hw.display);
  hw.config.RotatePanel = ms & MS_PANEL;  // libmodulove turns the display and swaps CLK/RST
  i2cGuardBegin();                        // a stuck display bus can no longer freeze the module
  hw.Init();
  // The outputs are written through the ports (writeOutputs), not through hw.outputs: no msFixLibOut4.
  DDRD |= _BV(0) | _BV(1) | _BV(4) | _BV(5) | _BV(6) | _BV(7);  // LED4, LED5, CLK LED, OUT1-3
  DDRB |= _BV(0) | _BV(1) | _BV(2);                           // OUT4-6
  DDRC |= _BV(0) | _BV(1) | _BV(2) | _BV(3);                  // LED1-3, LED6
  PORTD &= ~(_BV(0) | _BV(1) | _BV(4) | _BV(5) | _BV(6) | _BV(7));
  PORTB &= ~(_BV(0) | _BV(1) | _BV(2));
  PORTC &= ~(_BV(0) | _BV(1) | _BV(2) | _BV(3));
  clkBit = (ms & MS_PANEL) ? _BV(3) : _BV(5);  // CLK = D13 = PB5, RST = D11 = PB3 (swapped when turned)
  rstBit = (ms & MS_PANEL) ? _BV(5) : _BV(3);

  loadSettings();
  applyAll();
  tickPhase = tpe;
  extTickLen = tBase;

  hw.eb.setDebounceInterval(5);
  hw.eb.setMultiClickInterval(DCLICK_MS);
  hw.eb.setLongClickDuration(HOLD_MS);
  hw.eb.setIdleTimeout(IDLE_MS);
  hw.eb.setEncoderHandler(onTurn);
  hw.eb.setEncoderPressedHandler(onPressTurn);
  hw.eb.setPressedHandler(onPressed);
  hw.eb.setClickHandler(onClick);
  hw.eb.setDoubleClickHandler(onDoubleClick);
  hw.eb.setLongPressHandler(onLongPress);
  hw.eb.setIdleHandler(onIdle);

  // Timer1 in CTC mode makes the ticks; the clock and the outputs run from here (also during the start screen).
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    TCCR1A = 0;  // Arduino set Timer1 up for PWM on D9/D10; this firmware doesn't use analogWrite()
    TCCR1B = 0;
    TCNT1 = 0;
    OCR1A = tBase - 1;
    TIFR1 = _BV(OCF1A);
    TIMSK1 = _BV(OCIE1A);
    TCCR1B = _BV(WGM12) | T1_CS;
    pinsPrev = PINB;
    hw.AttachClockHandler(onInputChange);
  }
  introUntil = millis() + INTRO_MS;
}

void loop() {
  static uint32_t lastDrawMs;
  static uint16_t sigBeat;
  static uint8_t sigLit, sigState;
  hw.eb.update();
  uint32_t now = millis();
  if (introOn && (int32_t)(now - introUntil) >= 0) {
    introOn = false;
    redraw = true;
  }
  uint8_t f, st;
  uint16_t beat;
  bool run, ext;
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    f = fired;
    st = stepped;
    fired = 0;
    stepped = 0;
    beat = beatNo;
    run = running;
    ext = extOn;
  }
  for (uint8_t o = 0; o < 6; o++)
    if ((f >> o) & 1) lampAt[o] = now;
  uint8_t lit = litNow(now);
  uint8_t state = run | (ext << 1) | (pend << 2);
  if (f || st || lit != sigLit || beat != sigBeat || state != sigState) redraw = true;
  sigLit = lit;
  sigBeat = beat;
  sigState = state;
  if (hw.eb.isPressed() && !pressTurned) redraw = true;  // hold bar
  // Save once, 3 s after the last change. On an LGT8F328P the write freezes the chip ~46 ms:
  // wait for a moment without a gate (2 s at most) while running.
  if (settingsDirty && now - settingsChangedAt >= SAVE_MS
      && (!IS_LGT || !run || !gateBits || now - settingsChangedAt >= SAVE_MS + 2000)) {
    EEPROM.put(0, settings);
    settingsDirty = false;
  }
  if (redraw || now - lastDrawMs >= 250) {  // (the EXT blink)
    redraw = false;
    lastDrawMs = now;
    if (!drawScreen()) redraw = true;  // display bus guard skipped it: try again
  }
}
