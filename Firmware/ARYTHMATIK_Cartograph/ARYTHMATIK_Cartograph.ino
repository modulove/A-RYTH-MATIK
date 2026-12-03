#include "LGT8F_Compat.h"  // Nano + LGT8F328P from one .hex (chip setup, EEPROM) - must be the first include
#include "ModuleSetup.h"  // encoder direction and panel orientation, saved for the whole module
#include "EncoderLite.h"  // EncoderButton with a smaller update()
#include "src/libmodulove/arythmatik.h"
#include <avr/pgmspace.h>
#include <util/atomic.h>
#include <FastGPIO.h>
#include "GridsPattern.h"  // Grids' drum map and pattern generator (Emilie Gillet, GPL-3.0)

/*
 * Cartograph - the drum mode of Mutable Instruments Grids for the A-RYTH-MATIK (beta b2)
 * Based on Mutable Instruments Grids by Émilie Gillet, GPL-3.0; port for the A-RYTH-MATIK by Modulove.
 *
 * Copyright 2011-2012 Emilie Gillet (Grids: pattern generator, drum map, see GridsPattern.h)
 * Copyright 2026 Modulove (this port: clock, outputs, display and controls)
 *
 * This program is free software: you can redistribute it and/or modify it under the terms of
 * the GNU General Public License as published by the Free Software Foundation, either version 3
 * of the License, or (at your option) any later version. This program is distributed in the hope
 * that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU General Public License for
 * more details (LICENSE in this folder, or <http://www.gnu.org/licenses/>).
 *
 * The drum mode of Grids: a map of 5 x 5 drum patterns (nodes) with 32 steps each for BD, SD
 * and HH. X and Y (0..255) pick a spot on the map; its pattern is mixed from the four nodes
 * around it, a level 0..255 per part and step. FILL sets the level a step needs to play (more
 * fill = more hits), CHAOS adds a random amount per part, drawn anew on every step 1. A hit with a
 * level above 192 is accented.
 *
 * Outputs (triggers, 10 ms by default, or gates as Grids' gate mode):
 *   OUT1 BD   OUT2 SD   OUT3 HH   OUT4 BD accent   OUT5 SD accent   OUT6 HH accent
 *   An accent fires together with its accented hit. The LEDs follow the outputs (at least 25 ms).
 *
 * CLK in: Grids' clock: 4 ppqn (the default: a pulse = a 16th, every 2nd of the 32 steps plays,
 *         as in Grids), 8 ppqn (a pulse = a step) or 24 ppqn. No clock edge for 2 s = internal
 *         clock, 30..300 BPM (8 steps per beat as in Grids), with Grids' swing if it is on.
 * RST in: back to step 1. External clock: the next clock plays step 1 (as in Grids); a reset up
 *         to 5 ms after a clock edge (and within half a clock period) counts for that edge.
 *         Internal clock: step 1 plays at once and the clock period starts over.
 *
 * Timing: a clock edge (pin-change interrupt) or the internal clock (Timer1 compare) computes the
 * pulse right there (Grids' 8-bit pattern math, no division) and switches all outputs in one
 * write, about 50 us after the edge on every step (computed ahead in the loop it would be faster
 * on some steps and not on others: a constant delay is the better choice). Timer2 (0.5 ms tick)
 * ends the triggers, the CLK falling edge ends gates. The display and the controls never touch
 * the timing.
 *
 * Encoder (EncoderButton), performance view:
 *   turn          the focused parameter (fast turning = bigger steps)
 *   press + turn  X/Y focused: Y; a FILL focused: all three fills; CHAOS focused: tempo
 *   click         next parameter: X/Y > BD FILL > SD FILL > HH FILL > CHAOS
 *   double click  back to step 1 (as RST)
 *   triple click  dice: X and Y jump to a random spot
 *   hold 0.7 s    menu (a hint box with a bar shows up while holding)
 *   After dice or Init, a double click within 5 s undoes it.
 * Menu: turn = choose, click = edit (turn = value, click = done) or do it, press + turn = quick
 *   change, hold = back, 10 s untouched = back. Items: Tempo, Clock in (4 / 8 / 24 ppqn), Swing,
 *   Trigger (1 / 5 / 10 / 20 ms, gate), Reset step, Save now, Init all (asks
 *   first; can be undone), Exit.
 * Everything is saved 3 s after the last change. On an LGT8F (an EEPROM write stops that chip for
 * ~46 ms) only while no output is high and, with an external clock, only in a gap of 55 ms or
 * more before the next clock edge.
 *
 * Encoder direction and panel orientation: module setup (hold the button at power-on), ModuleSetup.h.
 * Start screen "Cartograph / beta b2" for 1.5 s; the clock, RST and the outputs already run.
 */

// Encoder direction and panel orientation come from the module setup (ModuleSetup.h): hold the
// button at power-on. The build options ENCODER_REVERSED and ROTATE_PANEL (REVERSE_ENCODER is
// accepted too) only give the start values for a module without a saved setup.
#if defined(REVERSE_ENCODER) && !defined(ENCODER_REVERSED)
#define ENCODER_REVERSED
#endif

uint8_t ms;                // module setup: MS_ENC, MS_PANEL
// CLK in PINB: D13 = PB5 (D11 = PB3 with the panel upside down); RST is the other one
#define clkBit ((ms & MS_PANEL) ? _BV(3) : _BV(5))
// Output pins of the normal panel. An upside-down panel swaps OUT1-3 with OUT4-6 (LEDs too): the
// bits of the outputs are rotated by 3 before they are written (rot3()).
typedef FastGPIO::Pin<5> PinOut1;
typedef FastGPIO::Pin<6> PinOut2;
typedef FastGPIO::Pin<7> PinOut3;
typedef FastGPIO::Pin<8> PinOut4;
typedef FastGPIO::Pin<9> PinOut5;
typedef FastGPIO::Pin<10> PinOut6;
typedef FastGPIO::Pin<14> PinLed1;
typedef FastGPIO::Pin<15> PinLed2;
typedef FastGPIO::Pin<16> PinLed3;
typedef FastGPIO::Pin<0> PinLed4;  // LED4/LED5 share D0/D1 with the serial port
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

// User interface timing (ms).
#define REFRESH_MS 20      // at most 50 display frames per second
#define INTRO_MS 1500      // start screen
#define LONG_PRESS_MS 700  // hold: menu / back
#define HOLD_HINT_MS 300   // held this long without turning: the hint box with its bar
#define CLICK_MS_PERF 250  // double / triple click window in the performance view
#define CLICK_MS_MENU 120  // menu: single clicks only, so answer fast
#define IDLE_MS 10000      // menu untouched this long: back to the performance view
#define POPUP_MS 1200      // value box after a change
#define FOCUS_MS 700       // value box after a click to the next parameter
#define TOAST_MS 1200      // message at the bottom
#define UNDO_MS 5000       // double click undoes dice / Init this long
#define RIPPLE_MS 180      // ripple on the map when a part fires (accent: longer and doubled)
#define RIPPLE_ACC_MS 200
#define LAMP_MS 120        // lamp next to a fill bar when its part fires

