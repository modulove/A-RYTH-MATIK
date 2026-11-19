#include "LGT8F_Compat.h"  // Nano + LGT8F328P from one .hex (chip setup, EEPROM) - must be the first include
#include "src/libmodulove/arythmatik.h"
#include <avr/pgmspace.h>
#include <util/atomic.h>
#include <FastGPIO.h>

/*
 * RedDots - a cosmological trigger engine under a starfield.
 * Every clock is a moment in the life of a small universe. After RST it is an ION COCOON, falls
 * off THE CLIFF, burns at the QUASI-STAR PEAK and ends in COSMIC DECAY, where it stays until the
 * next RST. Each epoch has its own rules for the six outputs. On the starfield every output has
 * two stars: they burst when it fires and stay a circle while it is high; the other stars twinkle
 * (in COSMIC DECAY the sky is dark). The header shows the epoch and the life line of the universe.
 *
 * Two timing engines divide the clock: A steps every DA clocks (outs 1-3), B every DB clocks
 * (outs 4-6). Clock 0 (the first one after RST) is a step of both.
 *   Outs 1-3, engine GRDS: Mutable Instruments Grids drum map corners (BD, SD, HH, 32 steps, one
 *            per A step); the epoch picks the corner. MU is the density: a step fires when its
 *            weight is above 255 - MU * 2.55 (MU 0 = silent).
 *   Outs 1-3, engine RAND, and outs 4-6 always: the epoch rules
 *     ION COCOON  clocks   0-149  35 % chance on each step of the output's engine
 *     THE CLIFF   clocks 150-189  80 % chance on every A or B step
 *     QUASI-PEAK  clocks 190-449  outs 1/3/5 on A steps, outs 2/4/6 on B steps, when the clock
 *                                 number is a multiple of 2 (outs 1, 2), 4 (outs 3, 4), 6 (outs 5, 6)
 *     CSM DECAY   clock 450 on    0.4 % chance on every clock
 *     then mutation: on each step of the output's engine the result flips with MU % chance.
 * Each output is a TRIG (15 ms), a GATE (DA or DB x 45 ms) or a F-FLIP (toggles when it fires).
 *
 * Timing: everything an output does happens in interrupts. The CLK edge (pin-change interrupt)
 * or the internal clock (Timer1) computes the clock's step right there (integer rules, a 16-bit
 * random generator) and switches the outputs; Timer2 (1 ms tick) ends triggers and gates. The
 * display only shows the latest state, so it can never delay or stretch an output.
 *
 * CLK in: one clock per rising edge. No clock edge for 2 s = internal clock (BPM, 4 clocks per beat).
 * RST in: back to clock 0 (ION COCOON, Grids step 0), all outputs low. The next CLK edge is clock 0,
 *         the downbeat. With the internal clock, or when a CLK edge came up to 5 ms before the
 *         reset, the reset plays clock 0 at once (a CLK edge up to 5 ms after it is that same clock).
 *
 * Encoder on the starfield (the performance view)
 *   turn          internal tempo 30..600 BPM (turn fast = bigger steps); with a clock patched it
 *                 shows the incoming BPM
 *   press + turn  MU
 *   click         clock card: tempo, clock number since RST, MU, DA / DB
 *   double click  BIG BANG? - click within 3 s = yes (as RST, new stars), turn = no
 *   hold 0.75 s   settings menu (a bar at the bottom fills while holding)
 * Encoder in the settings menu (starfield left, list right: BPM DA DB MU O1..O6 ENG RT)
 *   turn          move the highlight; while editing: change the value (turn fast = bigger steps)
 *   click         edit on / off (the value is inverted and shown big with a bar)
 *   press + turn  coarse: BPM +-10, DA / DB 1 2 3 4 6 8 12 16 24 32, MU +-25
 *   hold 0.75 s   back to the starfield (also after 8 s without an encoder action)
 * Settings are saved 3 s after the last change.
 */

// Configuration flags
//#define ENCODER_REVERSED
//#define ROTATE_PANEL  // RT is a setting; this only makes ON its value before the first save

// The CI builds the reversed .hex with -DENCODER_REVERSED (REVERSE_ENCODER is accepted too).
#if defined(REVERSE_ENCODER) && !defined(ENCODER_REVERSED)
#define ENCODER_REVERSED
#endif

#ifdef ROTATE_PANEL
#define DEFAULT_ROTATE 1
#else
#define DEFAULT_ROTATE 0
#endif

// Outputs and LEDs of the normal panel, bit 0 = OUT1. The rotated panel uses the same pins: its
// OUT1-3 / LED1-3 are the normal OUT4-6 / LED4-6 and the other way round, and CLK and RST in are
// swapped. RT can change at run time, so RedDots always drives these pins and swaps the halves
// itself (libmodulove's rotated pin table also has OUT4 on D1 instead of D5).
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
#define D13_BIT _BV(5)  // D13 = PB5: CLK in (RST in on the rotated panel)
#define D11_BIT _BV(3)  // D11 = PB3: RST in (CLK in on the rotated panel)

using namespace modulove;
using namespace arythmatik;

#define MIN_BPM 30
#define MAX_BPM 600
#define DEFAULT_BPM 120
#define EXT_TIMEOUT_US 2000000UL  // external clock = a CLK rising edge within the last 2 s
#define RESET_WINDOW_US 5000UL    // a CLK edge this close to RST belongs to the reset's clock 0
#define FRAME_MS 40               // display refresh, as the old firmware
#define INTRO_MS 1500            // start screen
#define SAVE_DELAY_MS 3000        // an EEPROM write stalls an LGT8F ~46 ms: save once, later
#define LONG_PRESS_MS 750         // the old firmware used EncoderButton's default
#define TWINKLE_CHANCE 8          // out of 256 per star and frame (the old random(0, 100) < 3)
#define DCLICK_MS 220             // multi-click interval on the starfield (double click = BIG BANG)
#define MENU_CLICK_MS 30          // in the menu: no double clicks, a click acts right after the release
#define IDLE_MS 8000              // no encoder action for 8 s: back to the starfield
#define HOLD_BAR_MS 150           // the hold bar appears after this

// UI layout and animations (frames of FRAME_MS)
#define MENU_TOP 10       // first menu row
#define ROW_H 9           // menu row height
#define MENU_ROWS 6       // rows on screen (the list scrolls)
#define PANEL_X 76        // left edge of the open menu panel
#define PANEL_STEP 13     // panel slide per frame (4 frames)
#define POPUP_FRAMES 38   // 1.5 s
#define CONFIRM_FRAMES 75 // 3 s to confirm BIG BANG
#define BANG_FRAMES 8     // big bang rings
#define FLASH_FRAMES 25   // 1 s inverted header after an epoch change
#define BURST_DONE 3      // a fired star: filled, ring + 1, ring + 2, then back
#define PRESS_TURNED 0x01 // turned while pressed: no hold bar, no long press
#define PRESS_HELD 0x02   // the long press fired

// Internal clock = Timer1 in CTC mode, one compare match per clock (15 s / BPM, 4 clocks per beat).
// The prescaler is chosen from F_CPU so the slowest tempo fits 16 bits (16 MHz Nano, 32 MHz LGT).
#if (F_CPU / 256UL * 15UL / MIN_BPM) <= 65536UL
#define T1_DIV 256UL
#define T1_CS _BV(CS12)
#else
#define T1_DIV 1024UL
#define T1_CS (_BV(CS12) | _BV(CS10))
#endif
#define T1_STEP_TICKS_1BPM (F_CPU / T1_DIV * 15UL)  // Timer1 counts per clock at 1 BPM

