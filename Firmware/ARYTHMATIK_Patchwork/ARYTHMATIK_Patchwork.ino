#include "LGT8F_Compat.h"  // Nano + LGT8F328P from one .hex (chip setup, EEPROM) - must be the first include
#include "ModuleSetup.h"  // encoder direction and panel orientation, saved for the whole module
#include "src/libmodulove/arythmatik.h"
#include <avr/pgmspace.h>
#include <util/atomic.h>
#include <FastGPIO.h>

/*
 * Patchwork - 6-channel trigger / gate sequencer for the A-RYTH-MATIK (beta b1)
 *
 * Port of "dots" by Johannes Strüber (https://github.com/johannesstrueber/dots). The original is
 * licensed CC BY-NC-SA 4.0 (https://creativecommons.org/licenses/by-nc-sa/4.0/); the licence of
 * this port is being clarified with the author.
 *
 * Pages (main menu):
 *   1. STEP SEQ        8 pages x 6 channels x 16 steps; LEN pages from page OFF + 1 play in a loop
 *   2. EUCLIDEAN SEQ   one Euclidean rhythm per channel: steps, hits, rotation, mute
 *   3. RANDOM TRIGGER  chance per channel (0-100 %), ALL channels at once or SEQ one by one
 *   4. CLOCK DIVIDER   /1 .. /16 per channel
 *   5. CONFIG          clock source, internal tempo, TRIG / GATE, page at power-up, save
 *   6. INSTRUCTIONS    short help
 * Only the four mode pages play; the main menu, CONFIG and INSTRUCTIONS are silent (as the
 * original).
 *
 * Timing: the CLK edge (pin-change interrupt) or the internal clock (Timer1, one step per 16th
 * note at 10-200 BPM) advances the page that is shown and switches the outputs right there. TRIG
 * = 10 ms triggers ended by Timer2, GATE = high for the whole step. The display shows the latest
 * state, so drawing never delays or stretches an output.
 *
 * RST: the page's reset option (RST, NONE, S_RDM, S_BCK, and on STEP SEQ also B_RDM, P_RDM).
 * RST = back to the start: the next clock plays step 1, so reset + clock together = step 1. With
 * the internal clock RST plays step 1 at once and the internal clock starts over from there.
 *
 * Encoder: turn = move the highlight; click = select / toggle, or edit a number (turn changes it,
 * click again or 10 s untouched = done); press + turn in the step grid = one row up / down;
 * hold 0.7 s and release = back to the main menu.
 * Settings and patterns are saved 3 s after the last change (CONFIG > SAVE saves at once).
 */

// Start values for a module without a saved setup (ModuleSetup.h); a saved setup wins.
//#define ENCODER_REVERSED
//#define ROTATE_PANEL

// REVERSE_ENCODER is accepted too.
#if defined(REVERSE_ENCODER) && !defined(ENCODER_REVERSED)
#define ENCODER_REVERSED
#endif

// Outputs and LEDs on the normal panel. The upside-down panel (module setup) swaps OUT1-3 with
// OUT4-6 together with their LEDs: writeOutputs() rotates the output mask by 3 bits.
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

#define MIN_BPM 10
#define MAX_BPM 200
#define EXT_TIMEOUT_US 2000000UL  // the incoming tempo is shown while CLK edges come within 2 s
#define INTRO_MS 1500             // start screen
#define SAVE_DELAY_MS 3000        // an EEPROM write stalls an LGT8F ~46 ms: save once, later
#define IDLE_MS 10000             // editing ends after 10 s without an encoder action
#define LONG_CLICK_MS 700         // hold and release: main menu

// Internal clock = Timer1 in CTC mode, one compare match per step (15 s / BPM, 16th notes).
// The prescaler is chosen from F_CPU so the slowest tempo fits 16 bits (16 MHz Nano, 32 MHz LGT).
#if (F_CPU / 256UL * 15UL / MIN_BPM) <= 65536UL
#define T1_DIV 256UL
#define T1_CS _BV(CS12)
#else
#define T1_DIV 1024UL
#define T1_CS (_BV(CS12) | _BV(CS10))
#endif
#define T1_STEP_TICKS_1BPM (F_CPU / T1_DIV * 15UL)  // Timer1 counts per step at 1 BPM

