#include "LGT8F_Compat.h"  // Nano + LGT8F328P from one .hex (chip setup, EEPROM) - must be the first include
#include "ModuleSetup.h"  // encoder direction and panel orientation, saved for the whole module
#include "src/libmodulove/arythmatik.h"
#include <avr/pgmspace.h>
#include <util/atomic.h>
#include <FastGPIO.h>

/*
 * Quantum Sequencer - clock divider / sequencer with negative time and time dilation (beta b2).
 *
 * 6 channels x 32 steps with physics-flavored chaos plus a rock-solid divider layer, so it can
 * actually drive a patch:
 *
 *   - Quantum Tunneling: chance to step 1-3 steps backward instead of forward (FREE channels)
 *   - Mutation:          chance for each step of the FREE channels to flip on RST COLLAPSE
 *   - Time Dilation:     RST DILATE loads max temporal mass; the clock then divides by 8, 7, 6,
 *                        ... back to 1 over the next 8 steps
 *
 *   Per channel:
 *     - Mode:   TRIG (20 ms trigger) / GATE (high for the whole step) / FLIP (flip-flop)
 *     - Lock:   LOCK = immune to mutation AND tunneling (use as clock anchor)
 *               FREE = full quantum behavior on this channel
 *     - Preset: loads /2, /4, /8, /16, /32, E3/8 or RAND into the channel ("-" keeps the pattern)
 *
 * IO mapping:
 *   CLK in  -> advance one step (or 1/N step while temporal mass is engaged)
 *   RST in  -> COLLAPSE: reset to step 0, mutate FREE channels, fire step 0. A CLK edge up to
 *                        5 ms after the reset is that same step 0, so reset + clock together =
 *                        step 0 and the next clock = step 1.
 *              DILATE:   load max temporal mass (no reset)
 *   OUT1..6 -> per-channel trigger / gate / flip-flop; the channel LEDs follow the outputs.
 *   The CLK LED mirrors CLK in.
 *
 * Timing: the outputs switch in interrupts. A CLK edge (pin-change interrupt) counts the time
 * dilation, decides tunneling (one number from a 16-bit xorshift) and sets the outputs of the new
 * step right there; an RST edge collapses or loads the temporal mass right there; Timer2 ends the
 * 20 ms triggers. The mutation flips come from masks the main loop draws ahead of time: an RST
 * that comes before the loop has drawn new ones (RSTs a few ms apart) resets without mutation.
 * The display and the encoder only run in the main loop: they can't delay or stretch an output.
 *
 * Default patch (first start):
 *   CH1 = /4  locked TRIG   (kick on quarters)
 *   CH2 = /2  locked TRIG   (hat on 8ths)
 *   CH3 = /16 locked TRIG   (bar pulse / chord change)
 *   CH4 = RND unlocked GATE
 *   CH5 = RND unlocked FLIP
 *   CH6 = RND unlocked FLIP
 *
 * Display: the performance view (header T/M/S, the wave, the 6 x 32 grid with a playhead frame
 * per channel; tunneling, collapse and dilation show up as they happen) and the menu: 7 pages of
 * 3 parameters (GLOBAL: Tunnel, Mutate, RST; CH1..CH6: Mode, Lock, Preset), the page as a header.
 *
 * Encoder (one model everywhere):
 *   turn            performance view: open the menu. Menu: move the highlight (all 21
 *                   parameters in a row). Edit: change the value (Tunnel/Mutate in 5 % steps,
 *                   10-15 % when turned fast).
 *   press + turn    menu: previous / next page (same row). Edit: Tunnel/Mutate in 25 % steps.
 *   click           performance view: open the menu. Menu: edit the highlighted parameter
 *                   (a box with the value and a bar). Edit: done.
 *   double click    the RST action now (COLLAPSE or DILATE, as set by RST).
 *   hold 0.8 s      undo the last pattern change by hand (a collapse by double click, the presets
 *                   loaded in one edit); hold again = redo.
 *   hold 0.3 s      shows what press + turn, hold and double click do (with the hold's progress).
 *   no action 5 s   back to the performance view.
 *   Changing a channel's mode sets its output low; the next step plays the new mode.
 *
 * Settings and the six patterns (as they are at that moment) are saved 3 s after the last change.
 */

// Configuration flags
//#define ENCODER_REVERSED
//#define ROTATE_PANEL
// Both flags only give the start values until a module setup is saved (ModuleSetup.h: hold the
// button while switching on).

// The CI builds the reversed .hex with -DENCODER_REVERSED (REVERSE_ENCODER is accepted too).
#if defined(REVERSE_ENCODER) && !defined(ENCODER_REVERSED)
#define ENCODER_REVERSED
#endif

// Physical pins of the panel the normal way up. An upside-down panel (module setup) is handled in
// writeOutputs() and onInputChange(): OUT1-3 / LED1-3 <-> OUT4-6 / LED4-6, CLK <-> RST.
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

Arythmatik hw;

// Timer2 = trigger length: a CTC tick of 0.5 ms that runs while a trigger is high (as in Fungi).
// Each output counts TRIG_TICKS ticks; the tick starts in phase with the step when no trigger was
// high, so a trigger lasts 20 ms (19.5-20 ms when another trigger was still high).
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

// ---------- constants, types and state (the PC test compiles this part too) ----------
#define FW_NAME "Quantum Sequencer"
#define FW_VERSION "beta b2"

#define NUM_STEPS 32
#define NUM_CHANNELS 6
#define NUM_GLOBAL_PARAMS 3                                // 0..2
#define MAX_PARAMS (NUM_GLOBAL_PARAMS + NUM_CHANNELS * 3)  // 3 + 18 = 21
#define PAGE_COUNT 7                                       // GLOBAL, CH1..CH6: 3 parameters each
#define MAX_MASS 8                 // RST DILATE: the clock divides by 8, 7, ... 1
#define TRIG_TICKS 40              // Timer2 ticks of 0.5 ms = the original 20 ms trigger
#define RESET_WINDOW_US 5000UL     // a CLK edge this soon after RST COLLAPSE is its step 0
#define SAVE_DELAY_MS 3000         // an EEPROM write stalls an LGT8F ~46 ms: save once, later
#define FRAME_MS 50                // the display is drawn at least every 50 ms (the wave moves)
#define WAVE_REF_MS 70             // the original drew a frame about every 70 ms: wave speed per 70 ms

// Encoder timing.
#define LONG_PRESS_MS 800          // hold: undo / redo
#define DOUBLE_CLICK_MS 250        // two clicks within 250 ms = double click (the RST action)
#define IDLE_MS 5000               // no encoder action for 5 s: back to the performance view
#define FAST_TURN_MS 90            // detents closer than this: Tunnel/Mutate in bigger steps

// Animation clock: the *_T counters count down in 10 ms ticks (main loop, see fxTick()).
#define FX_MS 10
#define INTRO_T 150                // start screen 1.5 s
#define TOAST_T 130                // message box 1.3 s
#define SLIDE_T 12                 // page change: the new page slides in (120 ms)
#define GLIDE_T 8                  // the highlight glides to the next row (80 ms)
#define POPUP_T 8                  // the edit box opens (80 ms)
#define TUNNEL_T 30                // a tunneling jump is shown 300 ms
#define COLLAPSE_T 40              // a collapse is shown 400 ms ...
#define FLASH_T 8                  // ... the FREE rows flash during its first 80 ms
#define PRESS_HINT_T 30            // button held 300 ms (no turn): the hint box