// Timer2 = trigger and gate length: a CTC tick of 1 ms that runs while a trigger or gate is high.
// Each output counts its ticks; the tick starts in phase with the clock when none was running, so
// a trigger lasts 15 ms (14-15 ms when another trigger or gate was running).
#define T2_TICK_HZ 1000UL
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
#define TRIG_TICKS 15                                   // TRIG: 15 ms
#define GATE_TICKS_PER_DIV 45                           // GATE: DA or DB x 45 ms

// ---------- cosmos: epochs and step rules (the PC test compiles this part too) ----------
enum : uint8_t { PRIMORDIAL_COCOON, THE_CLIFF, QUASI_STAR_PEAK, COSMIC_DECAY };
enum : uint8_t { MODE_TRIGGER, MODE_GATE, MODE_FLIPFLOP, MODE_COUNT };
enum : uint8_t { ENGINE_GRIDS, ENGINE_RANDOM };
#define CLIFF_AT 150  // clock (since RST) on which each epoch begins
#define PEAK_AT 190
#define DECAY_AT 450
#define MAX_DIV 32
// Chances out of 256 for an 8-bit random number (the old random(0, 100) < 35 / < 80, random(0, 1000) < 4)
#define CHANCE_COCOON 90  // 35.2 %
#define CHANCE_CLIFF 205  // 80.1 %
#define CHANCE_DECAY 1    // 0.39 %

// --- Mutable Instruments Grids drum-map corner patterns ---
// Each node = 3 voices (BD, SD, HH) x 32 steps x 1 byte (weight 0-255), node[voice * 32 + step].
// Source: pichenettes/eurorack grids/resources.cc, GPLv3, (c) Emilie Gillet.
// The 4 extreme corners of the 5x5 drum_map[][] grid:
//   node_10 -> (X=0,   Y=0)   straight / driving      -> THE_CLIFF
//   node_22 -> (X=255, Y=255) syncopated / chaotic    -> PRIMORDIAL_COCOON
//   node_24 -> (X=255, Y=0)   afro / polymetric       -> QUASI_STAR_PEAK
//   node_11 -> (X=0,   Y=255) sparse / hip-hop        -> COSMIC_DECAY
const uint8_t PROGMEM grids_node_10[96] = {
  145, 0, 0, 0, 0, 0, 109, 0, 0, 0, 0, 0, 255, 0, 109, 0, 72, 0, 218, 0, 0, 0, 0, 0, 36, 0, 0, 0, 182, 0, 0, 0,
  0, 0, 127, 0, 159, 0, 127, 0, 159, 0, 191, 0, 223, 0, 63, 0, 255, 0, 95, 0, 31, 0, 95, 0, 31, 0, 8, 0, 63, 0, 8, 0,
  255, 0, 0, 0, 145, 0, 0, 0, 182, 0, 109, 0, 109, 0, 109, 0, 218, 0, 0, 0, 72, 0, 0, 0, 182, 0, 72, 0, 182, 0, 36, 0
};
const uint8_t PROGMEM grids_node_11[96] = {
  255, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 255, 0, 0, 0, 218, 0, 72, 36, 0, 0, 182, 0, 0, 0, 145, 109,
  0, 0, 127, 0, 0, 0, 42, 0, 212, 0, 0, 212, 0, 0, 212, 0, 0, 0, 0, 0, 42, 0, 0, 0, 255, 0, 0, 0, 170, 170, 127, 85,
  145, 0, 109, 109, 218, 109, 72, 0, 145, 0, 72, 0, 218, 0, 109, 0, 182, 0, 109, 0, 255, 0, 72, 0, 182, 109, 36, 109, 255, 109, 109, 0
};
const uint8_t PROGMEM grids_node_22[96] = {
  255, 0, 0, 0, 42, 0, 0, 0, 212, 0, 0, 0, 8, 0, 212, 0, 170, 0, 0, 0, 85, 0, 0, 0, 212, 0, 8, 0, 127, 0, 8, 0,
  255, 0, 85, 0, 0, 0, 0, 0, 226, 0, 85, 0, 0, 0, 198, 0, 0, 0, 141, 0, 56, 0, 0, 0, 170, 0, 28, 0, 0, 0, 113, 0,
  113, 0, 56, 0, 255, 0, 0, 0, 85, 0, 56, 0, 226, 0, 0, 0, 0, 0, 170, 0, 0, 0, 141, 0, 28, 0, 28, 0, 198, 0, 28, 0
};
const uint8_t PROGMEM grids_node_24[96] = {
  170, 0, 0, 0, 0, 255, 0, 0, 198, 0, 0, 0, 0, 28, 0, 0, 141, 0, 0, 0, 0, 226, 0, 0, 56, 0, 0, 113, 0, 85, 0, 0,
  255, 0, 0, 0, 0, 113, 0, 0, 85, 0, 0, 0, 0, 226, 0, 0, 141, 0, 0, 8, 0, 170, 56, 56, 198, 0, 0, 56, 0, 141, 28, 0,
  255, 0, 0, 0, 0, 191, 0, 0, 159, 0, 0, 0, 0, 223, 0, 0, 95, 0, 0, 0, 0, 63, 0, 0, 127, 0, 0, 0, 0, 31, 0, 0
};
// Indexed by epoch, in flash too.
const uint8_t *const EPOCH_GRIDS[4] PROGMEM = {
  grids_node_22,  // PRIMORDIAL_COCOON
  grids_node_10,  // THE_CLIFF
  grids_node_24,  // QUASI_STAR_PEAK
  grids_node_11   // COSMIC_DECAY
};

// The step parameters (from the settings).
struct CosmosParams {
  uint8_t divA, divB;  // clocks per step of engine A (outs 1-3) and B (outs 4-6), 1..MAX_DIV
  uint8_t engine;      // outs 1-3: ENGINE_GRIDS or ENGINE_RANDOM
  uint8_t gridsThr;    // Grids: a step fires when its weight is above this (255 - MU * 2.55)
  uint16_t mutThr;     // mutation: chance out of 256 (MU %), 0..256
};

// The state of the universe.
struct Cosmos {
  uint16_t clocks;     // clocks since RST, counts up to DECAY_AT and stays there
  uint8_t cntA, cntB;  // position inside divider A / B: the clock that finds 0 is a step
  uint8_t grid;        // Grids step 0..31, played on A steps
  uint8_t m4, m6;      // clocks since RST mod 4 and mod 6 (QUASI-PEAK)
  uint8_t epoch;       // epoch of the last clock
  uint16_t rng;        // xorshift16 state, never 0
};

static inline uint16_t xs16(uint16_t x) {
  x ^= x << 7;
  x ^= x >> 9;
  x ^= x << 8;
  return x;
}

static inline uint8_t rnd8(Cosmos &c) {
  c.rng = xs16(c.rng);
  return c.rng >> 8;
}

static uint8_t epochOf(uint16_t clocks) {
  if (clocks < CLIFF_AT) return PRIMORDIAL_COCOON;
  if (clocks < PEAK_AT) return THE_CLIFF;
  if (clocks < DECAY_AT) return QUASI_STAR_PEAK;
  return COSMIC_DECAY;
}

// Back to the start (RST): the next clock is clock 0, a step of both engines and Grids step 0.
// The random numbers run on.
static void rewind(Cosmos &c) {
  c.clocks = 0;
  c.cntA = 0;
  c.cntB = 0;
  c.grid = 0;
  c.m4 = 0;
  c.m6 = 0;
  c.epoch = PRIMORDIAL_COCOON;
}