// Internal clock = Timer1 in CTC mode, one compare match per clock pulse (60 s / (BPM x ppqn)).
// The prescaler is chosen from F_CPU so the slowest pulse (30 BPM, 4 ppqn, swung long) fits.
#if (F_CPU / 256UL * 15UL / MIN_BPM * (128 + GRIDS_SWING_MAX) / 128) <= 65535UL
#define T1_DIV 256UL
#define T1_CS _BV(CS12)
#else
#define T1_DIV 1024UL
#define T1_CS (_BV(CS12) | _BV(CS10))
#endif
#define T1_TICKS_PER_MIN (F_CPU / T1_DIV * 60UL)
#define T1_TICK_US (T1_DIV * 1000000UL / F_CPU)  // 16 us at 16 MHz

// Timer2 = trigger length: a CTC tick of 0.5 ms that runs while an output or an LED is on. It is
// restarted in phase with every pulse that fires, so a new trigger lasts exactly its ticks.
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
#define LED_TICKS 50                                    // an LED stays on at least 25 ms

// Types first: the Arduino IDE puts its generated prototypes above the first function.
enum : uint8_t { RES_4, RES_8, RES_24, RES_COUNT };  // CLK in resolution (Grids' clock_resolution)
enum : uint8_t { TRIG_1, TRIG_5, TRIG_10, TRIG_20, TRIG_GATE, TRIG_COUNT };
enum : uint8_t { UI_PERF, UI_MENU, UI_EDIT, UI_CONFIRM };
enum : uint8_t { F_XY, F_BD, F_SD, F_HH, F_CHAOS, F_COUNT };  // focus in the performance view
enum : uint8_t { POP_NONE, POP_XY, POP_BD, POP_SD, POP_HH, POP_CHAOS, POP_FILLS, POP_TEMPO };
enum : uint8_t { T_NONE, T_STEP1, T_SAVED, T_DICE, T_INIT, T_UNDONE };
enum : uint8_t { M_TEMPO, M_CLOCK, M_SWING, M_TRIG, M_RESET, M_SAVE, M_INIT, M_EXIT, M_COUNT };
#define M_ACTIONS M_RESET  // items from here on are actions
#define MENU_ROWS 6

// Settings, saved in EEPROM as one block (EEPROM.put = one page swap on the LGT8F).
struct GridsSettings {
  char magic[4];    // "GRD1"
  uint8_t x, y;     // map X, Y
  uint8_t fill[3];  // BD, SD, HH fill
  uint8_t chaos;    // CHAOS (the swing amount when swing is on)
  uint16_t bpm;     // internal tempo, MIN_BPM..MAX_BPM
  uint8_t res;      // RES_4 / RES_8 / RES_24
  uint8_t swing;    // 0 / 1
  uint8_t trig;     // TRIG_1 .. TRIG_GATE
  uint8_t unused;   // was the encoder direction (beta b1); now in the module setup, ignored
};

const GridsSettings DEFAULTS PROGMEM = {
  { 'G', 'R', 'D', '1' }, 128, 128, { 160, 128, 176 }, 0, DEFAULT_BPM, RES_4, 0, TRIG_10, 0
};
const uint8_t PPQN[RES_COUNT] PROGMEM = { 4, 8, 24 };
const uint8_t PULSE_INC[RES_COUNT] PROGMEM = { 6, 3, 1 };  // ticks_granularity[] of grids.cc
const uint8_t TRIG_TICKS[TRIG_GATE] PROGMEM = { 2, 10, 20, 40 };
const char MENU_NAMES[M_COUNT][11] PROGMEM = {
  "Tempo", "Clock in", "Swing", "Trigger", "Reset step", "Save now", "Init all", "Exit"
};
const char RES_NAMES[RES_COUNT][8] PROGMEM = { "4 ppqn", "8 ppqn", "24 ppqn" };
const char TRIG_NAMES[TRIG_COUNT][6] PROGMEM = { "1 ms", "5 ms", "10 ms", "20 ms", "gate" };
const char LABELS[4][3] PROGMEM = { "BD", "SD", "HH", "CH" };

Arythmatik hw;

GridsSettings settings;  // loaded in setup()
GridsSettings undoBuf;   // the settings before dice / Init
bool settingsDirty = false;

// Shared between the interrupts and the main loop.
volatile bool extClock = false;     // a CLK rising edge came within the last 2 s
volatile uint32_t extPeriodUs = 0;  // time between the last two CLK edges, 0 = not known yet
volatile uint32_t lastClkUs;        // last CLK rising edge
volatile uint8_t pulseInc = 6;      // Grids pulses per clock pulse (6 / 3 / 1)
volatile bool gateMode = false;     // outputs are gates (until the clock's falling edge)
volatile uint8_t trigLen = 20;      // trigger length in Timer2 ticks (loop: at most half a step)
volatile uint16_t t1Top[2];         // Timer1 TOP: [0] steps 1, 2 (of 4), [1] steps 3, 4 (swing)
volatile uint16_t t1Half[2];        // half of it: the internal clock's falling edge (gate mode)
volatile uint8_t t1Sel;             // which of the two the running period uses
bool clockRunning = false;          // startClock() was called (Timer1 / Timer2 are ours)
volatile uint8_t outMask;           // outputs high, bit 0 = OUT1
volatile uint8_t ledHold;           // LEDs kept on for their minimum time
volatile uint8_t playedStep;        // the step that played last (0..31)
volatile uint8_t stepCount;         // +1 per step played (the display follows it)
volatile uint8_t hitLatch;          // outputs fired since the loop last looked (ripples, lamps)

// Interrupt-only state (the PCINT, Timer1 and Timer2 interrupts never interrupt each other).
uint8_t outTicks[6];  // Timer2 ticks until each trigger ends
uint8_t ledTicks[6];  // Timer2 ticks until each LED may go off
uint8_t pinsPrev;     // PINB at the last pin change

// User interface (main loop only).
uint8_t ui = UI_PERF;
uint8_t focus = F_XY;
uint8_t menuItem = M_TEMPO;
uint8_t menuTop = 0;
uint8_t popKind = POP_NONE;
uint8_t toastKind = T_NONE;
uint8_t undoKind = T_NONE;  // T_DICE / T_INIT while a double click undoes it
bool confirmYes = false;
bool introOn = true;
bool redraw = true;
bool held = false, heldTurned = false, longDone = false;
uint8_t hitOn;   // parts whose ripple / lamp is running (bit 0..2)
uint8_t hitAcc;  // ... and were accented
uint16_t hitMs[3];
uint16_t popMs, popLen, toastMs, undoMs, pressMs, lastTurnMs, settingsChangedAt, introMs;
uint16_t diceRng = 0xACE1;