// Menu layout.
#define LIST_Y 10                  // the 3 rows of a page: y 10, 19, 28
#define ROW_H 9
#define HINT_Y 40                  // what turning and clicking do
#define POPUP_TOP 10               // the edit box: y 10..38
#define POPUP_BOTTOM 38

// Channel config byte: mode in bits 0-1, LOCK in bit 2, preset in bits 4-6.
#define CFG_MODE 0x03
#define CFG_LOCK 0x04
#define CFG_PRESET_SHIFT 4
#define CFG_PRESET 0x70
#define CFG_UNUSED 0x88

// Types first: the Arduino IDE puts its generated prototypes above the first function.
enum : uint8_t { TRIG, GATE, FLIPFLOP, MODE_COUNT };
enum : uint8_t { COLLAPSE, DILATE };
enum : uint8_t {
  PRESET_NONE,      // no-op slot: keeps the pattern
  PRESET_DIV2,
  PRESET_DIV4,
  PRESET_DIV8,
  PRESET_DIV16,
  PRESET_DIV32,
  PRESET_EUC_3_8,   // 3 hits evenly in 8 steps, hit on step 1: x.x..x..
  PRESET_RANDOM,
  PRESET_COUNT
};
enum : uint8_t { UI_PERFORM, UI_MENU, UI_EDIT };
enum : uint8_t { TOAST_NONE, TOAST_COLLAPSE, TOAST_DILATE, TOAST_UNDO, TOAST_REDO, TOAST_NO_UNDO, TOAST_LOADED };

#define CH_CFG(mode, lock, preset) ((mode) | ((lock) ? CFG_LOCK : 0) | ((preset) << CFG_PRESET_SHIFT))

struct QuantumConfig {
  uint8_t tunnel;            // tunneling chance, 0..100 % in steps of 5
  uint8_t mutate;            // mutation chance per step, 0..100 % in steps of 5
  uint8_t rstMode;           // COLLAPSE / DILATE
  uint8_t ch[NUM_CHANNELS];  // CH_CFG(mode, lock, preset)
};

// Saved in EEPROM as one block (EEPROM.put = one page swap on the LGT8F).
struct QuantumSave {
  char magic[4];  // "QSQ1"
  QuantumConfig cfg;
  uint32_t seq[NUM_CHANNELS];
};

// Settings (main loop writes, the interrupts read).
volatile QuantumConfig cfg = {
  15, 20, COLLAPSE,
  { CH_CFG(TRIG, true, PRESET_DIV4), CH_CFG(TRIG, true, PRESET_DIV2), CH_CFG(TRIG, true, PRESET_DIV16),
    CH_CFG(GATE, false, PRESET_RANDOM), CH_CFG(FLIPFLOP, false, PRESET_RANDOM),
    CH_CFG(FLIPFLOP, false, PRESET_RANDOM) }
};

// Shared between the interrupts and the main loop.
volatile uint32_t seq[NUM_CHANNELS];      // the patterns, bit s = step s
volatile uint32_t mutMask[NUM_CHANNELS];  // the next mutation's flips (drawn ahead by the loop)
volatile bool mutReady = false;           // mutMask is drawn and not used yet
volatile uint8_t freeStep = 0;            // FREE channels follow this (subject to tunneling)
volatile uint8_t monoStep = 0;            // LOCKED channels follow this (always +1, no tunneling)
volatile uint8_t temporalMass = 0;        // > 0: clock edges per step (time dilation)
volatile uint8_t outBits = 0;             // output levels, bit 0 = OUT1 (FLIP: the flip-flop)
volatile uint8_t trigMask = 0;            // TRIG outputs high right now (Timer2 ends them)
volatile uint8_t stepCount = 0;           // +1 per step played (the display redraws)
volatile uint8_t tunnelCount = 0;         // +1 per tunneling jump (the display shows it) ...
volatile uint8_t tunnelFrom, tunnelTo;    // ... the last one
volatile uint8_t collapseCount = 0;       // +1 per COLLAPSE (the display shows it)
volatile bool resetWindow = false;        // the next CLK edge may still belong to the last RST
volatile uint32_t resetUs;                // last RST COLLAPSE

// Interrupt-only state (the PCINT and Timer2 interrupts never interrupt each other).
uint8_t trigTicks[NUM_CHANNELS];  // Timer2 ticks until each output's trigger ends
uint8_t divCount = 0;             // clock edges counted toward the next dilated step
uint16_t isrRng = 0xACE1;         // tunneling random numbers

// Main loop only.
uint32_t loopRng = 0x2545F491UL;  // patterns, mutation masks, the wave's noise
uint8_t maskAmount = 0xFF;        // the mutation amount mutMask was drawn with
bool settingsDirty = false;
uint32_t settingsChangedAt;
uint8_t uiMode = UI_PERFORM;
uint8_t selectedParam = 0;        // 0..20: page = / 3, row = % 3
uint8_t introT = INTRO_T;         // animation counters (10 ms ticks)
uint8_t toastT = 0, slideT = 0, glideT = 0, popupT = 0, tunnelT = 0, collapseT = 0;
uint8_t pressT = 0;               // how long the button is held (counts up, stops at 255)
uint8_t toastId = TOAST_NONE;
int8_t slideDir = 1;              // the new page comes from the right (+1) or the left (-1)
uint8_t glideFrom = 0;            // the row the highlight glides from
uint8_t seenTunnels = 0, seenCollapses = 0;
bool buttonDown = false;
bool pressUsed = false;           // this press turned or held: no hint box
bool undoValid = false, undoIsRedo = false;
bool presetLoaded = false;        // a preset was loaded in this edit (undo snapshot taken)
bool redraw = true;
uint16_t lastTurnMs;
uint16_t wavePhase = 0;           // 65536 = 2 pi
uint32_t fxMs;
uint32_t undoSeq[NUM_CHANNELS];   // the patterns before the last change by hand

static const char PRESET_LABEL[PRESET_COUNT][5] PROGMEM = {
  "-", "/2", "/4", "/8", "/16", "/32", "E3/8", "RAND"
};
static const char MODE_LABEL[MODE_COUNT][5] PROGMEM = { "TRIG", "GATE", "FLIP" };
static const char LOCK_LABEL[2][5] PROGMEM = { "LOCK", "FREE" };
static const char RST_LABEL[2][9] PROGMEM = { "COLLAPSE", "DILATE" };
static const char ITEM_LABEL[2][3][7] PROGMEM = { { "Tunnel", "Mutate", "RST" }, { "Mode", "Lock", "Preset" } };
// 64 * sin(i * pi / 128), i = 0..64: a quarter of the wave, 256 steps per period.
static const int8_t SINE_Q[65] PROGMEM = {
  0, 2, 3, 5, 6, 8, 9, 11, 12, 14, 16, 17, 19, 20, 22, 23, 24, 26, 27, 29, 30, 32,
  33, 34, 36, 37, 38, 39, 41, 42, 43, 44, 45, 46, 47, 48, 49, 50, 51, 52, 53, 54,
  55, 56, 56, 57, 58, 59, 59, 60, 60, 61, 61, 62, 62, 62, 63, 63, 63, 64, 64, 64,
  64, 64, 64
};
// ---------- end of constants, types and state ----------