// One clock: the outputs that fire on it (bit 0 = OUT1). No division, no float.
static uint8_t cosmosStep(Cosmos &c, const CosmosParams &p) {
  uint8_t ep = epochOf(c.clocks);
  c.epoch = ep;
  bool stepA = c.cntA == 0;
  if (++c.cntA >= p.divA) c.cntA = 0;
  bool stepB = c.cntB == 0;
  if (++c.cntB >= p.divB) c.cntB = 0;
  uint8_t pulse = (stepA ? 0x07 : 0) | (stepB ? 0x38 : 0);  // outputs whose engine steps now
  uint8_t fire = 0;
  uint8_t ch = 0;
  if (p.engine == ENGINE_GRIDS) {
    ch = 3;  // outs 1-3 play the epoch's Grids corner
    if (stepA) {
      const uint8_t *node = (const uint8_t *)pgm_read_ptr(&EPOCH_GRIDS[ep]) + c.grid;
      uint8_t thr = p.gridsThr;
      if (pgm_read_byte(node) > thr) fire |= 0x01;
      if (pgm_read_byte(node + 32) > thr) fire |= 0x02;
      if (pgm_read_byte(node + 64) > thr) fire |= 0x04;
    }
  }
  if (stepA) c.grid = (c.grid + 1) & 31;  // (also with RAND, as the old firmware)
  uint8_t quasi = 0;  // QUASI-PEAK: clock number a multiple of 2 / 4 / 6
  if (ep == QUASI_STAR_PEAK) {
    if (!(c.m4 & 1)) quasi |= 0x03;
    if (!c.m4) quasi |= 0x0C;
    if (!c.m6) quasi |= 0x30;
    quasi &= (stepA ? 0x15 : 0) | (stepB ? 0x2A : 0);  // outs 1/3/5 on A steps, 2/4/6 on B steps
  }
  for (uint8_t bit = 1 << ch; ch < 6; ch++, bit <<= 1) {
    bool f;
    switch (ep) {
      case PRIMORDIAL_COCOON: f = (pulse & bit) && rnd8(c) < CHANCE_COCOON; break;
      case THE_CLIFF: f = (stepA || stepB) && rnd8(c) < CHANCE_CLIFF; break;
      case QUASI_STAR_PEAK: f = quasi & bit; break;
      default: f = rnd8(c) < CHANCE_DECAY; break;
    }
    if ((pulse & bit) && rnd8(c) < p.mutThr) f = !f;  // mutation
    if (f) fire |= bit;
  }
  c.m4 = (c.m4 + 1) & 3;
  if (++c.m6 >= 6) c.m6 = 0;
  if (c.clocks < DECAY_AT) c.clocks++;
  return fire;
}

// A divider changes from `from` to `to` clocks: the position keeps its share of the way to the
// next step, as the old float accumulators did. Before clock 0 it stays 0 (clock 0 is a step).
static uint8_t remapCount(const Cosmos &c, uint8_t cnt, uint8_t from, uint8_t to) {
  if (c.clocks == 0) return 0;
  uint8_t since = cnt ? cnt - 1 : from - 1;  // clocks since the last step
  uint8_t s = (uint16_t)since * to / from;
  return (s + 1 >= to) ? 0 : s + 1;
}
// ---------- end of cosmos ----------

// Types first: the Arduino IDE puts its generated prototypes above the first function.
// Settings, saved in EEPROM as one block (EEPROM.put = one page swap on the LGT8F).
struct RedDotsSettings {
  char magic[4];    // "RDT1"
  uint16_t bpm;     // internal tempo, MIN_BPM..MAX_BPM
  uint8_t divA;     // DA 1..MAX_DIV
  uint8_t divB;     // DB 1..MAX_DIV
  uint8_t mu;       // MU 0..100, steps of 5
  uint8_t engine;   // ENGINE_GRIDS / ENGINE_RANDOM
  uint8_t rotate;   // RT: 1 = rotated panel
  uint8_t mode[6];  // MODE_TRIGGER / MODE_GATE / MODE_FLIPFLOP per output
};

// Settings menu items (the list on the right), and what the popup box can show.
enum : uint8_t { IT_TEMPO, IT_DA, IT_DB, IT_MU, IT_OUT1, IT_ENGINE = IT_OUT1 + 6, IT_RT, ITEM_COUNT };
#define POP_NONE 0xFF
#define POP_INFO 0xFE  // clock card (click on the starfield)
#define POP_BANG 0xFD  // "BIG BANG?" (double click on the starfield)

Arythmatik hw;

RedDotsSettings settings = { { 'R', 'D', 'T', '1' }, DEFAULT_BPM, 4, 6, 30, ENGINE_GRIDS, DEFAULT_ROTATE,
                             { MODE_TRIGGER, MODE_TRIGGER, MODE_GATE, MODE_GATE, MODE_FLIPFLOP, MODE_FLIPFLOP } };
bool settingsDirty = false;
uint32_t settingsChangedAt;

// Shared between the interrupts and the main loop.
volatile uint8_t outMask;          // outputs high right now, bit 0 = OUT1
volatile uint8_t firedMask;        // outputs that fired since the display last looked
volatile bool rotated;             // RT: rotated panel (outputs and CLK/RST in swapped)
volatile bool extClock = false;    // a CLK rising edge came within the last 2 s
volatile uint32_t extPeriodUs = 0; // time between the last two CLK edges, 0 = not known yet

// Interrupt side. The main loop changes these only inside ATOMIC_BLOCKs (the PCINT, Timer1 and
// Timer2 interrupts never interrupt each other).
Cosmos cosmos;
CosmosParams params;
uint8_t outMode[6];    // MODE_* per output
uint16_t gateLen[2];   // GATE length in Timer2 ticks: outs 1-3 (DA), outs 4-6 (DB)
uint16_t ticks[6];     // Timer2 ticks until each output's trigger / gate ends, 0 = no end
uint8_t clkBit = D13_BIT;
uint8_t rstBit = D11_BIT;
uint8_t pinsPrev;      // PINB at the last pin change
uint32_t lastClkUs;    // last CLK rising edge
uint32_t resetUs;      // last RST rising edge
bool resetWindow;      // the next CLK edge may still belong to the clock 0 the reset played

// Display / UI (main loop only). Animations count frames (FRAME_MS each).
bool configMode = false;    // the settings menu is open
bool editing = false;       // menu: turning changes the highlighted value
uint8_t focus = IT_TEMPO;   // highlighted menu item
uint8_t scrollTop = 0;      // first menu item on screen
uint8_t hiY = MENU_TOP;     // highlight bar y, glides to the focused row
uint8_t panelX = 128;       // left edge of the menu panel, slides between PANEL_X and 128
uint8_t popup = POP_NONE;   // popup box: a menu item, POP_INFO, POP_BANG or POP_NONE
uint8_t popupFrames;        // frames until the popup closes
uint8_t bangFrames;         // big bang rings (RST, BIG BANG, start screen)
uint8_t flashFrames;        // header inverted after an epoch change
uint8_t shownEpoch = PRIMORDIAL_COCOON;
uint16_t shownClocks;
uint8_t burst[6] = { BURST_DONE, BURST_DONE, BURST_DONE,  // frames since each output fired
                     BURST_DONE, BURST_DONE, BURST_DONE };
uint8_t pressState;         // PRESS_TURNED / PRESS_HELD since the button went down
bool introOn = true;        // start screen instead of the starfield
bool redraw = true;
uint32_t introUntil;
uint32_t lastTurnMs;
uint16_t starSeed;          // the 12 star positions follow from it (no star table in RAM)
uint16_t uiRng;             // xorshift16 for the twinkling (the interrupts have their own)