static inline uint16_t ms16() {
  return (uint16_t)millis();
}
static inline uint16_t since(uint16_t t) {
  return ms16() - t;
}

// ---------- outputs and clock pulses (interrupt side) ----------

// Six outputs and six LEDs, bit 0 = OUT1. FastGPIO writes are single sbi/cbi instructions: fast,
// and safe next to the main loop.
static inline uint8_t rot3(uint8_t g) {  // upside-down panel: OUT1-3 <-> OUT4-6
  return (ms & MS_PANEL) ? ((g << 3) | ((g & 0x3F) >> 3)) & 0x3F : g;
}
static inline void writeOutputs(uint8_t g) {
  g = rot3(g);
  PinOut1::setOutputValue(g & 0x01);
  PinOut2::setOutputValue(g & 0x02);
  PinOut3::setOutputValue(g & 0x04);
  PinOut4::setOutputValue(g & 0x08);
  PinOut5::setOutputValue(g & 0x10);
  PinOut6::setOutputValue(g & 0x20);
}
static inline void writeLeds(uint8_t g) {
  g = rot3(g);
  PinLed1::setOutputValue(g & 0x01);
  PinLed2::setOutputValue(g & 0x02);
  PinLed3::setOutputValue(g & 0x04);
  PinLed4::setOutputValue(g & 0x08);
  PinLed5::setOutputValue(g & 0x10);
  PinLed6::setOutputValue(g & 0x20);
}

// The outputs of one clock pulse, all in one write. Triggers: high now, Timer2 ends them; a
// trigger that fires again while it is still high stays high and gets its full length again.
// Gate mode: every pulse sets the outputs anew (Grids' Evaluate()), the falling edge ends them.
static void fire(uint8_t bits) {
  uint8_t m;
  if (gateMode) {
    m = bits;
  } else {
    if (!bits) return;
    uint8_t t = trigLen, bit = 1;
    for (uint8_t ch = 0; ch < 6; ch++, bit <<= 1) {
      if (bits & bit) outTicks[ch] = t;
    }
    m = outMask | bits;
  }
  outMask = m;
  writeOutputs(m);
  uint8_t l = ledHold;
  if (bits) {
    uint8_t bit = 1;
    for (uint8_t ch = 0; ch < 6; ch++, bit <<= 1) {
      if (bits & bit) ledTicks[ch] = LED_TICKS;
    }
    l |= bits;
    ledHold = l;
  }
  writeLeds(m | l);
  if (m | l) {  // the tick starts in phase with this pulse
    TCNT2 = 0;
    TIFR2 = _BV(OCF2A);
    TIMSK2 = _BV(OCIE2A);
  }
}

// Gate mode: the clock's falling edge (Grids' ClockFallingEdge()). The LEDs keep their time.
static void endGates() {
  outMask = 0;
  writeOutputs(0);
  writeLeds(ledHold);
}

// One clock pulse (CLK edge or internal clock): Grids' TickClock() and the outputs of this pulse.
static void playPulse() {
  uint8_t s = gridsStep;
  bool stepNow = (gridsPulse == 0);
  uint8_t bits = gridsTick(pulseInc);
  fire(bits);
  if (stepNow) {
    playedStep = s;
    stepCount++;
    hitLatch |= bits;
    if (!extClock) PinClkLed::setOutputValue((s & 7) == 0);  // internal clock: CLK LED = the beat
  }
}

// Back to step 1: PatternGenerator::Reset(). jack = the RST input (else a double click / menu).
static void onReset(bool jack) {
  uint32_t now = micros();
  gridsReset();
  if (!extClock) {
    // Internal clock: step 1 at once and the clock period starts over (Grids: Retrigger() and
    // clock.Reset()); the next pulse plays the step after it.
    TCNT1 = 0;
    t1Sel = 0;  // step 1 is a long step with swing
    OCR1A = t1Top[0];
    OCR1B = t1Half[0];
    TIFR1 = _BV(OCF1A) | _BV(OCF1B);
    playPulse();
  } else if (jack && extPeriodUs && now - lastClkUs < RESET_WINDOW_US
             && now - lastClkUs < (extPeriodUs >> 1)) {
    playPulse();  // the clock edge just before was meant as step 1: it plays step 1 now
  }
}

static void onClock() {
  bool wasExt = extClock;
  extClock = true;
  playPulse();  // outputs first, then the time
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
  uint8_t clk = clkBit;
  if ((rose | fell) & clk) PinClkLed::setOutputValue(pins & clk);  // CLK LED mirrors CLK in
  if (rose & (clk ^ 0x28)) onReset(true);  // RST is the other bit; reset first: a clock edge in the same interrupt plays step 1
  if (rose & clk) {
    onClock();
  } else if ((fell & clk) && gateMode && extClock) {
    endGates();
  }
}

// Internal clock: one compare match per clock pulse. Timer1 always runs; it only plays pulses
// while there is no external clock.
ISR(TIMER1_COMPA_vect) {
  if (extClock) {
    if (micros() - lastClkUs < EXT_TIMEOUT_US) return;
    extClock = false;  // no CLK edge for 2 s: the internal clock takes over from the current step
    extPeriodUs = 0;
  }
  // The period that starts now (TCNT1 was just cleared): Grids' swing makes it long after steps
  // 1, 2 (of 4) and short after steps 3, 4 (swing_amount() and Clock::Wrap()).
  uint8_t sel = (gridsStep & 2) ? 1 : 0;
  t1Sel = sel;
  OCR1A = t1Top[sel];
  OCR1B = t1Half[sel];
  playPulse();
}

// Gate mode with the internal clock: its falling edge, half a pulse after the pulse.
ISR(TIMER1_COMPB_vect) {
  if (!extClock) endGates();
}

