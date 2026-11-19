#include "LGT8F_Compat.h"  // Nano + LGT8F328P from one .hex (chip setup, EEPROM) - must be the first include
#include "src/libmodulove/arythmatik.h"
#include <avr/pgmspace.h>
#include <util/atomic.h>
#include <FastGPIO.h>

/*
 * DualGrids - two Grids-style drum maps side by side (beta b1)
 *
 * Each half of the display is a 16 x 8 map. Every cell blends four EDM corner patterns of 32
 * steps (NW House, NE Techno, SW D&B / Breaks, SE Trap / Half-time) by its distance to the
 * corners (bilinear). Each grid has a cursor on its map and plays BD / SD / HH:
 *   G1 -> OUT1 BD, OUT2 SD, OUT3 HH        G2 -> OUT4 BD, OUT5 SD, OUT6 HH
 * Per grid: clock divider /1../8, FILL 0..7 (the hit threshold of the blend) and a probability
 * 0..7 per voice (7 = always, 0 = never, else n/8), drawn after the blend decided a hit.
 *
 * Clock (menu "Clock"):
 *   linked  both grids run from CLK, RST does what the menu item RST says (the original):
 *           reset   both grids back to step 1: the next clock plays step 1. A reset up to 5 ms
 *                   after a clock edge (and within half a clock period) counts for that edge:
 *                   the grids play step 1 at once, the next clock step 2. So reset and clock
 *                   together start on step 1, whichever edge comes first.
 *           clk-G2  RST is G2's clock (G1 runs from CLK)
 *           rnd-G1 / rnd-G2 / rnd-12   a rising edge moves the cursor of G1 / G2 / both to a
 *                   random cell (in the interrupt: the next clock plays it)
 *   dual    two independent sides as in Buds: G1 runs from RST, G2 from CLK, each with its own
 *           edges, divider, steps, clock period and trigger ends. Reset: menu "Reset steps".
 * Each input's period is measured on its rising edges; a grid's gates follow the period of the
 * input that clocks it. A divided grid plays on the first edge after a reset, then every n-th.
 *
 * Timing: the pin-change interrupt handles both inputs, computes the step's hits right there
 * (8-bit arithmetic: no division, no 32-bit multiply) and switches the outputs of that edge in
 * one write; Timer2 (0.5 ms tick) ends every output's 10 ms trigger or gate. The main loop
 * computes the gate lengths ahead; the display and the menu never touch the timing.
 * Outputs (menu "Out"): trig = 10 ms triggers; gate = 80 / 50 / 30 % of the clock period for
 *   BD / SD / HH (5 % longer on odd-numbered, 5 % shorter on even-numbered steps, 3..800 ms);
 *   flip = every hit toggles its output.
 *
 * Encoder (EncoderButton: turn, press + turn, clicks, hold, press / release, idle):
 *   Maps:  turn = active cursor up / down, press + turn = left / right (fast = 2 or 4 cells),
 *          a pattern strip of the cell shows meanwhile; click = other grid active (the cursor
 *          pings), double click = cursor anchor, triple click = probability box, hold 0.75 s =
 *          menu. Holding shows a hint box with a bar that fills up to the menu.
 *   Menu and probability box: turn = move the highlight, click = edit (value box with a bar;
 *          turn = change, press + turn = jump to the lowest / highest value, click = done),
 *          press + turn on the list = quick change, hold = back, 10 s untouched = back to the
 *          maps. Reset steps asks first. Anchor and Probability are in the menu too.
 * Everything (cursors, anchor, probabilities, menu) is saved 3 s after the last change.
 *
 * Start screen "DualGrids / beta b1" for 1.5 s; the clock, RST and the outputs already run.
 */

// Configuration flags
//#define ENCODER_REVERSED
//#define ROTATE_PANEL

// The CI builds the reversed .hex with -DENCODER_REVERSED (REVERSE_ENCODER is accepted too).
#if defined(REVERSE_ENCODER) && !defined(ENCODER_REVERSED)
#define ENCODER_REVERSED
#endif

// The flags set the first-start values of the menu items OLED and Encoder. Settings saved by a
// build with other flags keep everything but these two (so a newly flashed variant does what it
// says).
#ifdef ROTATE_PANEL
#define BUILD_ROTATED 1
#else
#define BUILD_ROTATED 0
#endif
#ifdef ENCODER_REVERSED
#define BUILD_ENC_REVERSED 1
#else
#define BUILD_ENC_REVERSED 0
#endif
#define BUILD_FLAGS (BUILD_ROTATED | (BUILD_ENC_REVERSED << 1))

// Physical pins, panel the normal way up. "OLED 180" (menu, or ROTATE_PANEL) swaps the jacks in
// software: logical OUT1-3 / LED1-3 <-> physical OUT4-6 / LED4-6, CLK <-> RST. (libmodulove's
// rotated pin table has OUT4 on D1 instead of D5, so the outputs are set here.)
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
#define PB_D13 _BV(5)  // CLK in (panel normal), RST in (turned)
#define PB_D11 _BV(3)  // RST in (panel normal), CLK in (turned)

using namespace modulove;
using namespace arythmatik;

#define GRID_W 16
#define GRID_H 8
#define NUM_STEPS 32
#define MAX_W ((GRID_W - 1) * (GRID_H - 1))  // 105: the four corner weights of a cell add up to this
#define MAX_DIV 8
#define MAX_FILL 7
#define MAX_PROB 7

#define IN_RST 0                     // input numbers: the RST jack, the CLK jack
#define IN_CLK 1
#define CLK_PERIOD_MAX_US 2000000UL  // longer gaps don't count for the period; no edge for 2 s = no clock
#define DEFAULT_PERIOD_US 100000UL   // gate lengths before a clock was measured
#define RESET_WINDOW_US 5000UL       // a reset this soon after a clock edge counts for that edge
#define SAVE_DELAY_MS 3000           // an EEPROM write stalls an LGT8F ~46 ms: save once, later

// User interface timing (16-bit milliseconds in the main loop: every interval is far below 65 s).
#define REFRESH_MS 20        // at most 50 display frames per second
#define INTRO_MS 1500        // start screen
#define LONG_PRESS_MS 750    // hold: menu / back
#define HOLD_HINT_MS 300     // held this long without turning: the hint box with its bar
#define CLICK_MS_MAPS 250    // double / triple click window on the maps
#define CLICK_MS_MENU 120    // menu and probability box: single clicks only, so answer fast
#define IDLE_MS 10000        // menu / probability box untouched this long: back to the maps
#define PREVIEW_MS 1500      // pattern strip after a cursor move
#define MSG_MS 900           // message box
#define QUICK_MS 1200        // value box after a quick change (press + turn on the list)
#define LAMP_MS 60           // clock lamp blink
#define SWIPE_MS 160         // maps <-> menu
#define GROW_MS 120          // probability box opening
#define PING_MS 250          // cursor ping when the other grid becomes active
#define MENU_ROWS 7

// Timer2 = trigger and gate length: a CTC tick of 0.5 ms that runs while an output is timed
// (as in Fungi / Stitch). The tick starts in phase with the step when nothing was timed, so a
// trigger lasts 10 ms (9.5-10 ms when another output was still timed).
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
#define US_PER_TICK (1000000UL / T2_TICK_HZ)              // 500
#define TRIG_TICKS 20                                     // 10 ms
#define GATE_MIN_TICKS 6                                  // 3 ms
#define GATE_MAX_TICKS 1600                               // 800 ms