// ---------- outputs (interrupt side) ----------

uint8_t ms;  // module setup: MS_ENC, MS_PANEL (ModuleSetup.h); set once in setup()

// Six outputs and their LEDs, bit 0 = OUT1. FastGPIO writes are single sbi/cbi instructions:
// fast, and safe next to the main loop. Upside-down panel: OUT1-3 <-> OUT4-6 with their LEDs.
static inline void writeOutputs(uint8_t g) {
  if (ms & MS_PANEL) g = ((g & 0x07) << 3) | ((g >> 3) & 0x07);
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

// ---------- core: steps, tunneling, dilation, mutation, patterns (the PC test compiles this part too) ----------

// 16-bit xorshift for the interrupt side: a few shifts, no multiply. Never 0.
static uint16_t isrRandom() {
  uint16_t x = isrRng;
  x ^= x << 7;
  x ^= x >> 9;
  x ^= x << 8;
  isrRng = x;
  return x;
}

// xorshift32 for the main loop. Never 0.
static uint32_t random32() {
  uint32_t x = loopRng;
  x ^= x << 13;
  x ^= x >> 17;
  x ^= x << 5;
  loopRng = x;
  return x;
}

// A random byte -> 0..99, as random(100) (one 8 x 8 bit multiply).
static inline uint8_t percentOf(uint8_t r) {
  return ((uint16_t)r * 100) >> 8;
}

// Fire all channels for the current step counters (fireChannels() of the original). Interrupts
// off (PCINT interrupt, or the main loop at start-up / RST by double click).
static void playStep() {
  uint8_t mono = monoStep, fr = freeStep;
  uint8_t monoByte = mono >> 3, freeByte = fr >> 3;
  uint8_t monoBit = 1 << (mono & 7), freeBit = 1 << (fr & 7);
  uint8_t out = outBits, trig = 0;
  uint8_t bit = 1;
  for (uint8_t c = 0; c < NUM_CHANNELS; c++, bit <<= 1) {
    uint8_t cf = cfg.ch[c];
    const volatile uint8_t *pat = (const volatile uint8_t *)&seq[c];  // little endian: byte = 8 steps
    bool hit = (cf & CFG_LOCK) ? (pat[monoByte] & monoBit) : (pat[freeByte] & freeBit);
    uint8_t mode = cf & CFG_MODE;
    if (hit) {
      if (mode == TRIG) {
        out |= bit;
        trig |= bit;
        trigTicks[c] = TRIG_TICKS;  // a trigger that is still high stays high, 20 ms from now
      } else if (mode == GATE) {
        out |= bit;
      } else {
        out ^= bit;  // FLIPFLOP
      }
    } else if (mode == GATE) {
      out &= ~bit;
    }
  }
  outBits = out;
  writeOutputs(out);
  if (trig) {
    uint8_t was = trigMask;
    trigMask = was | trig;
    if (!was) {  // the 0.5 ms tick starts in phase with this step
      TCNT2 = 0;
      TIFR2 = _BV(OCF2A);
      TIMSK2 = _BV(OCIE2A);
    }
  }
  stepCount++;
}

// Timer2 tick (0.5 ms): ends the 20 ms triggers. The tick stops when no trigger is left.
static inline void triggerTick() {
  uint8_t m = trigMask, ended = 0;
  uint8_t bit = 1;
  for (uint8_t c = 0; c < NUM_CHANNELS; c++, bit <<= 1) {
    if (!(m & bit)) continue;
    if (trigTicks[c] && --trigTicks[c]) continue;
    ended |= bit;
  }
  if (ended) {
    m &= ~ended;
    trigMask = m;
    uint8_t o = outBits & ~ended;
    outBits = o;
    writeOutputs(o);
  }
  if (!m) TIMSK2 = 0;
}

// One step: LOCKED channels +1; FREE channels +1, or 1-3 steps back with the tunneling chance.
static void advanceTime() {
  monoStep = (monoStep + 1) & (NUM_STEPS - 1);
  uint16_t r = isrRandom();
  uint8_t fr = freeStep;
  if (percentOf(r >> 8) < cfg.tunnel) {
    uint8_t to = (fr - 1 - (((uint16_t)(uint8_t)r * 3) >> 8)) & (NUM_STEPS - 1);  // as random(1, 4)
    tunnelFrom = fr;
    tunnelTo = to;
    tunnelCount++;
    fr = to;
  } else {
    fr = (fr + 1) & (NUM_STEPS - 1);
  }
  freeStep = fr;
  playStep();
}

// CLK rising edge, with time dilation.
static void onClock() {
  if (resetWindow) {
    resetWindow = false;
    if (micros() - resetUs < RESET_WINDOW_US) return;  // reset + clock together: this edge is step 0
  }
  uint8_t m = temporalMass;
  if (m) {
    if (++divCount < m) return;
    divCount = 0;
    temporalMass = m - 1;
  }
  advanceTime();
}

// RST rising edge (or a double click). Interrupts off.
static void onReset() {
  if (cfg.rstMode == DILATE) {
    temporalMass = MAX_MASS;
    divCount = 0;
    return;
  }
  // COLLAPSE: step 0, mutate the FREE channels, fire step 0 (no advance).
  freeStep = 0;
  monoStep = 0;
  if (mutReady) {
    for (uint8_t c = 0; c < NUM_CHANNELS; c++) {
      if (!(cfg.ch[c] & CFG_LOCK)) seq[c] ^= mutMask[c];
    }
    mutReady = false;  // the loop draws the next flips
  }
  playStep();
  collapseCount++;
  resetUs = micros();
  resetWindow = true;
}

// Steps 0, n, 2n, ... (/n).
static uint32_t dividerPattern(uint8_t n) {
  uint32_t p = 0;
  for (int8_t s = NUM_STEPS - 1; s >= 0; s--) p = (p << 1) | ((s % n) == 0);
  return p;
}

// Euclidean rhythm E(k, n): hit i of k on step floor(i * n / k) of n (evenly spread, the first
// hit on step 1, the same placement as ARYTHMATIK_Euclid), repeated over the 32 steps.
static uint32_t euclidPattern(uint8_t k, uint8_t n) {
  if (!k || k > n || n > NUM_STEPS) return 0;
  uint32_t one = 0;
  for (uint8_t i = 0; i < k; i++) one |= 1UL << ((uint16_t)i * n / k);
  uint32_t p = 0;
  for (int8_t s = NUM_STEPS - 1; s >= 0; s--) p = (p << 1) | ((one >> (s % n)) & 1);
  return p;
}

// Load a preset into a channel (PRESET_NONE keeps the pattern). Main loop.
static void applyPreset(uint8_t c, uint8_t p) {
  uint32_t v;
  switch (p) {
    case PRESET_DIV2: v = dividerPattern(2); break;
    case PRESET_DIV4: v = dividerPattern(4); break;
    case PRESET_DIV8: v = dividerPattern(8); break;
    case PRESET_DIV16: v = dividerPattern(16); break;
    case PRESET_DIV32: v = dividerPattern(32); break;
    case PRESET_EUC_3_8: v = euclidPattern(3, 8); break;
    case PRESET_RANDOM: v = random32(); break;  // every step 50 %
    default: return;
  }
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    seq[c] = v;
  }
}