// End of the triggers and of the LEDs' minimum time. The tick stops when nothing is left.
ISR(TIMER2_COMPA_vect) {
  uint8_t m = outMask, l = ledHold, bit = 1;
  bool timed = !gateMode;
  for (uint8_t ch = 0; ch < 6; ch++, bit <<= 1) {
    if (timed && (m & bit) && !--outTicks[ch]) m &= ~bit;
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

static void nop() {}

// Start Timer1 (internal clock), Timer2 (trigger ends) and the CLK/RST handler.
static void startClock() {
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    TCCR1A = 0;  // Arduino set Timer1 up for PWM on D9/D10; Cartograph doesn't use analogWrite()
    TCCR1B = 0;
    TCNT1 = 0;
    t1Sel = 0;
    OCR1A = t1Top[0];
    OCR1B = t1Half[0];
    TIFR1 = _BV(OCF1A) | _BV(OCF1B);
    TIMSK1 = _BV(OCIE1A) | (gateMode ? _BV(OCIE1B) : 0);
    TCCR1B = _BV(WGM12) | T1_CS;  // CTC, TOP = OCR1A
    TIMSK2 = 0;  // Timer2: CTC tick, its interrupt is on only while an output or LED is on
    TCCR2A = _BV(WGM21);
    TCCR2B = T2_CS_BITS;
    OCR2A = T2_OCR;
    TCNT2 = 0;
    pinsPrev = PINB;
    hw.AttachClockHandler(onInputChange);  // libmodulove calls it on every CLK/RST pin change
    PCICR |= _BV(PCIE0);                   // pin change interrupt for CLK (D13 = PCINT5) and RST (D11 = PCINT3)
    PCMSK0 |= _BV(PCINT5) | _BV(PCINT3);
    clockRunning = true;
  }
}

// ---------- settings -> pattern and clock (main loop) ----------

// X, Y, fills, chaos and swing for the pattern generator (single bytes: no lock needed).
static void applyPattern() {
  gridsX = settings.x;
  gridsY = settings.y;
  for (uint8_t i = 0; i < GRIDS_PARTS; i++) gridsDensity[i] = settings.fill[i];
  gridsRandomness = settings.chaos;
  gridsSwing = settings.swing;
}

// Trigger length: the setting, but at most half the time between two steps (so a part that
// plays on consecutive steps still gets a falling edge in between). Called on every loop pass.
static void updateTrigLen() {
  if (settings.trig >= TRIG_GATE) return;
  uint8_t t = pgm_read_byte(&TRIG_TICKS[settings.trig]);
  uint32_t p;
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    p = extClock ? extPeriodUs : ((uint32_t)t1Top[1] + 1) * T1_TICK_US;
  }
  if (settings.res == RES_24) p *= 3;  // a step every 3 pulses
  if (p) {
    uint32_t lim = p / 1000;  // half a step in 0.5 ms ticks
    if (lim < 1) lim = 1;
    if (t > lim) t = lim;
  }
  trigLen = t;
}

// Tempo, resolution, swing and trigger mode for the interrupts.
static void applyClock() {
  uint32_t base = T1_TICKS_PER_MIN / ((uint32_t)settings.bpm * pgm_read_byte(&PPQN[settings.res]));
  uint8_t v = gridsSwingAmount();  // (applyPattern() first)
  uint16_t lng = base * (128 + v) / 128, shrt = base * (128 - v) / 128;
  bool gate = (settings.trig == TRIG_GATE);
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    t1Top[0] = lng - 1;
    t1Top[1] = shrt - 1;
    t1Half[0] = lng / 2;
    t1Half[1] = shrt / 2;
    pulseInc = pgm_read_byte(&PULSE_INC[settings.res]);
    if (gate != gateMode) {
      gateMode = gate;
      endGates();  // no trigger or gate of the old mode stays high
    }
    if (clockRunning) {  // (before startClock() Timer1 still runs the Arduino PWM setup)
      uint8_t sel = t1Sel;
      OCR1A = t1Top[sel];
      OCR1B = t1Half[sel];
      if (TCNT1 > OCR1A) TCNT1 = 0;  // past the new TOP it would count up to 0xFFFF first
      TIMSK1 = _BV(OCIE1A) | (gate ? _BV(OCIE1B) : 0);
    }
  }
  updateTrigLen();
}

static void applyAll() {
  applyPattern();
  applyClock();
}

// Grids resets the pattern when the clock resolution changes.
static void resetPattern() {
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    gridsReset();
  }
}

// ---------- settings: EEPROM ----------
static void loadDefaults() {
  memcpy_P(&settings, &DEFAULTS, sizeof settings);
}

void loadSettings() {
  loadDefaults();
  GridsSettings st;
  EEPROM.get(0, st);
  if (memcmp_P(st.magic, DEFAULTS.magic, 4) != 0) return;
  settings = st;  // X, Y, fills, chaos: any value is valid; the rest is checked
  settings.bpm = constrain(st.bpm, MIN_BPM, MAX_BPM);
  if (st.res >= RES_COUNT) settings.res = RES_4;
  settings.swing = st.swing & 1;
  if (st.trig >= TRIG_COUNT) settings.trig = TRIG_10;
}

void saveSettings() {
  EEPROM.put(0, settings);  // one block (an LGT8F stalls ~46 ms per EEPROM write)
  settingsDirty = false;
}

void settingsChanged() {
  settingsDirty = true;
  settingsChangedAt = ms16();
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

static int16_t detents(EncoderButton &eb) {
  int16_t inc = eb.increment();
  return (ms & MS_ENC) ? inc : -inc;  // hw.eb is EncoderButton(2, 3); the other A-RYTH-MATIK firmware use (3, 2) as normal
}

// Acceleration from the turning speed (detents per second): x2, x4, x8.
static int16_t accel(int16_t d) {
  uint16_t dt = since(lastTurnMs);
  lastTurnMs = ms16();
  uint16_t n = (d < 0) ? -d : d;
  if (n > 1000) n = 1000;
  uint16_t m = n * 10;  // n detents in dt ms: >= 90 / 50 / 25 per second = n x 11 / 20 / 40 >= dt
  uint8_t k = (m + n >= dt) ? 8 : (2 * m >= dt) ? 4 : (4 * m >= dt) ? 2 : 1;
  return d * k;
}

static uint8_t add255(uint8_t v, int16_t d) {
  int16_t r = (int16_t)v + d;
  return (r < 0) ? 0 : (r > 255) ? 255 : r;
}

static void popup(uint8_t kind, uint16_t len) {
  popKind = kind;
  popMs = ms16();
  popLen = len;
  redraw = true;
}

static void toast(uint8_t t) {
  toastKind = t;
  toastMs = ms16();
  redraw = true;
}

static void setUi(uint8_t u) {
  ui = u;
  popKind = POP_NONE;
  hw.eb.setMultiClickInterval(u == UI_PERF ? CLICK_MS_PERF : CLICK_MS_MENU);
  redraw = true;
}

static void resetFromUi() {
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    onReset(false);
  }
  toast(T_STEP1);
}

// Dice / Init keep the old settings for the undo (double click within 5 s).
static void keepUndo(uint8_t kind) {
  undoBuf = settings;
  undoKind = kind;
  undoMs = ms16();
  toast(kind);
}

static void undo() {
  bool resChanged = (undoBuf.res != settings.res);
  settings = undoBuf;
  undoKind = T_NONE;
  if (resChanged) resetPattern();
  applyAll();
  settingsChanged();
  toast(T_UNDONE);
}