// Timer2 = trigger length: a CTC tick of 0.5 ms that runs while a trigger is high (as in Fungi).
// Each output counts TRIG_TICKS ticks; the tick starts in phase with the step when no trigger was
// high, so a trigger lasts 10 ms (9.5-10 ms when another trigger was still high).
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

// Pages. The four mode pages (SEQ .. DIV) play, the others are silent.
enum : uint8_t { P_MENU, P_SEQ, P_EUC, P_RND, P_DIV, P_CONFIG, P_HELP, PAGE_COUNT };

// Reset options (the RESET item of the mode pages).
enum : uint8_t { R_RST, R_NONE, R_STEP_RANDOM, R_STEP_BACK, R_BAR_RANDOM, R_PAGE_RANDOM };

// Items of the menu bars and of the CONFIG list. The ones below I_NUM_END are numbers: click =
// edit, turn = change. I_PROB and I_DIV belong to the channel under the cursor.
enum : uint8_t {
  I_PAGE, I_LEN, I_OFF,    // STEP SEQ: page playing, pages in the loop, first page - 1
  I_EL, I_ES, I_EH, I_ER,  // EUCLIDEAN: cycle length, steps / hits / rotation of the track
  I_RCH,                   // RANDOM: channels used
  I_BPM,                   // internal tempo
  I_PROB, I_DIV,           // RANDOM chance, CLOCK DIVIDER division of a channel
  I_NUM_END,
  I_PLAY = I_NUM_END, I_RESET, I_BACK, I_MUTE, I_RMODE,
  I_CLK, I_OUT, I_BOOT, I_SAVE,
  I_CELL, I_TRACK, I_MODE  // grid cell, Euclidean track, main menu entry
};

// Types first: the Arduino IDE puts its generated prototypes above the first function.
// Settings and patterns, saved in EEPROM as one block (EEPROM.put = one page swap on the LGT8F).
// The bytes after seq[] are validated with SETTING_RANGES on load.
struct PatchworkSettings {
  char magic[4];        // "DOT1"
  uint16_t seq[8][6];   // STEP SEQ: [page][channel], bit s = step s + 1 on
  uint8_t seqLen;       // pages in the loop 1..8
  uint8_t seqOff;       // the loop starts at page seqOff + 1 (seqOff + seqLen <= 8)
  uint8_t resetMode;    // R_RST .. R_PAGE_RANDOM
  uint8_t clkInt;       // 1 = internal clock, 0 = CLK in
  uint8_t bpm;          // internal tempo MIN_BPM..MAX_BPM (16th notes)
  uint8_t gate;         // 0 = TRIG (10 ms), 1 = GATE (the whole step)
  uint8_t boot;         // page at power-up: P_MENU .. P_DIV
  uint8_t ranMode;      // 0 = ALL, 1 = SEQ
  uint8_t ranCh;        // RANDOM channels 1..6
  uint8_t ranProb[6];   // chance 0..10 (x 10 %)
  uint8_t eucLen;       // EUCLIDEAN cycle 4..16 steps (all tracks start again)
  uint8_t eucSteps[6];  // 1..eucLen
  uint8_t eucHits[6];   // 0..steps
  uint8_t eucRot[6];    // 0..steps - 1
  uint8_t eucMute;      // bit per track
  uint8_t div[6];       // CLOCK DIVIDER 1..16
};

// What the cursor positions of a page are: positions below `first` are cells / channels / menu
// entries (item `chan`), then come the `n` items of `ids` (bar items at the x of `xs`).
struct PageDef {
  uint8_t first, chan, n;
  const uint8_t *ids;
  const uint8_t *xs;
};

Arythmatik hw;

uint8_t ms;  // module setup: MS_ENC, MS_PANEL (ModuleSetup.h)

PatchworkSettings settings;
uint16_t settingsChangedAt;

// Shared between the interrupts and the main loop.
volatile uint8_t page;          // page shown (the loop sets it; the clock plays P_SEQ .. P_DIV)
volatile bool paused = false;   // PLAY / PAUSE: no steps, outputs low
volatile uint8_t stepCount;     // position: step 0..15 (SEQ), cycle step (EUC), channel (RND SEQ),
                                // clock count 0..63 (DIV). One position for all modes, as before.