// Draws the flips of the next RST COLLAPSE ahead of time: every step of every channel flips
// with the mutation chance (the RST applies them to the channels that are FREE at that moment).
// Main loop; again after each COLLAPSE and when the amount changes.
static void prepareMutation() {
  uint8_t amount = cfg.mutate;
  if (mutReady && amount == maskAmount) return;
  mutReady = false;  // (the RST interrupt only reads mutMask while mutReady is set)
  for (uint8_t c = 0; c < NUM_CHANNELS; c++) {
    uint32_t m = 0;
    if (amount) {
      for (uint8_t s = 0; s < NUM_STEPS; s += 4) {
        uint32_t r = random32();
        for (uint8_t j = 0; j < 4; j++, r >>= 8) {
          m >>= 1;
          if (percentOf(r) < amount) m |= 0x80000000UL;
        }
      }
    }
    mutMask[c] = m;
  }
  maskAmount = amount;
  mutReady = true;
}
// ---------- end of core ----------

// ---------- ui: what the encoder does, animation clock (the PC test runs this part too) ----------

static void settingsChanged() {
  settingsDirty = true;
  settingsChangedAt = millis();
}

static void showToast(uint8_t id) {
  toastId = id;
  toastT = TOAST_T;
}

// Any encoder action ends the start screen and redraws.
static void touchUi() {
  introT = 0;
  redraw = true;
}

static uint8_t stepPercent(uint8_t v, int16_t inc) {
  int16_t n = (int16_t)v + inc * 5;
  return constrain(n, 0, 100);
}

static uint8_t wrapAdd(uint8_t v, int16_t inc, uint8_t count) {
  int16_t n = ((int16_t)v + inc) % count;
  return (n < 0) ? n + count : n;
}

// New mode for a channel: its output goes low, the next step plays the new mode.
static void setMode(uint8_t c, uint8_t mode) {
  uint8_t bit = 1 << c;
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    cfg.ch[c] = (cfg.ch[c] & ~CFG_MODE) | mode;
    trigMask &= ~bit;
    uint8_t o = outBits & ~bit;
    outBits = o;
    writeOutputs(o);
  }
}

// The patterns as they are now, for undo.
static void saveUndo() {
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    for (uint8_t c = 0; c < NUM_CHANNELS; c++) undoSeq[c] = seq[c];
  }
  undoValid = true;
  undoIsRedo = false;
}

// Hold: swap the patterns with the undo copy (undo, and again = redo).
static void undoPatterns() {
  if (!undoValid) {
    showToast(TOAST_NO_UNDO);
    return;
  }
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    for (uint8_t c = 0; c < NUM_CHANNELS; c++) {
      uint32_t p = seq[c];
      seq[c] = undoSeq[c];
      undoSeq[c] = p;
    }
  }
  undoIsRedo = !undoIsRedo;
  showToast(undoIsRedo ? TOAST_UNDO : TOAST_REDO);
  settingsChanged();
}

// Turn in the edit box: mul = 1 normally, 2-3 when turned fast, 5 with press + turn.
static void editParam(int16_t inc, uint8_t mul) {
  uint8_t sel = selectedParam;
  if (sel == 0) {
    cfg.tunnel = stepPercent(cfg.tunnel, inc * mul);
    return;
  }
  if (sel == 1) {
    cfg.mutate = stepPercent(cfg.mutate, inc * mul);  // the loop draws new mutation masks
    return;
  }
  if (sel == 2) {
    cfg.rstMode = (cfg.rstMode == COLLAPSE) ? DILATE : COLLAPSE;
    return;
  }
  // Channel sub-params: 3 entries per channel (mode, lock, preset).
  uint8_t idx = sel - NUM_GLOBAL_PARAMS;
  uint8_t c = idx / 3;
  uint8_t sub = idx % 3;
  uint8_t cf = cfg.ch[c];
  if (sub == 0) {
    setMode(c, wrapAdd(cf & CFG_MODE, inc, MODE_COUNT));
  } else if (sub == 1) {
    cfg.ch[c] = cf ^ CFG_LOCK;
  } else {
    if (!presetLoaded) {  // the first preset of this edit: the patterns before it can come back
      saveUndo();
      presetLoaded = true;
    }
    uint8_t p = wrapAdd((cf & CFG_PRESET) >> CFG_PRESET_SHIFT, inc, PRESET_COUNT);
    cfg.ch[c] = (cf & ~CFG_PRESET) | (p << CFG_PRESET_SHIFT);
    applyPreset(c, p);
  }
}

static void openMenu() {
  uiMode = UI_MENU;
  slideT = SLIDE_T;
  slideDir = 1;
  glideT = 0;
}

static void leaveEdit() {
  uiMode = UI_MENU;
  if (presetLoaded) showToast(TOAST_LOADED);
  presetLoaded = false;
}

// Double click: the RST action now (a COLLAPSE can be undone).
static void manualReset() {
  bool collapse = cfg.rstMode == COLLAPSE;
  if (collapse) saveUndo();
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    onReset();
  }
  showToast(collapse ? TOAST_COLLAPSE : TOAST_DILATE);
}

// Turn (pressed = press + turn); inc > 0 = clockwise.
static void uiTurn(int16_t inc, bool pressed) {
  if (inc == 0) return;
  uint16_t now = millis();
  uint16_t dt = now - lastTurnMs;
  lastTurnMs = now;
  touchUi();
  if (pressed) pressUsed = true;
  if (uiMode == UI_PERFORM) {  // the first detent only opens the menu
    openMenu();
    return;
  }
  if (uiMode == UI_MENU) {
    uint8_t oldPage = selectedParam / 3, oldRow = selectedParam % 3;
    uint8_t sel = pressed ? wrapAdd(oldPage, inc, PAGE_COUNT) * 3 + oldRow : wrapAdd(selectedParam, inc, MAX_PARAMS);
    if (sel / 3 != oldPage) {
      slideT = SLIDE_T;
      slideDir = (inc > 0) ? 1 : -1;
      glideT = 0;
    } else {
      glideFrom = oldRow;
      glideT = GLIDE_T;
    }
    selectedParam = sel;
    return;
  }
  uint8_t mul = pressed ? 5 : (dt < FAST_TURN_MS / 2) ? 3 : (dt < FAST_TURN_MS) ? 2 : 1;
  editParam(inc, mul);
  settingsChanged();
}

static void uiClick() {
  touchUi();
  if (uiMode == UI_PERFORM) {
    openMenu();
  } else if (uiMode == UI_MENU) {
    uiMode = UI_EDIT;
    popupT = POPUP_T;
    presetLoaded = false;
  } else {
    leaveEdit();
  }
}