static void dice() {
  keepUndo(T_DICE);
  uint16_t r = diceRng ^ (uint16_t)micros();
  for (uint8_t i = 0; i < 2; i++) {  // xorshift16
    r ^= r << 7;
    r ^= r >> 9;
    r ^= r << 8;
  }
  if (!r) r = 0xACE1;
  diceRng = r;
  settings.x = r & 0xFF;
  settings.y = r >> 8;
  applyPattern();
  settingsChanged();
}

static void initAll() {
  keepUndo(T_INIT);
  bool resChanged = (settings.res != pgm_read_byte(&DEFAULTS.res));
  loadDefaults();
  if (resChanged) resetPattern();
  applyAll();
  settingsChanged();
}

// Menu item values.
static void itemText(uint8_t i, char *b) {
  switch (i) {
    case M_TEMPO:
      utoa(settings.bpm, b, 10);
      strcat_P(b, PSTR(" BPM"));
      break;
    case M_CLOCK: strcpy_P(b, RES_NAMES[settings.res]); break;
    case M_SWING: strcpy_P(b, settings.swing ? PSTR("on") : PSTR("off")); break;
    case M_TRIG: strcpy_P(b, TRIG_NAMES[settings.trig]); break;
    default: b[0] = 0;
  }
}

static uint8_t stepChoice(uint8_t v, int16_t d, uint8_t n) {
  if (d > 0 && v + 1 < n) return v + 1;
  if (d < 0 && v > 0) return v - 1;
  return v;
}

static void changeItem(uint8_t i, int16_t d) {
  switch (i) {
    case M_TEMPO: {
      int16_t b = (int16_t)settings.bpm + accel(d);
      settings.bpm = constrain(b, MIN_BPM, MAX_BPM);
      break;
    }
    case M_CLOCK: {
      uint8_t r = stepChoice(settings.res, d, RES_COUNT);
      if (r != settings.res) resetPattern();  // as Grids does
      settings.res = r;
      break;
    }
    case M_SWING: settings.swing = stepChoice(settings.swing, d, 2); break;
    case M_TRIG: settings.trig = stepChoice(settings.trig, d, TRIG_COUNT); break;
    default: return;
  }
  applyAll();
  settingsChanged();
}

static void menuAction(uint8_t i) {
  switch (i) {
    case M_RESET:
      setUi(UI_PERF);
      resetFromUi();
      break;
    case M_SAVE:
      saveSettings();
      setUi(UI_PERF);
      toast(T_SAVED);
      break;
    case M_INIT:
      confirmYes = false;
      setUi(UI_CONFIRM);
      break;
    default:
      setUi(UI_PERF);
  }
}

static void uiTurn(int16_t d, bool pressed) {
  if (introOn) introOn = false;  // an encoder action ends the start screen (and does its job)
  redraw = true;
  if (ui == UI_PERF) {
    int16_t a = accel(d);
    if (focus == F_XY) {
      if (pressed) settings.y = add255(settings.y, a);
      else settings.x = add255(settings.x, a);
      popup(POP_XY, POPUP_MS);
    } else if (focus == F_CHAOS) {
      if (pressed) {
        int16_t b = (int16_t)settings.bpm + a;
        settings.bpm = constrain(b, MIN_BPM, MAX_BPM);
        popup(POP_TEMPO, POPUP_MS);
      } else {
        settings.chaos = add255(settings.chaos, a);
        popup(POP_CHAOS, POPUP_MS);
      }
    } else if (pressed) {  // all three fills together
      for (uint8_t i = 0; i < 3; i++) settings.fill[i] = add255(settings.fill[i], a);
      popup(POP_FILLS, POPUP_MS);
    } else {
      settings.fill[focus - F_BD] = add255(settings.fill[focus - F_BD], a);
      popup(POP_BD + focus - F_BD, POPUP_MS);
    }
    applyPattern();
    if (focus == F_CHAOS) applyClock();  // tempo, or the swing amount
    settingsChanged();
  } else if (ui == UI_MENU) {
    if (pressed && menuItem < M_ACTIONS) {  // quick change, value box for a moment
      changeItem(menuItem, d);
      popup(POP_TEMPO, POPUP_MS);  // (any kind: the menu shows its value box)
    } else if (!pressed) {
      popKind = POP_NONE;
      int8_t m = (int8_t)menuItem + (d > 0 ? 1 : -1);
      menuItem = constrain(m, 0, M_COUNT - 1);
      if (menuItem < menuTop) menuTop = menuItem;
      if (menuItem >= menuTop + MENU_ROWS) menuTop = menuItem - MENU_ROWS + 1;
    }
  } else if (ui == UI_EDIT) {
    changeItem(menuItem, d);
  } else if (ui == UI_CONFIRM) {
    confirmYes = (d > 0);
  }
}

static void uiClick(uint8_t n) {
  if (introOn) introOn = false;
  redraw = true;
  switch (ui) {
    case UI_PERF:
      if (n == 1) {
        focus = (focus + 1) % F_COUNT;
        popup(POP_XY + focus, FOCUS_MS);
      } else if (n == 2) {
        if (undoKind != T_NONE) undo();
        else resetFromUi();
      } else if (n == 3) {
        dice();
      }
      break;
    case UI_MENU:
      if (menuItem < M_ACTIONS) setUi(UI_EDIT);
      else menuAction(menuItem);
      break;
    case UI_EDIT:
      setUi(UI_MENU);
      break;
    case UI_CONFIRM:
      if (confirmYes) {
        initAll();
        setUi(UI_PERF);
      } else {
        setUi(UI_MENU);
      }
      break;
  }
}

static void uiLongPress() {
  if (introOn) introOn = false;
  if (ui == UI_PERF) setUi(UI_MENU);
  else if (ui == UI_MENU) setUi(UI_PERF);
  else setUi(UI_MENU);  // edit / confirm: back to the list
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
  redraw = true;
}

void onIdle(EncoderButton &) {
  if (ui != UI_PERF) setUi(UI_PERF);
}

// ---------- display ----------
#define PAD_C(v) (1 + (((uint16_t)(v) * 3) >> 4))   // map 0..255 -> pad x 1..48
#define PAD_R(v) (49 - (((uint16_t)(v) * 3) >> 4))  // map 0..255 -> pad y 49..2 (Y up)
#define RX 54                                        // right panel
#define STRIP_Y 52                                   // the 32-step strip

static void __attribute__((noinline)) dot(int16_t x, int16_t y) {
  hw.display.drawPixel(x, y, WHITE);
}