volatile uint8_t seqPage = 1;   // STEP SEQ page playing (and shown), 1..8
volatile uint8_t firedMask;     // outputs that fired on the last step (display)
volatile uint8_t stepTick;      // +1 per step, reset and CLK edge: the display redraws
volatile uint8_t trigMask;      // TRIG: outputs high right now, bit 0 = OUT1
volatile uint32_t lastClkUs;    // last CLK rising edge
volatile uint16_t extPeriod;    // time between the last two CLK edges in 32 us, 0 = not known

// Interrupt-only state (the PCINT, Timer1 and Timer2 interrupts never interrupt each other).
uint8_t trigTicks;     // Timer2 ticks until the triggers end (all end 10 ms after the last step)
uint8_t divCnt[6];     // CLOCK DIVIDER: clocks since each channel last fired
uint8_t pinsPrev;      // PINB at the last pin change
uint8_t beat = 3;      // internal clock: step inside the beat, for the CLK LED
bool armed = true;     // the next clock plays the position itself (after RST and at power-up)
uint16_t rng;          // xorshift16 for RANDOM and the random reset options

// UI (main loop only). Times in ms, 16 bits (they only measure short spans).
uint8_t curs;          // cursor (highlight) on the page
uint8_t eucTrack;      // EUCLIDEAN track shown and edited
uint8_t editId;        // number being edited
struct {
  bool editing : 1;    // a number is being edited
  bool intro : 1;      // start screen
  bool redraw : 1;     // draw again
  bool dirty : 1;      // settings changed, not saved yet
  bool extShown : 1;   // the incoming tempo is shown (not "--")
} ui = { false, true, true, false, false };
uint16_t introStart;
uint16_t lastTurnMs;

static void settingsChanged();
static void saveSettings();
static void goPage(uint8_t p);

#include "ConstantsProgMem.h"
#include "PatternMath.h"
#include "Engine.h"
#include "Display.h"
#include "SplashScreen.h"
#include "MainMenu.h"
#include "StepSequencer.h"
#include "EuclideanSequencer.h"
#include "RandomTrigger.h"
#include "ClockDivider.h"
#include "ConfigMenu.h"
#include "Instructions.h"

// ---------- settings ----------

const char MAGIC[4] PROGMEM = { 'D', 'O', 'T', '1' };

// The bytes after seq[]: groups of (count, lo, hi); a value outside gets its first-start value.
const uint8_t SETTING_RANGES[] PROGMEM = {
  1, 1, 8,               // seqLen
  1, 0, 7,               // seqOff
  1, 0, R_PAGE_RANDOM,   // resetMode
  1, 0, 1,               // clkInt
  1, MIN_BPM, MAX_BPM,   // bpm
  1, 0, 1,               // gate
  1, P_MENU, P_DIV,      // boot
  1, 0, 1,               // ranMode
  1, 1, 6,               // ranCh
  6, 0, 10,              // ranProb
  1, 4, 16,              // eucLen
  6, 1, 16,              // eucSteps
  6, 0, 16,              // eucHits
  6, 0, 15,              // eucRot
  1, 0, 63,              // eucMute
  6, 1, 16,              // div
  0
};
const uint8_t SETTING_DEFAULTS[] PROGMEM = {
  1, 0, R_RST, 1, 80, 0, P_MENU, 0, 6,
  5, 5, 5, 5, 5, 5,
  16,
  16, 16, 12, 8, 16, 16,
  4, 3, 5, 3, 7, 2,
  0, 0, 0, 0, 0, 0,
  0,
  1, 2, 4, 3, 6, 8
};
static_assert(offsetof(PatchworkSettings, div) + 6 - offsetof(PatchworkSettings, seqLen) == sizeof(SETTING_DEFAULTS),
              "settings layout");

void loadSettings() {
  EEPROM.get(0, settings);
  bool ok = memcmp_P(settings.magic, MAGIC, 4) == 0;
  if (!ok) {
    memset(&settings, 0, sizeof settings);  // empty step grid
    memcpy_P(settings.magic, MAGIC, 4);
  }
  uint8_t *tail = &settings.seqLen;
  uint8_t i = 0;
  for (const uint8_t *r = SETTING_RANGES; uint8_t n = pgm_read_byte(r); r += 3) {
    for (; n; n--, i++) {
      uint8_t v = tail[i];
      if (!ok || v < pgm_read_byte(r + 1) || v > pgm_read_byte(r + 2)) tail[i] = pgm_read_byte(&SETTING_DEFAULTS[i]);
    }
  }
  if (settings.seqLen + settings.seqOff > 8) settings.seqOff = 8 - settings.seqLen;
  fixTracks();
}