// ---------- outputs and clock (interrupt side) ----------

// Six outputs and their LEDs, bit 0 = OUT1. FastGPIO writes are single sbi/cbi instructions:
// fast, and safe next to the main loop.
static inline void writeOutputs(uint8_t g) {
  if (rotated) g = (uint8_t)((g & 0x07) << 3) | (g >> 3);  // rotated OUT1-3 = the pins of OUT4-6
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

// One clock: its step fires the outputs right now. TRIG and GATE start their Timer2 count (a
// TRIG or GATE that fires again while high stays high and counts again), F-FLIP toggles.
static void playStep() {
  uint8_t fire = cosmosStep(cosmos, params);
  if (!fire) return;
  uint8_t m = outMask;
  bool timed = false;
  uint8_t bit = 1;
  for (uint8_t ch = 0; ch < 6; ch++, bit <<= 1) {
    if (!(fire & bit)) continue;
    uint8_t mode = outMode[ch];
    if (mode == MODE_FLIPFLOP) {
      m ^= bit;
      ticks[ch] = 0;
    } else {
      m |= bit;
      ticks[ch] = (mode == MODE_GATE) ? gateLen[ch < 3 ? 0 : 1] : TRIG_TICKS;
      timed = true;
    }
  }
  outMask = m;
  firedMask |= fire;
  writeOutputs(m);
  if (timed && !(TIMSK2 & _BV(OCIE2A))) {  // the tick starts in phase with this clock
    TCNT2 = 0;
    TIFR2 = _BV(OCF2A);
    TIMSK2 = _BV(OCIE2A);
  }
}

static void onReset() {
  uint32_t now = micros();
  bool late = extClock && now - lastClkUs < RESET_WINDOW_US;  // the CLK edge just before was the downbeat
  rewind(cosmos);
  for (uint8_t ch = 0; ch < 6; ch++) ticks[ch] = 0;
  TIMSK2 = 0;
  outMask = 0;
  resetUs = now;
  resetWindow = false;
  TCNT1 = 0;  // the internal clock starts over: its next clock comes one full period after the reset
  TIFR1 = _BV(OCF1A);
  if (late || !extClock) {
    playStep();  // clock 0 now (straight from the old outputs to the new ones)
    resetWindow = !late;
    if (!extClock) PinClkLed::setOutputValueHigh();  // beat LED: clock 0
  }
  writeOutputs(outMask);
}

static void onClock() {
  uint32_t now = micros();
  if (extClock) extPeriodUs = now - lastClkUs;
  lastClkUs = now;
  extClock = true;
  if (resetWindow) {
    resetWindow = false;
    if (now - resetUs < RESET_WINDOW_US) return;  // reset + clock together: the reset played clock 0
  }
  playStep();
}

// libmodulove's ISR(PCINT0_vect) calls this on every pin change of CLK or RST.
void onInputChange() {
  uint8_t pins = PINB;
  uint8_t rose = pins & ~pinsPrev;
  uint8_t changed = pins ^ pinsPrev;
  pinsPrev = pins;
  if (changed & clkBit) PinClkLed::setOutputValue(pins & clkBit);  // CLK LED mirrors CLK in
  if (rose & rstBit) onReset();  // reset first: a clock edge in the same interrupt is its clock 0
  if (rose & clkBit) onClock();
}

// Internal clock: one compare match per clock. Timer1 always runs; it only plays clocks while
// there is no external clock.
ISR(TIMER1_COMPA_vect) {
  uint32_t now = micros();
  if (resetWindow && now - resetUs >= RESET_WINDOW_US) resetWindow = false;
  if (extClock) {
    if (now - lastClkUs < EXT_TIMEOUT_US) return;
    extClock = false;  // no CLK edge for 2 s: the internal clock takes over
    extPeriodUs = 0;
  }
  bool beat = cosmos.m4 == 0;
  playStep();
  PinClkLed::setOutputValue(beat);  // CLK LED shows the beat (every 4 clocks from clock 0)
}

// End of triggers and gates. The tick stops when no output is counting.
ISR(TIMER2_COMPA_vect) {
  uint8_t ended = 0, bit = 1;
  bool running = false;
  for (uint8_t ch = 0; ch < 6; ch++, bit <<= 1) {
    uint16_t t = ticks[ch];
    if (!t) continue;
    if (--t) {
      running = true;
    } else {
      ended |= bit;
    }
    ticks[ch] = t;
  }
  if (ended) {
    uint8_t m = outMask & ~ended;
    outMask = m;
    writeOutputs(m);
  }
  if (!running) TIMSK2 = 0;
}

static uint16_t tempoTop(uint16_t bpm) {
  return (uint16_t)(T1_STEP_TICKS_1BPM / bpm - 1);
}

// Start Timer1 (internal clock), Timer2 (trigger ends) and the CLK/RST handler.
static void startClock() {
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    TCCR1A = 0;  // Arduino set Timer1 up for PWM on D9/D10; RedDots doesn't use analogWrite()
    TCCR1B = 0;
    TCNT1 = 0;
    OCR1A = tempoTop(settings.bpm);
    TIFR1 = _BV(OCF1A);
    TIMSK1 = _BV(OCIE1A);
    TCCR1B = _BV(WGM12) | T1_CS;  // CTC, TOP = OCR1A
    TIMSK2 = 0;  // Timer2: CTC tick, its interrupt is on only while a trigger or gate is high
    TCCR2A = _BV(WGM21);
    TCCR2B = T2_CS_BITS;
    OCR2A = T2_OCR;
    TCNT2 = 0;
    pinsPrev = PINB;
    hw.AttachClockHandler(onInputChange);  // libmodulove calls it on every CLK/RST pin change
  }
}

static void applyTempo() {
  uint16_t top = tempoTop(settings.bpm);
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    OCR1A = top;
    if (TCNT1 > top) TCNT1 = 0;  // past the new TOP it would count up to 0xFFFF first
  }
}

// ---------- settings -> interrupt side ----------

static void applyDivider(uint8_t group, uint8_t d) {
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    if (group == 0) {
      cosmos.cntA = remapCount(cosmos, cosmos.cntA, params.divA, d);
      params.divA = d;
    } else {
      cosmos.cntB = remapCount(cosmos, cosmos.cntB, params.divB, d);
      params.divB = d;
    }
    gateLen[group] = (uint16_t)d * GATE_TICKS_PER_DIV;  // from the next GATE on
  }
}

static void applyMutation() {
  uint8_t density = (uint16_t)settings.mu * 255 / 100;  // the old Grids density, MU * 2.55
  uint16_t mut = ((uint16_t)settings.mu * 256 + 50) / 100;
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    params.gridsThr = 255 - density;
    params.mutThr = mut;
  }
}

// A new mode starts with the output low (a GATE would otherwise stay high when it becomes F-FLIP).
static void applyMode(uint8_t ch) {
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    outMode[ch] = settings.mode[ch];
    ticks[ch] = 0;
    outMask &= ~(1 << ch);
    writeOutputs(outMask);
  }
}

// RT: outputs and CLK/RST in move to the other jacks at once, the display turns.
static void applyRotation() {
  bool r = settings.rotate;
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    rotated = r;
    clkBit = r ? D11_BIT : D13_BIT;
    rstBit = r ? D13_BIT : D11_BIT;
    writeOutputs(outMask);
  }
  hw.display.setRotation(r ? 2 : 0);
}