static void uiDoubleClick() {
  touchUi();
  manualReset();
}

static void uiLongPress() {
  touchUi();
  pressUsed = true;
  undoPatterns();
}

static void uiPressed() {
  touchUi();
  buttonDown = true;
  pressUsed = false;
  pressT = 0;
}

static void uiReleased() {
  buttonDown = false;
  redraw = true;
}

// No encoder action for IDLE_MS: back to the performance view.
static void uiIdle() {
  if (uiMode == UI_EDIT) leaveEdit();
  if (uiMode != UI_PERFORM) {
    uiMode = UI_PERFORM;
    redraw = true;
  }
}

static inline bool pressHintOn() {
  return buttonDown && !pressUsed && pressT >= PRESS_HINT_T && !introT;
}

static inline void countDown(uint8_t &t, uint8_t d) {
  t = (t > d) ? t - d : 0;
}

// Animation clock: counts the *_T counters down, moves the wave. Main loop.
static void fxTick(uint32_t now) {
  uint32_t e = (now - fxMs) / FX_MS;
  if (!e) return;
  fxMs += e * FX_MS;
  if (e > 255) e = 255;
  uint8_t d = e;
  // The original: phase += 0.05 + 0.005 * tunnel rad per frame (522 + 52 * tunnel here).
  wavePhase += (uint16_t)((522UL + 52UL * cfg.tunnel) * (d > 25 ? 25 : d) * FX_MS / WAVE_REF_MS);
  countDown(introT, d);
  countDown(toastT, d);
  countDown(slideT, d);
  countDown(glideT, d);
  countDown(popupT, d);
  countDown(tunnelT, d);
  countDown(collapseT, d);
  if (buttonDown) pressT = (pressT > 255 - d) ? 255 : pressT + d;
}

// Quantum events from the interrupts: show them.
static void pollEvents() {
  uint8_t t = tunnelCount;
  if (t != seenTunnels) {
    seenTunnels = t;
    tunnelT = TUNNEL_T;
  }
  uint8_t c = collapseCount;
  if (c != seenCollapses) {
    seenCollapses = c;
    collapseT = COLLAPSE_T;
  }
}

static bool animating() {
  return slideT || glideT || popupT || tunnelT || collapseT || toastT || pressHintOn();
}
// ---------- end of ui ----------

// ---------- interrupts and timers ----------

uint8_t pinsPrev;  // PINB at the last pin change (PCINT interrupt only)

// libmodulove's ISR(PCINT0_vect) calls this on every pin change of CLK or RST.
void onInputChange() {
  uint8_t pins = PINB;
  uint8_t rose = pins & ~pinsPrev;
  uint8_t changed = pins ^ pinsPrev;
  pinsPrev = pins;
  uint8_t clkBit = (ms & MS_PANEL) ? _BV(3) : _BV(5);  // CLK in D13 = PB5 (turned panel: D11 = PB3)
  uint8_t rstBit = (ms & MS_PANEL) ? _BV(5) : _BV(3);
  if (changed & clkBit) PinClkLed::setOutputValue(pins & clkBit);  // CLK LED mirrors CLK in
  if (rose & rstBit) onReset();  // reset first: a clock edge in the same interrupt is its step 0
  if (rose & clkBit) onClock();
}

// Timer2: the end of the 20 ms triggers.
ISR(TIMER2_COMPA_vect) {
  triggerTick();
}

// Timer2 (trigger ends) and the CLK/RST handler.
static void startClock() {
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    TIMSK2 = 0;  // Timer2: CTC tick, its interrupt is on only while a trigger is high
    TCCR2A = _BV(WGM21);
    TCCR2B = T2_CS_BITS;
    OCR2A = T2_OCR;
    TCNT2 = 0;
    pinsPrev = PINB;
    hw.AttachClockHandler(onInputChange);  // libmodulove calls it on every CLK/RST pin change
  }
}

// ---------- settings ----------
// noinline: its block on the stack only while it runs (not under the display drawing in loop()).
static bool __attribute__((noinline)) loadSettings() {
  QuantumSave s;
  EEPROM.get(0, s);
  if (s.magic[0] != 'Q' || s.magic[1] != 'S' || s.magic[2] != 'Q' || s.magic[3] != '1') return false;
  if (s.cfg.tunnel <= 100 && s.cfg.tunnel % 5 == 0) cfg.tunnel = s.cfg.tunnel;
  if (s.cfg.mutate <= 100 && s.cfg.mutate % 5 == 0) cfg.mutate = s.cfg.mutate;
  if (s.cfg.rstMode <= DILATE) cfg.rstMode = s.cfg.rstMode;
  for (uint8_t c = 0; c < NUM_CHANNELS; c++) {
    uint8_t v = s.cfg.ch[c];
    if ((v & CFG_MODE) < MODE_COUNT && !(v & CFG_UNUSED)) cfg.ch[c] = v;
    seq[c] = s.seq[c];
  }
  return true;
}

// Settings and the patterns as they are now, one block (an LGT8F stalls ~46 ms per EEPROM write).
static void __attribute__((noinline)) saveSettings() {
  QuantumSave s;
  s.magic[0] = 'Q';
  s.magic[1] = 'S';
  s.magic[2] = 'Q';
  s.magic[3] = '1';
  s.cfg.tunnel = cfg.tunnel;
  s.cfg.mutate = cfg.mutate;
  s.cfg.rstMode = cfg.rstMode;
  for (uint8_t c = 0; c < NUM_CHANNELS; c++) {
    s.cfg.ch[c] = cfg.ch[c];
    ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
      s.seq[c] = seq[c];
    }
  }
  EEPROM.put(0, s);
  settingsDirty = false;
}

// ---------- encoder (libmodulove's hw.eb, EncoderButton) ----------

static int16_t turnIncrement(EncoderButton &eb) {
  int16_t inc = eb.increment();
  if (!(ms & MS_ENC)) inc = -inc;  // hw.eb counts the other way round than a normal encoder
  return inc;
}

void onTurn(EncoderButton &eb) {
  uiTurn(turnIncrement(eb), false);
}

void onPressTurn(EncoderButton &eb) {
  uiTurn(turnIncrement(eb), true);
}

void onClick(EncoderButton &) {
  uiClick();
}

void onDoubleClick(EncoderButton &) {
  uiDoubleClick();
}

void onLongPress(EncoderButton &) {
  uiLongPress();
}

void onPressed(EncoderButton &) {
  uiPressed();
}

void onReleased(EncoderButton &) {
  uiReleased();
}

void onIdle(EncoderButton &) {
  uiIdle();
}

// ---------- display (the PC test renders it with this same code) ----------

// 64 * sin(a * 2 pi / 256).
static int8_t sine64(uint8_t a) {
  uint8_t q = a & 0x7F;
  if (q > 64) q = 128 - q;
  int8_t v = (int8_t)pgm_read_byte(&SINE_Q[q]);
  return (a & 0x80) ? -v : v;
}

static void printLabel(const char *pgm) {
  hw.display.print((const __FlashStringHelper *)pgm);
}

// Copies a flash string to b. Returns its length.
static uint8_t copyP(char *b, const char *pgm) {
  uint8_t n = 0;
  while ((b[n] = pgm_read_byte(pgm + n))) n++;
  return n;
}