// Text colour and size (setTextColor() and setTextSize() are inline: one copy each).
static void __attribute__((noinline)) ink(uint16_t c) {
  hw.display.setTextColor(c);
}
static void __attribute__((noinline)) size(uint8_t n) {
  hw.display.setTextSize(n);
}

// Text at a place (one copy of setCursor + print: every call site stays short).
static void __attribute__((noinline)) txt(int16_t x, int16_t y, const __FlashStringHelper *s) {
  hw.display.setCursor(x, y);
  hw.display.print(s);
}
static void __attribute__((noinline)) txt(int16_t x, int16_t y, const char *s) {
  hw.display.setCursor(x, y);
  hw.display.print(s);
}

// A ring around (cx, cy) (midpoint circle); gaps = 0 solid, 1 / 3 = every 2nd / 4th dot. It may
// reach out of the map: drawScreen() clears the rest of the screen after the map.
static void ring(int8_t cx, int8_t cy, int8_t r, uint8_t gaps) {
  int8_t x = r, y = 0, err = 1 - r;
  while (x >= y) {
    if (!(y & gaps)) {
      for (uint8_t q = 0; q < 8; q++) {
        int8_t a = (q & 4) ? y : x, b = (q & 4) ? x : y;
        dot(cx + ((q & 1) ? -a : a), cy + ((q & 2) ? -b : b));
      }
    }
    y++;
    if (err < 0) {
      err += 2 * y + 1;
    } else {
      x--;
      err += 2 * (y - x) + 1;
    }
  }
}

// The map: 5 x 5 nodes, the four the pattern is mixed from as squares sized by their share,
// the X/Y cursor with guide lines, ripples when the parts fire. Frame: solid = X/Y focused.
static void drawPad() {
  Adafruit_SSD1306 &d = hw.display;
  uint8_t gap = (ui == UI_PERF && focus == F_XY) ? 1 : 2;
  for (uint8_t t = 0; t <= 50; t += gap) {
    dot(t, 0);
    dot(t, 50);
    dot(0, t);
    dot(50, t);
  }
  for (uint8_t i = 0; i < 5; i++) {
    for (uint8_t j = 0; j < 5; j++) dot(1 + 12 * i, 49 - 12 * j);
  }
  uint8_t x = settings.x, y = settings.y;
  uint8_t ci = x >> 6, cj = y >> 6, fx = x << 2, fy = y << 2;
  for (uint8_t k = 0; k < 4; k++) {
    uint8_t wx = (k & 1) ? fx : 255 - fx, wy = (k & 2) ? fy : 255 - fy;
    uint8_t w = ((uint16_t)wx * wy) >> 8;
    int8_t h = (w > 150) ? 2 : (w > 30) ? 1 : 0;
    int8_t nx = 1 + 12 * (ci + (k & 1)), ny = 49 - 12 * (cj + ((k >> 1) & 1));
    if (h) d.fillRect(nx - h, ny - h, 2 * h + 1, 2 * h + 1, WHITE);
    else d.drawRect(nx - 1, ny - 1, 3, 3, WHITE);  // part of the cell, (almost) no share
  }
  int8_t px = PAD_C(x), py = PAD_R(y);
  for (uint8_t t = 2; t < 49; t += 3) {  // dotted guide lines
    dot(px, t);
    dot(t, py);
  }
  d.fillRect(px - 2, py - 2, 5, 5, BLACK);
  d.drawRect(px - 2, py - 2, 5, 5, WHITE);
  dot(px, py);
  for (uint8_t v = 0; v < 3; v++) {  // ripples: BD solid, SD dotted, HH fine dots
    if (!(hitOn & (1 << v))) continue;
    uint16_t age = since(hitMs[v]);
    bool acc = hitAcc & (1 << v);
    int8_t r = 4 + (age >> (acc ? 3 : 4));  // an accent spreads faster and wider, doubled
    uint8_t gaps = (v == 0) ? 0 : (v == 1) ? 1 : 3;
    ring(px, py, r, gaps);
    if (acc) ring(px, py, r - 2, gaps);
  }
}

static void drawBar(int16_t x, int16_t y, uint8_t w, uint8_t v, bool dither) {
  Adafruit_SSD1306 &d = hw.display;
  d.drawRect(x, y, w, 7, WHITE);
  uint8_t f = (uint16_t)v * (w - 2) / 255;
  if (!dither) {
    d.fillRect(x + 1, y + 1, f, 5, WHITE);
  } else {  // CHAOS: grainy
    for (uint8_t i = 0; i < f; i++) {
      for (uint8_t j = (i & 1); j < 5; j += 2) dot(x + 1 + i, y + 1 + j);
    }
  }
}

static void printRight(int16_t xr, int16_t y, uint16_t v) {
  char b[6];
  utoa(v, b, 10);
  txt(xr - 6 * strlen(b), y, b);
}

// Clock line, the three fills with their lamps, CHAOS.
static void drawPanel() {
  Adafruit_SSD1306 &d = hw.display;
  bool ext = extClock;
  txt(RX, 0, ext ? F("EXT") : F("INT"));
  uint16_t bpm = settings.bpm;
  if (ext) {
    uint32_t p;
    ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
      p = extPeriodUs;
    }
    p *= pgm_read_byte(&PPQN[settings.res]);
    bpm = p ? (60000000UL + p / 2) / p : 0;
  }
  if (bpm) printRight(96, 0, bpm);  // (an external clock: once its period is known)
  printRight(128, 0, playedStep + 1);
  for (uint8_t r = 0; r < 4; r++) {
    int16_t y = 11 + 10 * r;
    bool foc = (ui == UI_PERF && focus == F_BD + r);
    if (foc) {
      d.fillRect(RX - 1, y - 1, 13, 9, WHITE);
      ink(BLACK);
    }
    txt(RX, y, (r == 3 && settings.swing) ? F("SW") : (const __FlashStringHelper *)LABELS[r]);
    ink(WHITE);
    drawBar(68, y, 50, r < 3 ? settings.fill[r] : settings.chaos, r == 3 && !settings.swing);
    if (r < 3 && (hitOn & (1 << r))) {  // lamp: bigger for an accent, shrinks
      uint16_t age = since(hitMs[r]);
      int8_t h = (hitAcc & (1 << r)) ? 3 : 2;
      if (age > LAMP_MS / 2) h--;
      if (age < LAMP_MS) d.fillRect(124 - h, y + 3 - h, 2 * h + 1, 2 * h + 1, WHITE);
    }
  }
}