// Types first: the Arduino IDE puts its generated prototypes above the first function.
enum : uint8_t { CLK_LINKED, CLK_DUAL };
enum : uint8_t { RST_RESET, RST_CLK_G2, RST_RND_G1, RST_RND_G2, RST_RND_BOTH, RST_MODE_COUNT };
enum : uint8_t { OUT_TRIG, OUT_GATE, OUT_FLIP, OUT_MODE_COUNT };
enum : uint8_t { UI_MAPS, UI_MENU, UI_PROB };
enum : uint8_t { ANIM_NONE, ANIM_TO_MENU, ANIM_TO_MAPS, ANIM_GROW, ANIM_PING };
enum : uint8_t { MSG_NONE, MSG_ANCHOR_ON, MSG_ANCHOR_OFF, MSG_RESET, MSG_DUAL_RST };
enum : uint8_t {
  M_CLOCK, M_G1_DIV, M_G1_FILL, M_G2_DIV, M_G2_FILL, M_LENGTH, M_RST, M_OUT, M_ANCHOR, M_PROB,
  M_RESET, M_ROTATE, M_ENC, M_COUNT
};
enum : uint8_t { K_NUM, K_CHOICE, K_ACTION };

// One grid (shared between the interrupts and the main loop).
struct Grid {
  uint8_t x, y;      // cursor, 0..GRID_W - 1, 0..GRID_H - 1 (y = 0 at the top)
  uint8_t fill;      // 0..MAX_FILL
  uint8_t div;       // 1..MAX_DIV
  uint8_t prob[3];   // BD, SD, HH: 0..MAX_PROB
  uint8_t step;      // the step the next play plays, 0..seqLength - 1
  uint8_t clkCount;  // position inside the divider (0 = the next edge plays)
};

// Settings, saved in EEPROM as one block (EEPROM.put = one page swap on the LGT8F).
struct DualGridsSettings {
  char magic[4];        // "DGR1"
  uint8_t build;        // BUILD_FLAGS of the firmware that saved them
  uint8_t rotated;      // menu OLED: 0 / 180
  uint8_t encReversed;  // menu Encoder: fwd / rev
  uint8_t anchored;     // cursor anchor
  uint8_t clockMode;    // CLK_LINKED / CLK_DUAL
  uint8_t seqLength;    // 16 or 32
  uint8_t rstMode;
  uint8_t outMode;
  uint8_t x[2], y[2], fill[2], div[2];
  uint8_t prob[2][3];
};

// A menu item: name, value range (lo..hi), kind.
struct MenuItem {
  char name[12];
  uint8_t lo, hi, kind;
};

Arythmatik hw;

// --- EDM corner patterns (32 steps), bit 0 = BD, bit 1 = SD, bit 2 = HH ---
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

const MenuItem MENU[M_COUNT] PROGMEM = {
  { "Clock", 0, 1, K_CHOICE },
  { "G1 div", 1, MAX_DIV, K_NUM },
  { "G1 fill", 0, MAX_FILL, K_NUM },
  { "G2 div", 1, MAX_DIV, K_NUM },
  { "G2 fill", 0, MAX_FILL, K_NUM },
  { "Length", 0, 1, K_CHOICE },
  { "RST", 0, RST_MODE_COUNT - 1, K_CHOICE },
  { "Out", 0, OUT_MODE_COUNT - 1, K_CHOICE },
  { "Anchor", 0, 1, K_CHOICE },
  { "Probability", 0, 0, K_ACTION },
  { "Reset steps", 0, 0, K_ACTION },
  { "OLED", 0, 1, K_CHOICE },
  { "Encoder", 0, 1, K_CHOICE },
};
const char RST_NAMES[RST_MODE_COUNT][7] PROGMEM = { "reset", "clk-G2", "rnd-G1", "rnd-G2", "rnd-12" };
const char OUT_NAMES[OUT_MODE_COUNT][5] PROGMEM = { "trig", "gate", "flip" };

// Shared between the interrupts and the main loop.
volatile Grid grid[2] = {
  { 0, 0, 4, 1, { MAX_PROB, MAX_PROB, MAX_PROB }, 0, 0 },
  { GRID_W - 1, GRID_H - 1, 4, 1, { MAX_PROB, MAX_PROB, MAX_PROB }, 0, 0 }
};
volatile uint8_t clockMode = CLK_LINKED;
volatile uint8_t seqLength = NUM_STEPS;  // 16 or 32
volatile uint8_t rstMode = RST_RESET;
volatile uint8_t outMode = OUT_TRIG;
volatile uint8_t rotated = BUILD_ROTATED;  // jacks swapped (menu OLED 180)
volatile uint8_t outState;                 // logical outputs high, bit 0 = OUT1
volatile uint8_t timedMask;                // outputs Timer2 ends (trig / gate mode)
volatile uint8_t cursorMoves;              // +1 when RST moved a cursor (redraw)
volatile uint8_t edgeSeen;                 // bit n: input n had a rising edge since power-up
volatile uint8_t edgeCount[2];             // rising edges per input (low 8 bits): clock lamps
volatile uint32_t lastEdgeUs[2];           // last rising edge per input
volatile uint32_t periodUs[2] = { DEFAULT_PERIOD_US, DEFAULT_PERIOD_US };  // smoothed
volatile uint16_t gateTicks[2][3][2];      // gate lengths per grid, voice, even / odd step

// Interrupt-only state (the PCINT and Timer2 interrupts never interrupt each other).
uint16_t outTicks[6];   // Timer2 ticks until each timed output goes low
uint8_t pinsPrev;       // PINB at the last pin change
uint8_t lastClkFired;   // outputs the last CLK edge fired (a late reset replays that edge)
uint16_t rng = 0xACE1;  // xorshift16: probabilities and random cursors

// Main loop only.
uint8_t ui = UI_MAPS;
uint8_t activeGrid = 0;  // the grid the encoder moves on the maps
uint8_t menuFocus = M_CLOCK;
uint8_t menuTop = 0;
uint8_t probFocus = 0;  // 0..2 = G1 BD SD HH, 3..5 = G2
bool editing = false;   // menu / probability box: turning changes the value
bool confirming = false;  // Reset steps asks first
bool probFromMenu = false;
bool anchored = false;
bool encReversed = BUILD_ENC_REVERSED;
bool introOn = true;
bool redraw = true;
bool settingsDirty = false;
uint8_t anim = ANIM_NONE;
uint8_t msg = MSG_NONE;
uint8_t lampSeen[2];  // edgeCount the lamps last blinked for
// From the encoder callbacks (main loop: hw.eb.update()), handled in handleUi().
uint8_t clickCount = 0;
bool longPress = false, idleNow = false;
bool held = false, heldTurned = false;
int16_t rawY = 0, rawX = 0;      // detents, direction applied
int16_t turnY = 0, turnX = 0;    // detents with acceleration (cursor moves)
// 16-bit millisecond time stamps
uint16_t pressMs, lastTurnYMs, lastTurnXMs, animMs, msgMs, previewMs, quickMs, lampMs[2];
uint16_t settingsChangedAt, introAt;
bool previewOn = false, quickOn = false;

static inline uint16_t ms16() {
  return (uint16_t)millis();
}
static inline uint16_t since(uint16_t t) {
  return ms16() - t;
}

// ---------- outputs and steps (interrupt side) ----------

static inline uint16_t nextRand() {
  uint16_t x = rng;
  x ^= x << 7;
  x ^= x >> 9;
  x ^= x << 8;
  rng = x;
  return x;
}