static void saveSettings() {
  EEPROM.put(0, settings);  // one block (an LGT8F stalls ~46 ms per EEPROM write)
  ui.dirty = false;
  ui.redraw = true;
}

static void settingsChanged() {
  ui.dirty = true;
  settingsChangedAt = millis();
}

// ---------- pages and cursor ----------

// Highest reset option a mode page offers (the others act as RST there).
static uint8_t maxReset(uint8_t p) {
  return (p == P_SEQ) ? R_PAGE_RANDOM : (p == P_DIV) ? R_NONE : R_STEP_BACK;
}

static void goPage(uint8_t p) {
  uint8_t from = page;
  allLow();
  page = p;
  ui.editing = false;
  curs = (p == P_MENU && from != P_MENU) ? from - 1 : 0;  // the menu shows where you came from
  if (p == P_EUC) paused = false;  // EUCLIDEAN has no PAUSE (as the original)
  if (p >= P_SEQ && p <= P_DIV && settings.resetMode > maxReset(p)) {
    settings.resetMode = R_RST;  // an option this page doesn't offer (as the original)
    settingsChanged();
  }
  ui.redraw = true;
}

// The item under the cursor.
static uint8_t itemAt() {
  PageDef d;
  readPage(page, d);
  if (curs < d.first) return d.chan;
  return pgm_read_byte(&d.ids[curs - d.first]);
}

static void moveCursor(int16_t inc) {
  PageDef d;
  uint8_t p = page;
  readPage(p, d);
  int16_t n = d.first + d.n, c = (int16_t)curs + inc;
  while (c < 0) c += n;
  while (c >= n) c -= n;
  if (p == P_RND) {  // skip the channels RANDOM doesn't use
    uint8_t k = settings.ranCh;
    if (c >= k && c < 6) c = (inc > 0) ? 6 : k - 1;
  }
  curs = c;
}

// ---------- encoder ----------

static void turn(int16_t inc, bool pressed) {
  if (!(ms & MS_ENC)) inc = -inc;  // hw.eb is EncoderButton(2, 3); the other A-RYTH-MATIK firmware use (3, 2) as normal
  if (inc == 0) return;
  uint16_t now = millis(), dt = now - lastTurnMs;
  lastTurnMs = now;
  ui.intro = false;  // an encoder action ends the start screen (and does what it always does)
  ui.redraw = true;
  if (ui.editing) {
    editValue(inc, dt);
  } else if (pressed && page == P_SEQ && curs < 96) {
    curs = (curs + (inc > 0 ? 16 : 80)) % 96;  // press + turn in the grid: one row down / up
  } else {
    moveCursor(inc);
  }
}

void onTurn(EncoderButton &eb) {
  turn(eb.increment(), false);
}

void onPressTurn(EncoderButton &eb) {
  turn(eb.increment(), true);
}

void onClick(EncoderButton &) {
  ui.intro = false;
  ui.redraw = true;
  if (ui.editing) {  // click while editing: done
    ui.editing = false;
    return;
  }
  uint8_t id = itemAt();
  if (id < I_NUM_END) {
    editId = id;
    ui.editing = true;
    return;
  }
  PatchworkSettings &s = settings;
  switch (id) {
    case I_CELL:
      ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
        s.seq[seqPage - 1][curs >> 4] ^= (uint16_t)1 << (curs & 15);
      }
      break;
    case I_TRACK:
      eucTrack = curs;
      curs = 6;  // on to LENGTH (as the original)
      return;
    case I_MODE:
      goPage(curs + 1);
      return;
    case I_PLAY:
      paused = !paused;
      if (paused) allLow();
      return;
    case I_RESET:
      s.resetMode = (s.resetMode >= maxReset(page)) ? R_RST : s.resetMode + 1;
      break;
    case I_BACK:
      goPage(P_MENU);
      return;
    case I_MUTE:
      s.eucMute ^= 1 << eucTrack;
      break;
    case I_RMODE:
      s.ranMode ^= 1;
      break;
    case I_CLK:
      s.clkInt ^= 1;
      break;
    case I_OUT:
      s.gate ^= 1;
      allLow();
      break;
    case I_BOOT:
      s.boot = (s.boot >= P_DIV) ? P_MENU : s.boot + 1;
      break;
    case I_SAVE:
      saveSettings();
      return;
  }
  settingsChanged();
}