// The 32 steps x 3 parts as they play now (current X/Y, fills and this bar's chaos): a line =
// hit, a block = accented hit; at 4 ppqn only the 16 steps that play. Inverted column = the step
// that played last, dots below = the beats.
static void drawStrip() {
  Adafruit_SSD1306 &d = hw.display;
  uint8_t n = (settings.res == RES_4) ? 16 : 32;
  uint8_t w = 128 / n, inc = 32 / n;
  uint8_t pert[3];
  for (uint8_t i = 0; i < 3; i++) pert[i] = gridsPerturbation[i];
  for (uint8_t c = 0; c < n; c++) {
    uint8_t s = c * inc;
    uint8_t bits = gridsDrumHits(s, settings.x, settings.y, settings.fill, pert);
    int16_t x0 = c * w;
    for (uint8_t v = 0; v < 3; v++) {
      if (!(bits & (1 << v))) continue;
      int16_t y0 = STRIP_Y + 4 * v;
      if (bits & (8 << v)) d.fillRect(x0, y0, w - 1, 3, WHITE);
      else d.drawFastHLine(x0, y0 + 1, w - 1, WHITE);
    }
    if ((s & 7) == 0) dot(x0, 63);
  }
  uint8_t c = playedStep / inc;
  d.fillRect(c * w, STRIP_Y - 1, w - 1, 13, SSD1306_INVERSE);
}

static void drawBox(int16_t x, int16_t y, int16_t w, int16_t h) {
  hw.display.fillRect(x, y, w, h, BLACK);
  hw.display.drawRect(x, y, w, h, WHITE);
}

// A value box: title, the value (big when it fits) and a bar for 0..255 (bar < 0: none).
static void drawValueBox(int16_t x, int16_t w, const char *title, const char *value, int16_t bar) {
  Adafruit_SSD1306 &d = hw.display;
  drawBox(x, 9, w, 42);
  txt(x + 4, 13, title);
  bool big = strlen(value) * 12 <= (uint16_t)(w - 6);
  size(big ? 2 : 1);
  txt(x + 4, big ? 25 : 29, value);
  size(1);
  if (bar >= 0) drawBar(x + 4, 42, w - 8, bar, false);
}

static uint8_t tempoBar() {
  return (uint16_t)(settings.bpm - MIN_BPM) * 255 / (MAX_BPM - MIN_BPM);
}

static void appendNum(char *b, uint16_t v) {
  utoa(v, b + strlen(b), 10);
}

// The value box of the performance view, over the right panel (the map stays visible).
static void drawPopup() {
  char t[12], b[12];
  int16_t bar = -1;
  uint8_t k = popKind;
  b[0] = 0;
  if (k == POP_XY) {
    strcpy_P(t, PSTR("X / Y"));
    appendNum(b, settings.x);
    strcat_P(b, PSTR(" / "));
    appendNum(b, settings.y);
  } else if (k == POP_FILLS) {
    strcpy_P(t, PSTR("ALL FILLS"));
    for (uint8_t i = 0; i < 3; i++) {
      if (i) strcat_P(b, PSTR(" "));
      appendNum(b, settings.fill[i]);
    }
  } else if (k == POP_TEMPO) {
    strcpy_P(t, extClock ? PSTR("INT TEMPO") : PSTR("TEMPO"));  // (with a clock: for later)
    appendNum(b, settings.bpm);
    bar = tempoBar();
  } else if (k == POP_CHAOS) {
    bar = settings.chaos;
    if (settings.swing) {  // Grids: with swing on, CHAOS is the swing amount
      strcpy_P(t, PSTR("SWING"));
      appendNum(b, (128 + gridsSwingAmount()) * 100 / 256);  // the long step's share
      strcat_P(b, PSTR("%"));
    } else {
      strcpy_P(t, PSTR("CHAOS"));
      appendNum(b, bar);
    }
  } else {
    strcpy_P(t, LABELS[k - POP_BD]);
    strcat_P(t, PSTR(" FILL"));
    bar = settings.fill[k - POP_BD];
    appendNum(b, bar);
  }
  drawValueBox(52, 76, t, b, bar);
}

static const __FlashStringHelper *toastText(uint8_t t) {
  switch (t) {
    case T_STEP1: return F("step 1");
    case T_SAVED: return F("saved");
    case T_DICE: return F("dice - 2x: undo");
    case T_INIT: return F("init - 2x: undo");
    default: return F("undone");
  }
}

static void drawToast() {
  Adafruit_SSD1306 &d = hw.display;
  const __FlashStringHelper *s = toastText(toastKind);
  int16_t w = 6 * strlen_P((const char *)s) + 6;
  d.fillRect(64 - w / 2, 52, w, 12, WHITE);
  ink(BLACK);
  txt(64 - w / 2 + 3, 54, s);
  ink(WHITE);
}

static void drawMenu() {
  Adafruit_SSD1306 &d = hw.display;
  d.fillRect(0, 0, 128, 9, WHITE);
  ink(BLACK);
  txt(2, 1, F("CARTOGRAPH"));
  txt(86, 1, F("beta b2"));
  ink(WHITE);
  for (uint8_t r = 0; r < MENU_ROWS; r++) {
    uint8_t i = menuTop + r;
    if (i >= M_COUNT) break;
    int16_t y = 11 + 9 * r;
    bool sel = (i == menuItem);
    if (sel) {
      d.fillRect(0, y - 1, 123, 9, WHITE);
      ink(BLACK);
    }
    char b[11];
    strcpy_P(b, MENU_NAMES[i]);
    txt(3, y, b);
    itemText(i, b);
    txt(120 - 6 * strlen(b), y, b);
    ink(WHITE);
  }
  // scroll bar
  d.drawFastVLine(126, 10, 54, WHITE);
  int16_t th = 54 * MENU_ROWS / M_COUNT;
  d.fillRect(125, 10 + (54 - th) * menuTop / (M_COUNT - MENU_ROWS), 3, th, WHITE);
}

// Menu: the value box of the item (editing, or after a quick change), or the Init question.
static void drawEditBox() {
  char t[19], b[12];
  int16_t bar = -1;
  if (ui == UI_CONFIRM) {
    strcpy_P(t, PSTR("Init all settings?"));
    strcpy_P(b, confirmYes ? PSTR("yes") : PSTR("no"));
  } else {
    strcpy_P(t, MENU_NAMES[menuItem]);
    if (ui == UI_EDIT) strcat_P(t, PSTR(": edit"));
    itemText(menuItem, b);
    if (menuItem == M_TEMPO) bar = tempoBar();
  }
  drawValueBox(4, 120, t, b, bar);
  if (ui == UI_CONFIRM) {
    txt(8, 42, F("turn, then click"));
  }
}