// Six outputs and their LEDs, bit 0 = OUT1 (logical). FastGPIO writes are single sbi/cbi
// instructions: fast, and safe next to the main loop.
static void writeOutputs(uint8_t m) {
  if (rotated) m = ((m << 3) | (m >> 3)) & 0x3F;  // panel turned: OUT1-3 are the jacks OUT4-6
  PinOut1::setOutputValue(m & 0x01);
  PinLed1::setOutputValue(m & 0x01);
  PinOut2::setOutputValue(m & 0x02);
  PinLed2::setOutputValue(m & 0x02);
  PinOut3::setOutputValue(m & 0x04);
  PinLed3::setOutputValue(m & 0x04);
  PinOut4::setOutputValue(m & 0x08);
  PinLed4::setOutputValue(m & 0x08);
  PinOut5::setOutputValue(m & 0x10);
  PinLed5::setOutputValue(m & 0x10);
  PinOut6::setOutputValue(m & 0x20);
  PinLed6::setOutputValue(m & 0x20);
}

// The hits of one edge (bit 0 = OUT1) on the outputs, all in one write: triggers / gates go high
// now and Timer2 ends them (stepGrid() set their lengths); in flip mode each hit toggles its
// output. A trigger or gate that fires again while it is still high stays high and gets its full
// length again.
static void fireOutputs(uint8_t bits) {
  if (!bits) return;
  uint8_t m = outState;
  if (outMode == OUT_FLIP) {
    m ^= bits;
  } else {
    uint8_t was = timedMask;
    timedMask = was | bits;
    m |= bits;
    if (!was) {  // the tick starts in phase with this step
      TCNT2 = 0;
      TIFR2 = _BV(OCF2A);
      TIMSK2 = _BV(OCIE2A);
    }
  }
  outState = m;
  writeOutputs(m);
}

// ---------- grid map (the PC test compiles this part too) ----------

// The hits of cell (x, y) on step s (bit 0 = BD, 1 = SD, 2 = HH) before the probabilities. The
// four corner patterns are weighted by the cell's position (bilinear: the weights add up to
// MAX_W); a voice hits when the weights of the corners that have it reach the FILL threshold.
// 8-bit arithmetic only (the weights, their sums and the threshold are all <= 105).
static uint8_t mapHits(uint8_t x, uint8_t y, uint8_t fill, uint8_t s) {
  uint8_t mx = (GRID_W - 1) - x, my = (GRID_H - 1) - y;
  uint8_t wNW = mx * my, wNE = x * my, wSW = mx * y, wSE = x * y;
  uint8_t thr = (uint16_t)(MAX_W * (8 - fill)) >> 3;  // fill 0..7: 105..13
  const uint8_t *p = &cornerPatterns[0][s];
  uint8_t pNW = pgm_read_byte(p);
  uint8_t pNE = pgm_read_byte(p + NUM_STEPS);
  uint8_t pSW = pgm_read_byte(p + 2 * NUM_STEPS);
  uint8_t pSE = pgm_read_byte(p + 3 * NUM_STEPS);
  uint8_t hits = 0;
  for (uint8_t m = 1; m < 8; m <<= 1) {
    uint8_t sum = 0;
    if (pNW & m) sum += wNW;
    if (pNE & m) sum += wNE;
    if (pSW & m) sum += wSW;
    if (pSE & m) sum += wSE;
    if (sum >= thr) hits |= m;
  }
  return hits;
}

// A grid's hits on step s, with each voice's probability (7 = always, 0 = never, else n/8).
static uint8_t gridHits(volatile Grid &gr, uint8_t s) {
  uint8_t hits = mapHits(gr.x, gr.y, gr.fill, s);
  for (uint8_t v = 0, m = 1; v < 3; v++, m <<= 1) {
    if (!(hits & m)) continue;
    uint8_t pr = gr.prob[v];
    if (pr < MAX_PROB && !(pr && (uint8_t)(nextRand() >> 13) < pr)) hits &= ~m;
  }
  return hits;
}
// ---------- end of grid map ----------

// One clock edge for grid g: through the divider; on a step its hits and the lengths of their
// triggers / gates. Returns the hits on the outputs (bit 0 = OUT1); the caller fires them.
static uint8_t stepGrid(uint8_t g) {
  volatile Grid &gr = grid[g];
  uint8_t c = gr.clkCount;
  uint8_t hits = 0;
  if (c == 0) {
    uint8_t s = gr.step;
    hits = gridHits(gr, s);
    uint8_t n = s + 1;
    if (n >= seqLength) n = 0;
    gr.step = n;
    uint8_t mode = outMode;
    if (hits && mode != OUT_FLIP) {
      uint16_t *t = &outTicks[g ? 3 : 0];
      uint8_t par = s & 1;
      for (uint8_t v = 0; v < 3; v++) {
        if (hits & (1 << v)) t[v] = (mode == OUT_GATE) ? gateTicks[g][v][par] : TRIG_TICKS;
      }
    }
  }
  if (++c >= gr.div) c = 0;
  gr.clkCount = c;
  return g ? hits << 3 : hits;
}

static void randomCursor(uint8_t g) {
  uint16_t r = nextRand();
  grid[g].x = r >> 12;       // 0..15
  grid[g].y = (r >> 4) & 7;  // 0..7
  cursorMoves++;
}

// Rising edge on input i: its period (3/4 old + 1/4 new; a gap of 2 s or more doesn't count).
static void measure(uint8_t i, uint32_t now) {
  uint8_t bit = 1 << i;
  if (edgeSeen & bit) {
    uint32_t d = now - lastEdgeUs[i];
    if (d < CLK_PERIOD_MAX_US) {
      uint32_t p = periodUs[i];
      periodUs[i] = p - (p >> 2) + (d >> 2);
    }
  }
  edgeSeen |= bit;
  lastEdgeUs[i] = now;
  edgeCount[i]++;
}

// Linked clock: RST does what the menu item RST says. `now` = this edge.
static void onReset(uint32_t now) {
  uint8_t mode = rstMode;
  if (mode == RST_CLK_G2) {
    fireOutputs(stepGrid(1));
    return;
  }
  if (mode != RST_RESET) {
    if (mode != RST_RND_G2) randomCursor(0);
    if (mode != RST_RND_G1) randomCursor(1);
    return;
  }
  for (uint8_t g = 0; g < 2; g++) {
    grid[g].step = 0;
    grid[g].clkCount = 0;
  }
  if (!(edgeSeen & (1 << IN_CLK))) return;
  uint32_t ago = now - lastEdgeUs[IN_CLK];
  if (ago < RESET_WINDOW_US && ago < (periodUs[IN_CLK] >> 1)) {
    // The clock edge just before was this reset's downbeat: it plays step 1 now (its triggers
    // have gone out already; in flip mode its toggles are taken back).
    uint8_t b = stepGrid(0) | stepGrid(1);
    if (outMode == OUT_FLIP) {
      uint8_t m = outState ^ lastClkFired ^ b;
      outState = m;
      writeOutputs(m);
    } else {
      fireOutputs(b);
    }
    lastClkFired = b;
  }
}

// libmodulove's ISR(PCINT0_vect) calls this on every pin change of CLK or RST. Both inputs are
// handled here, RST first: a clock edge in the same interrupt then plays step 1 (linked) or both
// grids switch their outputs together (dual).
void onInputChange() {
  uint8_t pins = PINB;
  uint8_t rose = pins & ~pinsPrev;
  uint8_t changed = pins ^ pinsPrev;
  pinsPrev = pins;
  uint8_t clkBit = rotated ? PB_D11 : PB_D13;
  uint8_t rstBit = rotated ? PB_D13 : PB_D11;
  if (changed & clkBit) PinClkLed::setOutputValue(pins & clkBit);  // CLK LED mirrors CLK in
  bool r = rose & rstBit, c = rose & clkBit;
  if (!r && !c) return;
  uint32_t now = micros();
  if (clockMode == CLK_DUAL) {  // G1 from RST, G2 from CLK, each on its own
    uint8_t b = 0;
    if (r) {
      measure(IN_RST, now);
      b = stepGrid(0);
    }
    if (c) {
      measure(IN_CLK, now);
      b |= stepGrid(1);
    }
    fireOutputs(b);
    return;
  }
  if (r) {
    measure(IN_RST, now);
    onReset(now);
  }
  if (c) {
    measure(IN_CLK, now);
    uint8_t b = stepGrid(0);
    if (rstMode != RST_CLK_G2) b |= stepGrid(1);
    fireOutputs(b);
    lastClkFired = b;
  }
}