static void applySettings() {
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    params.divA = settings.divA;
    params.divB = settings.divB;
    gateLen[0] = (uint16_t)settings.divA * GATE_TICKS_PER_DIV;
    gateLen[1] = (uint16_t)settings.divB * GATE_TICKS_PER_DIV;
    params.engine = settings.engine;
    for (uint8_t ch = 0; ch < 6; ch++) outMode[ch] = settings.mode[ch];
  }
  applyMutation();
  applyRotation();
}

void loadSettings() {
  RedDotsSettings st;
  EEPROM.get(0, st);
  if (st.magic[0] != 'R' || st.magic[1] != 'D' || st.magic[2] != 'T' || st.magic[3] != '1') return;
  settings.bpm = constrain(st.bpm, MIN_BPM, MAX_BPM);
  if (st.divA >= 1 && st.divA <= MAX_DIV) settings.divA = st.divA;
  if (st.divB >= 1 && st.divB <= MAX_DIV) settings.divB = st.divB;
  if (st.mu <= 100 && st.mu % 5 == 0) settings.mu = st.mu;
  if (st.engine <= ENGINE_RANDOM) settings.engine = st.engine;
  if (st.rotate <= 1) settings.rotate = st.rotate;
  for (uint8_t ch = 0; ch < 6; ch++) {
    if (st.mode[ch] < MODE_COUNT) settings.mode[ch] = st.mode[ch];
  }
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
// One model everywhere: turn = move / adjust, click = edit on / off (menu) or info (starfield),
// press + turn = coarse or second control, double click = BIG BANG (asks first), hold = menu.

static void newStars() {
  uiRng = xs16(uiRng);
  starSeed = uiRng;
}

static void openPopup(uint8_t what) {
  popup = what;
  popupFrames = (what == POP_BANG) ? CONFIRM_FRAMES : POPUP_FRAMES;
  redraw = true;
}

// The universe starts again (BIG BANG): as RST, the next clock is clock 0. New stars.
static void bigBang() {
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    rewind(cosmos);
    for (uint8_t ch = 0; ch < 6; ch++) ticks[ch] = 0;
    TIMSK2 = 0;
    outMask = 0;
    writeOutputs(0);
    resetWindow = false;
  }
  newStars();
  bangFrames = BANG_FRAMES;
}

static void setMenu(bool on) {
  configMode = on;
  editing = false;
  popup = POP_NONE;
  newStars();  // the starfield is narrower next to the menu (as the old firmware)
  hw.eb.setMultiClickInterval(on ? MENU_CLICK_MS : DCLICK_MS);
  redraw = true;
}

// Encoder acceleration: detents that come fast count more (dt = ms since the last one).
static int16_t accel(int16_t inc, uint32_t dt, uint8_t fast, uint8_t medium) {
  if (dt < 50) return inc * fast;
  if (dt < 110) return inc * medium;
  return inc;
}

// press + turn on DA / DB: the musical dividers.
static const uint8_t MUSICAL_DIVS[10] PROGMEM = { 1, 2, 3, 4, 6, 8, 12, 16, 24, 32 };
static uint8_t musicalStep(uint8_t d, int16_t inc) {
  for (; inc > 0; inc--) {
    uint8_t i = 0;
    while (i < 9 && pgm_read_byte(&MUSICAL_DIVS[i]) <= d) i++;
    d = pgm_read_byte(&MUSICAL_DIVS[i]);
  }
  for (; inc < 0; inc++) {
    int8_t i = 9;
    while (i > 0 && pgm_read_byte(&MUSICAL_DIVS[i]) >= d) i--;
    d = pgm_read_byte(&MUSICAL_DIVS[i]);
  }
  return d;
}

// Change an item by inc detents. coarse = press + turn.
static void adjustItem(uint8_t it, int16_t inc, bool coarse, uint32_t dt) {
  switch (it) {
    case IT_TEMPO: {
      int16_t b = (int16_t)settings.bpm + (coarse ? inc * 10 : accel(inc, dt, 5, 2));
      settings.bpm = constrain(b, MIN_BPM, MAX_BPM);
      applyTempo();
      break;
    }
    case IT_DA:
    case IT_DB: {
      uint8_t &d = (it == IT_DA) ? settings.divA : settings.divB;
      if (coarse) {
        d = musicalStep(d, inc);
      } else {
        d = constrain((int16_t)d + accel(inc, dt, 2, 1), 1, MAX_DIV);
      }
      applyDivider(it - IT_DA, d);
      break;
    }
    case IT_MU:
      settings.mu = constrain((int16_t)settings.mu + inc * (coarse ? 25 : 5), 0, 100);
      applyMutation();
      break;
    case IT_ENGINE:  // any turn flips GRDS / RAND (as the old firmware)
      settings.engine ^= 1;
      params.engine = settings.engine;
      break;
    case IT_RT:  // any turn flips RT
      settings.rotate ^= 1;
      applyRotation();
      break;
    default: {  // OUT1..OUT6: TRIG -> GATE -> F-FLIP
      uint8_t ch = it - IT_OUT1;
      int16_t m = ((int16_t)settings.mode[ch] + inc) % MODE_COUNT;
      if (m < 0) m += MODE_COUNT;
      settings.mode[ch] = m;
      applyMode(ch);
    }
  }
  settingsChanged();
}

static void moveFocus(int16_t inc) {
  focus = constrain((int16_t)focus + inc, 0, ITEM_COUNT - 1);
  if (focus < scrollTop) scrollTop = focus;
  if (focus >= scrollTop + MENU_ROWS) scrollTop = focus - MENU_ROWS + 1;
  popup = POP_NONE;
}

static int16_t turnInc(EncoderButton &eb) {
  int16_t inc = eb.increment();
#ifndef ENCODER_REVERSED
  inc = -inc;  // hw.eb is EncoderButton(2, 3); the other A-RYTH-MATIK firmware use (3, 2) as normal
#endif
  return inc;
}

// Starts every encoder action: ends the start screen, takes the time since the last turn.
static uint32_t encoderAction() {
  introOn = false;
  redraw = true;
  uint32_t now = millis(), dt = now - lastTurnMs;
  lastTurnMs = now;
  return dt;
}

// Turn: menu = move the highlight / change the value (editing); starfield = internal tempo.
void onTurn(EncoderButton &eb) {
  int16_t inc = turnInc(eb);
  if (inc == 0) return;
  uint32_t dt = encoderAction();
  if (popup == POP_BANG) {  // turning = no
    popup = POP_NONE;
    return;
  }
  if (configMode) {
    if (editing) {
      adjustItem(focus, inc, false, dt);
    } else {
      moveFocus(inc);
    }
  } else {
    if (!extClock) adjustItem(IT_TEMPO, inc, false, dt);
    openPopup(IT_TEMPO);  // (with a clock patched it shows the incoming tempo)
  }
}

// Press + turn: menu = coarse change of the highlighted item; starfield = MU.
void onPressTurn(EncoderButton &eb) {
  int16_t inc = turnInc(eb);
  if (inc == 0) return;
  uint32_t dt = encoderAction();
  pressState |= PRESS_TURNED;
  if (popup == POP_BANG) {
    popup = POP_NONE;
    return;
  }
  uint8_t it = configMode ? focus : (uint8_t)IT_MU;
  adjustItem(it, inc, configMode, dt);
  openPopup(it);
}

// Released after press + turn: the popup stays 1.5 s from now.
void onTurnReleased(EncoderButton &) {
  if (popup != POP_NONE && popup < ITEM_COUNT) popupFrames = POPUP_FRAMES;
}

void onPressed(EncoderButton &) {
  pressState = 0;  // the hold bar starts
}