// Held without turning: what press + turn does, and a bar that fills up to the long press.
static void drawHoldBox() {
  Adafruit_SSD1306 &d = hw.display;
  bool perf = (ui == UI_PERF);
  drawBox(4, 12, 120, perf ? 40 : 28);
  txt(9, 16, F("turn: "));  // (= press + turn: the button is held)
  if (perf) d.print(focus == F_XY ? F("Y") : focus == F_CHAOS ? F("tempo") : F("all fills"));
  else d.print(F("quick set"));
  txt(9, 27, perf ? F("menu") : F("back"));
  uint16_t t = since(pressMs) - HOLD_HINT_MS;
  if (t > LONG_PRESS_MS - HOLD_HINT_MS) t = LONG_PRESS_MS - HOLD_HINT_MS;
  uint8_t w = t * 78 / (LONG_PRESS_MS - HOLD_HINT_MS);
  d.drawRect(40, 27, 80, 7, WHITE);
  d.fillRect(41, 28, w, 5, WHITE);
  if (perf) {
    txt(9, 39, F("2x step 1  3x dice"));
  }
}

static void drawIntro() {
  Adafruit_SSD1306 &d = hw.display;
  size(2);
  txt(4, 8, F("Cartograph"));
  size(1);
  txt(43, 27, F("beta b2"));
  txt(13, 42, F("based on MI Grids"));
  txt(16, 52, F("by Emilie Gillet"));
}

// Draw the current state and send it. False = not shown (display bus guard: try again).
static bool drawScreen() {
  Adafruit_SSD1306 &d = hw.display;
  d.clearDisplay();
  size(1);
  ink(WHITE);
  d.setTextWrap(false);
  if (introOn) {
    drawIntro();
  } else if (ui == UI_PERF) {
    drawPad();
    d.fillRect(51, 0, 77, 51, BLACK);  // what the ripples drew outside the map
    d.fillRect(0, 51, 128, 13, BLACK);
    drawPanel();
    drawStrip();
    if (popKind != POP_NONE) drawPopup();
  } else {
    drawMenu();
    if (ui != UI_MENU || popKind != POP_NONE) drawEditBox();
  }
  if (!introOn) {
    if (toastKind != T_NONE) drawToast();
    if (held && !heldTurned && !longDone && since(pressMs) >= HOLD_HINT_MS) drawHoldBox();
  }
  return i2cGuardShow(d);
}

// Which animations and boxes need the next frame (and which ended).
static void updateTimers() {
  uint8_t h;
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    h = hitLatch;
    hitLatch = 0;
  }
  uint16_t now = ms16();
  if (h & 7) {
    hitAcc = (hitAcc & ~h) | ((h >> 3) & h);  // accent bits of the parts that fired
    hitOn |= h & 7;
  }
  for (uint8_t v = 0, bit = 1; v < 3; v++, bit <<= 1) {
    if (h & bit) hitMs[v] = now;
    if (hitOn & bit) {
      if ((uint16_t)(now - hitMs[v]) >= ((hitAcc & bit) ? RIPPLE_ACC_MS : RIPPLE_MS)) hitOn &= ~bit;
      redraw = true;  // (one more frame after the end)
    }
  }
  if (popKind != POP_NONE && since(popMs) >= popLen) {
    popKind = POP_NONE;
    redraw = true;
  }
  if (toastKind != T_NONE && since(toastMs) >= (toastKind == undoKind ? UNDO_MS : TOAST_MS)) {
    toastKind = T_NONE;
    redraw = true;
  }
  if (undoKind != T_NONE && since(undoMs) >= UNDO_MS) undoKind = T_NONE;
  if (held && !heldTurned && !longDone && since(pressMs) >= HOLD_HINT_MS) redraw = true;  // the bar grows
}

// The calls of EncoderButton's update() (EncoderLite.h). No double / triple click handler: the
// click handler gets the click count.
struct EbHandlers : EbNone {
  static const bool hasIdle = true;
  static void encoder(EncoderButton &eb) { onTurn(eb); }
  static void encoderPressed(EncoderButton &eb) { onPressedTurn(eb); }
  static void click(EncoderButton &eb) { onClick(eb); }
  static void pressed(EncoderButton &eb) { onPressed(eb); }
  static void released(EncoderButton &eb) { onReleased(eb); }
  static void encoderReleased(EncoderButton &eb) { onReleased(eb); }
  static void idle(EncoderButton &eb) { onIdle(eb); }
};

void setup() {
  ms = moduleSetup(hw.display);  // setup screen with the button held at power-on; before the display is touched

  loadSettings();
  applyAll();  // (Timer1 is not running yet: only its values are set)

  i2cGuardBegin();  // a stuck display bus can no longer freeze the module

  // Outputs and LEDs as outputs. Cartograph sets them itself (FastGPIO): libmodulove's rotated pin
  // table has OUT4 on D1 instead of D5.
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

  // The rest of libmodulove's hw.Init() (its pin setup is not needed: the outputs are set above,
  // CLK and RST are inputs after a reset): the display, and the do-nothing RST handler (the pin
  // change interrupt is switched on in startClock()).
  hw.AttachResetHandler(nop);
  hw.display.begin(SSD1306_SWITCHCAPVCC, OLED_ADDRESS);
  delay(1000);
  hw.display.clearDisplay();
  hw.display.setTextSize(1);
  hw.display.setTextColor(WHITE);
  hw.display.display();
  hw.display.setRotation((ms & MS_PANEL) ? 2 : 0);

  // libmodulove's encoder (D2/D3, switch D12); the long press is timed here (no turning).
  hw.eb.setDebounceInterval(5);
  hw.eb.setMultiClickInterval(CLICK_MS_PERF);
  hw.eb.setLongClickDuration(LONG_PRESS_MS - 50);  // a release after the long press is no click
  hw.eb.setIdleTimeout(IDLE_MS);

  startClock();  // clock, reset and the outputs run from here on (also during the start screen)
  introMs = ms16();
}

void loop() {
  static uint16_t lastDrawMs;
  static uint8_t drawnSteps;
  static bool drawnExt;

  ebUpdate<EbHandlers>(hw.eb);
  if (held && !heldTurned && !longDone && since(pressMs) >= LONG_PRESS_MS) {
    longDone = true;
    uiLongPress();
  }
  if (introOn && since(introMs) >= INTRO_MS) {
    introOn = false;
    redraw = true;
  }

  updateTrigLen();
  updateTimers();
  uint8_t s = stepCount;
  bool ext = extClock;
  if (s != drawnSteps || ext != drawnExt) {  // the playhead moved, the clock source changed
    drawnSteps = s;
    drawnExt = ext;
    redraw = true;
  }
  if (ext && since(lastDrawMs) >= 500) redraw = true;  // keep the incoming BPM fresh

  if (settingsDirty && since(settingsChangedAt) >= SAVE_DELAY_MS && saveGap()) saveSettings();

  if (redraw && since(lastDrawMs) >= REFRESH_MS) {
    redraw = false;
    lastDrawMs = ms16();
    if (!drawScreen()) redraw = true;  // display bus guard skipped it: try again
  }
}