// End of the triggers and gates. The tick stops when no output is timed.
ISR(TIMER2_COMPA_vect) {
  uint8_t t = timedMask, ended = 0;
  uint8_t bit = 1;
  for (uint8_t ch = 0; ch < 6; ch++, bit <<= 1) {
    if (!(t & bit)) continue;
    if (outTicks[ch] && --outTicks[ch]) continue;
    ended |= bit;
  }
  if (ended) {
    t &= ~ended;
    timedMask = t;
    uint8_t m = outState & ~ended;
    outState = m;
    writeOutputs(m);
  }
  if (!t) TIMSK2 = 0;
}

// Start Timer2 (trigger ends) and the CLK/RST handler.
static void startClock() {
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    TIMSK2 = 0;  // Timer2: CTC tick, its interrupt is on only while an output is timed
    TCCR2A = _BV(WGM21);
    TCCR2B = T2_CS_BITS;
    OCR2A = T2_OCR;
    TCNT2 = 0;
    pinsPrev = PINB;
    hw.AttachClockHandler(onInputChange);  // libmodulove calls it on every CLK/RST pin change
  }
}

// ---------- clock sources and gate lengths (main loop) ----------

// The input that clocks grid g.
static uint8_t gridInput(uint8_t g) {
  if (clockMode == CLK_DUAL) return g ? IN_CLK : IN_RST;
  return (g && rstMode == RST_CLK_G2) ? IN_RST : IN_CLK;
}

// An edge on input i within the last 2 s.
static bool clockPresent(uint8_t i) {
  uint32_t t;
  uint8_t seen;
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    t = lastEdgeUs[i];
    seen = edgeSeen;
  }
  return (seen & (1 << i)) && micros() - t < CLK_PERIOD_MAX_US;
}

static uint16_t clampTicks(uint32_t t) {
  if (t < GATE_MIN_TICKS) return GATE_MIN_TICKS;
  if (t > GATE_MAX_TICKS) return GATE_MAX_TICKS;
  return (uint16_t)t;
}

// Gate mode: 80 / 50 / 30 % of the period for BD / SD / HH, 5 % longer on even and 5 % shorter
// on odd steps (counted from 0), 3..800 ms. Computed here, so the interrupt only looks them up.
static void updateGateTicks(uint8_t g, uint32_t p) {
  static const uint8_t PCT[3] PROGMEM = { 80, 50, 30 };
  uint16_t t[3][2];
  for (uint8_t v = 0; v < 3; v++) {
    uint32_t base = p * pgm_read_byte(&PCT[v]) / (US_PER_TICK * 100);
    uint32_t var = base / 20;
    t[v][0] = clampTicks(base + var);
    t[v][1] = clampTicks(base - var);
  }
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    for (uint8_t v = 0; v < 3; v++) {
      gateTicks[g][v][0] = t[v][0];
      gateTicks[g][v][1] = t[v][1];
    }
  }
}

// Keeps each grid's gate lengths on the period of the input that clocks it.
static void syncGateTicks() {
  static uint32_t used[2] = { 0, 0 };
  for (uint8_t g = 0; g < 2; g++) {
    uint32_t p;
    uint8_t i = gridInput(g);
    ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
      p = periodUs[i];
    }
    if (p != used[g]) {
      used[g] = p;
      updateGateTicks(g, p);
    }
  }
}

// ---------- settings ----------

static void settingsChanged() {
  settingsDirty = true;
  settingsChangedAt = ms16();
}

static uint8_t inRange(uint8_t v, uint8_t lo, uint8_t hi, uint8_t def) {
  return (v >= lo && v <= hi) ? v : def;
}

// Before the interrupts run: every field is checked on its own (a bad one keeps its default).
void loadSettings() {
  DualGridsSettings st;
  EEPROM.get(0, st);
  if (st.magic[0] != 'D' || st.magic[1] != 'G' || st.magic[2] != 'R' || st.magic[3] != '1') return;
  if (st.build == BUILD_FLAGS) {
    rotated = inRange(st.rotated, 0, 1, BUILD_ROTATED);
    encReversed = inRange(st.encReversed, 0, 1, BUILD_ENC_REVERSED);
  }
  anchored = st.anchored == 1;
  clockMode = inRange(st.clockMode, CLK_LINKED, CLK_DUAL, CLK_LINKED);
  seqLength = (st.seqLength == 16) ? 16 : NUM_STEPS;
  rstMode = inRange(st.rstMode, 0, RST_MODE_COUNT - 1, RST_RESET);
  outMode = inRange(st.outMode, 0, OUT_MODE_COUNT - 1, OUT_TRIG);
  for (uint8_t g = 0; g < 2; g++) {
    grid[g].x = inRange(st.x[g], 0, GRID_W - 1, grid[g].x);
    grid[g].y = inRange(st.y[g], 0, GRID_H - 1, grid[g].y);
    grid[g].fill = inRange(st.fill[g], 0, MAX_FILL, grid[g].fill);
    grid[g].div = inRange(st.div[g], 1, MAX_DIV, grid[g].div);
    for (uint8_t v = 0; v < 3; v++) grid[g].prob[v] = inRange(st.prob[g][v], 0, MAX_PROB, MAX_PROB);
  }
}

void saveSettings() {
  DualGridsSettings st;
  st.magic[0] = 'D';
  st.magic[1] = 'G';
  st.magic[2] = 'R';
  st.magic[3] = '1';
  st.build = BUILD_FLAGS;
  st.rotated = rotated;
  st.encReversed = encReversed;
  st.anchored = anchored;
  st.clockMode = clockMode;
  st.seqLength = seqLength;
  st.rstMode = rstMode;
  st.outMode = outMode;
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {  // RST can move a cursor meanwhile
    for (uint8_t g = 0; g < 2; g++) {
      st.x[g] = grid[g].x;
      st.y[g] = grid[g].y;
      st.fill[g] = grid[g].fill;
      st.div[g] = grid[g].div;
      for (uint8_t v = 0; v < 3; v++) st.prob[g][v] = grid[g].prob[v];
    }
  }
  EEPROM.put(0, st);  // one block (an LGT8F stalls ~46 ms per EEPROM write)
  settingsDirty = false;
}

// ---------- encoder callbacks (main loop, from hw.eb.update()) ----------

static int16_t detents(EncoderButton &eb) {
  int16_t inc = eb.increment();
  return encReversed ? inc : -inc;  // hw.eb is EncoderButton(2, 3); the other A-RYTH-MATIK firmware use (3, 2) as normal
}

// The original's acceleration for the cursors: x2 under 70 ms, x4 under 25 ms between detents.
static int16_t accelerate(int16_t inc, uint16_t &lastMs) {
  uint16_t d = since(lastMs);
  lastMs = ms16();
  if (d < 25) return inc * 4;
  if (d < 70) return inc * 2;
  return inc;
}

void onTurn(EncoderButton &eb) {
  int16_t d = detents(eb);
  rawY += d;
  turnY += accelerate(d, lastTurnYMs);
}

void onPressedTurn(EncoderButton &eb) {
  int16_t d = detents(eb);
  rawX += d;
  turnX += accelerate(d, lastTurnXMs);
  heldTurned = true;
}