// Click: BIG BANG question = yes; menu = edit on / off; starfield = clock card, double click = BIG BANG?
void onClick(EncoderButton &eb) {
  encoderAction();
  if (popup == POP_BANG) {
    popup = POP_NONE;
    bigBang();
  } else if (configMode) {
    editing = !editing;  // (several quick clicks count as one)
    if (editing) {
      openPopup(focus);
    } else {
      popup = POP_NONE;
    }
  } else if (eb.clickCount() == 2) {
    openPopup(POP_BANG);
  } else if (eb.clickCount() == 1) {
    openPopup(POP_INFO);
  }
}

// Hold (fires while held): menu on / off.
void onLongPress(EncoderButton &) {
  encoderAction();
  pressState |= PRESS_HELD;
  setMenu(!configMode);
}

// No encoder action for IDLE_MS: back to the starfield.
void onIdle(EncoderButton &) {
  if (configMode) setMenu(false);
  if (popup == POP_INFO || popup < ITEM_COUNT) popup = POP_NONE;
  redraw = true;
}

// ---------- display (the PC preview compiles this part too) ----------

static uint8_t uiRnd() {
  uiRng = xs16(uiRng);
  return uiRng >> 8;
}

static const __FlashStringHelper *epochName(uint8_t ep) {
  switch (ep) {
    case THE_CLIFF: return F("THE CLIFF");
    case QUASI_STAR_PEAK: return F("QUASI-PEAK");
    case COSMIC_DECAY: return F("CSM DECAY");
    default: return F("ION COCOON");
  }
}

static const __FlashStringHelper *engineName(uint8_t e) {
  return (e == ENGINE_GRIDS) ? F("GRDS") : F("RAND");
}

// Menu row: label and value of an item (short forms).
static void itemLabel(uint8_t it, char *s) {
  if (it >= IT_OUT1 && it < IT_OUT1 + 6) {
    s[0] = 'O';
    s[1] = '1' + it - IT_OUT1;
    s[2] = 0;
    return;
  }
  switch (it) {
    case IT_TEMPO: strcpy_P(s, PSTR("BPM")); break;
    case IT_DA: strcpy_P(s, PSTR("DA")); break;
    case IT_DB: strcpy_P(s, PSTR("DB")); break;
    case IT_MU: strcpy_P(s, PSTR("MU")); break;
    case IT_ENGINE: strcpy_P(s, PSTR("ENG")); break;
    default: strcpy_P(s, PSTR("RT")); break;
  }
}

// Value text; full = the popup's long forms (F-FLIP, GRIDS / RANDOM).
static void itemValue(uint8_t it, char *s, bool full) {
  switch (it) {
    case IT_TEMPO: utoa(settings.bpm, s, 10); break;
    case IT_DA: utoa(settings.divA, s, 10); break;
    case IT_DB: utoa(settings.divB, s, 10); break;
    case IT_MU: utoa(settings.mu, s, 10); break;
    case IT_ENGINE:
      if (full) strcpy_P(s, settings.engine == ENGINE_GRIDS ? PSTR("GRIDS") : PSTR("RANDOM"));
      else strcpy_P(s, settings.engine == ENGINE_GRIDS ? PSTR("GRDS") : PSTR("RAND"));
      break;
    case IT_RT: strcpy_P(s, settings.rotate ? PSTR("ON") : PSTR("OFF")); break;
    default: {
      uint8_t m = settings.mode[it - IT_OUT1];
      if (m == MODE_GATE) strcpy_P(s, PSTR("GATE"));
      else if (m == MODE_FLIPFLOP) strcpy_P(s, full ? PSTR("F-FLIP") : PSTR("FLIP"));
      else strcpy_P(s, PSTR("TRIG"));
    }
  }
}

// 12 stars, two per output (output n: stars n and n + 6), from starSeed: x 4..123 (4..71 next to
// the menu), y 14..53, radius 1..3. A star whose output fires bursts (filled, then a ring that
// grows for two frames); it stays a circle while its output is high (GATE, F-FLIP). The others
// are small points that twinkle now and then; in COSMIC DECAY they are dark (the old firmware
// showed them only when they twinkled, and not in COSMIC DECAY). mark = output whose stars get a
// crosshair (menu).
static __attribute__((noinline)) void drawStars(uint8_t ep, uint8_t out, uint8_t mark) {
  Adafruit_SSD1306 &d = hw.display;
  uint8_t w = configMode ? 72 - 4 : 124 - 4;
  uint16_t s = starSeed;
  for (uint8_t i = 0; i < 12; i++) {
    s = xs16(s);
    uint8_t x = 4 + (uint8_t)(((uint16_t)(uint8_t)s * w) >> 8);
    uint8_t y = 14 + (uint8_t)(((s >> 8) * 40) >> 8);
    s = xs16(s);
    uint8_t r = 1 + (uint8_t)(((uint16_t)(uint8_t)s * 3) >> 8);
    uint8_t ch = (i < 6) ? i : i - 6;
    uint8_t b = burst[ch];
    if (b == 0) {
      d.fillCircle(x, y, r, WHITE);
    } else {
      if (b < BURST_DONE) d.drawCircle(x, y, r + b, WHITE);
      if (out & (1 << ch)) {
        d.drawCircle(x, y, r, WHITE);
        if (r > 2) d.drawPixel(x, y, WHITE);
      } else if (b >= BURST_DONE && ep != COSMIC_DECAY) {  // (the decayed universe is dark)
        d.drawPixel(x, y, WHITE);
        if (uiRnd() < TWINKLE_CHANCE) {  // twinkle: a small sparkle
          d.drawPixel(x - 1, y, WHITE);
          d.drawPixel(x + 1, y, WHITE);
          d.drawPixel(x, y - 1, WHITE);
          d.drawPixel(x, y + 1, WHITE);
        }
      }
    }
    if (ch == mark) {  // crosshair
      uint8_t m = r + 3;
      d.drawFastHLine(x - m - 2, y, 3, WHITE);
      d.drawFastHLine(x + m, y, 3, WHITE);
      d.drawFastVLine(x, y - m - 2, 3, WHITE);
      d.drawFastVLine(x, y + m, 3, WHITE);
    }
  }
}

// Header: epoch (inverted for a second after it changed) and the life line below it: solid up to
// the clock since RST, dotted after, ticks where THE CLIFF and the QUASI-PEAK begin.
static __attribute__((noinline)) void drawHeader(uint8_t ep, uint16_t clocks) {
  Adafruit_SSD1306 &d = hw.display;
  if (flashFrames) {
    d.fillRect(0, 0, 128, 9, WHITE);
    d.setTextColor(BLACK);
  }
  d.setCursor(2, 1);
  d.print(F("EP:"));
  d.print(epochName(ep));
  d.setCursor(configMode ? 108 : 104, 1);
  if (configMode) {
    d.print(F("CFG"));
  } else {
    d.print(engineName(settings.engine));
  }
  d.setTextColor(WHITE);
  uint8_t pos = (uint32_t)clocks * 127 / DECAY_AT;
  d.drawFastHLine(0, 9, pos + 1, WHITE);
  for (uint8_t x = pos + 4 - (pos & 3); x < 128; x += 4) d.drawPixel(x, 9, WHITE);
  d.drawPixel((uint32_t)CLIFF_AT * 127 / DECAY_AT, 10, WHITE);
  d.drawPixel((uint32_t)PEAK_AT * 127 / DECAY_AT, 10, WHITE);
  d.drawFastVLine(pos, 10, 2, WHITE);  // where the universe is now
}