static uint8_t lenP(const char *pgm) {
  uint8_t n = 0;
  while (pgm_read_byte(pgm + n)) n++;
  return n;
}

// v (0..255) in decimal into b. Returns the length.
static uint8_t fmtNum(char *b, uint8_t v) {
  uint8_t n = 0;
  if (v >= 100) b[n++] = '0' + v / 100;
  if (v >= 10) b[n++] = '0' + (v / 10) % 10;
  b[n++] = '0' + v % 10;
  b[n] = 0;
  return n;
}

// A flash string centred on the display.
static void printCentred(const char *pgm, int16_t y) {
  hw.display.setCursor((SCREEN_WIDTH - 6 * lenP(pgm)) / 2, y);
  printLabel(pgm);
}

static uint32_t readPattern(uint8_t c) {
  uint32_t p;
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    p = seq[c];
  }
  return p;
}

// The value of parameter p as text (at most 8 characters). Returns its length.
static uint8_t valueText(uint8_t p, char *b) {
  if (p < 2) {
    uint8_t n = fmtNum(b, p ? cfg.mutate : cfg.tunnel);
    b[n++] = '%';
    b[n] = 0;
    return n;
  }
  if (p == 2) return copyP(b, RST_LABEL[cfg.rstMode]);
  uint8_t cf = cfg.ch[(p - NUM_GLOBAL_PARAMS) / 3];
  switch ((p - NUM_GLOBAL_PARAMS) % 3) {
    case 0: return copyP(b, MODE_LABEL[cf & CFG_MODE]);
    case 1: return copyP(b, LOCK_LABEL[(cf & CFG_LOCK) ? 0 : 1]);
    default: return copyP(b, PRESET_LABEL[(cf & CFG_PRESET) >> CFG_PRESET_SHIFT]);
  }
}

// The choices of parameter p: their number (0 = a percentage, idx = its value) and the current one.
static uint8_t choiceOf(uint8_t p, uint8_t &idx) {
  if (p < 2) {
    idx = p ? cfg.mutate : cfg.tunnel;
    return 0;
  }
  if (p == 2) {
    idx = cfg.rstMode;
    return 2;
  }
  uint8_t cf = cfg.ch[(p - NUM_GLOBAL_PARAMS) / 3];
  switch ((p - NUM_GLOBAL_PARAMS) % 3) {
    case 0: idx = cf & CFG_MODE; return MODE_COUNT;
    case 1: idx = (cf & CFG_LOCK) ? 0 : 1; return 2;
    default: idx = (cf & CFG_PRESET) >> CFG_PRESET_SHIFT; return PRESET_COUNT;
  }
}

static void printPageTitle(uint8_t page) {
  if (page) {
    hw.display.print(F("CH "));
    hw.display.print(page);
  } else {
    hw.display.print(F("GLOBAL"));
  }
}

static void drawIntro() {
  Adafruit_SSD1306 &d = hw.display;
  d.setCursor(13, 20);
  d.print(F(FW_NAME));
  d.setCursor(43, 36);
  d.print(F(FW_VERSION));
}

// Mutated sine waveform around y = mid (clipped to lo..hi), stretched horizontally while temporal
// mass is loaded. Fixed point version of the original: 65536 = 2 pi, the wave in 1/8 px. A collapse
// flattens it (it grows back within 400 ms), a tunneling jump makes it glitch.
static void drawWave(uint8_t mass, uint8_t mid, uint8_t lo, uint8_t hi) {
  Adafruit_SSD1306 &d = hw.display;
  uint8_t mutate = cfg.mutate;
  uint16_t pxStep = 522 / (mass ? mass : 1);  // 0.05 rad per pixel / time stretch
  int16_t noiseK = (int16_t)mutate * 32 / 25 + 3 * tunnelT;  // noise: +-mutate % of the 8 px amplitude
  uint8_t amp = 64 - (uint16_t)collapseT * 64 / COLLAPSE_T;   // 64 = full height
  uint16_t a = wavePhase;
  uint32_t r = 0;
  for (uint8_t x = 0; x < SCREEN_WIDTH; x++, a += pxStep) {
    int16_t v = sine64(a >> 8);  // 8 px = 64
    if (noiseK) {
      if (!(x & 3)) r = random32();
      v += ((int16_t)(int8_t)r * noiseK) >> 8;
      r >>= 8;
    }
    if (amp < 64) v = v * amp / 64;
    int16_t y = mid + v / 8;
    d.drawPixel(x, constrain(y, lo, hi), WHITE);
  }
}

// The 6 x 32 grid (y 40..63): one row per channel, a dot at the right edge for LOCK, a frame
// around the step each channel plays. The FREE rows flash when a collapse comes.
static void drawGrid(uint8_t mono, uint8_t fr) {
  Adafruit_SSD1306 &d = hw.display;
  bool flash = collapseT > COLLAPSE_T - FLASH_T;
  for (uint8_t c = 0; c < NUM_CHANNELS; c++) {
    uint8_t y = 40 + c * 4;
    uint32_t p = readPattern(c);
    for (uint8_t s = 0; s < NUM_STEPS; s++, p >>= 1) {
      uint8_t x = s * 4;
      if (p & 1) {
        d.fillRect(x, y, 3, 3, WHITE);
      } else {
        d.drawPixel(x + 1, y + 1, WHITE);
      }
    }
    bool locked = cfg.ch[c] & CFG_LOCK;
    if (locked) d.drawPixel(127, y + 1, WHITE);
    d.drawRect((locked ? mono : fr) * 4 - 1, y - 1, 5, 5, WHITE);
    if (flash && !locked) d.fillRect(0, y - 1, SCREEN_WIDTH, 5, INVERSE);
  }
}

// The last tunneling jump as an arrow above the grid (y 36..38), from the old step back to the new.
static void drawTunnelArrow() {
  Adafruit_SSD1306 &d = hw.display;
  uint8_t from, to;
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    from = tunnelFrom;
    to = tunnelTo;
  }
  int16_t x0 = to * 4 + 1, x1 = from * 4 + 1;
  if (x0 <= x1) {
    d.drawFastHLine(x0, 37, x1 - x0 + 1, WHITE);
  } else {  // back across step 0
    d.drawFastHLine(0, 37, x1 + 1, WHITE);
    d.drawFastHLine(x0, 37, SCREEN_WIDTH - x0, WHITE);
  }
  d.drawPixel(x0 + 1, 36, WHITE);  // arrow head at the new step
  d.drawPixel(x0 + 1, 38, WHITE);
  d.drawFastVLine(x1, 36, 3, WHITE);  // the old step
}