void onClick(EncoderButton &eb) {
  clickCount = eb.clickCount();
}

void onLongPress(EncoderButton &) {
  longPress = true;
  held = false;
}

void onPressed(EncoderButton &) {
  held = true;
  heldTurned = false;
  pressMs = ms16();
}

void onReleased(EncoderButton &) {  // (also after press + turn)
  held = false;
  redraw = true;
}

void onIdle(EncoderButton &) {
  idleNow = true;
}

// ---------- user interface (main loop) ----------

static void setUi(uint8_t s) {
  ui = s;
  editing = false;
  confirming = false;
  quickOn = false;
  hw.eb.setMultiClickInterval(s == UI_MAPS ? CLICK_MS_MAPS : CLICK_MS_MENU);
  redraw = true;
}

static void startAnim(uint8_t a) {
  anim = a;
  animMs = ms16();
  redraw = true;
}

static void showMsg(uint8_t m) {
  msg = m;
  msgMs = ms16();
  redraw = true;
}

static int8_t wrapAdd(int8_t v, int16_t d, int8_t n) {
  int16_t r = (int16_t)v + d;
  while (r < 0) r += n;
  while (r >= n) r -= n;
  return (int8_t)r;
}

static int8_t clampAdd(int8_t v, int16_t d, int8_t lo, int8_t hi) {
  int16_t r = (int16_t)v + d;
  return (int8_t)((r < lo) ? lo : (r > hi) ? hi : r);
}

// Cursor of the active grid; anchored: both cursors by the same amount, wrapping at the edges so
// their offset stays. The pattern strip of the cell shows for a moment.
static void moveCursors(int16_t dx, int16_t dy) {
  uint8_t a = activeGrid;
  bool moved = false;
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {  // RST can move a cursor too
    if (anchored) {
      int8_t ax = wrapAdd(grid[a].x, dx, GRID_W), ay = wrapAdd(grid[a].y, dy, GRID_H);
      if (ax != grid[a].x || ay != grid[a].y) {
        for (uint8_t g = 0; g < 2; g++) {
          grid[g].x = wrapAdd(grid[g].x, dx, GRID_W);
          grid[g].y = wrapAdd(grid[g].y, dy, GRID_H);
        }
        moved = true;
      }
    } else {
      int8_t ax = clampAdd(grid[a].x, dx, 0, GRID_W - 1), ay = clampAdd(grid[a].y, dy, 0, GRID_H - 1);
      if (ax != grid[a].x || ay != grid[a].y) {
        grid[a].x = ax;
        grid[a].y = ay;
        moved = true;
      }
    }
  }
  previewOn = true;
  previewMs = ms16();
  redraw = true;
  if (moved) settingsChanged();
}

static void resetSequencer() {
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    for (uint8_t g = 0; g < 2; g++) {
      grid[g].step = 0;
      grid[g].clkCount = 0;
    }
  }
}

static uint8_t itemLo(uint8_t i) {
  return pgm_read_byte(&MENU[i].lo);
}
static uint8_t itemHi(uint8_t i) {
  return pgm_read_byte(&MENU[i].hi);
}
static uint8_t itemKind(uint8_t i) {
  return pgm_read_byte(&MENU[i].kind);
}
static bool itemLocked(uint8_t i) {  // RST clocks G1 in dual mode
  return i == M_RST && clockMode == CLK_DUAL;
}

static uint8_t itemValue(uint8_t i) {
  switch (i) {
    case M_CLOCK: return clockMode;
    case M_G1_DIV: return grid[0].div;
    case M_G1_FILL: return grid[0].fill;
    case M_G2_DIV: return grid[1].div;
    case M_G2_FILL: return grid[1].fill;
    case M_LENGTH: return seqLength == NUM_STEPS;
    case M_RST: return rstMode;
    case M_OUT: return outMode;
    case M_ANCHOR: return anchored;
    case M_ROTATE: return rotated;
    case M_ENC: return encReversed;
    default: return 0;
  }
}

static void setItem(uint8_t i, uint8_t v) {
  switch (i) {
    case M_CLOCK:
      ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {  // the dividers start over with the new sources
        clockMode = v;
        grid[0].clkCount = 0;
        grid[1].clkCount = 0;
      }
      break;
    case M_G1_DIV: grid[0].div = v; break;
    case M_G1_FILL: grid[0].fill = v; break;
    case M_G2_DIV: grid[1].div = v; break;
    case M_G2_FILL: grid[1].fill = v; break;
    case M_LENGTH:
      ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
        uint8_t len = v ? NUM_STEPS : 16;
        seqLength = len;
        for (uint8_t g = 0; g < 2; g++) {
          if (grid[g].step >= len) grid[g].step = 0;
        }
      }
      break;
    case M_RST:
      ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
        rstMode = v;
        grid[0].clkCount = 0;
        grid[1].clkCount = 0;
      }
      break;
    case M_OUT:
      ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {  // new mode, all outputs low, no timers
        outMode = v;
        TIMSK2 = 0;
        timedMask = 0;
        outState = 0;
        writeOutputs(0);
      }
      break;
    case M_ANCHOR: anchored = v; break;
    case M_ROTATE:
      ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
        rotated = v;
        writeOutputs(outState);  // the outputs move to their jacks on the turned panel
      }
      hw.display.setRotation(v ? 2 : 0);
      break;
    case M_ENC: encReversed = v; break;
  }
  settingsChanged();
  redraw = true;
}

// Turn d detents on an item: numbers stop at their ends, choices go round (one per turn, as in
// the original); jump = to the lowest / highest value.
static void changeItem(uint8_t i, int16_t d, bool jump) {
  if (itemKind(i) == K_ACTION || itemLocked(i) || !d) return;
  uint8_t lo = itemLo(i), hi = itemHi(i), v = itemValue(i), n;
  if (jump) {
    n = (d > 0) ? hi : lo;
  } else if (itemKind(i) == K_NUM) {
    n = clampAdd(v, d, lo, hi);
  } else {
    n = (d > 0) ? ((v < hi) ? v + 1 : lo) : ((v > lo) ? v - 1 : hi);
  }
  if (n != v) setItem(i, n);
}

static void openProb(bool fromMenu) {
  probFromMenu = fromMenu;
  setUi(UI_PROB);
  startAnim(ANIM_GROW);
}

static void backToMaps() {
  bool fromMenu = (ui == UI_MENU);
  setUi(UI_MAPS);
  if (fromMenu) startAnim(ANIM_TO_MAPS);
}

static void menuClick() {
  if (confirming) {  // second click on Reset steps: yes
    confirming = false;
    resetSequencer();
    showMsg(MSG_RESET);
    return;
  }
  if (menuFocus == M_PROB) {
    openProb(true);
  } else if (menuFocus == M_RESET) {
    confirming = true;
  } else if (itemLocked(menuFocus)) {
    showMsg(MSG_DUAL_RST);
  } else {
    editing = !editing;
  }
  redraw = true;
}

static void menuTurn(int16_t d, bool pressed) {
  redraw = true;
  if (confirming) {  // turning answers no
    confirming = false;
    return;
  }
  if (editing) {
    changeItem(menuFocus, d, pressed);
  } else if (pressed) {  // quick change without opening the value box
    if (itemKind(menuFocus) == K_ACTION || itemLocked(menuFocus)) return;
    changeItem(menuFocus, d, false);
    quickOn = true;
    quickMs = ms16();
  } else {
    menuFocus = clampAdd(menuFocus, d, 0, M_COUNT - 1);
    quickOn = false;
    if (menuFocus < menuTop) menuTop = menuFocus;
    if (menuFocus >= menuTop + MENU_ROWS) menuTop = menuFocus - MENU_ROWS + 1;
  }
}