// Bar (numeric items) or option boxes (lists) at y.
static void drawGauge(uint8_t it, uint8_t x, uint8_t y, uint8_t w) {
  Adafruit_SSD1306 &d = hw.display;
  uint16_t v, lo, hi;
  switch (it) {
    case IT_TEMPO: v = settings.bpm; lo = MIN_BPM; hi = MAX_BPM; break;
    case IT_DA: v = settings.divA; lo = 1; hi = MAX_DIV; break;
    case IT_DB: v = settings.divB; lo = 1; hi = MAX_DIV; break;
    case IT_MU: v = settings.mu; lo = 0; hi = 100; break;
    default: {  // options: one box each, the current one filled
      uint8_t n = (it == IT_ENGINE || it == IT_RT) ? 2 : MODE_COUNT;
      uint8_t cur = (it == IT_ENGINE) ? settings.engine : (it == IT_RT) ? settings.rotate : settings.mode[it - IT_OUT1];
      for (uint8_t k = 0; k < n; k++) {
        if (k == cur) d.fillRect(x + k * 10, y - 1, 7, 5, WHITE);
        else d.drawRect(x + k * 10, y - 1, 7, 5, WHITE);
      }
      return;
    }
  }
  d.drawRect(x, y, w, 3, WHITE);
  d.fillRect(x, y, (uint8_t)((uint32_t)(v - lo) * w / (hi - lo)), 3, WHITE);
}

// Value popup: name, value (big when it fits), unit, bar. Over the starfield, beside the menu.
static __attribute__((noinline)) void drawPopup(uint8_t it, bool ext, uint32_t extBpm) {
  Adafruit_SSD1306 &d = hw.display;
  uint8_t x0 = configMode ? 2 : 14, w = configMode ? 72 : 100;
  d.fillRect(x0, 16, w, 36, BLACK);
  d.drawRect(x0, 16, w, 36, WHITE);
  d.setCursor(x0 + 4, 19);
  char v[8];
  bool extTempo = it == IT_TEMPO && ext && !configMode;
  if (extTempo) {
    d.print(F("EXT CLOCK"));
    if (extBpm) utoa(extBpm, v, 10);
    else strcpy_P(v, PSTR("---"));
  } else {
    switch (it) {
      case IT_TEMPO: d.print(F("TEMPO")); break;
      case IT_DA: d.print(F("DIVIDER A")); break;
      case IT_DB: d.print(F("DIVIDER B")); break;
      case IT_MU: d.print(settings.engine == ENGINE_GRIDS ? F("MU/DENSITY") : F("MUTATION")); break;
      case IT_ENGINE: d.print(F("OUTS 1-3")); break;
      case IT_RT: d.print(F("ROTATE")); break;
      default:
        d.print(F("OUT"));
        d.print((char)('1' + it - IT_OUT1));
        d.print(F(" MODE"));
    }
    itemValue(it, v, true);
  }
  uint8_t len = strlen(v);
  bool big = len * 12 <= w - 8 - (it <= IT_MU ? 24 : 0);
  d.setTextSize(big ? 2 : 1);
  d.setCursor(x0 + 4, big ? 29 : 33);
  d.print(v);
  d.setTextSize(1);
  if (it <= IT_MU) {  // unit
    d.setCursor(d.getCursorX() + 3, 36);
    d.print(it == IT_TEMPO ? F("BPM") : it == IT_MU ? F("%") : F("CLK"));
  }
  if (!extTempo) drawGauge(it, x0 + 4, 46, w - 8);
}

// A number (Print's own number printing needs a 33-byte buffer on the stack).
static __attribute__((noinline)) void printNum(uint32_t v) {
  char b[11];
  ultoa(v, b, 10);
  hw.display.print(b);
}

// Clock card (click on the starfield).
static __attribute__((noinline)) void drawInfo(bool ext, uint32_t bpm, uint16_t clocks) {
  Adafruit_SSD1306 &d = hw.display;
  d.fillRect(4, 16, 120, 36, BLACK);
  d.drawRect(4, 16, 120, 36, WHITE);
  d.setCursor(9, 20);
  d.print(ext ? F("EXT ") : F("INT "));
  if (bpm) {
    printNum(bpm);
  } else {
    d.print(F("---"));
  }
  d.print(F(" BPM"));
  d.setCursor(95, 20);
  d.print(engineName(settings.engine));
  d.setCursor(9, 30);
  d.print(F("CLOCK "));
  printNum(clocks);
  if (clocks >= DECAY_AT) d.print('+');
  d.setCursor(9, 40);
  d.print(F("MU "));
  printNum(settings.mu);
  d.print(F("  A/"));
  printNum(settings.divA);
  d.print(F(" B/"));
  printNum(settings.divB);
}

// "BIG BANG?" with the time left to say yes.
static void drawBangAsk() {
  Adafruit_SSD1306 &d = hw.display;
  d.fillRect(4, 16, 120, 36, BLACK);
  d.drawRect(4, 16, 120, 36, WHITE);
  d.setTextSize(2);
  d.setCursor(10, 20);
  d.print(F("BIG BANG?"));
  d.setTextSize(1);
  d.setCursor(10, 38);
  d.print(F("click = yes"));
  d.drawFastHLine(10, 48, (uint16_t)popupFrames * 108 / CONFIRM_FRAMES, WHITE);
}

// Rings from the centre: RST, BIG BANG, start screen.
static void drawBang(uint8_t cy) {
  Adafruit_SSD1306 &d = hw.display;
  uint8_t k = BANG_FRAMES - bangFrames;
  d.drawCircle(64, cy, 3 + k * 9, WHITE);
  if (k > 1) d.drawCircle(64, cy, k * 9 - 7, WHITE);
}

// Settings list on the right: inverted highlight (outlined, value inverted while editing),
// scroll bar, slides in and out.
static __attribute__((noinline)) void drawMenu(bool ext) {
  Adafruit_SSD1306 &d = hw.display;
  uint8_t px = panelX;
  d.fillRect(px, 10, 128 - px, 54, BLACK);
  d.drawFastVLine(px, 10, 54, WHITE);
  char s[8];
  for (uint8_t row = 0; row < MENU_ROWS; row++) {
    uint8_t it = scrollTop + row;
    uint8_t y = MENU_TOP + row * ROW_H + 1;
    itemLabel(it, s);
    d.setCursor(px + 3, y);
    d.print(s);
    if (it == IT_TEMPO && ext) {
      strcpy_P(s, PSTR("EXT"));
    } else {
      itemValue(it, s, false);
    }
    d.setCursor(px + 50 - 6 * strlen(s), y);
    d.print(s);
  }
  uint8_t hy = hiY;
  if (editing) {
    itemValue(focus, s, false);
    uint8_t vw = 6 * strlen(s);
    d.drawRect(px + 1, hy, 126 - px, ROW_H, WHITE);
    d.fillRect(px + 49 - vw, hy + 1, vw + 1, ROW_H - 2, INVERSE);
  } else {
    d.fillRect(px + 1, hy, 126 - px, ROW_H, INVERSE);
  }
  uint8_t th = 54 * MENU_ROWS / ITEM_COUNT;  // scroll bar
  d.drawFastVLine(127, 10 + 54 * scrollTop / ITEM_COUNT, th, WHITE);
}