// Hold and release: back to the main menu.
void onLongClick(EncoderButton &) {
  ui.intro = false;
  if (page != P_MENU) goPage(P_MENU);
}

// 10 s untouched: editing ends.
void onIdle(EncoderButton &) {
  if (ui.editing) {
    ui.editing = false;
    ui.redraw = true;
  }
}

// ---------- display ----------

// Draw the page (or the start screen) and send it. False = not shown (try again).
static bool drawScreen() {
  hw.display.clearDisplay();
  uint8_t led = 6;
  if (ui.intro) {
    led = drawSplash((uint16_t)((uint16_t)millis() - introStart));
  } else {
    switch (page) {
      case P_MENU: drawMainMenu(); break;
      case P_SEQ: drawStepSequencer(); break;
      case P_EUC: drawEuclidean(); break;
      case P_RND: drawRandomTrigger(); break;
      case P_DIV: drawClockDivider(); break;
      case P_CONFIG: drawConfigMenu(); break;
      default: drawInstructions(); break;
    }
  }
  // Start screen on a silent page: the channel LEDs light one after another with the dots (the
  // original pulsed the outputs at power-up). The clock never drives the outputs on these pages.
  if (!modePage(page)) writeLeds(led < 6 ? 1 << led : 0);
  return i2cGuardShow(hw.display);
}

void setup() {
  // Encoder direction and panel orientation (setup screen with the button held at power-on).
  ms = moduleSetup(hw.display);
  hw.config.RotatePanel = ms & MS_PANEL;  // libmodulove turns the display and swaps CLK/RST

  loadSettings();

  i2cGuardBegin();  // a stuck display bus can no longer freeze the module
  hw.Init();
  hw.display.setTextWrap(false);

  // Outputs and LEDs as outputs. Patchwork sets them itself (FastGPIO): libmodulove's rotated pin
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

  // libmodulove's encoder (D2/D3, switch D12); Patchwork creates no second one on the same pins.
  hw.eb.setDebounceInterval(5);
  hw.eb.setMultiClickInterval(30);  // no double clicks: a click fires right after the release
  hw.eb.setLongClickDuration(LONG_CLICK_MS);
  hw.eb.setEncoderHandler(onTurn);
  hw.eb.setEncoderPressedHandler(onPressTurn);
  hw.eb.setClickHandler(onClick);
  hw.eb.setLongClickHandler(onLongClick);
  hw.eb.setIdleTimeout(IDLE_MS);
  hw.eb.setIdleHandler(onIdle);

  rng = (uint16_t)chipRandomSeed() | 1;  // never 0
  seqPage = settings.seqOff + 1;
  goPage(settings.boot);
  startClock();  // clock, reset and outputs run from here on (also during the start screen)
  introStart = millis();
}

void loop() {
  static uint8_t drawnTick;
  static uint16_t lastDrawMs;

  hw.eb.update();

  uint16_t now = millis();
  if (ui.intro) {
    if ((uint16_t)(now - introStart) >= INTRO_MS) {
      ui.intro = false;
      ui.redraw = true;
    } else if ((uint16_t)(now - lastDrawMs) >= 100) {
      ui.redraw = true;  // the dots appear one by one
    }
  }
  if (!settings.clkInt) {  // incoming tempo: "--" once the clock has stopped for 2 s
    bool alive = extBpm() != 0;
    if (alive != ui.extShown) {
      ui.extShown = alive;
      ui.redraw = true;
    }
  }
  // Save when no trigger is high (the LGT8F's ~46 ms stall would make it longer), at the latest
  // 2 s later.
  uint16_t sinceChange = now - settingsChangedAt;
  if (ui.dirty && sinceChange >= SAVE_DELAY_MS && (!trigMask || sinceChange >= SAVE_DELAY_MS + 2000)) {
    saveSettings();
  }

  // Only the latest state is drawn: steps the display could not keep up with are skipped.
  uint8_t t = stepTick;
  if (t != drawnTick || ui.redraw) {
    drawnTick = t;
    ui.redraw = false;
    lastDrawMs = now;
    if (!drawScreen()) ui.redraw = true;  // display bus guard skipped it: try again
  }
}