static void probTurn(int16_t d, bool pressed) {
  redraw = true;
  if (!editing && !pressed) {
    probFocus = clampAdd(probFocus, d, 0, 5);
    return;
  }
  volatile uint8_t &p = grid[probFocus / 3].prob[probFocus % 3];
  uint8_t n = (editing && pressed) ? ((d > 0) ? MAX_PROB : 0) : clampAdd(p, d, 0, MAX_PROB);
  if (n != p) {
    p = n;
    settingsChanged();
  }
}

// Clicks, hold, idle and turns, as the encoder callbacks left them.
static void handleUi() {
  if (idleNow) {
    idleNow = false;
    if (ui != UI_MAPS) backToMaps();
  }
  if (longPress) {
    longPress = false;
    clickCount = 0;
    rawX = rawY = turnX = turnY = 0;
    if (ui == UI_MAPS) {
      setUi(UI_MENU);
      startAnim(ANIM_TO_MENU);
    } else if (ui == UI_PROB && probFromMenu) {
      setUi(UI_MENU);
    } else {
      backToMaps();
    }
    return;
  }
  uint8_t clicks = clickCount;
  clickCount = 0;
  int16_t ry = rawY, rx = rawX, dy = turnY, dx = turnX;
  rawY = rawX = turnY = turnX = 0;

  if (ui == UI_MAPS) {
    if (clicks == 1) {
      activeGrid ^= 1;
      startAnim(ANIM_PING);
    } else if (clicks == 2) {
      anchored = !anchored;
      settingsChanged();
      showMsg(anchored ? MSG_ANCHOR_ON : MSG_ANCHOR_OFF);
    } else if (clicks == 3) {
      openProb(false);
    }
    if (dx || dy) moveCursors(dx, dy);
  } else if (ui == UI_MENU) {
    if (clicks) menuClick();
    if (ry) menuTurn(ry, false);
    if (rx) menuTurn(rx, true);
  } else {
    if (clicks) {
      editing = !editing;
      redraw = true;
    }
    if (ry) probTurn(ry, false);
    if (rx) probTurn(rx, true);
  }
}

// ---------- display ----------

// Split screen: left half G1, right half G2, divided by a line at x = 63 (solid: linked clock,
// dashed: dual). Each half is the 16 x 8 map as dots, 4 px apart across and 8 px down; the
// cursor is 3 x 3. Above the map, next to the divider, each grid's clock lamp.
#define SPLIT_DIVIDER_X 63
#define SPLIT_SPACING_X 4
#define SPLIT_SPACING_Y 8
#define SPLIT_START_Y 4
#define SPLIT_START_X_LEFT 1
#define SPLIT_START_X_RIGHT 65

enum : uint8_t { CURSOR_ACTIVE, CURSOR_OTHER, CURSOR_ANCHORED };

static int16_t cellX(uint8_t g, uint8_t x) {
  return (g ? SPLIT_START_X_RIGHT : SPLIT_START_X_LEFT) + x * SPLIT_SPACING_X;
}
static int16_t cellY(uint8_t y) {
  return SPLIT_START_Y + y * SPLIT_SPACING_Y;
}

static void drawHalfGrid(int16_t ox, uint8_t g, uint8_t cx, uint8_t cy, uint8_t style) {
  Adafruit_SSD1306 &d = hw.display;
  for (uint8_t y = 0; y < GRID_H; y++) {
    for (uint8_t x = 0; x < GRID_W; x++) d.drawPixel(ox + cellX(g, x), cellY(y), WHITE);
  }
  int16_t px = ox + cellX(g, cx), py = cellY(cy);
  switch (style) {
    case CURSOR_ACTIVE:  // filled
      d.fillRect(px - 1, py - 1, 3, 3, WHITE);
      break;
    case CURSOR_OTHER:  // hollow (the map's dot in the middle cleared: else it looks filled)
      d.drawRect(px - 1, py - 1, 3, 3, WHITE);
      d.drawPixel(px, py, BLACK);
      break;
    default:  // anchored: four corners and the centre
      d.drawPixel(px - 1, py - 1, WHITE);
      d.drawPixel(px + 1, py - 1, WHITE);
      d.drawPixel(px, py, WHITE);
      d.drawPixel(px - 1, py + 1, WHITE);
      d.drawPixel(px + 1, py + 1, WHITE);
      break;
  }
}

// Clock lamp of grid g: a short line while its input has a clock (an edge within 2 s), a bigger
// block for a moment on each edge.
static void drawLamp(int16_t ox, uint8_t g) {
  uint8_t i = gridInput(g);
  int16_t x = ox + (g ? 65 : 57);
  if (since(lampMs[g]) < LAMP_MS) {  // (updateTimers() starts the blink)
    hw.display.fillRect(x, 0, 5, 2, WHITE);
  } else if (clockPresent(i)) {
    hw.display.drawFastHLine(x, 0, 5, WHITE);
  }
}

static void drawGridMap(int16_t ox) {
  Adafruit_SSD1306 &d = hw.display;
  uint8_t cx[2], cy[2];
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    for (uint8_t g = 0; g < 2; g++) {
      cx[g] = grid[g].x;
      cy[g] = grid[g].y;
    }
  }
  if (clockMode == CLK_DUAL) {
    for (uint8_t y = 0; y < 64; y += 4) d.drawFastVLine(ox + SPLIT_DIVIDER_X, y, 2, WHITE);
  } else {
    d.drawFastVLine(ox + SPLIT_DIVIDER_X, 0, 64, WHITE);
  }
  for (uint8_t g = 0; g < 2; g++) {
    // Anchored wins over active / other: that they move together matters more at a glance.
    uint8_t style = anchored ? CURSOR_ANCHORED : (g == activeGrid && ui == UI_MAPS) ? CURSOR_ACTIVE : CURSOR_OTHER;
    drawHalfGrid(ox, g, cx[g], cy[g], style);
    drawLamp(ox, g);
  }
}

// Pattern strip of the active cell across the screen (at the bottom, or at the top when the
// cursor is in the lower half): BD, SD, HH per step; a thin mark = probability below 7, none =
// probability 0. The line below the rows marks the step that played last.
static void drawPreview() {
  Adafruit_SSD1306 &d = hw.display;
  uint8_t g = activeGrid, x, y, f, st, pr[3];
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    x = grid[g].x;
    y = grid[g].y;
    f = grid[g].fill;
    st = grid[g].step;
    for (uint8_t v = 0; v < 3; v++) pr[v] = grid[g].prob[v];
  }
  bool bottom = y < GRID_H / 2;
  int16_t c = bottom ? 52 : 0;
  d.fillRect(0, bottom ? 51 : 0, 128, 13, BLACK);
  d.drawFastHLine(0, bottom ? 51 : 12, 128, WHITE);
  uint8_t len = seqLength, pitch = 128 / len;
  for (uint8_t s = 0; s < len; s++) {
    uint8_t h = mapHits(x, y, f, s);
    for (uint8_t v = 0; v < 3; v++) {
      if ((h & (1 << v)) && pr[v]) d.fillRect(s * pitch, c + 1 + 3 * v, pitch - 1, pr[v] >= MAX_PROB ? 2 : 1, WHITE);
    }
  }
  uint8_t last = (st ? st : len) - 1;
  d.drawFastHLine(last * pitch, c + 10, pitch - 1, WHITE);
}

static void drawBox(int16_t x, int16_t y, int16_t w, int16_t h) {
  hw.display.fillRect(x, y, w, h, BLACK);
  hw.display.drawRect(x, y, w, h, WHITE);
}

static void printCentered(const __FlashStringHelper *s, int16_t y) {
  hw.display.setCursor(64 - 3 * strlen_P((const char *)s), y);
  hw.display.print(s);
}