static void drawIntro() {
  Adafruit_SSD1306 &d = hw.display;
  if (bangFrames) drawBang(28);
  d.fillRect(20, 14, 88, 18, BLACK);
  d.setTextSize(2);
  d.setCursor(22, 16);
  d.print(F("RedDots"));
  d.setTextSize(1);
  d.setCursor(43, 42);
  d.print(F("beta b1"));
  d.drawCircle(10, 22, 3, WHITE);
  d.drawPixel(10, 22, WHITE);
  d.drawCircle(117, 46, 2, WHITE);
  d.drawCircle(20, 52, 1, WHITE);
  d.drawPixel(108, 10, WHITE);
  d.drawPixel(6, 42, WHITE);
}

// One animation step per frame. fired = outputs that fired since the last frame.
static void uiFrame(uint8_t ep, uint8_t fired, uint16_t clocks) {
  for (uint8_t ch = 0; ch < 6; ch++) {
    if (fired & (1 << ch)) burst[ch] = 0;
    else if (burst[ch] < BURST_DONE) burst[ch]++;
  }
  if (bangFrames) bangFrames--;
  if (flashFrames) flashFrames--;
  if (clocks < shownClocks) bangFrames = BANG_FRAMES;  // RST or BIG BANG
  shownClocks = clocks;
  if (ep != shownEpoch) {
    shownEpoch = ep;
    flashFrames = FLASH_FRAMES;
  }
  if (popup != POP_NONE && !(editing && popup == focus) && popupFrames && !--popupFrames) popup = POP_NONE;
  if (configMode) {
    panelX = (panelX > PANEL_X + PANEL_STEP) ? panelX - PANEL_STEP : PANEL_X;
  } else if (panelX < 128) {
    panelX = (panelX < 128 - PANEL_STEP) ? panelX + PANEL_STEP : 128;
  }
  int8_t dy = (int8_t)(MENU_TOP + (focus - scrollTop) * ROW_H - hiY);  // the highlight glides
  if (dy) hiY += (dy > 1 || dy < -1) ? dy / 2 : dy;
}

// The whole screen. out = outputs high, hold = hold bar length (0..128 px).
static void drawCosmos(uint8_t ep, uint8_t out, uint16_t clocks, bool ext, uint32_t bpm, uint8_t hold) {
  Adafruit_SSD1306 &d = hw.display;
  d.clearDisplay();
  d.setTextSize(1);
  d.setTextColor(WHITE);
  d.setTextWrap(false);
  if (introOn) {
    drawIntro();
    return;
  }
  drawHeader(ep, clocks);
  uint8_t mark = (panelX < 128 && focus >= IT_OUT1 && focus < IT_OUT1 + 6) ? focus - IT_OUT1 : 0xFF;
  drawStars(ep, out, mark);
  uint8_t bit = 1;
  for (uint8_t ch = 0; ch < 6; ch++, bit <<= 1) {  // output monitor
    bool lit = (out & bit) || burst[ch] < 2;
    if (configMode) {
      if (lit) d.fillRect(2 + ch * 12, 60, 9, 3, WHITE);
      else d.drawRect(2 + ch * 12, 60, 9, 3, WHITE);
    } else {
      if (lit) d.fillRect(2 + ch * 21, 57, 18, 5, WHITE);
      else d.drawRect(2 + ch * 21, 57, 18, 5, WHITE);
    }
  }
  if (bangFrames) drawBang(34);
  if (panelX < 128) drawMenu(ext);
  if (popup == POP_INFO) {
    drawInfo(ext, bpm, clocks);
  } else if (popup == POP_BANG) {
    drawBangAsk();
  } else if (popup != POP_NONE) {
    drawPopup(popup, ext, bpm);
  }
  if (hold) d.drawFastHLine(0, 63, hold, INVERSE);  // hold: the menu opens / closes when it is full
}
// ---------- end of display ----------

// Draw the latest state and send it. False = not shown (the bus guard skipped it).
static bool drawScreen() {
  uint8_t ep, fired, out;
  uint16_t clocks;
  uint32_t p;
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    ep = cosmos.epoch;
    fired = firedMask;
    firedMask = 0;
    out = outMask;
    clocks = cosmos.clocks;
    p = extPeriodUs;
  }
  bool ext = extClock;
  uint32_t bpm = settings.bpm;
  if (ext) bpm = p ? (15000000UL + p / 2) / p : 0;  // BPM with the clock as 16ths (4 PPQN)
  uint8_t hold = 0;
  if (hw.eb.isPressed() && !pressState) {
    uint32_t t = hw.eb.currentDuration();
    if (t >= HOLD_BAR_MS) hold = (t >= LONG_PRESS_MS) ? 128 : (uint8_t)(t * 128 / LONG_PRESS_MS);
  }
  uiFrame(ep, fired, clocks);
  drawCosmos(ep, out, clocks, ext, bpm, hold);
  return i2cGuardShow(hw.display);
}

void setup() {
#ifdef ENCODER_REVERSED
  hw.config.ReverseEncoder = true;
#endif
  // hw.config.RotatePanel stays false: RedDots sets the pins and the display rotation itself (RT).

  loadSettings();
  uint32_t seed = chipRandomSeed();
  uint16_t s = (uint16_t)seed ^ (uint16_t)(seed >> 16);
  cosmos.rng = s ? s : 0xACE1;
  uiRng = cosmos.rng ^ 0x5A5A;
  if (!uiRng) uiRng = 0x1D2B;
  rewind(cosmos);
  newStars();

  i2cGuardBegin();  // a stuck display bus can no longer freeze the module
  hw.Init();

  // Outputs and LEDs as outputs (FastGPIO, the normal pin table: see writeOutputs()).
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

  // libmodulove's encoder (D2/D3, switch D12); RedDots creates no second one on the same pins.
  hw.eb.setDebounceInterval(5);
  hw.eb.setMultiClickInterval(DCLICK_MS);
  hw.eb.setLongClickDuration(LONG_PRESS_MS);
  hw.eb.setIdleTimeout(IDLE_MS);
  hw.eb.setEncoderHandler(onTurn);
  hw.eb.setEncoderPressedHandler(onPressTurn);
  hw.eb.setEncoderReleasedHandler(onTurnReleased);
  hw.eb.setPressedHandler(onPressed);
  hw.eb.setClickHandler(onClick);
  hw.eb.setLongPressHandler(onLongPress);
  hw.eb.setIdleHandler(onIdle);

  applySettings();  // also the display rotation (RT)
  startClock();     // clock, reset and the internal clock run from here on (also on the start screen)
  introUntil = millis() + INTRO_MS;
  bangFrames = BANG_FRAMES;  // the start screen opens with a big bang
}

void loop() {
  static bool shownExt = false;
  static uint32_t lastDrawMs;

  hw.eb.update();

  uint32_t now = millis();
  if (introOn && (int32_t)(now - introUntil) >= 0) {  // start screen over: the starfield
    introOn = false;
    redraw = true;
  }
  bool ext = extClock;
  if (ext != shownExt && !introOn) {  // clock patched in or gone: show the tempo for a moment
    shownExt = ext;
    if (!configMode && popup == POP_NONE) openPopup(IT_TEMPO);
  }
  // Save when no trigger or gate is high (the LGT8F's ~46 ms stall would make it longer), at the
  // latest 2 s later.
  if (settingsDirty && now - settingsChangedAt >= SAVE_DELAY_MS
      && (!(TIMSK2 & _BV(OCIE2A)) || now - settingsChangedAt >= SAVE_DELAY_MS + 2000)) {
    saveSettings();
  }

  // Stars twinkle and animations run, so the screen is drawn at a steady rate (and at once after
  // an encoder action). A frame the bus guard skipped is simply followed by the next one.
  if (redraw || now - lastDrawMs >= FRAME_MS) {
    redraw = false;
    lastDrawMs = now;
    drawScreen();
  }
}
