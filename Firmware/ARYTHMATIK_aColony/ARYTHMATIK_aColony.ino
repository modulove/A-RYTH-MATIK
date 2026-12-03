#include "LGT8F_Compat.h"  // Nano + LGT8F328P from one .hex (chip setup, EEPROM) - must be the first include
#include "ModuleSetup.h"  // encoder direction and panel orientation, saved for the whole module
#include "EncoderLite.h"  // EncoderButton with a smaller update()
#include "src/libmodulove/arythmatik.h"
#include <avr/pgmspace.h>
#include <util/atomic.h>
#include <FastGPIO.h>

/*
 * aColony - a Game of Life trigger sequencer for the A-RYTH-MATIK (beta b2).
 *
 * Port of Automata from OuroborosModules by Chronos 'phantombeta' Ouroboros (GPL-3.0-or-later);
 * A-RYTH-MATIK port by Modulove.
 *
 *   OuroborosModules
 *   Copyright (C) 2024-2025 Chronos "phantombeta" Ouroboros
 *   A-RYTH-MATIK port: Copyright (C) 2026 Modulove
 *
 *   This program is free software: you can redistribute it and/or modify it under the terms of
 *   the GNU General Public License as published by the Free Software Foundation, either version 3
 *   of the License, or (at your option) any later version.
 *
 *   This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
 *   without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 *   See the GNU General Public License for more details (LICENSE in this folder, or
 *   <https://www.gnu.org/licenses/>).
 *
 * This folder is GPL-3.0-or-later; the rest of the repository is MIT.
 *
 * Ported from the original (AutomataLife.cpp, AutomataCommon.cpp, Automata.cpp): the board of
 * 32 x 20 cells that wraps around at all edges, the rules as birth/survival masks (B/S) with the
 * original's ten presets, the seed and the default seed (an R-pentomino), the sequence length
 * with its end of cycle (the board goes back to the seed), random density and randomize, cell
 * markers per trigger output, the trigger count modes (newborn / living cells) and the options
 * "randomize on manual / automatic reset". New for the A-RYTH-MATIK: 6 outputs, GATE and FLIP
 * outputs (from the owner's Fungimata), the encoder UI and the internal clock.
 *
 * Each clock step is one generation. A trigger output fires when one of its marked cells is born
 * in that generation (NEW) or is alive in it (LIVE).
 *
 * Timing: the main loop computes the next generation's outputs ahead of time (queue of one); the
 * clock edge (pin-change interrupt) or the internal clock (Timer1) plays it: the triggers go high
 * right on the edge and Timer2 ends them after 10 ms. The display shows the generation that is
 * playing; a frame only starts when it can't delay the computation of a step (fewer frames at
 * fast clocks, none above ~40 steps per second). A step that comes before its generation is
 * ready (only while an LGT8F freezes for an EEPROM write) does nothing.
 *
 * Outputs: OUT1..OUT5 = trigger sets 1-5, OUT6 = trigger set 6 or EOC (end of cycle, the
 * default). Per output: count mode NEW / LIVE and output mode TRIG (10 ms trigger) / GATE (high
 * for the whole step) / FLIP (flip-flop). The channel LEDs follow the outputs.
 *
 * CLK in: one step per rising edge (or per 2/4/8 edges with the divider). No clock edge for
 * 2 s = internal clock, 4 steps per beat. RST in: back to the seed (or a random board, setting
 * ON RST); a clock edge up to 5 ms after the reset is that same downbeat.
 *
 * Encoder (board view / edit view / menu, see README.md):
 *   board: turn = LENGTH, press+turn = DENSITY, click = edit view, double click = new random seed,
 *          triple click = reset to the seed, hold = menu
 *   edit:  turn = cursor x, press+turn = cursor y, click = toggle the cell, double click = next
 *          layer (SEED, OUT1..OUT6), triple click = clear the layer (asks first), hold = back
 *   menu:  turn = select / change, click = change on/off or run, press+turn = change, hold = back
 * Settings, the seed and the markers are saved 3 s after the last change.
 *
 * RAM: one board in RAM (20 x 32 bits). The seed (two slots: the one before the last seed
 * change stays for UNDO) and the markers of the 6 outputs (one 32 x 20 bit layer each, so a cell
 * can drive several outputs as in the original) live in EEPROM and are read from there; edits
 * wait in a short list until they are written. Saves build the EEPROM image in the display
 * buffer (between two frames) and write it as one block.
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
// bits of the outputs are rotated by 3 before they are written.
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

// ---------- constants ----------
#define BOARD_W 32     // cells; one uint32_t per row, bit x = column x (as the original: 32 x 20)
#define BOARD_H 20
#define OUTPUTS 6
#define LAYERS 7       // edit layers: 0 = seed, 1..6 = the markers of OUT1..OUT6
#define MAX_LENGTH 64  // sequence length 1..64 (0 = loop off)
#define COL_X 98       // status column: x 98..127, the board is x 0..95, y 0..59

#define MIN_BPM 30
#define MAX_BPM 600
#define DEFAULT_BPM 120
#define EXT_TIMEOUT_US 2000000UL  // external clock = a CLK rising edge within the last 2 s
#define RESET_WINDOW_US 5000UL    // a CLK edge this soon after RST is the reset's downbeat
#define SAVE_DELAY_MS 3000        // an EEPROM write stalls an LGT8F ~46 ms: save once, later
#define SAVE_FORCE_MS 5000        // ... as soon as no trigger is high, at the latest after 5 s
#define LONG_PRESS_MS 600
#define MULTI_CLICK_MS 250
#define IDLE_MS 20000             // edit view, menu: back to the board after 20 s without input
#define INTRO_MS 1500
#define POPUP_MS 1500
#define TOAST_MS 900
#define CONFIRM_MS 4000
#define FLASH_MS 120              // marked cells of the outputs that fired light up
#define RIPPLE_MS 300             // end of cycle: a ripple over the board
#define FRAME_MS 40               // redraw interval while something moves
#define FRAME_COST 40             // a frame + the computation after it, in 1.024 ms (see drawWindowOpen)
#define BLINK_MS 400              // edit cursor period
#define TEST_STEP_MS 400

// Internal clock = Timer1 in CTC mode, one compare match per step (15 s / BPM, 4 steps per beat).
// The prescaler is chosen from F_CPU so the slowest tempo fits 16 bits (16 MHz Nano, 32 MHz LGT).
#if (F_CPU / 256UL * 15UL / MIN_BPM) <= 65536UL
#define T1_DIV 256UL
#define T1_CS _BV(CS12)
#else
#define T1_DIV 1024UL
#define T1_CS (_BV(CS12) | _BV(CS10))
#endif
#define T1_STEP_TICKS_1BPM (F_CPU / T1_DIV * 15UL)  // Timer1 counts per step at 1 BPM

// Timer2 = trigger length: a CTC tick of 0.5 ms that runs while a trigger is high. It starts in
// phase with the step, so a trigger lasts 10 ms (or until the next step that fires a trigger).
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
#define TRIG_TICKS 20                                   // 10 ms

// EEPROM image (also built in the display buffer when saving): settings, two seed slots, the
// markers of OUT1..OUT6. Rows are 4 bytes (little endian, bit x = column x), XORed with 0x5A so
// that an empty row is not an all-0xFF word (the LGT8F writes those one by one, see
// LGT8F_Compat.h) and a full row isn't either.
#define EE_SEED0 24
#define EE_SEED1 104
#define EE_MARKS 184
#define LAYER_BYTES 80
#define EE_IMAGE 664
#define EE_XOR 0x5A
#define TOGGLE_MAX 8   // edited cells waiting to be written

// Queue entry: bits 0..5 = OUT1..OUT6 hit (OUT6 = EOC when it is in EOC mode), bit 6 = EOC.
#define ENTRY_EOC 0x40
#define FLASH_NO_CELLS 0x80  // flashBits: outputs only (end of cycle: the board is the seed again)

// Output modes per output: count mode * 3 + kind; OUT6 also OM_EOC.
#define K_TRIG 0
#define K_GATE 1
#define K_FLIP 2
#define OM_EOC 6

#define F_RST_RAND 0x01  // RST: random board instead of the seed (original: randomize on manual reset)
#define F_EOC_RAND 0x02  // end of cycle: random board (original: randomize on automatic reset)
#define F_UNUSED 0x04    // was the encoder direction (beta b1); now in the module setup, ignored

#define PRESET_COUNT 10

// Types first: the Arduino IDE puts its generated prototypes above the first function.
// Settings (RAM copy), saved in EEPROM as one block with the seed and the markers.
struct __attribute__((packed)) AutomataData {  // (packed: the same layout on the PC test)
  uint16_t birth;     // bit n: a dead cell with n live neighbours is born (n = 0..8)
  uint16_t survive;   // bit n: a live cell with n live neighbours survives
  uint16_t bpm;       // internal tempo, MIN_BPM..MAX_BPM
  uint8_t length;     // sequence length 1..64, 0 = loop off
  uint8_t density;    // random density 0..100 %
  uint8_t divIdx;     // external clock divider 1 << divIdx
  uint8_t flags;      // F_RST_RAND | F_EOC_RAND | F_UNUSED
  uint8_t seedSlot;   // 0/1: which EEPROM slot holds the seed
  uint8_t out[OUTPUTS];  // output modes (0..5, OUT6 also OM_EOC)
};
// The settings block at EEPROM address 0 (24 bytes, the seed slots follow).
struct __attribute__((packed)) AutomataSettings {
  char magic[4];  // "ATM1"
  AutomataData d;
  uint8_t spare[3];
};
static_assert(sizeof(AutomataSettings) == 24, "settings block = 24 bytes before the seed slots");

struct RulePreset {
  uint16_t birth;
  uint16_t survive;
  char name[11];
};

union Row {  // a board row: bit x = column x; b[0] = columns 0..7 (AVR is little endian)
  uint32_t w;
  uint8_t b[4];
};

enum : uint8_t { UI_PLAY, UI_EDIT, UI_MENU, UI_RULES, UI_TEST };
enum : uint8_t { POP_NONE, POP_LENGTH, POP_DENSITY, POP_TOAST, POP_CONFIRM };
enum : uint8_t { T_RANDOM, T_RESET, T_KEPT, T_UNDO, T_CLEARED, T_EXT, T_INT, T_LAYER };
enum : uint8_t {
  MI_RULE, MI_BSEDIT, MI_LENGTH, MI_DENSITY, MI_RANDOM, MI_RESET, MI_KEEP, MI_UNDO,
  MI_OUT1, MI_OUT2, MI_OUT3, MI_OUT4, MI_OUT5, MI_OUT6, MI_ONRST, MI_ONEOC,
  MI_TEMPO, MI_CLKDIV, MI_TEST, MI_EXIT, MI_COUNT
};
#define MENU_ROWS 6

// The original's presets (AutomataCommon.cpp).
const RulePreset PRESETS[PRESET_COUNT] PROGMEM = {
  { 0x008, 0x00C, "Life" },        // B3/S23, Conway's Game of Life (the default)
  { 0x018, 0x018, "34 Life" },     // B34/S34
  { 0x048, 0x00C, "HighLife" },    // B36/S23
  { 0x004, 0x000, "Seeds" },       // B2/S
  { 0x0AA, 0x0AA, "Replicator" },  // B1357/S1357
  { 0x1E8, 0x1E0, "Diamoeba" },    // B35678/S5678
  { 0x048, 0x026, "2x2" },         // B36/S125
  { 0x1C8, 0x1D8, "Day&Night" },   // B3678/S34678
  { 0x148, 0x034, "Morley" },      // B368/S245
  { 0x1D0, 0x1E8, "Anneal" },      // B4678/S35678
};

// The original's default seed (DefaultBoard_Seed): an R-pentomino near the centre. (x, y) pairs.
const uint8_t DEFAULT_SEED[] PROGMEM = { 15, 8, 14, 9, 15, 9, 15, 10, 16, 10 };
// Starter markers for the default seed, the 16-step loop and NEW: (x, y, output) triples. Chosen
// from the cells' births in steps 1..16 (OUT6 = EOC on step 16):
//   OUT1 x...x...x...x.x.   OUT2 ....x..x....x...   OUT3 ......x...x...x.
//   OUT4 xxx....x.x.x.x..   OUT5 .......x.......x
const uint8_t DEFAULT_MARKS[] PROGMEM = {
  14, 10, 1, 12, 9, 1,
  17, 10, 2, 10, 11, 2,
  17, 11, 3, 11, 9, 3, 10, 8, 3,
  14, 8, 4, 13, 9, 4, 16, 10, 4,
  15, 7, 5, 8, 10, 5,
};

Arythmatik hw;

AutomataData settings = { 0x008, 0x00C, DEFAULT_BPM, 16, 25, 0, 0, 0, { 0, 0, 0, 0, 0, OM_EOC } };

// Shared between the interrupts and the main loop.
volatile uint8_t qEntry;           // outputs of the next step, computed ahead by the main loop
volatile uint8_t qReady;           // qEntry is valid and not played yet
volatile uint8_t playedSteps;      // steps played since RST (low 8 bits)
volatile uint8_t epoch;            // +1 on RST: the main loop goes back to the seed
volatile uint8_t trigMask;         // TRIG outputs high right now, bit 0 = OUT1
volatile uint8_t gateLvl;          // GATE outputs high
volatile uint8_t flipLvl;          // FLIP outputs high
volatile uint8_t trigTicks;        // Timer2 ticks until the triggers end
volatile uint8_t modeTrig, modeGate, modeFlip;  // which outputs are TRIG (incl. EOC), GATE, FLIP
volatile uint8_t testOut;          // output test: this output mask instead of the sequencer
volatile uint8_t clockDivider = 1; // CLK edges per step
volatile bool extClock = false;    // a CLK rising edge came within the last 2 s
volatile uint16_t extPeriod = 0;   // time between the last two CLK edges in 1.024 ms, 0 = not known
volatile uint16_t stepT;           // time of the last step played, micros() >> 10

// Interrupt-only state (the PCINT, Timer1 and Timer2 interrupts never interrupt each other).
uint8_t pinsPrev;    // PINB at the last pin change
uint8_t divCount;    // position inside the divider
uint8_t beatStep;    // internal clock: step inside the beat, for the CLK LED
uint32_t lastClkUs;  // last CLK rising edge
uint32_t resetUs;    // last RST rising edge
bool resetWindow;    // the next CLK edge may still belong to the last reset

// Board (main loop only): the generation that is playing.
uint32_t shown[BOARD_H];
uint8_t shownStep;      // == playedSteps once the loop has caught up
uint8_t shownPos;       // steps since the seed, for the sequence length (stays 0 while the loop is off)
uint8_t seenEpoch = 0xFF;
bool entryQueued;       // qEntry holds the entry for step shownStep + 1 (played or not)
bool entryStale = true; // something changed: compute the queued entry again
uint8_t activeMask;     // outputs whose markers count (OUT6 not in EOC mode)
uint8_t aliveMask;      // outputs in LIVE count mode
uint32_t rngState = 1;

// Storage (main loop only).
uint16_t toggles[TOGGLE_MAX];  // edited cells: bits 0..9 = y * 32 + x, bits 10..12 = layer
uint8_t toggleCount;
bool dirty;             // settings or toggles not saved yet
bool eeWriting;         // ATmega: the display buffer holds an image being written byte by byte
uint16_t changedAt;

// UI (main loop only). Times are millis() & 0xFFFF.
uint8_t uiMode = UI_PLAY;
uint8_t editLayer;      // 0 = seed, 1..6 = OUT1..OUT6
uint8_t curX = 15, curY = 9;
uint8_t menuIdx;
bool menuEditing;
uint8_t ruleCur;        // B/S editor: 0..8 = B0..B8, 9..17 = S0..S8
uint8_t testCh;
bool testManual;
uint8_t popKind = POP_NONE, popArg;
uint16_t popAt;         // (also the start screen's and the output test's start time)
uint8_t flashBits;      // outputs that just fired (their marked cells light up, unless FLASH_NO_CELLS)
bool rippleOn, introOn = true, redraw = true, ignorePressTurn;
uint16_t animAt, lastTurnAt, lastDrawAt;  // animAt: the last step (flash or ripple)

static inline uint16_t ms16() {
  return (uint16_t)millis();
}

// ---------- outputs and steps (interrupt side) ----------

// Six outputs and their LEDs, bit 0 = OUT1. FastGPIO writes are single sbi/cbi instructions:
// fast, and safe next to the main loop. (One copy: inlined in every caller it took 1 KB.)
static void __attribute__((noinline)) writeOutputs(uint8_t g) {
  if (testOut) g = testOut;
  if (ms & MS_PANEL) g = ((g << 3) | ((g & 0x3F) >> 3)) & 0x3F;  // upside-down panel: OUT1-3 <-> OUT4-6
  PinOut1::setOutputValue(g & 0x01);
  PinLed1::setOutputValue(g & 0x01);
  PinOut2::setOutputValue(g & 0x02);
  PinLed2::setOutputValue(g & 0x02);
  PinOut3::setOutputValue(g & 0x04);
  PinLed3::setOutputValue(g & 0x04);
  PinOut4::setOutputValue(g & 0x08);
  PinLed4::setOutputValue(g & 0x08);
  PinOut5::setOutputValue(g & 0x10);
  PinLed5::setOutputValue(g & 0x10);
  PinOut6::setOutputValue(g & 0x20);
  PinLed6::setOutputValue(g & 0x20);
}

// One clock step: play the entry the main loop computed for it. TRIG outputs go high and Timer2
// ends them 10 ms later, GATE outputs follow the hits for the whole step, FLIP outputs toggle.
static void __attribute__((noinline)) playStep(uint32_t now) {
  if (!qReady) return;  // nothing ready (clock faster than the loop): this edge is no step
  uint8_t e = qEntry;
  qReady = 0;
  playedSteps++;
  stepT = now >> 10;
  uint8_t g = e & modeGate;
  gateLvl = g;
  flipLvl = (flipLvl ^ (e & modeFlip)) & modeFlip;
  uint8_t t = e & modeTrig;
  if (t) {
    trigMask = t;  // a trigger still high from the step before ends now (only above 100 steps/s)
    trigTicks = TRIG_TICKS;
    TCNT2 = 0;  // the tick starts in phase with this step
    TIFR2 = _BV(OCF2A);
    TIMSK2 = _BV(OCIE2A);
  }
  writeOutputs(trigMask | g | flipLvl);
}

// RST (and the manual reset, with interrupts off): back to the seed. The entry computed ahead is
// dropped, GATE and FLIP outputs go low, the internal clock starts over.
static void __attribute__((noinline)) onReset(uint32_t now) {
  qReady = 0;
  playedSteps = 0;
  epoch++;
  gateLvl = 0;
  flipLvl = 0;
  writeOutputs(trigMask);
  divCount = 0;
  beatStep = 0;
  resetUs = now;
  resetWindow = true;
  TCNT1 = 0;  // the internal clock's next step comes one full period after the reset
  TIFR1 = _BV(OCF1A);
  if (!extClock) PinClkLed::setOutputValueHigh();  // beat LED: step 0
}

static void onClock() {
  uint32_t now = micros();
  if (extClock) {
    uint32_t d = (now - lastClkUs) >> 10;
    extPeriod = (d > 0xFFFF) ? 0xFFFF : (uint16_t)d;
  }
  lastClkUs = now;
  extClock = true;
  if (resetWindow) {
    resetWindow = false;
    if (now - resetUs < RESET_WINDOW_US) {  // reset + clock together: this edge is the seed
      divCount = (clockDivider > 1) ? 1 : 0;
      return;
    }
  }
  if (divCount == 0) playStep(now);
  if (++divCount >= clockDivider) divCount = 0;
}

// libmodulove's ISR(PCINT0_vect) calls this on every pin change of CLK or RST.
void onInputChange() {
  uint8_t pins = PINB;
  uint8_t rose = pins & ~pinsPrev;
  uint8_t changed = pins ^ pinsPrev;
  pinsPrev = pins;
  uint8_t clk = clkBit;
  if (changed & clk) PinClkLed::setOutputValue(pins & clk);  // CLK LED mirrors CLK in
  if (rose & (clk ^ 0x28)) onReset(micros());  // RST is the other bit; reset first: a clock edge in the same interrupt is its downbeat
  if (rose & clk) onClock();
}

// Internal clock: one compare match per step. Timer1 always runs; it only plays steps while
// there is no external clock.
ISR(TIMER1_COMPA_vect) {
  uint32_t now = micros();
  if (resetWindow && now - resetUs >= RESET_WINDOW_US) resetWindow = false;
  if (extClock) {
    if (now - lastClkUs < EXT_TIMEOUT_US) return;
    extClock = false;  // no CLK edge for 2 s: the internal clock takes over
    extPeriod = 0;
    divCount = 0;
  }
  playStep(now);
  beatStep = (beatStep + 1) & 3;
  PinClkLed::setOutputValue(beatStep == 0);  // CLK LED shows the beat (every 4 steps)
}

// End of the 10 ms triggers. The tick stops when they have ended.
ISR(TIMER2_COMPA_vect) {
  if (trigTicks && --trigTicks) return;
  trigMask = 0;
  TIMSK2 = 0;
  writeOutputs(gateLvl | flipLvl);
}

static uint16_t tempoTop(uint16_t bpm) {
  return (uint16_t)(T1_STEP_TICKS_1BPM / bpm - 1);
}

static void nop() {}

// Start Timer1 (internal clock), Timer2 (trigger ends) and the CLK/RST handler.
static void startClock() {
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    TCCR1A = 0;  // Arduino set Timer1 up for PWM on D9/D10; aColony doesn't use analogWrite()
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
    PCICR |= _BV(PCIE0);                   // pin change interrupt for CLK (D13 = PCINT5) and RST (D11 = PCINT3)
    PCMSK0 |= _BV(PCINT5) | _BV(PCINT3);
  }
}

static void applyTempo() {
  uint16_t top = tempoTop(settings.bpm);
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    OCR1A = top;
    if (TCNT1 > top) TCNT1 = 0;  // past the new TOP it would count up to 0xFFFF first
  }
}

// ---------- Life (main loop only) ----------

// The next generation of one row from the row and the rows above and below it, 8 cells at once
// (bit-parallel, one byte of the row after the other). Same rule as AutomataLife::process():
// count the 8 neighbours (the board wraps around at all edges); a live cell survives if bit
// <count> of the survival mask is set, a dead cell is born if bit <count> of the birth mask is set.
static uint32_t lifeRow(uint32_t up, uint32_t mid, uint32_t dn) {
  Row rows[3], r;
  rows[0].w = up;
  rows[1].w = mid;
  rows[2].w = dn;
  for (uint8_t j = 0; j < 4; j++) {
    uint8_t jl = (j - 1) & 3, jr = (j + 1) & 3;  // the bytes left and right (wrapping around)
    uint8_t c[4] = { 0, 0, 0, 0 };               // neighbour count (0..8) of the 8 cells, bit planes
    for (uint8_t k = 0; k < 3; k++) {
      const uint8_t *p = rows[k].b;
      uint8_t x = p[j];
      uint8_t nb[3] = {
        (uint8_t)((x << 1) | (p[jl] >> 7)),  // bit i = the cell left of i
        (uint8_t)((x >> 1) | (p[jr] << 7)),  // bit i = the cell right of i
        x                                    // (not for the cell's own row)
      };
      for (uint8_t q = 0; q < ((k == 1) ? 2 : 3); q++) {
        uint8_t carry = nb[q];  // count += neighbour: a bit-sliced increment
        for (uint8_t i = 0; i < 4 && carry; i++) {
          uint8_t t = c[i] & carry;
          c[i] ^= carry;
          carry = t;
        }
      }
    }
    uint8_t x = rows[1].b[j];
    uint8_t res = 0;
    uint16_t bm = settings.birth, sm = settings.survive;
    for (uint8_t n = 0; n <= 8; n++, bm >>= 1, sm >>= 1) {
      uint8_t want = (bm & 1) | ((sm & 1) << 1);  // 1 = born, 2 = survives, 3 = both
      if (!want) continue;
      uint8_t e = (want == 1) ? ~x : (want == 2) ? x : 0xFF;
      for (uint8_t i = 0; i < 4; i++) e &= ((n >> i) & 1) ? c[i] : ~c[i];  // the cells with n neighbours
      res |= e;
    }
    r.b[j] = res;
  }
  return r.w;
}

// One generation, in place.
static void lifeStep(uint32_t *bd) {
  uint32_t first = bd[0], prev = bd[BOARD_H - 1];
  for (uint8_t y = 0; y < BOARD_H; y++) {
    uint32_t cur = bd[y];
    uint32_t next = (y + 1 < BOARD_H) ? bd[y + 1] : first;
    bd[y] = lifeRow(prev, cur, next);
    prev = cur;
  }
}

static uint32_t rnd32() {  // xorshift32, never 0
  uint32_t x = rngState;
  x ^= x << 13;
  x ^= x >> 17;
  x ^= x << 5;
  rngState = x;
  return x;
}

// Random board: each cell alive with the chance DENSITY (as AutomataLife::randomize()).
static void randomBoard(uint32_t *bd) {
  uint16_t th = (uint16_t)settings.density * 256 / 100;  // 0..256
  Row r;
  for (uint8_t y = 0; y < BOARD_H; y++) {
    for (uint8_t j = 0; j < 4; j++) {
      uint8_t v = 0;
      for (uint8_t bit = 1; bit; bit <<= 1) {
        if ((uint8_t)(rnd32() >> 24) < th) v |= bit;
      }
      r.b[j] = v;
    }
    bd[y] = r.w;
  }
}

// ---------- storage: EEPROM image, layers, edits ----------

static uint8_t rd(uint16_t a) {
  if (eeWriting) return hw.display.getBuffer()[a];  // (ATmega) the image being written is newer
  return EEPROM.read(a);
}

static uint16_t layerAddr(uint8_t layer) {
  if (layer == 0) return settings.seedSlot ? EE_SEED1 : EE_SEED0;
  return EE_MARKS + (uint16_t)(layer - 1) * LAYER_BYTES;
}

// Edited cells of one layer row that are not written yet.
static uint32_t toggleMask(uint8_t layer, uint8_t y) {
  uint32_t m = 0;
  uint16_t key = ((uint16_t)layer << 10) | ((uint16_t)y << 5);
  for (uint8_t i = 0; i < toggleCount; i++) {
    uint16_t t = toggles[i];
    if ((t & 0xFFE0) == key) m |= 1UL << (t & 31);
  }
  return m;
}

// Row y of a layer (0 = seed, 1..6 = the markers of OUT1..OUT6), bit x = column x.
static uint32_t layerRow(uint8_t layer, uint8_t y) {
  uint16_t a = layerAddr(layer) + 4 * y;
  uint32_t v = 0;
  for (int8_t i = 3; i >= 0; i--) v = (v << 8) | (uint8_t)(rd(a + i) ^ EE_XOR);
  if (toggleCount) v ^= toggleMask(layer, y);
  return v;
}

static void loadSeed(uint32_t *bd) {
  for (uint8_t y = 0; y < BOARD_H; y++) bd[y] = layerRow(0, y);
}

// LGT8F: an EEPROM write freezes the chip for ~46 ms (timers too). Wait until no trigger is high
// (at most 12 ms), so the freeze can't stretch one.
static void waitTriggersLow() {
  uint16_t t0 = ms16();
  while (trigMask && (uint16_t)(ms16() - t0) < 12) {
  }
}

// Flip cell (x, y) of the layer at EEPROM address a0 in an image.
static void flipBit(uint8_t *img, uint16_t a0, uint8_t x, uint8_t y) {
  img[a0 + 4 * y + (x >> 3)] ^= 1 << (x & 7);
}

// The whole EEPROM image in the display buffer, with the edits not written yet. The display
// buffer is free between two frames: drawing waits until the image is written.
static uint8_t *imageBegin() {
  uint8_t *img = hw.display.getBuffer();
  if (img && !eeWriting) {  // (while the ATmega still writes the last image, that image is the newest)
    for (uint16_t i = 0; i < EE_IMAGE; i++) img[i] = EEPROM.read(i);
    for (uint8_t i = 0; i < toggleCount; i++) {
      uint16_t t = toggles[i];
      flipBit(img, layerAddr(t >> 10), t & 31, (t >> 5) & 31);
    }
    toggleCount = 0;
  }
  return img;
}

// Settings into the image, image into the EEPROM. LGT8F: only the bytes that changed, as one
// block (one ~46 ms freeze). ATmega: eeService() writes the changed bytes one by one in the
// background (3.4 ms each, nothing freezes), drawing waits until it is done.
static void putSettings(uint8_t *img) {
  img[0] = 'A';
  img[1] = 'T';
  img[2] = 'M';
  img[3] = '1';
  memcpy(img + 4, &settings, sizeof(settings));
  memset(img + 4 + sizeof(settings), 0, sizeof(AutomataSettings) - 4 - sizeof(settings));
}

static void imageCommit(uint8_t *img) {
  putSettings(img);
  dirty = false;
  if (IS_LGT) {
    uint16_t first = 0, last = EE_IMAGE;
    while (first < last && EEPROM.read(first) == img[first]) first++;
    while (last > first && EEPROM.read(last - 1) == img[last - 1]) last--;
    if (first < last) {
      waitTriggersLow();
      EEPROM.lgtWriteBlock(first, img + first, last - first);
    }
    redraw = true;
  } else {
    eeWriting = true;
  }
}

// ATmega: write the first byte of the image that differs when the EEPROM is ready (called every
// loop; the image can still change meanwhile).
static void eeService() {
  if (!eeWriting || (EECR & _BV(EEPE))) return;
  const uint8_t *img = hw.display.getBuffer();
  for (uint16_t a = 0; a < EE_IMAGE; a++) {
    if (eeprom_read_byte((const uint8_t *)a) != img[a]) {
      eeprom_write_byte((uint8_t *)a, img[a]);  // starts the write, doesn't wait for it
      return;
    }
  }
  eeWriting = false;
  redraw = true;
}

static void saveNow() {
  uint8_t *img = imageBegin();
  if (img) imageCommit(img);
}

static void __attribute__((noinline)) markDirty() {
  dirty = true;
  changedAt = ms16();
}

// Toggle one cell of a layer. The edit waits in the list until the next save.
static void toggleCell(uint8_t layer, uint8_t x, uint8_t y) {
  uint16_t t = ((uint16_t)layer << 10) | ((uint16_t)y << 5) | x;
  if (!eeWriting) {
    for (uint8_t i = 0; i < toggleCount; i++) {
      if (toggles[i] == t) {  // toggled back: nothing to write any more
        toggles[i] = toggles[--toggleCount];
        markDirty();
        return;
      }
    }
    if (toggleCount < TOGGLE_MAX) {
      toggles[toggleCount++] = t;
      markDirty();
      return;
    }
    saveNow();  // list full: write it now (an LGT8F freezes ~46 ms)
  }
  if (eeWriting) {  // ATmega: the image being written takes the edit
    flipBit(hw.display.getBuffer(), layerAddr(layer), x, y);
  } else if (toggleCount < TOGGLE_MAX) {  // (LGT8F: the list is empty again)
    toggles[toggleCount++] = t;
    markDirty();
  }
}

// A seed into the other slot and make it the seed: the old one stays for UNDO.
static void newSeed(const uint32_t *bd) {
  uint8_t *img = imageBegin();
  if (!img) return;  // (no display buffer: nothing can be saved)
  settings.seedSlot ^= 1;
  uint8_t *p = img + layerAddr(0);
  for (uint8_t y = 0; y < BOARD_H; y++) {
    uint32_t v = bd ? bd[y] : 0;
    for (uint8_t i = 0; i < 4; i++, v >>= 8) *p++ = (uint8_t)v ^ EE_XOR;
  }
  imageCommit(img);
}

static void clearMarks(uint8_t layer) {
  uint8_t *img = imageBegin();
  if (!img) return;
  memset(img + layerAddr(layer), EE_XOR, LAYER_BYTES);
  imageCommit(img);
}

// First start (or EEPROM from another firmware): default settings, seed and markers.
static void writeDefaults() {
  uint8_t *img = hw.display.getBuffer();
  if (!img) return;
  memset(img, EE_XOR, EE_IMAGE);
  putSettings(img);
  for (uint8_t i = 0; i < sizeof(DEFAULT_SEED); i += 2) {
    flipBit(img, EE_SEED0, pgm_read_byte(&DEFAULT_SEED[i]), pgm_read_byte(&DEFAULT_SEED[i + 1]));
  }
  memcpy(img + EE_SEED1, img + EE_SEED0, LAYER_BYTES);  // (UNDO before any change: the same seed)
  for (uint8_t i = 0; i < sizeof(DEFAULT_MARKS); i += 3) {
    flipBit(img, layerAddr(pgm_read_byte(&DEFAULT_MARKS[i + 2])), pgm_read_byte(&DEFAULT_MARKS[i]),
            pgm_read_byte(&DEFAULT_MARKS[i + 1]));
  }
  if (IS_LGT) {
    EEPROM.lgtWriteBlock(0, img, EE_IMAGE);
  } else {
    for (uint16_t i = 0; i < EE_IMAGE; i++) EEPROM.update(i, img[i]);  // (before the clock runs)
  }
}

// Largest valid value of each byte from AutomataData::length on.
const uint8_t SETTINGS_MAX[] PROGMEM = { MAX_LENGTH, 100, 3, F_RST_RAND | F_EOC_RAND | F_UNUSED, 1, 5, 5, 5, 5, 5, OM_EOC };
static_assert(sizeof(SETTINGS_MAX) == sizeof(AutomataData) - 6, "one maximum per byte");

static bool loadSettings() {
  AutomataSettings st;
  EEPROM.get(0, st);
  if (st.magic[0] != 'A' || st.magic[1] != 'T' || st.magic[2] != 'M' || st.magic[3] != '1') return false;
  // Anything out of range (another firmware's data, a half-written block): the defaults.
  if (st.d.birth > 0x1FF || st.d.survive > 0x1FF || st.d.bpm < MIN_BPM || st.d.bpm > MAX_BPM) return false;
  const uint8_t *b = &st.d.length;
  for (uint8_t i = 0; i < sizeof(SETTINGS_MAX); i++) {
    if (b[i] > pgm_read_byte(&SETTINGS_MAX[i])) return false;
  }
  settings = st.d;
  return true;
}

// ---------- sequencer (main loop) ----------

// Output modes -> the interrupt's masks; GATE/FLIP/TRIG outputs that changed their mode go low.
static void applyOutputModes() {
  uint8_t t = 0, g = 0, f = 0, act = 0, alive = 0;
  for (uint8_t ch = 0, bit = 1; ch < OUTPUTS; ch++, bit <<= 1) {
    uint8_t m = settings.out[ch];
    if (m == OM_EOC) {
      t |= bit;
      continue;
    }
    act |= bit;
    if (m >= 3) alive |= bit;
    uint8_t k = (m >= 3) ? m - 3 : m;
    if (k == K_TRIG) t |= bit;
    else if (k == K_GATE) g |= bit;
    else f |= bit;
  }
  activeMask = act;
  aliveMask = alive;
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    modeTrig = t;
    modeGate = g;
    modeFlip = f;
    trigMask &= t;
    gateLvl &= g;
    flipLvl &= f;
    writeOutputs(trigMask | gateLvl | flipLvl);
  }
  entryStale = true;
}

// Which outputs the next generation of `bd` fires (bd itself stays as it is).
static uint8_t nextHits(const uint32_t *bd) {
  uint8_t want = activeMask, hits = 0;
  if (!want) return 0;
  uint32_t prev = bd[BOARD_H - 1];
  for (uint8_t y = 0; y < BOARD_H; y++) {
    uint32_t cur = bd[y];
    uint32_t nr = lifeRow(prev, cur, (y + 1 < BOARD_H) ? bd[y + 1] : bd[0]);
    prev = cur;
    if (!nr) continue;
    uint32_t born = nr & ~cur;
    for (uint8_t ch = 0, bit = 1; ch < OUTPUTS; ch++, bit <<= 1) {
      if (!(want & bit) || (hits & bit)) continue;
      uint32_t m = (aliveMask & bit) ? nr : born;
      if (m && (layerRow(ch + 1, y) & m)) hits |= bit;
    }
    if (hits == want) break;
  }
  return hits;
}

// The entry for the step after the one playing: the outputs of the next generation, and the end
// of cycle when the sequence length is reached (then the board goes back to the seed).
static uint8_t computeEntry() {
  uint8_t e = nextHits(shown);
  if (settings.length && shownPos + 1 >= settings.length) {
    e |= ENTRY_EOC;
    if (settings.out[OUTPUTS - 1] == OM_EOC) e |= 0x20;
  }
  return e;
}

// Hand the entry to the interrupts, unless a step or RST came meanwhile (the loop catches up
// first and computes it again).
static void refillEntry() {
  uint8_t e = computeEntry();
  bool ok = false;
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    if (epoch == seenEpoch && playedSteps == shownStep) {
      qEntry = e;
      qReady = 1;
      ok = true;
    }
  }
  if (ok) {
    entryQueued = true;
    entryStale = false;
  }
}

static void boardAfterReset(bool random) {
  if (random) randomBoard(shown);
  else loadSeed(shown);
}

// After RST: the interrupt has dropped the entry; the board goes back to the seed.
static void restartBoard() {
  uint8_t e = epoch;
  boardAfterReset(settings.flags & F_RST_RAND);
  shownStep = 0;
  shownPos = 0;
  seenEpoch = e;
  entryQueued = false;
  entryStale = true;
  flashBits = 0;
  redraw = true;
}

static void requestReset() {
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    onReset(micros());
  }
}

// The interrupt played the queued entry: the board follows (the next generation, or the seed
// after the end of cycle) and the fired cells flash.
static void syncSteps(uint16_t now) {
  uint8_t p, ep;
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    p = playedSteps;
    ep = epoch;
  }
  if (ep != seenEpoch || p == shownStep) return;  // (after RST the loop restarts first)
  if ((uint8_t)(p - shownStep) != 1 || !entryQueued) {  // (never expected) start over
    requestReset();
    return;
  }
  uint8_t e = qEntry;  // (the interrupt only reads it)
  entryQueued = false;
  shownStep = p;
  animAt = now;
  if (e & ENTRY_EOC) {
    boardAfterReset(settings.flags & F_EOC_RAND);
    shownPos = 0;
    rippleOn = true;
    flashBits = (e & activeMask) | FLASH_NO_CELLS;  // (the board is the seed now: its cells didn't fire)
  } else {
    lifeStep(shown);
    if (settings.length) shownPos++;
    flashBits = e & activeMask;
  }
  redraw = true;
}

// ---------- actions ----------

static void __attribute__((noinline)) toast(uint8_t msg, uint8_t arg) {
  popKind = POP_TOAST;
  popArg = (msg << 3) | arg;
  popAt = ms16();
  redraw = true;
}

static void doRandom() {  // a new random seed, and the board starts from it (the loop counts on)
  randomBoard(shown);
  newSeed(shown);
  entryStale = true;
  toast(T_RANDOM, 0);
}

static void doKeep() {  // the board as it is becomes the seed
  newSeed(shown);
  toast(T_KEPT, 0);
}

static void doUndo() {  // back to the seed before the last change (again = redo)
  uint8_t *img = imageBegin();
  if (!img) return;
  settings.seedSlot ^= 1;
  imageCommit(img);
  loadSeed(shown);
  entryStale = true;
  toast(T_UNDO, 0);
}

static void doClear(uint8_t layer) {
  if (layer == 0) newSeed(0);
  else clearMarks(layer);
  entryStale = true;
  toast(T_CLEARED, layer);
}

static int8_t presetIndex() {
  for (uint8_t i = 0; i < PRESET_COUNT; i++) {
    if (pgm_read_word(&PRESETS[i].birth) == settings.birth && pgm_read_word(&PRESETS[i].survive) == settings.survive) return i;
  }
  return -1;
}

// ---------- UI: input ----------

static int16_t wrapAdd(int16_t v, int16_t d, int16_t n) {
  v += d;
  while (v < 0) v += n;
  while (v >= n) v -= n;
  return v;
}

static int16_t turnInc(EncoderButton &eb) {
  int16_t inc = eb.increment();
  return (ms & MS_ENC) ? inc : -inc;  // hw.eb is EncoderButton(2, 3); the other A-RYTH-MATIK firmware use (3, 2) as normal
}

// Fast turns go further: x4 below 40 ms per detent, x2 below 90 ms.
static int16_t accel(int16_t inc) {
  uint16_t now = ms16();
  uint16_t dt = now - lastTurnAt;
  lastTurnAt = now;
  if (dt < 40) return inc * 4;
  if (dt < 90) return inc * 2;
  return inc;
}

static void wake() {
  introOn = false;  // an encoder action ends the start screen (and does what it always does)
  redraw = true;
}

static void __attribute__((noinline)) popup(uint8_t kind) {
  popKind = kind;
  popAt = ms16();
}

static void setTest(bool on) {
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    testOut = on ? (1 << testCh) : 0;
    writeOutputs(trigMask | gateLvl | flipLvl);
  }
  popAt = ms16();
}

static void __attribute__((noinline)) showMode(uint8_t m) {
  if (uiMode == UI_TEST && m != UI_TEST) setTest(false);
  uiMode = m;
  menuEditing = false;
  popKind = POP_NONE;
  redraw = true;
}

static bool isAction(uint8_t item) {
  return item == MI_BSEDIT || item == MI_RANDOM || item == MI_RESET || item == MI_KEEP || item == MI_UNDO
         || item == MI_TEST || item == MI_EXIT;
}

static void menuAdjust(uint8_t item, int16_t d) {
  int8_t s = (d > 0) ? 1 : -1;
  switch (item) {
    case MI_RULE: {
      int8_t p = presetIndex();
      p = (p < 0) ? 0 : wrapAdd(p, s, PRESET_COUNT);
      settings.birth = pgm_read_word(&PRESETS[p].birth);
      settings.survive = pgm_read_word(&PRESETS[p].survive);
      entryStale = true;
      break;
    }
    case MI_LENGTH:
      settings.length = constrain((int16_t)settings.length + d, 0, MAX_LENGTH);
      entryStale = true;
      popup(POP_LENGTH);
      break;
    case MI_DENSITY:
      settings.density = constrain((int16_t)settings.density + d, 0, 100);
      popup(POP_DENSITY);
      break;
    case MI_OUT1:
    case MI_OUT2:
    case MI_OUT3:
    case MI_OUT4:
    case MI_OUT5:
    case MI_OUT6: {
      uint8_t ch = item - MI_OUT1;
      settings.out[ch] = wrapAdd(settings.out[ch], s, (ch == OUTPUTS - 1) ? 7 : 6);
      applyOutputModes();
      break;
    }
    case MI_ONRST:
      settings.flags ^= F_RST_RAND;
      break;
    case MI_ONEOC:
      settings.flags ^= F_EOC_RAND;
      break;
    case MI_TEMPO:
      settings.bpm = constrain((int16_t)settings.bpm + d, MIN_BPM, MAX_BPM);
      applyTempo();
      break;
    case MI_CLKDIV:
      settings.divIdx = constrain((int8_t)settings.divIdx + s, 0, 3);
      clockDivider = 1 << settings.divIdx;
      break;
    default:
      return;
  }
  markDirty();
}

static void menuAction(uint8_t item) {
  switch (item) {
    case MI_BSEDIT:
      showMode(UI_RULES);
      break;
    case MI_RANDOM:
      doRandom();
      break;
    case MI_RESET:
      requestReset();
      toast(T_RESET, 0);
      break;
    case MI_KEEP:
      doKeep();
      break;
    case MI_UNDO:
      doUndo();
      break;
    case MI_TEST:
      showMode(UI_TEST);
      testCh = 0;
      testManual = false;
      setTest(true);
      break;
    default:
      showMode(UI_PLAY);
      break;
  }
}

void onTurn(EncoderButton &eb) {
  int16_t inc = turnInc(eb);
  if (!inc) return;
  wake();
  switch (uiMode) {
    case UI_PLAY:
      menuAdjust(MI_LENGTH, accel(inc));
      break;
    case UI_EDIT:
      if (popKind == POP_CONFIRM) {  // turning = no
        popKind = POP_NONE;
        break;
      }
      curX = wrapAdd(curX, accel(inc), BOARD_W);
      break;
    case UI_MENU:
      if (menuEditing) {
        menuAdjust(menuIdx, accel(inc));
      } else {
        menuIdx = constrain((int16_t)menuIdx + inc, 0, MI_COUNT - 1);
      }
      break;
    case UI_RULES:
      ruleCur = wrapAdd(ruleCur, inc, 18);
      break;
    case UI_TEST:
      testCh = wrapAdd(testCh, inc, OUTPUTS);
      testManual = true;
      setTest(true);
      break;
  }
}

void onPressTurn(EncoderButton &eb) {
  int16_t inc = turnInc(eb);
  if (!inc || ignorePressTurn) return;
  wake();
  switch (uiMode) {
    case UI_PLAY:
      menuAdjust(MI_DENSITY, accel(inc));
      break;
    case UI_EDIT:
      if (popKind == POP_CONFIRM) {
        popKind = POP_NONE;
        break;
      }
      curY = wrapAdd(curY, accel(inc), BOARD_H);
      break;
    case UI_MENU:
      menuAdjust(menuIdx, accel(inc));
      break;
    default:
      onTurn(eb);
      break;
  }
}

void onRelease(EncoderButton &) {
  ignorePressTurn = false;
}

void onClick(EncoderButton &) {
  wake();
  switch (uiMode) {
    case UI_PLAY:
      showMode(UI_EDIT);
      break;
    case UI_EDIT:
      if (popKind == POP_CONFIRM) {
        doClear(popArg);
      } else {
        toggleCell(editLayer, curX, curY);
        if (editLayer) entryStale = true;
      }
      break;
    case UI_MENU:
      if (isAction(menuIdx)) menuAction(menuIdx);
      else menuEditing = !menuEditing;
      break;
    case UI_RULES:
      if (ruleCur < 9) settings.birth ^= 1 << ruleCur;
      else settings.survive ^= 1 << (ruleCur - 9);
      entryStale = true;
      markDirty();
      break;
    case UI_TEST:
      showMode(UI_MENU);
      break;
  }
}

void onDoubleClick(EncoderButton &) {
  wake();
  switch (uiMode) {
    case UI_PLAY:
      doRandom();
      break;
    case UI_EDIT:
      popKind = POP_NONE;
      editLayer = (editLayer + 1) % LAYERS;
      toast(T_LAYER, editLayer);
      break;
    case UI_MENU:
      showMode(UI_PLAY);
      break;
    default:
      showMode(UI_MENU);
      break;
  }
}

void onTripleClick(EncoderButton &) {
  wake();
  switch (uiMode) {
    case UI_PLAY:
      requestReset();
      toast(T_RESET, 0);
      break;
    case UI_EDIT:
      popKind = POP_CONFIRM;
      popArg = editLayer;
      popAt = ms16();
      break;
    case UI_MENU:
      showMode(UI_PLAY);
      break;
    default:
      showMode(UI_MENU);
      break;
  }
}

void onLongPress(EncoderButton &) {
  wake();
  ignorePressTurn = true;  // until the button is released
  switch (uiMode) {
    case UI_PLAY:
      showMode(UI_MENU);
      break;
    case UI_RULES:
    case UI_TEST:
      showMode(UI_MENU);
      break;
    default:
      showMode(UI_PLAY);
      break;
  }
}

void onIdle(EncoderButton &) {
  if (uiMode != UI_PLAY) showMode(UI_PLAY);
}

// ---------- display ----------

// One pixel straight into the display buffer (the board: much faster than drawPixel()).
static inline void setPx(uint8_t *buf, uint8_t x, uint8_t y) {
  if (ms & MS_PANEL) {
    x = 127 - x;  // 180 degrees, as the display rotation libmodulove sets
    y = 63 - y;
  }
  buf[(uint16_t)(y >> 3) * 128 + x] |= 1 << (y & 7);
}

static void block(uint8_t *buf, int8_t x0, int8_t y0, uint8_t w, uint8_t h) {
  for (int8_t y = y0; y < y0 + (int8_t)h; y++) {
    if (y < 0 || y >= 64) continue;
    for (int8_t x = x0; x < x0 + (int8_t)w; x++) {
      if (x >= 0) setPx(buf, x, y);
    }
  }
}

// 3x5 digits and B, S, /, E for the rule string and the outputs (in the spirit of the original's
// dot font).
const uint8_t TINY_FONT[14][3] PROGMEM = {
  { 0x1F, 0x11, 0x1F }, { 0x12, 0x1F, 0x10 }, { 0x1D, 0x15, 0x17 }, { 0x15, 0x15, 0x1F },
  { 0x07, 0x04, 0x1F }, { 0x17, 0x15, 0x1D }, { 0x1F, 0x15, 0x1D }, { 0x01, 0x01, 0x1F },
  { 0x1F, 0x15, 0x1F }, { 0x17, 0x15, 0x1F }, { 0x1F, 0x15, 0x0A }, { 0x12, 0x15, 0x09 },
  { 0x18, 0x04, 0x03 }, { 0x1F, 0x15, 0x11 },
};

static uint8_t tinyChar(uint8_t *buf, uint8_t x, uint8_t y, char c) {
  uint8_t g = (c >= '0' && c <= '9') ? c - '0' : (c == 'B') ? 10 : (c == 'S') ? 11 : (c == '/') ? 12 : 13;
  for (uint8_t i = 0; i < 3; i++) {
    uint8_t col = pgm_read_byte(&TINY_FONT[g][i]);
    for (uint8_t j = 0; j < 5; j++) {
      if (col & (1 << j)) setPx(buf, x + i, y + j);
    }
  }
  return x + 4;
}

// Character i of the rule string "B3/S23" (0 past its end). At most 21 characters.
static char ruleChar(uint8_t i) {
  for (uint8_t r = 0; r < 2; r++) {
    if (r) {
      if (i == 0) return '/';
      i--;
    }
    if (i == 0) return r ? 'S' : 'B';
    i--;
    uint16_t m = r ? settings.survive : settings.birth;
    for (uint8_t n = 0; n <= 8; n++, m >>= 1) {
      if (!(m & 1)) continue;
      if (i == 0) return '0' + n;
      i--;
    }
  }
  return 0;
}

// The rule string into p, at most max - 1 characters.
static void ruleText(char *p, uint8_t max) {
  uint8_t i = 0;
  while (i + 1 < max && (*p = ruleChar(i))) p++, i++;
  *p = 0;
}

static char *fmtNum(char *p, uint16_t v) {
  char t[5];
  uint8_t n = 0;
  do {
    t[n++] = '0' + v % 10;
    v /= 10;
  } while (v);
  while (n) *p++ = t[--n];
  *p = 0;
  return p;
}

static char *fmtP(char *p, PGM_P s) {
  while ((*p = pgm_read_byte(s++))) p++;
  return p;
}

// String n of a list of NUL-separated strings in flash.
static PGM_P nthString(PGM_P s, uint8_t n) {
  while (n--) {
    while (pgm_read_byte(s++)) {
    }
  }
  return s;
}

// Rule string in the tiny font: one line "B3/S23" if it fits into the column, else B and S on
// two lines.
static void drawRuleTiny(uint8_t *buf, uint8_t x, uint8_t y) {
  uint8_t len = 0;
  while (ruleChar(len)) len++;
  uint8_t x0 = x;
  char c;
  for (uint8_t i = 0; (c = ruleChar(i)); i++) {
    if (len > 7 && c == 'S') {  // two lines
      x = x0;
      y += 7;
    }
    if (x <= 125) x = tinyChar(buf, x, y, c);
  }
}

static uint8_t outputsNow() {
  uint8_t o;
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    o = trigMask | gateLvl | flipLvl;
  }
  return o;
}

// Six output boxes (and their numbers; OUT6 in EOC mode shows an E): filled while the output is
// high or just fired. `mark` = this output gets a frame (edit view: its layer).
static void drawOutputBoxes(uint8_t *buf, uint8_t y, uint8_t mark) {
  Adafruit_SSD1306 &d = hw.display;
  uint8_t o = outputsNow() | (flashBits & 0x3F);
  if (rippleOn && settings.out[OUTPUTS - 1] == OM_EOC) o |= 0x20;
  for (uint8_t ch = 0; ch < OUTPUTS; ch++) {
    uint8_t x = COL_X + 5 * ch;
    if (o & (1 << ch)) d.fillRect(x, y, 4, 7, SSD1306_WHITE);
    else d.drawRect(x, y, 4, 7, SSD1306_WHITE);
    if (mark == ch + 1) d.drawFastHLine(x, y + 14, 4, SSD1306_WHITE);
    tinyChar(buf, x, y + 8, (ch == OUTPUTS - 1 && settings.out[ch] == OM_EOC) ? 'E' : '1' + ch);
  }
}

// Text colour and size (setTextColor() and setTextSize() are inline: one copy each).
static void __attribute__((noinline)) ink(uint16_t c) {
  hw.display.setTextColor(c);
}
static void __attribute__((noinline)) size(uint8_t n) {
  hw.display.setTextSize(n);
}

static void __attribute__((noinline)) printAt(uint8_t x, uint8_t y, const char *s) {
  hw.display.setCursor(x, y);
  hw.display.print(s);
}

static void __attribute__((noinline)) printAtF(uint8_t x, uint8_t y, const __FlashStringHelper *s) {
  hw.display.setCursor(x, y);
  hw.display.print(s);
}

// The board: live cells 2x2 squares (3 pixel pitch, as the original's grid), dead marked cells a
// dot, marked live cells of an output that just fired light up as 4x4 squares. Edit view: the
// layer's cells (seed / markers) are the squares, live cells are dots.
static void drawBoard(uint8_t *buf, bool edit) {
  uint8_t fire = (edit || (flashBits & FLASH_NO_CELLS)) ? 0 : flashBits;
  for (uint8_t y = 0; y < BOARD_H; y++) {
    uint32_t live = shown[y], marks = 0, fired = 0;
    if (edit) {
      marks = layerRow(editLayer, y);
    } else {
      for (uint8_t ch = 0, bit = 1; ch < OUTPUTS; ch++, bit <<= 1) {
        if (!(activeMask & bit)) continue;
        uint32_t m = layerRow(ch + 1, y);
        marks |= m;
        if (fire & bit) fired |= m;
      }
      fired &= live;
    }
    uint8_t py = 3 * y;
    for (uint8_t x = 0, px = 0; x < BOARD_W; x++, px += 3, live >>= 1, marks >>= 1, fired >>= 1) {
      if (fired & 1) {
        block(buf, px - 1, py - 1, 4, 4);
      } else if (edit) {
        if (marks & 1) block(buf, px, py, 2, 2);
        else if (live & 1) setPx(buf, px + 1, py + 1);
      } else if (live & 1) {
        block(buf, px, py, 2, 2);
      } else if (marks & 1) {
        setPx(buf, px, py);
      }
    }
  }
}

// Loop position under the board (2 pixels, 96 wide) and the step counter in the column.
static void drawProgress(uint8_t *buf) {
  if (!settings.length) return;
  uint8_t w = (uint16_t)96 * shownPos / settings.length;
  block(buf, 0, 62, w, 2);
  for (uint8_t x = 0; x < 96; x += 6) setPx(buf, x, 62);  // ticks
}

static void drawStatusPlay(uint8_t *buf) {
  Adafruit_SSD1306 &d = hw.display;
  char s[12];
  drawRuleTiny(buf, COL_X, 0);
  for (uint8_t x = COL_X; x < 128; x += 2) setPx(buf, x, 14);
  if (settings.length) {
    char *p = fmtNum(s, shownPos);
    *p++ = '/';
    fmtNum(p, settings.length);
  } else {
    char *p = s;
    *p++ = 'G';
    fmtNum(p, shownStep);
  }
  printAt(COL_X, 17, s);
  bool ext = extClock;
  if (ext) {
    char *p = fmtP(s, PSTR("EXT"));
    if (clockDivider > 1) {
      *p++ = '/';
      fmtNum(p, clockDivider);
    }
  } else {
    fmtNum(s, settings.bpm);
  }
  printAt(COL_X, 27, s);
  if (!ext) {
    // beat dot next to the tempo
    if ((playedSteps & 3) == 0) d.fillRect(COL_X + 26, 28, 3, 3, SSD1306_WHITE);
  }
  char *p = fmtNum(s, settings.density);
  *p++ = '%';
  *p = 0;
  printAt(COL_X, 37, s);
  drawOutputBoxes(buf, 49, 0);
}

// "SEED" or "OUT3" into p, returns the end.
static char *layerName(char *p, uint8_t layer) {
  if (!layer) return fmtP(p, PSTR("SEED"));
  return fmtNum(fmtP(p, PSTR("OUT")), layer);
}

static void drawStatusEdit(uint8_t *buf) {
  Adafruit_SSD1306 &d = hw.display;
  char s[12];
  d.fillRect(COL_X - 1, 0, 31, 10, SSD1306_WHITE);
  ink(SSD1306_BLACK);
  layerName(s, editLayer);
  printAt(COL_X + 2, 1, s);
  ink(SSD1306_WHITE);
  if (editLayer) {
    uint8_t m = settings.out[editLayer - 1];
    if (m == OM_EOC) {
      printAtF(COL_X, 13, F("EOC"));
    } else {
      printAtF(COL_X, 13, (m >= 3) ? F("LIVE") : F("NEW"));
      uint8_t k = (m >= 3) ? m - 3 : m;
      printAtF(COL_X, 22, (k == K_TRIG) ? F("TRIG") : (k == K_GATE) ? F("GATE") : F("FLIP"));
    }
  } else {
    printAtF(COL_X, 13, F("start"));
    printAtF(COL_X, 22, F("cells"));
  }
  char *p = fmtNum(s, curX);
  *p++ = ',';
  fmtNum(p, curY);
  printAt(COL_X, 35, s);
  drawOutputBoxes(buf, 49, editLayer);
}

// Edit cursor: a frame in the gaps around the cell, blinking.
static void drawCursor(uint16_t now) {
  if ((uint16_t)(now % BLINK_MS) >= BLINK_MS * 3 / 4) return;
  hw.display.drawRect(3 * curX - 1, 3 * curY - 1, 4, 4, SSD1306_WHITE);  // (clipped at the edges)
}

// End of cycle: two rectangles ripple out from the centre of the board (drawn inverted).
static void drawRipple(uint16_t now) {
  uint8_t r = (uint16_t)(now - animAt) / 25 + 1;  // 1..15
  if (r > 15) return;
  hw.display.drawRect(48 - 3 * r, 30 - 2 * r, 6 * r, 4 * r, SSD1306_INVERSE);
  if (r > 3) hw.display.drawRect(57 - 3 * r, 36 - 2 * r, 6 * r - 18, 4 * r - 12, SSD1306_INVERSE);
}

static void box(uint8_t x, uint8_t y, uint8_t w, uint8_t h) {
  hw.display.fillRect(x, y, w, h, SSD1306_BLACK);
  hw.display.drawRect(x, y, w, h, SSD1306_WHITE);
}

// First menu row shown: the selection stays in the third row while the list scrolls.
static uint8_t menuTop() {
  return constrain((int8_t)menuIdx - 2, 0, MI_COUNT - MENU_ROWS);
}

// Value box with a bar (LENGTH, DENSITY), a short message, or the clear confirmation.
static void drawPopup() {
  Adafruit_SSD1306 &d = hw.display;
  char s[12];
  if (popKind == POP_LENGTH || popKind == POP_DENSITY) {
    bool len = popKind == POP_LENGTH;
    uint8_t v = len ? settings.length : settings.density;
    uint8_t y = 17;  // (in the menu: away from the row that is being changed)
    if (uiMode == UI_MENU) y = (menuIdx - menuTop() < 3) ? 37 : 10;
    box(6, y, 84, 27);
    printAtF(11, y + 4, len ? F("LENGTH") : F("DENSITY"));
    if (len && !v) {
      fmtP(s, PSTR("OFF"));
    } else {
      char *p = fmtNum(s, v);
      if (!len) *p++ = '%', *p = 0;
    }
    printAt(85 - 6 * strlen(s), y + 4, s);
    d.drawRect(11, y + 15, 74, 7, SSD1306_WHITE);
    uint8_t w = (uint16_t)70 * v / (len ? MAX_LENGTH : 100);
    d.fillRect(13, y + 17, w, 3, SSD1306_WHITE);
  } else if (popKind == POP_TOAST) {
    uint8_t msg = popArg >> 3;
    static const char MSG[] PROGMEM = "NEW SEED\0RESET\0BOARD=SEED\0UNDO SEED\0CLEARED\0EXT CLOCK\0INT CLOCK";
    if (msg == T_LAYER) layerName(s, popArg & 7);
    else fmtP(s, nthString(MSG, msg));
    uint8_t w = 6 * strlen(s) + 6;
    bool menu = uiMode == UI_MENU;  // (board: top centre of the board; menu: middle of the screen)
    uint8_t x = (menu ? 64 : 48) - w / 2, y = menu ? 28 : 2;
    d.fillRect(x - 1, y - 1, w + 2, 13, SSD1306_BLACK);
    d.fillRect(x, y, w, 11, SSD1306_WHITE);
    ink(SSD1306_BLACK);
    printAt(x + 3, y + 2, s);
    ink(SSD1306_WHITE);
  } else if (popKind == POP_CONFIRM) {
    box(4, 16, 88, 30);
    char *p = layerName(fmtP(s, PSTR("CLEAR ")), popArg);
    *p++ = '?';
    *p = 0;
    printAt(9, 20, s);
    printAtF(9, 32, F("click = yes"));
  }
}

// Menu: item names and their values.
static const char MENU_NAMES[] PROGMEM =
  "RULE\0B/S EDIT\0LENGTH\0DENSITY\0RANDOM\0RESET\0KEEP\0UNDO\0OUT1\0OUT2\0OUT3\0OUT4\0OUT5\0OUT6\0"
  "ON RST\0ON EOC\0TEMPO\0CLK DIV\0TEST\0EXIT\0";
static const char OM_NAMES[] PROGMEM = "NEW TRIG\0NEW GATE\0NEW FLIP\0LIVE TRIG\0LIVE GATE\0LIVE FLIP\0EOC\0";

static void menuValue(uint8_t item, char *s) {
  char *p = s;
  *p = 0;
  switch (item) {
    case MI_RULE: {
      int8_t i = presetIndex();
      fmtP(s, (i < 0) ? PSTR("custom") : PRESETS[i].name);
      break;
    }
    case MI_BSEDIT:
      ruleText(s, 12);
      break;
    case MI_LENGTH:
      if (settings.length) fmtNum(s, settings.length);
      else fmtP(s, PSTR("OFF"));
      break;
    case MI_DENSITY:
      p = fmtNum(s, settings.density);
      *p++ = '%';
      *p = 0;
      break;
    case MI_RANDOM:
    case MI_RESET:
    case MI_KEEP:
    case MI_UNDO:
      fmtP(s, nthString(PSTR("new seed\0to seed\0board=seed\0last seed"), item - MI_RANDOM));
      break;
    case MI_ONRST:
    case MI_ONEOC:
      fmtP(s, (settings.flags & ((item == MI_ONRST) ? F_RST_RAND : F_EOC_RAND)) ? PSTR("RANDOM") : PSTR("SEED"));
      break;
    case MI_TEMPO:
      p = fmtNum(s, settings.bpm);
      fmtP(p, PSTR(" BPM"));
      break;
    case MI_CLKDIV:
      *p++ = '/';
      fmtNum(p, clockDivider);
      break;
    case MI_TEST:
      fmtP(s, PSTR("outputs"));
      break;
    default:
      if (item >= MI_OUT1 && item <= MI_OUT6) fmtP(s, nthString(OM_NAMES, settings.out[item - MI_OUT1]));
      break;
  }
}

static void drawMenu() {
  Adafruit_SSD1306 &d = hw.display;
  char s[12];
  uint8_t top = menuTop();
  d.fillRect(0, 0, 128, 9, SSD1306_WHITE);
  ink(SSD1306_BLACK);
  printAtF(2, 1, F("aColony"));
  uint8_t o = outputsNow() | (flashBits & 0x3F);
  for (uint8_t ch = 0; ch < OUTPUTS; ch++) {  // live outputs in the title bar
    d.fillRect(92 + 6 * ch, (o & (1 << ch)) ? 2 : 6, 4, (o & (1 << ch)) ? 5 : 1, SSD1306_BLACK);
  }
  for (uint8_t row = 0; row < MENU_ROWS; row++) {
    uint8_t item = top + row;
    if (item >= MI_COUNT) break;
    uint8_t y = 10 + 9 * row;
    bool sel = item == menuIdx;
    if (sel) d.fillRect(0, y, 124, 9, SSD1306_WHITE);
    ink(sel ? SSD1306_BLACK : SSD1306_WHITE);
    d.setCursor(2, y + 1);
    d.print((const __FlashStringHelper *)nthString(MENU_NAMES, item));
    menuValue(item, s);
    uint8_t w = 6 * strlen(s);
    uint8_t x = 122 - w;
    if (sel && menuEditing) {
      d.fillRect(x - 2, y + 1, w + 3, 7, SSD1306_BLACK);
      ink(SSD1306_WHITE);
    }
    printAt(x, y + 1, s);
  }
  ink(SSD1306_WHITE);
  // scroll bar
  d.drawFastVLine(126, 10, 54, SSD1306_WHITE);
  uint8_t th = 54 * MENU_ROWS / MI_COUNT;
  uint8_t ty = 10 + (uint16_t)(54 - th) * top / (MI_COUNT - MENU_ROWS);
  d.fillRect(125, ty, 3, th, SSD1306_WHITE);
}

// B/S editor: the 9 birth and 9 survival bits as boxes (as the original's rule editor).
static void drawRules(uint8_t *buf, uint16_t now) {
  Adafruit_SSD1306 &d = hw.display;
  char s[12];
  uint8_t len = 0;
  while (ruleChar(len)) len++;
  if (len <= 16) printAtF(2, 0, F("RULE"));  // (a very long rule string takes the whole line)
  d.setCursor(126 - 6 * len, 0);
  for (uint8_t i = 0; i < len; i++) d.write(ruleChar(i));
  for (uint8_t r = 0; r < 2; r++) {
    uint8_t y = 14 + 22 * r;
    uint16_t m = r ? settings.survive : settings.birth;
    printAtF(2, y + 1, r ? F("S") : F("B"));
    for (uint8_t n = 0; n < 9; n++) {
      uint8_t x = 13 + 12 * n;
      if (m & (1 << n)) d.fillRect(x, y, 9, 9, SSD1306_WHITE);
      else d.drawRect(x, y, 9, 9, SSD1306_WHITE);
      tinyChar(buf, x + 3, y + 11, '0' + n);
      if (ruleCur == 9 * r + n && (uint16_t)(now % BLINK_MS) < BLINK_MS * 3 / 4) {
        d.drawRect(x - 2, y - 2, 13, 13, SSD1306_WHITE);
      }
    }
  }
  int8_t i = presetIndex();
  fmtP(s, (i < 0) ? PSTR("custom") : PRESETS[i].name);
  printAt(2, 56, s);
  printAtF(80, 56, F("hold:ok"));
}

static void drawTest() {
  Adafruit_SSD1306 &d = hw.display;
  char s[8];
  printAtF(31, 2, F("OUTPUT TEST"));
  size(2);
  char *p = fmtP(s, PSTR("OUT "));
  fmtNum(p, testCh + 1);
  printAt(34, 22, s);
  size(1);
  printAtF(4, 54, testManual ? F("turn: next") : F("turn: select"));
  printAtF(92, 54, F("click"));
}

// Start screen: name, version, credit, and a glider walking along.
// The 4 phases of a glider moving right and down, in a 4 x 4 box (row bits, bit 0 = left);
// after them it is one cell further right and down.
const uint8_t GLIDER[4][4] PROGMEM = {
  { 0x2, 0x4, 0x7, 0x0 }, { 0x0, 0x5, 0x6, 0x2 }, { 0x0, 0x4, 0x5, 0x6 }, { 0x0, 0x2, 0xC, 0x6 },
};

static void drawIntro(uint8_t *buf, uint16_t now) {
  Adafruit_SSD1306 &d = hw.display;
  size(2);
  printAtF(22, 6, F("aColony"));
  size(1);
  printAtF(43, 27, F("beta b2"));
  printAtF(1, 55, F("OuroborosModules port"));
  uint8_t t = (uint16_t)(now - popAt) / 100;  // a generation every 100 ms
  uint8_t ph = t & 3, off = t >> 2;
  for (uint8_t r = 0; r < 4; r++) {
    uint8_t bits = pgm_read_byte(&GLIDER[ph][r]);
    for (uint8_t c = 0; c < 4; c++) {
      if (bits & (1 << c)) block(buf, 6 + 3 * (c + off), 36 + 3 * (r + off), 2, 2);
    }
  }
}

// Draw the current view and send it. False = not shown (try again).
static bool drawScreen(uint16_t now) {
  uint8_t *buf = hw.display.getBuffer();
  if (!buf) return false;
  Adafruit_SSD1306 &d = hw.display;
  d.clearDisplay();
  size(1);
  d.setTextWrap(false);
  ink(SSD1306_WHITE);
  if (introOn) {
    drawIntro(buf, now);
  } else if (uiMode == UI_MENU) {
    drawMenu();
    if (popKind != POP_NONE) drawPopup();  // LENGTH / DENSITY bar, messages of the actions
  } else if (uiMode == UI_RULES) {
    drawRules(buf, now);
  } else if (uiMode == UI_TEST) {
    drawTest();
  } else {
    bool edit = uiMode == UI_EDIT;
    drawBoard(buf, edit);
    for (uint8_t y = 0; y < 60; y += 2) setPx(buf, 96, y);
    if (edit) {
      drawCursor(now);
      drawStatusEdit(buf);
    } else {
      drawProgress(buf);
      if (rippleOn) drawRipple(now);
      drawStatusPlay(buf);
    }
    if (popKind != POP_NONE) drawPopup();
  }
  return i2cGuardShow(hw.display);
}

// A frame (drawing + I2C, up to ~36 ms) blocks the loop: it starts only if it is over, and the
// step after it computed, before the step after the next one (the next one is computed already).
// With a step period below ~44 ms that means right after a step, below ~24 ms not at all: the
// display waits until the clock is slower.
static bool drawWindowOpen() {
  if (eeWriting || !entryQueued) return false;
  bool ext;
  uint16_t p;      // step period in 1.024 ms, 0 = not known
  uint16_t ago;    // 1.024 ms since the last step
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    ext = extClock;
    p = extPeriod;
    ago = (uint16_t)(micros() >> 10) - stepT;
  }
  if (ext) p = (p && p < 0x1000) ? p * clockDivider : 0;
  else p = 14648 / settings.bpm;
  if (!p) return true;
  if (ago >= p) return FRAME_COST < p;  // (the next step is due any moment)
  return ago + FRAME_COST < 2 * p;
}

// Timed UI things: start screen, popups, animations, output test chase.
static bool __attribute__((noinline)) since(uint16_t now, uint16_t t, uint16_t ms) {
  return (uint16_t)(now - t) >= ms;
}

static bool uiTimers(uint16_t now) {
  bool anim = false;
  if (introOn) {
    if (since(now, popAt, INTRO_MS)) {
      introOn = false;
      redraw = true;
    }
    anim = true;
  }
  if (popKind != POP_NONE) {
    uint16_t dur = (popKind == POP_CONFIRM) ? CONFIRM_MS : (popKind == POP_TOAST) ? TOAST_MS : POPUP_MS;
    if (since(now, popAt, dur)) {
      popKind = POP_NONE;
      redraw = true;
    }
  }
  if (flashBits) {
    if (since(now, animAt, FLASH_MS)) {
      flashBits = 0;
      redraw = true;
    }
    anim = true;
  }
  if (rippleOn) {
    if (since(now, animAt, RIPPLE_MS)) {
      rippleOn = false;
      redraw = true;
    }
    anim = true;
  }
  if (uiMode == UI_EDIT || uiMode == UI_RULES) anim = true;  // blinking cursor
  if (uiMode == UI_TEST && !testManual && since(now, popAt, TEST_STEP_MS)) {
    testCh = (testCh + 1) % OUTPUTS;
    setTest(true);
    redraw = true;
  }
  return anim;
}

// The calls of EncoderButton's update() (EncoderLite.h).
struct EbHandlers : EbNone {
  static const bool hasIdle = true, hasDouble = true, hasTriple = true;
  static void encoder(EncoderButton &eb) { onTurn(eb); }
  static void encoderPressed(EncoderButton &eb) { onPressTurn(eb); }
  static void encoderReleased(EncoderButton &eb) { onRelease(eb); }
  static void released(EncoderButton &eb) { onRelease(eb); }
  static void click(EncoderButton &eb) { onClick(eb); }
  static void doubleClick(EncoderButton &eb) { onDoubleClick(eb); }
  static void tripleClick(EncoderButton &eb) { onTripleClick(eb); }
  static void longPress(EncoderButton &eb) { onLongPress(eb); }
  static void idle(EncoderButton &eb) { onIdle(eb); }
};

void setup() {
  ms = moduleSetup(hw.display);  // setup screen with the button held at power-on; before the display is touched

  i2cGuardBegin();  // a stuck display bus can no longer freeze the module

  // Outputs and LEDs as outputs. aColony sets them itself (FastGPIO): libmodulove's rotated pin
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

  if (!loadSettings()) writeDefaults();  // (uses the display buffer: after hw.Init())
  clockDivider = 1 << settings.divIdx;
  rngState = chipRandomSeed() | 1;
  applyOutputModes();

  // libmodulove's encoder (D2/D3, switch D12); aColony creates no second one on the same pins.
  hw.eb.setDebounceInterval(5);
  hw.eb.setMultiClickInterval(MULTI_CLICK_MS);
  hw.eb.setLongClickDuration(LONG_PRESS_MS);
  hw.eb.setIdleTimeout(IDLE_MS);

  epoch = 0;
  restartBoard();  // the seed and the first step are ready before the clock runs
  refillEntry();
  startClock();
  popAt = ms16();  // the loop shows the start screen until INTRO_MS
}

void loop() {
  static bool shownExt = false;

  ebUpdate<EbHandlers>(hw.eb);
  eeService();

  if (epoch != seenEpoch) restartBoard();  // RST
  uint16_t now = ms16();
  syncSteps(now);
  if (!entryQueued || entryStale) refillEntry();

  bool ext = extClock;
  if (ext != shownExt) {  // clock patched in or gone
    shownExt = ext;
    if (!introOn && uiMode == UI_PLAY) toast(ext ? T_EXT : T_INT, 0);
  }
  bool anim = uiTimers(now);

  if (dirty && !eeWriting) {
    uint16_t el = now - changedAt;
    if (el >= SAVE_DELAY_MS && (!trigMask || el >= SAVE_FORCE_MS)) saveNow();
  }

  // Only the latest state is drawn: steps the display could not keep up with are skipped.
  if ((redraw || (anim && (uint16_t)(now - lastDrawAt) >= FRAME_MS)) && drawWindowOpen()) {
    redraw = false;
    lastDrawAt = now;
    if (!drawScreen(now)) redraw = true;  // display bus guard skipped it: try again
  }
}