static const __FlashStringHelper *msgText(uint8_t m) {
  switch (m) {
    case MSG_ANCHOR_ON: return F("ANCHOR ON");
    case MSG_ANCHOR_OFF: return F("ANCHOR OFF");
    case MSG_RESET: return F("STEPS RESET");
    default: return F("dual: RST = G1 clock");
  }
}

static void drawMsg() {
  drawBox(2, 24, 124, 15);
  printCentered(msgText(msg), 28);
}

// Segment bar: segs segments in w px; filled = the first v (numbers) or only number v (choices).
static void drawBar(int16_t x, int16_t y, int16_t w, uint8_t segs, uint8_t v, bool level) {
  int16_t sw = w / segs;
  for (uint8_t i = 0; i < segs; i++) {
    bool on = level ? (i < v) : (i == v);
    if (on) {
      hw.display.fillRect(x + i * sw, y, sw - 2, 5, WHITE);
    } else {
      hw.display.drawRect(x + i * sw, y, sw - 2, 5, WHITE);
    }
  }
}

static void valueText(uint8_t i, uint8_t v, char *b) {
  const char *s;
  switch (i) {
    case M_G1_DIV:
    case M_G2_DIV:
      b[0] = '/';
      b[1] = '0' + v;
      b[2] = 0;
      return;
    case M_G1_FILL:
    case M_G2_FILL:
      b[0] = '0' + v;
      b[1] = 0;
      return;
    case M_CLOCK: s = v ? PSTR("dual") : PSTR("linked"); break;
    case M_LENGTH: s = v ? PSTR("32") : PSTR("16"); break;
    case M_RST: s = itemLocked(i) ? PSTR("G1 clk") : RST_NAMES[v]; break;
    case M_OUT: s = OUT_NAMES[v]; break;
    case M_ANCHOR: s = v ? PSTR("on") : PSTR("off"); break;
    case M_ROTATE: s = v ? PSTR("180") : PSTR("0"); break;
    case M_ENC: s = v ? PSTR("rev") : PSTR("fwd"); break;
    default: s = PSTR("\x10"); break;  // an action: arrow
  }
  strcpy_P(b, s);
}

// Value box of a menu item: name, value (with arrows while editing) and its bar.
static void drawValueBox(uint8_t i, int16_t y0) {
  Adafruit_SSD1306 &d = hw.display;
  char b[8];
  uint8_t v = itemValue(i);
  valueText(i, v, b);
  drawBox(0, y0, 128, 24);
  d.setCursor(4, y0 + 4);
  d.print((const __FlashStringHelper *)MENU[i].name);
  uint8_t n = strlen(b) + (editing ? 4 : 0);
  d.setCursor(124 - 6 * n, y0 + 4);
  if (editing) d.print(F("\x11 "));
  d.print(b);
  if (editing) d.print(F(" \x10"));
  bool num = itemKind(i) == K_NUM;
  uint8_t hi = itemHi(i);
  drawBar(4, y0 + 15, 122, num ? hi : hi + 1, v, num);
}

// What the encoder does now, for the header line of the menu.
static const __FlashStringHelper *menuHint() {
  if (confirming) return F("click: yes  turn: no");
  if (editing) return F("\x1b\x1a change  click: ok");
  switch (menuFocus) {
    case M_CLOCK: return clockMode == CLK_DUAL ? F("dual: RST\x1aG1 CLK\x1aG2") : F("linked: CLK\x1aG1+G2");
    case M_ANCHOR: return F("click: edit  maps: 2x");
    case M_PROB: return F("click: open  maps: 3x");
    case M_RESET: return F("click: reset steps");
    default: return itemLocked(menuFocus) ? F("dual: RST = G1 clock") : F("\x18\x19 move  click: edit");
  }
}

static void drawMenu(int16_t ox) {
  Adafruit_SSD1306 &d = hw.display;
  d.setCursor(ox + 1, 0);
  d.print(menuHint());
  for (uint8_t row = 0; row < MENU_ROWS; row++) {
    uint8_t i = menuTop + row;
    if (i >= M_COUNT) break;
    int16_t y = 8 + row * 8;
    bool focus = (i == menuFocus);
    if (focus) d.fillRect(ox, y, 125, 8, WHITE);
    d.setTextColor(focus ? BLACK : WHITE);
    d.setCursor(ox + 2, y);
    d.print((const __FlashStringHelper *)MENU[i].name);
    char b[8];
    valueText(i, itemValue(i), b);
    d.setCursor(ox + 123 - 6 * strlen(b), y);
    d.print(b);
    d.setTextColor(WHITE);
  }
  // scroll bar
  int16_t th = 56 * MENU_ROWS / M_COUNT;
  int16_t ty = 8 + (56 - th) * menuTop / (M_COUNT - MENU_ROWS);
  d.fillRect(ox + 126, ty, 2, th, WHITE);
  if (ox) return;  // (swiping)
  bool lower = menuFocus - menuTop >= 4;  // the box goes where the highlight isn't
  int16_t y0 = lower ? 9 : 40;
  if (confirming) {
    drawBox(0, y0, 128, 24);
    d.setCursor(4, y0 + 4);
    d.print(F("Reset steps?"));
    d.setCursor(4, y0 + 13);
    d.print(F("both grids to step 1"));
  } else if (editing || (quickOn && since(quickMs) < QUICK_MS)) {
    drawValueBox(menuFocus, y0);
  }
}

static void printProb(uint8_t p) {
  if (p >= MAX_PROB) {
    hw.display.print(F("always"));
  } else if (!p) {
    hw.display.print(F("never"));
  } else {
    hw.display.print(p);
    hw.display.print(F("/8"));
  }
}

// Probability box on top of the maps: per voice 0..7 for both grids; the highlight is framed
// (turn moves it) or filled (editing: turn changes the value). grow < 256: opening.
static void drawProbBox(uint16_t grow) {
  Adafruit_SSD1306 &d = hw.display;
  const int16_t boxX = 14, boxY = 6, boxW = 100, boxH = 52;
  if (grow < 256) {
    int16_t w = (uint32_t)boxW * grow >> 8, h = (uint32_t)boxH * grow >> 8;
    if (w > 2 && h > 2) drawBox(64 - w / 2, 32 - h / 2, w, h);
    return;
  }
  drawBox(boxX, boxY, boxW, boxH);
  uint8_t g = probFocus / 3, v = probFocus % 3;
  uint8_t p = grid[g].prob[v];
  if (editing) {  // "G2 SD 5/8"
    d.setCursor(boxX + 8, boxY + 3);
    d.print(g ? F("G2 ") : F("G1 "));
    d.print(v == 0 ? F("BD ") : v == 1 ? F("SD ") : F("HH "));
    printProb(p);
  } else {
    d.setCursor(boxX + 38, boxY + 3);
    d.print(F("PROB"));
  }
  d.setCursor(boxX + 32, boxY + 13);
  d.print(F("G1  G2"));
  for (uint8_t r = 0; r < 3; r++) {
    int16_t rowY = boxY + 22 + r * 8;
    d.setCursor(boxX + 8, rowY);
    d.print(r == 0 ? F("BD:") : r == 1 ? F("SD:") : F("HH:"));
    for (uint8_t c = 0; c < 2; c++) {
      int16_t x = boxX + 36 + 30 * c;
      bool focus = (c == g && r == v);
      if (focus && editing) {
        d.fillRect(x - 3, rowY - 1, 11, 9, WHITE);
        d.setTextColor(BLACK);
      } else if (focus) {
        d.drawRect(x - 3, rowY - 1, 11, 9, WHITE);
      }
      d.setCursor(x, rowY);
      d.print(grid[c].prob[r]);
      d.setTextColor(WHITE);
    }
  }
  drawBar(boxX + 8, boxY + 46, 86, MAX_PROB, p, true);
}