// The quantum event right now as an inverted tag at the top right of the wave.
static void drawEventTag(uint8_t mass) {
  Adafruit_SSD1306 &d = hw.display;
  char b[12];
  uint8_t n;
  if (collapseT) {
    n = copyP(b, PSTR("COLLAPSE"));
  } else if (tunnelT) {
    uint8_t from, to;
    ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
      from = tunnelFrom;
      to = tunnelTo;
    }
    n = copyP(b, PSTR("TUNNEL -"));
    n += fmtNum(b + n, (from - to) & (NUM_STEPS - 1));
  } else if (mass) {
    n = copyP(b, PSTR("DILATE /"));
    n += fmtNum(b + n, mass);
  } else {
    return;
  }
  int16_t x = SCREEN_WIDTH - 6 * n - 2;
  d.fillRect(x - 1, 9, 6 * n + 3, 9, BLACK);
  d.setCursor(x + 1, 10);
  d.print(b);
  d.fillRect(x - 1, 9, 6 * n + 3, 9, INVERSE);
}

// --- PERFORMANCE VIEW ---
static void drawPerformanceView(uint8_t mono, uint8_t fr, uint8_t mass) {
  Adafruit_SSD1306 &d = hw.display;
  // One-line header.
  d.setCursor(0, 0);
  d.print(F("T:"));
  d.print(cfg.tunnel);
  d.print(F(" M:"));
  d.print(cfg.mutate);
  d.print(F(" S:"));
  d.print(fr);

  drawWave(mass, 22, 10, 34);
  if (tunnelT) drawTunnelArrow();
  drawGrid(mono, fr);
  drawEventTag(mass);
}

// --- MENU ---

// Header bar (inverted): the page, and 7 dots for the pages with the current one as a block.
static void drawMenuHeader(uint8_t page, int16_t xo) {
  Adafruit_SSD1306 &d = hw.display;
  d.setCursor(3 + xo, 1);
  printPageTitle(page);
  for (uint8_t i = 0; i < PAGE_COUNT; i++) {
    uint8_t x = 92 + i * 5;
    if (i == page) {
      d.fillRect(x, 2, 4, 5, WHITE);
    } else {
      d.drawFastHLine(x + 1, 4, 2, WHITE);
    }
  }
  d.fillRect(0, 0, SCREEN_WIDTH, 9, INVERSE);
}

// One row of the page: name, value (right), a small bar for the percentages.
static void drawRow(uint8_t page, uint8_t row, int16_t xo) {
  Adafruit_SSD1306 &d = hw.display;
  uint8_t p = page * 3 + row;
  int16_t y = LIST_Y + row * ROW_H;
  d.setCursor(4 + xo, y + 1);
  printLabel(ITEM_LABEL[page ? 1 : 0][row]);
  char b[10];
  uint8_t n = valueText(p, b);
  d.setCursor(124 - 6 * n + xo, y + 1);
  d.print(b);
  if (p < 2) {
    uint8_t v = p ? cfg.mutate : cfg.tunnel;
    d.drawRect(46 + xo, y + 2, 42, 5, WHITE);
    d.fillRect(47 + xo, y + 3, v * 40 / 100, 3, WHITE);
  }
}

// The edit box (y 10..38): page and parameter, the value large between arrows, a bar below
// (filled for the percentages, one segment per choice otherwise). It opens from its row.
static void drawPopup(uint8_t page, uint8_t row) {
  Adafruit_SSD1306 &d = hw.display;
  uint8_t p = page * 3 + row;
  int16_t rowTop = LIST_Y + row * ROW_H, rowBottom = rowTop + ROW_H - 1;
  uint8_t k = POPUP_T - popupT;  // 0..POPUP_T: how far it is open
  int16_t top = rowTop - (rowTop - POPUP_TOP) * k / POPUP_T;
  int16_t bottom = rowBottom + (POPUP_BOTTOM - rowBottom) * k / POPUP_T;
  d.drawRect(0, top, SCREEN_WIDTH, bottom - top + 1, WHITE);
  if (popupT) return;
  d.setCursor(4, 13);
  printPageTitle(page);
  d.setCursor(4, 22);
  printLabel(ITEM_LABEL[page ? 1 : 0][row]);
  char b[10];
  uint8_t n = valueText(p, b);
  uint8_t size = (n <= 5) ? 2 : 1;  // COLLAPSE / DILATE don't fit large
  int16_t w = 6 * size * n;
  int16_t x = 114 - w;
  d.setTextSize(size);
  d.setCursor(x, size == 2 ? 13 : 17);
  d.print(b);
  d.setTextSize(1);
  d.setCursor(x - 8, 17);
  d.write(0x11);  // the arrows: turning changes this
  d.setCursor(117, 17);
  d.write(0x10);
  uint8_t idx;
  uint8_t cnt = choiceOf(p, idx);
  if (!cnt) {
    d.drawRect(4, 31, 120, 5, WHITE);
    d.fillRect(5, 32, (uint16_t)idx * 118 / 100, 3, WHITE);
  } else {
    uint8_t w2 = (120 - 2 * (cnt - 1)) / cnt;
    for (uint8_t i = 0; i < cnt; i++) {
      uint8_t sx = 4 + i * (w2 + 2);
      if (i == idx) {
        d.fillRect(sx, 31, w2, 5, WHITE);
      } else {
        d.drawRect(sx, 31, w2, 5, WHITE);
      }
    }
  }
}

// What turning and clicking do right now (y 40).
static void drawHint(uint8_t p) {
  const char *h;
  if (uiMode == UI_MENU) {
    h = PSTR("TURN:item CLICK:edit");
  } else if (p < 2) {
    h = PSTR("TURN:+-5% CLICK:done");
  } else if (p >= NUM_GLOBAL_PARAMS && (p - NUM_GLOBAL_PARAMS) % 3 == 2) {
    h = PSTR("TURN:load CLICK:done");
  } else {
    h = PSTR("TURN:set  CLICK:done");
  }
  printCentred(h, HINT_Y);
}

// A channel's pattern as bars (y 50..59) with the step it plays (as the original edit view).
static void drawChannelBars(uint8_t c, uint8_t mono, uint8_t fr, int16_t xo) {
  Adafruit_SSD1306 &d = hw.display;
  uint32_t p = readPattern(c);
  for (uint8_t s = 0; s < NUM_STEPS; s++, p >>= 1) {
    int16_t x = s * 4 + xo;
    if (p & 1) {
      d.fillRect(x, 50, 3, 10, WHITE);
    } else {
      d.drawFastHLine(x, 55, 3, WHITE);
    }
  }
  uint8_t head = (cfg.ch[c] & CFG_LOCK) ? mono : fr;  // the step this channel plays
  d.drawRect(head * 4 + xo, 48, 4, 14, WHITE);
}

static void drawMenu(uint8_t mono, uint8_t fr, uint8_t mass) {
  Adafruit_SSD1306 &d = hw.display;
  uint8_t page = selectedParam / 3, row = selectedParam % 3;
  int16_t xo = (int16_t)slideDir * slideT * (SCREEN_WIDTH / SLIDE_T);  // page change: slides in
  drawMenuHeader(page, xo);
  if (uiMode == UI_EDIT) {
    drawPopup(page, row);
  } else {
    for (uint8_t i = 0; i < 3; i++) drawRow(page, i, xo);
    int16_t hy = LIST_Y + row * ROW_H;
    if (glideT) hy += ((int16_t)glideFrom - row) * ROW_H * glideT / GLIDE_T;
    d.fillRect(xo, hy, SCREEN_WIDTH, ROW_H, INVERSE);  // the highlight
  }
  drawHint(selectedParam);
  if (page) {
    drawChannelBars(page - 1, mono, fr, xo);
  } else {
    drawWave(mass, 55, 48, 63);  // GLOBAL: the wave shows Tunnel, Mutate and dilation
  }
}

// Message box (1.3 s) after an action: two lines per TOAST_* (a table in flash, not a switch:
// GCC would put a switch's table of pointers in RAM).
static const char TOAST_TEXT[TOAST_LOADED + 1][2][18] PROGMEM = {
  { "", "" },
  { "COLLAPSE", "hold: undo" },
  { "DILATE", "clock / 8 ... / 1" },
  { "UNDO", "hold: redo" },
  { "REDO", "hold: undo" },
  { "NOTHING TO UNDO", "" },
  { "PATTERN LOADED", "hold: undo" },
};

static void drawToast() {
  Adafruit_SSD1306 &d = hw.display;
  const char *l1 = TOAST_TEXT[toastId][0], *l2 = TOAST_TEXT[toastId][1];
  bool two = pgm_read_byte(l2);
  d.fillRect(8, 19, 112, 26, BLACK);
  d.drawRect(8, 19, 112, 26, WHITE);
  d.drawRect(10, 21, 108, 22, WHITE);
  printCentred(l1, two ? 24 : 28);
  if (two) printCentred(l2, 33);
}

// Button held (no turn yet): what press + turn, hold and double click do, and the hold's progress.
static void drawPressHint() {
  Adafruit_SSD1306 &d = hw.display;
  d.fillRect(6, 11, 116, 43, BLACK);
  d.drawRect(6, 11, 116, 43, WHITE);
  d.setCursor(11, 14);
  d.print(F("TURN"));
  d.setCursor(59, 14);
  d.print(uiMode == UI_EDIT ? (selectedParam < 2 ? F("+-25%") : F("set")) : F("page"));
  d.setCursor(11, 23);
  d.print(F("HOLD"));
  d.setCursor(59, 23);
  d.print(!undoValid ? F("(no undo)") : undoIsRedo ? F("redo") : F("undo"));
  d.setCursor(11, 32);
  d.print(F("2xCLICK"));
  d.setCursor(59, 32);
  printLabel(RST_LABEL[cfg.rstMode]);
  // the hold: full at LONG_PRESS_MS
  uint16_t w = (uint16_t)(pressT - PRESS_HINT_T) * 106 / (LONG_PRESS_MS / FX_MS - PRESS_HINT_T);
  d.drawRect(10, 44, 108, 6, WHITE);
  d.fillRect(11, 45, w > 106 ? 106 : w, 4, WHITE);
}

// Draw the latest state and send it. False = not shown (display bus guard): try again.
static bool drawScreen() {
  uint8_t mono, fr, mass;
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    mono = monoStep;
    fr = freeStep;
    mass = temporalMass;
  }
  hw.display.clearDisplay();
  if (introT) {
    drawIntro();
  } else {
    if (uiMode == UI_PERFORM) {
      drawPerformanceView(mono, fr, mass);
    } else {
      drawMenu(mono, fr, mass);
    }
    if (toastT) {
      drawToast();
    } else if (pressHintOn()) {
      drawPressHint();
    }
  }
  return i2cGuardShow(hw.display);
}
// ---------- end of display ----------

void setup() {
  // Encoder direction and panel orientation (setup screen with the button held at power-on).
  ms = moduleSetup(hw.display);
  hw.config.RotatePanel = ms & MS_PANEL;  // libmodulove turns the display; the pins are set here

  bool loaded = loadSettings();

  i2cGuardBegin();  // a stuck display bus can no longer freeze the module
  hw.Init();

  // Outputs and LEDs as outputs. Set here (FastGPIO): libmodulove's rotated pin table has OUT4 on
  // D1 instead of D5.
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

  hw.display.setTextSize(1);
  hw.display.setTextColor(WHITE);
  hw.display.setTextWrap(false);  // (the sliding pages draw text partly off the display)

  // Random numbers: noise of A6/A7, the start-up time and (LGT8F) the chip ID.
  uint32_t seed = chipRandomSeed();
  if (seed) loopRng = seed;
  uint16_t s16 = (uint16_t)(seed >> 16) ^ (uint16_t)seed;
  if (s16) isrRng = s16;

  if (!loaded) {  // first start: the default patch
    for (uint8_t c = 0; c < NUM_CHANNELS; c++) applyPreset(c, (cfg.ch[c] & CFG_PRESET) >> CFG_PRESET_SHIFT);
  }
  prepareMutation();  // the first RST already has its flips

  // libmodulove's encoder (D2/D3, switch D12).
  hw.eb.setDebounceInterval(5);
  hw.eb.setMultiClickInterval(DOUBLE_CLICK_MS);
  hw.eb.setLongClickDuration(LONG_PRESS_MS);
  hw.eb.setIdleTimeout(IDLE_MS);
  hw.eb.setEncoderHandler(onTurn);
  hw.eb.setEncoderPressedHandler(onPressTurn);
  hw.eb.setClickHandler(onClick);
  hw.eb.setDoubleClickHandler(onDoubleClick);
  hw.eb.setLongPressHandler(onLongPress);
  hw.eb.setPressedHandler(onPressed);
  hw.eb.setReleasedHandler(onReleased);
  hw.eb.setEncoderReleasedHandler(onReleased);  // (released after press + turn)
  hw.eb.setIdleHandler(onIdle);

  startClock();  // CLK, RST and the triggers run from here on (also during the start screen)
  fxMs = millis();
}

void loop() {
  static uint8_t drawnStep, drawnMass;
  static bool wasIntro = true, wasAnim = false;
  static uint16_t lastDrawMs;  // (drawn at least every 50 ms: never stale)

  hw.eb.update();
  prepareMutation();  // after a COLLAPSE or a new mutation amount

  uint32_t now = millis();
  if (resetWindow) {  // the window is over: a much later clock edge never counts as step 0
    ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
      if (micros() - resetUs >= RESET_WINDOW_US) resetWindow = false;
    }
  }
  fxTick(now);
  pollEvents();
  bool intro = introT;
  if (intro != wasIntro) {  // start screen over
    wasIntro = intro;
    redraw = true;
  }

  // Save when no trigger is high (the LGT8F's ~46 ms stall would make it longer), at the latest
  // 2 s later.
  if (settingsDirty && now - settingsChangedAt >= SAVE_DELAY_MS
      && (!trigMask || now - settingsChangedAt >= SAVE_DELAY_MS + 2000)) {
    saveSettings();
  }

  // Only the latest state is drawn: steps the display could not keep up with are skipped. While
  // something animates, every pass draws a frame.
  bool anim = !intro && animating();
  uint8_t s = stepCount, m = temporalMass;
  if (redraw || anim || wasAnim
      || (!intro && (s != drawnStep || m != drawnMass || (uint16_t)now - lastDrawMs >= FRAME_MS))) {
    wasAnim = anim;
    redraw = false;
    lastDrawMs = now;
    if (drawScreen()) {
      drawnStep = s;
      drawnMass = m;
    } else {
      redraw = true;  // display bus guard skipped it: try again
    }
  }
}