// Held without turning: what turning does now, and a bar that fills up to the long press.
static void drawHoldBox() {
  Adafruit_SSD1306 &d = hw.display;
  bool maps = (ui == UI_MAPS);
  int16_t h = maps ? 38 : 28;
  drawBox(4, 32 - h / 2, 120, h);
  int16_t y = 32 - h / 2 + 5;
  d.setCursor(9, y);
  if (maps) {
    d.print(F("turn: cursor \x1b \x1a"));
  } else if (editing) {
    d.print(F("turn: min / max"));
  } else {
    d.print(F("turn: quick change"));
  }
  d.setCursor(9, y + 10);
  d.print(maps ? F("menu") : F("back"));
  uint16_t t = since(pressMs) - HOLD_HINT_MS;
  int16_t w = (uint32_t)t * 78 / (LONG_PRESS_MS - HOLD_HINT_MS);
  if (w > 78) w = 78;
  d.drawRect(38, y + 10, 80, 7, WHITE);
  d.fillRect(39, y + 11, w, 5, WHITE);
  if (maps) {
    d.setCursor(9, y + 20);
    d.print(F("2x anchor  3x prob"));
  }
}

static void drawIntro() {
  Adafruit_SSD1306 &d = hw.display;
  d.setTextSize(2);
  d.setCursor(10, 18);
  d.print(F("DualGrids"));
  d.setTextSize(1);
  d.setCursor(43, 42);
  d.print(F("beta b1"));
}

// Draw the current state and send it. False = not shown (display bus guard: try again).
static bool drawScreen() {
  Adafruit_SSD1306 &d = hw.display;
  d.clearDisplay();
  d.setTextSize(1);
  d.setTextColor(WHITE);
  d.setTextWrap(false);
  uint16_t t = since(animMs);
  if (introOn) {
    drawIntro();
  } else if (anim == ANIM_TO_MENU || anim == ANIM_TO_MAPS) {  // swipe: maps left, menu right
    int16_t ox = (int16_t)((uint32_t)128 * t / SWIPE_MS);
    if (ox > 128) ox = 128;
    if (anim == ANIM_TO_MENU) ox = 128 - ox;
    drawGridMap(ox - 128);
    drawMenu(ox);
  } else if (ui == UI_MENU) {
    drawMenu(0);
  } else {
    drawGridMap(0);
    if (ui == UI_PROB) {
      drawProbBox(anim == ANIM_GROW ? (uint16_t)((uint32_t)t * 256 / GROW_MS) : 256);
    } else {
      if (previewOn) drawPreview();
      if (anim == ANIM_PING) {  // a ring grows around the newly active cursor
        int16_t r = 2 + 6 * t / PING_MS;
        d.drawRect(cellX(activeGrid, grid[activeGrid].x) - r, cellY(grid[activeGrid].y) - r, 2 * r + 1, 2 * r + 1, WHITE);
      }
    }
  }
  if (!introOn && msg != MSG_NONE) drawMsg();
  if (!introOn && held && !heldTurned && since(pressMs) >= HOLD_HINT_MS) drawHoldBox();
  return i2cGuardShow(d);
}

// Which overlays and animations need the next frame (and which ended).
static void updateTimers() {
  uint16_t t = since(animMs);
  uint16_t len = (anim == ANIM_GROW) ? GROW_MS : (anim == ANIM_PING) ? PING_MS : SWIPE_MS;
  if (anim != ANIM_NONE) {
    if (t >= len) anim = ANIM_NONE;  // (one more frame: the final state)
    redraw = true;
  }
  if (msg != MSG_NONE && since(msgMs) >= MSG_MS) {
    msg = MSG_NONE;
    redraw = true;
  }
  if (quickOn && since(quickMs) >= QUICK_MS) {
    quickOn = false;
    redraw = true;
  }
  if (previewOn) {
    static uint8_t shownStep;
    uint8_t s = grid[activeGrid].step;
    if (since(previewMs) >= PREVIEW_MS) {
      previewOn = false;
      redraw = true;
    } else if (s != shownStep) {  // the playhead moved
      shownStep = s;
      redraw = true;
    }
  }
  if (held && !heldTurned && since(pressMs) >= HOLD_HINT_MS) redraw = true;  // the bar grows
  // Clock lamps: a blink on every edge of a grid's input, and a frame when it ends.
  if (ui != UI_MENU) {
    for (uint8_t g = 0; g < 2; g++) {
      uint8_t e = edgeCount[gridInput(g)];
      if (e != lampSeen[g]) {
        lampSeen[g] = e;
        lampMs[g] = ms16();
        redraw = true;
      } else if (since(lampMs[g]) < LAMP_MS + REFRESH_MS) {
        redraw = true;
      }
    }
  }
}

void setup() {
  loadSettings();
  updateGateTicks(0, DEFAULT_PERIOD_US);
  updateGateTicks(1, DEFAULT_PERIOD_US);

  i2cGuardBegin();  // a stuck display bus can no longer freeze the module
  hw.Init();        // (config.RotatePanel stays false: the panel rotation is done here)
  hw.display.setRotation(rotated ? 2 : 0);

  // Outputs and LEDs as outputs, all low.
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

  uint32_t seed = chipRandomSeed();
  uint16_t r = (uint16_t)seed ^ (uint16_t)(seed >> 16);
  if (r) rng = r;  // (xorshift must not start at 0)

  // libmodulove's encoder (D2/D3, switch D12).
  hw.eb.setLongClickDuration(LONG_PRESS_MS);
  hw.eb.setMultiClickInterval(CLICK_MS_MAPS);
  hw.eb.setIdleTimeout(IDLE_MS);
  hw.eb.setEncoderHandler(onTurn);
  hw.eb.setEncoderPressedHandler(onPressedTurn);
  hw.eb.setClickHandler(onClick);
  hw.eb.setLongPressHandler(onLongPress);
  hw.eb.setPressedHandler(onPressed);
  hw.eb.setReleasedHandler(onReleased);
  hw.eb.setEncoderReleasedHandler(onReleased);
  hw.eb.setIdleHandler(onIdle);

  startClock();  // clock, reset and the outputs run from here on (also during the start screen)
  introAt = ms16();
}

void loop() {
  static uint16_t lastDrawMs;
  static uint8_t shownMoves;

  hw.eb.update();

  bool input = clickCount || longPress || idleNow || rawY || rawX || turnY || turnX;
  if (input || held) {
    if (introOn) {  // an encoder action ends the start screen (and does what it always does)
      introOn = false;
      redraw = true;
    }
    if (input) handleUi();
  }
  if (introOn && since(introAt) >= INTRO_MS) {
    introOn = false;
    redraw = true;
  }

  syncGateTicks();

  uint8_t moves = cursorMoves;
  if (moves != shownMoves) {  // RST moved a cursor
    shownMoves = moves;
    redraw = true;
  }
  if (!introOn) updateTimers();

  // Save when no trigger or gate is high (the LGT8F's ~46 ms stall would make it longer), at the
  // latest 2 s later.
  uint16_t dirtyFor = since(settingsChangedAt);
  if (settingsDirty && dirtyFor >= SAVE_DELAY_MS && (!timedMask || dirtyFor >= SAVE_DELAY_MS + 2000)) {
    saveSettings();
  }

  if (redraw && since(lastDrawMs) >= REFRESH_MS) {
    redraw = false;
    lastDrawMs = ms16();
    if (!drawScreen()) redraw = true;  // display bus guard skipped it: try again
  }
}
