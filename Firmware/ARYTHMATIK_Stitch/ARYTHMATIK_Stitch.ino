/**
 * ARYTHMATIK_Gate-seq2 aka "STITCH" is a U8x8 based text-only, lean sequencer firmware.
 *
 * NEW
 * - Output Mode: Trigger(10ms) / Gate / Flip-Flop
 *   • Bottom menu item: OUT:TRG / OUT:GAT / OUT:FF
 *   • Serial: T0 (TRG), T1 (GAT), T2 (FF)
 *   • Persisted in EEPROM
  *
 * Existing goodies:
 * - U8x8 (U8g2) text driver (no framebuffer) -> fast & tiny
 * - Tight timing: PCINT for EXT clock, Timer1 for INT clock, direct port writes
 *   • Steps, RST actions, AUTO repeat/switch/fill changes and the end of the 10 ms
 *     triggers (Timer2) all happen in interrupts: OLED updates do not move any output
 * - MANUAL edit + AUTO preset banks (TECH, DUB, HOUSE, HALF) + GENERATIVE
 * - Double-length presets: BASE[0..5] + FILL[6..11]
 * - Fill system (periodic 1/2/4/8/16, one-shot via RST=Fill)
 * - GEN/MUT one-shots + RST jack live override (Reset/Fill/Gen/Mut)
 * - Secret menu: ROT/ENC/CLK/RIN defaults + SAVE(Hold)/FACT(Hold)
 *   ROT (panel upside down: display, jacks) and ENC (encoder direction) are the module setup
 *   shared with the other firmwares (ModuleSetup.h, EEPROM byte 1000)
 * - Serial @115200 mini protocol:
 *     P?                           -> P=hhhh,hhhh,hhhh,hhhh,hhhh,hhhh
 *     P=hhhh,...                   -> load pattern + save
 *     C?                           -> C=bpm,clk,mode,style,fill,rep,sw,enc,oled,rst,fper,out
 *     B###                         -> BPM 60..240
 *     K0/1                         -> Clock 0=EXT,1=INT
 *     M0/1                         -> Mode  0=MAN,1=AUTO
 *     S0..4                        -> Style 0..3 banks, 4=GEN
 *     F0/1                         -> Fill enable
 *     R0..4                        -> Repeat token (4/8/16/32/ET)
 *     W0..4                        -> Switch span (2/4/8/16/ET)
 *     E0/1                         -> Encoder dir 0=CW,1=CCW
 *     O0/1                         -> OLED flip 0/180
 *     N0..3                        -> Default RST jack action (persisted)
 *     T0/1/2                       -> Output mode TRG/GAT/FF
 *     G / U                        -> one-shot Generate / Mutate
 *     D0 / D1                      -> Debug off/on
 *     X                            -> simulate RST edge with current (live) IN action
 *     Q                            -> Factory reset
 *
 * Board: Arduino Nano (ATmega328P)
 * Libs : U8g2 (U8x8), EncoderButton
 */

#include <Arduino.h>
#include "LGT8F_Compat.h"  // Nano + LGT8F328P from one .hex (chip setup, EEPROM)
// Module setup byte (EEPROM address 1000, shared by all firmwares): encoder direction and panel
// orientation. Stitch draws with U8x8, so only the plain parts of the header are used here
// (msLoad(), the macros); the secret menu is Stitch's setup screen and writes the same byte.
#include "ModuleSetup.h"
#include <Wire.h>
#include <U8x8lib.h>
#include <avr/pgmspace.h>
#include <util/atomic.h>
#include <EncoderButton.h>

// --------------- Pins / ports ------------------
#define CH1_PD_BIT 5  // D5
#define CH2_PD_BIT 6  // D6
#define CH3_PD_BIT 7  // D7
#define CH4_PB_BIT 0  // D8
#define CH5_PB_BIT 1  // D9
#define CH6_PB_BIT 2  // D10

#define LED1_PC_BIT 0  // A0
#define LED2_PC_BIT 1  // A1
#define LED3_PC_BIT 2  // A2
#define LED4_PD_BIT 0  // D0 (unused while Serial)
#define LED5_PD_BIT 1  // D1 (unused while Serial)
#define LED6_PC_BIT 3  // A3

#define CLK_PB_BIT 5  // D13, PCINT5
#define RST_PB_BIT 3  // D11, PCINT3

// ---------------- Display (U8x8) ----------------
U8X8_SSD1306_128X64_NONAME_HW_I2C u8x8(/*reset=*/U8X8_PIN_NONE);
volatile bool uiDirty = true;
unsigned long nextOledMs = 0;
const uint16_t OLED_INTERVAL_MS = 40;  // 25 Hz (reduced from 50 Hz for performance)

// --------------- Encoder+Button ---------------
EncoderButton encBtn(3, 2, 12);  // A=D3, B=D2, SW=D12
unsigned long lastEncHandledMs = 0;
const uint8_t ENC_RATE_MS = 8;  // Encoder debounce interval

// --------------- Timing Constants ---------------
const uint16_t SECRET_MENU_BOOT_HOLD_MS = 3000;   // Hold button on boot to enter secret menu
const uint16_t SECRET_MENU_RUNTIME_HOLD_MS = 5000; // Hold button during runtime to enter secret menu
const uint16_t SECRET_MENU_SAVE_HOLD_MS = 1500;    // Hold to save in secret menu
const uint16_t SECRET_MENU_FACTORY_HOLD_MS = 4000; // Hold to factory reset in secret menu

// --------------- EEPROM layout ----------------
#define EE_SIG_ADDR 0
#define EE_SIG_VAL  0xA7
// 1..12 -> current pattern words (ch1..ch6 hi/lo)
#define EE_OLED_ROT 13  // 0/1 -> u8x8.setFlipMode()
#define EE_ENC_DIR  14  // 0=CW, 1=CCW
// 15 free
#define EE_CLK_SRC  16  // 0=EXT, 1=INT
#define EE_TEMPO    17  // 60..240
// 18..19 free
#define EE_GENRE    20  // 0..4 (0..3 banks, 4=GEN)
#define EE_MODE     21  // 0=MAN,1=AUTO
#define EE_REPEAT   22  // 0..4 (ET=4)
#define EE_FILLIN   23  // 0/1
#define EE_SW       24  // 0..4
#define EE_RST      25  // default RST action (0=Reset,1=Fill,2=Gen,3=Mut)
#define EE_FPER     26  // fill-period index 0..4 => 1/2/4/8/16 repeats
#define EE_OMODE    27  // output mode 0=TRG,1=GAT,2=FF
#define EE_TIMEOUT  28  // menu timeout in seconds (1..30)
#define EE_IMAGE_SIZE (EE_TIMEOUT + 1)  // bytes 0..EE_TIMEOUT, saved as one block

// --- Globals ---
uint8_t oledFlip = 0;

// Pin mapping helpers (for OLED rotation support)
// When rotated, physical I/O needs logical remapping:
// CLK<->RST, CH1<->CH4, CH2<->CH5, CH3<->CH6
static inline uint8_t mapClkPin() { return oledFlip ? RST_PB_BIT : CLK_PB_BIT; }
static inline uint8_t mapRstPin() { return oledFlip ? CLK_PB_BIT : RST_PB_BIT; }
static inline uint8_t mapOutputChannel(uint8_t ch) {
  if (!oledFlip) return ch;
  switch(ch) {
    case 0: return 3; // CH1->CH4
    case 1: return 4; // CH2->CH5
    case 2: return 5; // CH3->CH6
    case 3: return 0; // CH4->CH1
    case 4: return 1; // CH5->CH2
    case 5: return 2; // CH6->CH3
    default: return ch;
  }
}

// ---------- debug + timeout UI ----------
#define DEBUG 1
#if DEBUG
bool dbg = false;                    // serial D1/D0
volatile uint8_t dbg_rst_evt = 255;  // last RST action seen (0..3), 255 = none
#endif

// ---------- idle timeout bar (bottom line) ----------
uint8_t menuTimeoutSec = 5;  // configurable timeout (bar view) - saved in secret menu
unsigned long lastUIActivityMs = 0;
bool hideUI = false;

// ---------- deferred EEPROM writes (performance optimization) ----------
bool eepromDirty = false;
unsigned long lastEepromWriteMs = 0;
const uint16_t EEPROM_WRITE_DELAY_MS = 2000;  // 2 seconds after last change

// ---------------- Clock/Timing -----------------
#define TRIG_US 10000UL
#define STEPS_PER_BEAT 4

// Timer1 = internal clock: CTC, one compare interrupt per step, OCR1A + 1 = T1_STEP_CONST / bpm.
// Prescaler = the smallest one that fits 60 BPM into 16 bits: 64 at 16 MHz (3750000 / bpm,
// as before), 256 at 32 MHz (LGT8F core, 1875000 / bpm).
#define T1_COUNTS_PER_BPM(p) (F_CPU * (60UL / STEPS_PER_BEAT) / (p))
#if T1_COUNTS_PER_BPM(1UL) / 60 <= 65536UL
#define T1_PRESCALER 1UL
#define T1_CS_BITS (_BV(CS10))
#elif T1_COUNTS_PER_BPM(8UL) / 60 <= 65536UL
#define T1_PRESCALER 8UL
#define T1_CS_BITS (_BV(CS11))
#elif T1_COUNTS_PER_BPM(64UL) / 60 <= 65536UL
#define T1_PRESCALER 64UL
#define T1_CS_BITS (_BV(CS11) | _BV(CS10))
#elif T1_COUNTS_PER_BPM(256UL) / 60 <= 65536UL
#define T1_PRESCALER 256UL
#define T1_CS_BITS (_BV(CS12))
#else
#define T1_PRESCALER 1024UL
#define T1_CS_BITS (_BV(CS12) | _BV(CS10))
#endif
#define T1_STEP_CONST T1_COUNTS_PER_BPM(T1_PRESCALER)

// Timer2 = trigger length (TRG mode): CTC tick of 0.5 ms that runs while a trigger is high.
// Each channel counts TRIG_TICKS ticks; the tick restarts in phase with the step when no
// trigger was high, so a trigger lasts exactly 10 ms.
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
#define T2_OCR (F_CPU / T2_TICK_HZ / T2_PRESCALER - 1)        // 249 at 16 and 32 MHz
#define TRIG_TICKS ((uint8_t)(TRIG_US * T2_TICK_HZ / 1000000UL))  // 20

enum ClockSrc { CLK_EXT = 0, CLK_INT = 1 };
volatile uint8_t  clkSource = CLK_EXT;
volatile uint16_t bpm = 120;

// Output mode
enum OutMode : uint8_t { OUT_TRG = 0, OUT_GAT = 1, OUT_FF = 2 };
volatile uint8_t outMode = OUT_TRG;

// The module setup: oledFlip (panel upside down) and encDir (encoder reversed) are kept in the
// shared byte, the secret menu and the serial commands O and E change it.
static void saveModuleSetup();

// step engine
volatile uint8_t step_count = 1;  // 1..16
volatile uint8_t wrappedEdge = 0;
volatile uint8_t stepEdgeFlag = 0;
volatile uint8_t resetEdgeFlag = 0;
volatile uint8_t outBits = 0;  // CH1..CH6 mask
volatile uint8_t trigTicks[6];   // TRG: Timer2 ticks until the trigger ends
volatile uint8_t trigActiveMask = 0;

// ----------------- UI / Menu -------------------
int8_t  encDir = +1;  // +1 normal / -1 reverse
uint8_t mode   = 0;   // 0=MANUAL, 1=AUTO
uint8_t enc    = 96;  // selection index

// step selector range
const uint8_t STEP_MIN = 1;
const uint8_t STEP_MAX = 96;

// menu item IDs (bottom row)
const uint8_t ENC_MODE   = 97;   // MODE
const uint8_t ENC_RESET  = 98;   // RESET (hard)
const uint8_t ENC_STYLE  = 99;   // STYLE:xx (AUTO only)
const uint8_t ENC_FILLIN = 100;  // FILL:Y/N
const uint8_t ENC_CLK    = 101;  // CLK:E/I
const uint8_t ENC_BPM    = 102;  // BPM:xxx
const uint8_t ENC_REP    = 103;  // REP:xx/ET
const uint8_t ENC_SW     = 104;  // SW:xx/ET
const uint8_t ENC_GEN    = 105;  // GEN
const uint8_t ENC_MUT    = 106;  // MUT
const uint8_t ENC_RIN    = 107;  // IN:X  (RST input action, live override)
const uint8_t ENC_FPER   = 108;  // F-EV:n (fill period)
const uint8_t ENC_OMODE  = 109;  // OUT:TRG/GAT/FF
const uint8_t ENC_LAST   = ENC_OMODE;

int16_t menuScrollCol = 0;

// -------------- Secret menu state --------------
bool  secretMenuActive = false;
uint8_t secretIndex    = 0;  // 0 OLED, 1 ENC, 2 CLK, 3 RIN (default), 4 TIMEOUT, 5 SAVE, 6 FACT
long secretEncOld      = 0;
bool secWasPressed     = false;
unsigned long secPressStart = 0;

// --------------- Patterns/state ---------------
// The step interrupt reads the patterns, and the interrupts also change them (AUTO wrap, RST
// Fill/Gen/Mut) together with the AUTO counters and the LFSR. The loop changes any of them
// only inside ATOMIC_BLOCK (onClick, serial commands), which is also a compiler barrier.
uint16_t ch1_step = 0x8888, ch2_step = 0x0808, ch3_step = 0xCCCC;
uint16_t ch4_step = 0x2222, ch5_step = 0xFFFF, ch6_step = 0x0000;

uint8_t genre = 0;               // 0=TECH 1=DUB 2=HOUSE 3=HALF 4=GEN
uint8_t fillin = 1;              // fill enable
uint8_t sw = 0;                  // switch span token
int repeat = 2, repeat_max = 16, repeat_done = 0;
int sw_max = 1, sw_done = 0;

uint8_t change_bnk1 = 0, change_bnk2 = 0, change_bnk3 = 0, change_bnk4 = 0;

// RST action (live)
enum RstAction : uint8_t { RIN_RESET = 0, RIN_FILL = 1, RIN_GEN = 2, RIN_MUT = 3 };
uint8_t rstAction = RIN_RESET;             // runtime override (bottom menu)
volatile uint8_t rstActionFlag = 0;        // set by ISR for non-reset actions

// Fill scheduler
uint8_t fillPeriodIdx = 2;  // 0..4 -> 1/2/4/8/16 repeats
bool    fillActive = false; // true while preset FILL variant is loaded (banks 0..3)

static inline uint8_t fillPeriodFromIdx(uint8_t i) { return (uint8_t)(1u << i); }

// ========== PRESET PATTERNS (double length: BASE[0..5], FILL[6..11]) ==========
const static uint16_t bnk1_ptn[8][12] PROGMEM = {
 { 0x8888, 0x0808, 0xDDDD, 0x2222, 0x1000, 0x0022,
   0x8888, 0x88AF, 0xDDDD, 0x2222, 0x1000, 0x0022 },
 { 0x8888, 0x0808, 0xFFFF, 0x2222, 0x1000, 0x0022,
   0x8888, 0x88AF, 0xFFFF, 0x2222, 0x1000, 0x0022 },
 { 0x8888, 0x0808, 0xCCCC, 0x2222, 0x1000, 0x0022,
   0x8888, 0x88AF, 0xCCCC, 0x2222, 0x1000, 0x0022 },
 { 0x8888, 0x0808, 0x4545, 0x2222, 0x1000, 0x0022,
   0x88AF, 0x0808, 0x4545, 0x2222, 0x1000, 0x0022 },
 { 0x8888, 0x0808, 0xFFFF, 0x2222, 0x1000, 0x0022,
   0x88AF, 0x0808, 0xFFFF, 0x2222, 0x1000, 0x0022 },
 { 0x8888, 0x0809, 0xDDDD, 0x2222, 0x1000, 0x0022,
   0x0000, 0x0809, 0xDDDD, 0x2222, 0x1000, 0x0022 },
 { 0x8888, 0x0849, 0xDDDD, 0x2222, 0x1000, 0x0022,
   0x0000, 0x0849, 0xDDDD, 0x2222, 0x1000, 0x0022 },
 { 0x8888, 0x0802, 0xDDDD, 0x2222, 0x1000, 0x0022,
   0x8896, 0x0869, 0xDDDD, 0x2222, 0x1000, 0x0022 }
};

const static uint16_t bnk2_ptn[8][12] PROGMEM = {
 { 0x8888, 0x0808, 0xDDDD, 0x2222, 0x1240, 0x0022,
   0x8888, 0x0809, 0xDDDD, 0x2222, 0x1240, 0x0022 },
 { 0x8888, 0x0808, 0xFFFF, 0x2222, 0x1240, 0x0022,
   0x000A, 0x0849, 0xDDDD, 0x2222, 0x1000, 0x0022 },
 { 0x8889, 0x0808, 0xCCCC, 0x2222, 0x1240, 0x0022,
   0x8888, 0x0000, 0xCCCC, 0x2222, 0x1240, 0x0022 },
 { 0x8889, 0x0808, 0x4545, 0x2222, 0x1240, 0x0022,
   0x8888, 0x0809, 0x4545, 0x2222, 0x1240, 0x0022 },
 { 0x888C, 0x0808, 0xFFFF, 0x2222, 0x1240, 0x0022,
   0x8888, 0x8888, 0xFFFF, 0x2222, 0x1240, 0x0022 },
 { 0x888C, 0x0809, 0xDDDD, 0x2222, 0x1240, 0x0022,
   0x999F, 0x0000, 0xDDDD, 0x2222, 0x1240, 0x0022 },
 { 0x0000, 0x0849, 0xDDDD, 0x2222, 0x1240, 0x0022,
   0x000A, 0x0849, 0xDDDD, 0x2222, 0x1000, 0x0022 },
 { 0x0000, 0x0802, 0xDDDD, 0x2222, 0x1240, 0x0022,
   0x000A, 0x0802, 0xDDDD, 0x2222, 0x1000, 0x0022 }
};

const static uint16_t bnk3_ptn[8][12] PROGMEM = {
 { 0x8888, 0x0808, 0x2222, 0x0000, 0x0040, 0x0101,
   0x8888, 0x88AF, 0x2222, 0x0000, 0x0040, 0x0101 },
 { 0x888A, 0x0808, 0x2323, 0x0000, 0x0040, 0x0101,
   0x8888, 0x88AF, 0x2323, 0x0000, 0x0040, 0x0101 },
 { 0x8888, 0x0808, 0xCCCC, 0x2222, 0x0040, 0x0101,
   0x8888, 0x88AF, 0xCCCC, 0x2222, 0x0040, 0x0101 },
 { 0x888A, 0x0808, 0xCCCC, 0x2222, 0x0040, 0x0101,
   0x8888, 0x88AF, 0xCCCC, 0x2222, 0x0040, 0x0101 },
 { 0x8888, 0x0808, 0xFFFF, 0x2222, 0x0040, 0x0101,
   0x0000, 0x0808, 0xFFFF, 0x2222, 0x0040, 0x0101 },
 { 0x888A, 0x0808, 0xFFFF, 0x2222, 0x0040, 0x0101,
   0x0000, 0x0808, 0xFFFF, 0x2222, 0x0040, 0x0101 },
 { 0x888A, 0x0808, 0xFFFF, 0x2222, 0x0040, 0x4112,
   0x0000, 0x0808, 0xFFFF, 0x2222, 0x0040, 0x4112 },
 { 0x8888, 0x0808, 0xCCCC, 0x2222, 0x0040, 0x4112,
   0x88AF, 0x0808, 0xCCCC, 0x2222, 0x0040, 0x4112 }
};

const static uint16_t bnk4_ptn[8][12] PROGMEM = {
 { 0x8000, 0x0080, 0xAAAA, 0x0202, 0x0040, 0x0101,
   0x8020, 0x008B, 0xAAAA, 0x0200, 0x0040, 0x0101 },
 { 0x8020, 0x0080, 0xAAAA, 0x0202, 0x0040, 0x0101,
   0x8024, 0x0087, 0xAAAA, 0x0200, 0x0040, 0x0101 },
 { 0x9020, 0x0080, 0xFFFF, 0x0202, 0x0012, 0x0101,
   0x9024, 0x008F, 0xFFFF, 0x0200, 0x0010, 0x0101 },
 { 0x8420, 0x0080, 0xAAAA, 0x2020, 0x0040, 0x4112,
   0x8424, 0x0089, 0xAAAF, 0x2000, 0x0040, 0x4112 },
 { 0x8000, 0x0080, 0x8888, 0x2222, 0x0010, 0x0101,
   0x8002, 0x0088, 0x8888, 0x2220, 0x0013, 0x0101 },
 { 0x8024, 0x0080, 0xEEEE, 0x0202, 0x0040, 0x4112,
   0x8024, 0x009B, 0xEEEE, 0x0200, 0x0040, 0x4112 },
 { 0xA020, 0x0084, 0xAAAA, 0x0202, 0x0010, 0x0101,
   0xA022, 0x00AD, 0xAAAA, 0x0200, 0x0010, 0x0101 },
 { 0x8000, 0x0080, 0x2222, 0x0000, 0x0040, 0x4112,
   0x8004, 0x0083, 0x2222, 0x0000, 0x0040, 0x4112 }
};

// --------- display guard (I2C) ----------
// i2cGuardBegin() (LGT8F_Compat.h) frees a stuck bus and makes every I2C call give up after
// 25 ms. After a timeout the display is re-initialised and updates pause for 1 s; the
// sequencer runs in interrupts and does not notice.
uint8_t oledFlipShown = 0;  // flip mode last sent to the display (sent again after a re-init)
static void applyOLEDflip(uint8_t flip) { oledFlipShown = flip ? 1 : 0; u8x8.setFlipMode(oledFlipShown); }
static inline bool oledPaused() { return i2cGuardPaused(); }
static inline bool oledBusFailed() { return Wire.getWireTimeoutFlag(); }  // stop drawing this frame
// Call after a display update. On an I2C timeout: free the bus, re-initialise the display,
// pause updates for 1 s and request a redraw. Returns true in that case.
static bool oledCheckGuard() {
  if (!i2cGuardTimedOut()) return false;
  i2cGuardBegin();
  u8x8.begin();
  u8x8.setFlipMode(oledFlipShown);
  u8x8.setInverseFont(0);
  i2cGuardTimedOut();  // a timeout during the re-init is covered by the pause
  i2cGuardPause();
  uiDirty = true;
  return true;
}

// --------- fwd decls ----------
static void recalcTimer1();
static void internalClockStart();
static void internalClockStop();
static void writeOutputsFast(uint8_t mask);
static void writeLEDsFast(uint8_t mask);
static void handleStepEdgeISR();
static void handleResetEdgeISR();
static void runRstAction(uint8_t a);

void OLED_display();
void save_data();
static void storeSteps(uint8_t *ee);
static void setDefaultSettings(uint8_t *ee);
void change_step();
void loadPresetBase(uint8_t bank, uint8_t idx);
void loadPresetFill(uint8_t bank, uint8_t idx);
void fillin_step();

// UI helpers
void drawGrid();
void drawCaret();
void drawBottomMenu();
uint8_t bottomItemCount();
uint8_t bottomItemIdAt(uint8_t idx);
uint8_t bottomItemWidthCh(uint8_t id);
uint8_t buildItemLabel(uint8_t id, char* out);  // returns length

// Secret menu
void secretMenuLoop();
void drawSecretMenu(uint8_t progress);

// EncoderButton handlers
void onRotate(EncoderButton& eb);
void onRotatePressed(EncoderButton& eb);
void onClick(EncoderButton& eb);

// -------- Fast LFSR random (optimized replacement for random()) --------
static uint16_t lfsr = 0xACE1;  // seed
static inline uint8_t fastRandom8() {
  lfsr = (lfsr >> 1) ^ (-(int16_t)(lfsr & 1) & 0xB400);
  return (uint8_t)lfsr;
}
static inline uint16_t fastRandom16() {
  fastRandom8();
  return lfsr;
}
static inline bool fastRandomChance(uint8_t percent) {
  return (fastRandom8() % 100) < percent;
}

// -------- GEN + MUT (compact musical) --------
static void genRandomPattern(uint16_t& a, uint16_t& b, uint16_t& c, uint16_t& d, uint16_t& e, uint16_t& f) {
  a = (1u << 15) | (1u << 11) | (1u << 7) | (1u << 3);
  if (fastRandomChance(40)) a |= (1u << 13);
  if (fastRandomChance(25)) a |= (1u << 1);
  b = 0; for (uint8_t i=0;i<16;i++) if (fastRandomChance(50)) b |= (1u<<(15-i));
  c = 0; if (fastRandomChance(80)) c |= (1u<<11); if (fastRandomChance(65)) c |= (1u<<3);
  d = 0; for (uint8_t i=0;i<5;i++)  if (fastRandomChance(30)) d |= (1u<<(fastRandom8()&15));
  e = 0; for (uint8_t i=0;i<3;i++)  if (fastRandomChance(25)) e |= (1u<<(fastRandom8()&15));
  f = fastRandomChance(30) ? 0xF000 : 0x0000;
}
static inline void mutateMask(uint16_t& m, uint16_t anchorMask) {
  uint8_t changes = 1 + (fastRandom8() % 3);
  for (uint8_t i=0;i<changes;i++){
    uint8_t pos = fastRandom8() & 15;
    uint16_t bit = (uint16_t)(1u<<pos);
    if (anchorMask & bit) continue;
    uint8_t r = fastRandom8() % 100;
    if (r<60) m ^= bit;
    else if (r<80) m |= bit;
    else m &= ~bit;
  }
}
static inline void mutatePatternAll() {
  const uint16_t anchors = (1u<<15)|(1u<<11)|(1u<<7)|(1u<<3);
  mutateMask(ch1_step, anchors);
  mutateMask(ch2_step, 0);
  mutateMask(ch3_step, 0);
  mutateMask(ch4_step, 0);
  mutateMask(ch5_step, 0);
  mutateMask(ch6_step, 0);
}

// ---------- helpers ----------
// The Timer1 helpers restore the interrupt state (they are also called inside ATOMIC_BLOCK).
static void recalcTimer1() {
  // OCR1A = F_CPU * 60 / (prescaler * 4 steps/beat * BPM) - 1  (16 MHz: 3750000 / BPM - 1)
  uint32_t ocr = T1_STEP_CONST / (uint32_t)bpm;
  if (ocr > 0) ocr--;
  if (ocr < 1000UL)  ocr = 1000UL;
  if (ocr > 65535UL) ocr = 65535UL;
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    OCR1A = (uint16_t)ocr;
  }
}
static void internalClockStart() {
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    TCCR1A = 0; TCCR1B = 0;
    recalcTimer1();
    TCCR1B |= _BV(WGM12);
    TCCR1B |= T1_CS_BITS;
    TIMSK1 |= _BV(OCIE1A);
  }
}
static void internalClockStop() {
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    TIMSK1 &= ~_BV(OCIE1A);
    TCCR1B = 0;
  }
}
// Timer2 tick for the trigger length, started in phase with the step (interrupts off).
static inline void trigTimerStart() {
  TCNT2 = 0;
  TIFR2 = _BV(OCF2A);
  TIMSK2 |= _BV(OCIE2A);
}
static void writeOutputsFast(uint8_t mask) {
  // Apply channel mapping for OLED rotation
  uint8_t mapped = 0;
  for (uint8_t i=0; i<6; i++) {
    if (mask & (1<<i)) mapped |= (1 << mapOutputChannel(i));
  }
  if (mapped & (1<<0)) PORTD |= _BV(CH1_PD_BIT); else PORTD &= ~_BV(CH1_PD_BIT);
  if (mapped & (1<<1)) PORTD |= _BV(CH2_PD_BIT); else PORTD &= ~_BV(CH2_PD_BIT);
  if (mapped & (1<<2)) PORTD |= _BV(CH3_PD_BIT); else PORTD &= ~_BV(CH3_PD_BIT);
  if (mapped & (1<<3)) PORTB |= _BV(CH4_PB_BIT); else PORTB &= ~_BV(CH4_PB_BIT);
  if (mapped & (1<<4)) PORTB |= _BV(CH5_PB_BIT); else PORTB &= ~_BV(CH5_PB_BIT);
  if (mapped & (1<<5)) PORTB |= _BV(CH6_PB_BIT); else PORTB &= ~_BV(CH6_PB_BIT);
}
static void writeLEDsFast(uint8_t mask) {
  // Apply channel mapping for OLED rotation
  uint8_t mapped = 0;
  for (uint8_t i=0; i<6; i++) {
    if (mask & (1<<i)) mapped |= (1 << mapOutputChannel(i));
  }
  if (mapped & (1<<0)) PORTC |= _BV(LED1_PC_BIT); else PORTC &= ~_BV(LED1_PC_BIT);
  if (mapped & (1<<1)) PORTC |= _BV(LED2_PC_BIT); else PORTC &= ~_BV(LED2_PC_BIT);
  if (mapped & (1<<2)) PORTC |= _BV(LED3_PC_BIT); else PORTC &= ~_BV(LED3_PC_BIT);
  if (mapped & (1<<5)) PORTC |= _BV(LED6_PC_BIT); else PORTC &= ~_BV(LED6_PC_BIT);
}

static void saveModuleSetup() {
  EEPROM.update(MS_ADDR, MS_TAG | (oledFlip ? MS_PANEL : 0) | (encDir < 0 ? MS_ENC : 0));
}

// ====== tiny serial (pattern + config) ======
static char sBuf[64];
static inline void serialInit() { Serial.begin(115200); }
static inline void printHex4(uint16_t v) {
  if (v < 0x1000) Serial.print('0');
  if (v < 0x100)  Serial.print('0');
  if (v < 0x10)   Serial.print('0');
  Serial.print(v, HEX);
}
static bool parse6hex(const char* p, uint16_t out[6]) {
  for (uint8_t i=0;i<6;i++){
    char* endp;
    unsigned long v = strtoul(p, &endp, 16);
    if (endp == p) return false;
    out[i] = (uint16_t)v;
    if (i<5){ if (*endp != ',') return false; p = endp+1; }
  }
  return true;
}
static void serialPoll() {
  if (!Serial.available()) return;
  size_t n = Serial.readBytesUntil('\n', sBuf, sizeof(sBuf)-1);
  if (!n) return;
  if (sBuf[n-1] == '\r') n--;
  sBuf[n] = 0;

  // DEBUG D0/D1
  if (sBuf[0]=='D' && (sBuf[1]=='0' || sBuf[1]=='1')){
    #if DEBUG
      dbg = (sBuf[1]=='1');
    #endif
    Serial.println(F("OK"));
    return;
  }

  // Output mode: T0/1/2
  if (sBuf[0]=='T') {
    int v = atoi(&sBuf[1]);
    v = constrain(v,0,2);
    outMode = (uint8_t)v;
    markDirty();
    Serial.println(F("OK")); return;
  }

  // X : simulate RST action
  if (sBuf[0]=='X' && sBuf[1]==0){
    ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {  // same code as the RST interrupt
      if (rstAction == RIN_RESET) handleResetEdgeISR();
      else runRstAction(rstAction);
    }
    uiDirty=true;
    #if DEBUG
    if (dbg) { Serial.print(F("D:RST action=")); Serial.println((int)rstAction); }
    #endif
    Serial.println(F("OK"));
    return;
  }

  // G / U : one-shots
  if (sBuf[0]=='G' && sBuf[1]==0){
    ATOMIC_BLOCK(ATOMIC_RESTORESTATE) { runRstAction(RIN_GEN); }
    uiDirty=true;
    Serial.println(F("OK")); return;
  }
  if (sBuf[0]=='U' && sBuf[1]==0){
    ATOMIC_BLOCK(ATOMIC_RESTORESTATE) { runRstAction(RIN_MUT); }
    uiDirty=true;
    Serial.println(F("OK")); return;
  }

  // B### : BPM
  if (sBuf[0]=='B'){
    int v = atoi(&sBuf[1]); v = constrain(v,60,240);
    if (v != bpm){ bpm=v; markDirty(); recalcTimer1(); }
    Serial.println(F("OK")); return;
  }

  // K0/1 : Clock
  if (sBuf[0]=='K'){
    clkSource = (sBuf[1]=='1') ? 1 : 0;
    markDirty();
    if (clkSource==CLK_INT) internalClockStart(); else internalClockStop();
    Serial.println(F("OK")); return;
  }

  // M0/1 : Mode
  if (sBuf[0]=='M'){
    mode = (sBuf[1]=='1') ? 1 : 0;
    markDirty();
    Serial.println(F("OK")); return;
  }

  // S0..4 : Style
  if (sBuf[0]=='S'){
    int v = atoi(&sBuf[1]);
    genre = constrain(v,0,4);
    markDirty();
    Serial.println(F("OK")); return;
  }

  // F0/1 : Fill enable
  if (sBuf[0]=='F'){
    fillin = (sBuf[1]=='1');
    markDirty();
    Serial.println(F("OK")); return;
  }

  // R0..4 : Repeat token
  if (sBuf[0]=='R'){
    int v = atoi(&sBuf[1]);
    ATOMIC_BLOCK(ATOMIC_RESTORESTATE) { repeat = constrain(v,0,4); }  // 16-bit, read at the wrap
    markDirty();
    Serial.println(F("OK")); return;
  }

  // W0..4 : Switch span
  if (sBuf[0]=='W'){
    int v = atoi(&sBuf[1]);
    sw = constrain(v,0,4);
    markDirty();
    Serial.println(F("OK")); return;
  }

  // O0/1 : OLED flip
  if (sBuf[0]=='O'){
    oledFlip = (sBuf[1]=='1')?1:0;
    saveModuleSetup();
    applyOLEDflip(oledFlip); uiDirty=true;
    Serial.println(F("OK")); return;
  }

  // E0/1 : Encoder dir
  if (sBuf[0]=='E'){
    bool ccw = (sBuf[1]=='1');
    encDir = ccw?-1:+1;
    saveModuleSetup();
    Serial.println(F("OK")); return;
  }

  // N0..3 : default RST jack action (persist default; runtime override via bottom menu)
  if (sBuf[0]=='N'){
    int v = atoi(&sBuf[1]);
    v = constrain(v,0,3);
    EEPROM.update(EE_RST, (uint8_t)v);
    Serial.println(F("OK")); return;
  }

  // P? : dump pattern
  if (sBuf[0]=='P' && sBuf[1]=='?'){
    uint16_t v[6];
    ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {  // one consistent pattern
      v[0]=ch1_step; v[1]=ch2_step; v[2]=ch3_step;
      v[3]=ch4_step; v[4]=ch5_step; v[5]=ch6_step;
    }
    Serial.print(F("P="));
    for (uint8_t i=0;i<6;i++){
      printHex4(v[i]); Serial.print((i<5) ? ',' : '\n');
    }
    return;
  }

  // P=hhhh,... : set pattern + save
  if (sBuf[0]=='P' && sBuf[1]=='='){
    uint16_t v[6];
    if (parse6hex(&sBuf[2], v)){
      ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
        ch1_step=v[0]; ch2_step=v[1]; ch3_step=v[2];
        ch4_step=v[3]; ch5_step=v[4]; ch6_step=v[5];
      }
      save_data(); uiDirty=true;
      Serial.print(F("OK\n"));
    } else Serial.print(F("ERR\n"));
    return;
  }

  // C? => full config dump (...,rst,fper,out)
  if (sBuf[0]=='C' && sBuf[1]=='?'){
    Serial.print(F("C="));
    Serial.print((int)bpm);       Serial.print(',');
    Serial.print((int)clkSource); Serial.print(',');
    Serial.print((int)mode);      Serial.print(',');
    Serial.print((int)genre);     Serial.print(',');
    Serial.print((int)fillin);    Serial.print(',');
    Serial.print((int)repeat);    Serial.print(',');
    Serial.print((int)sw);        Serial.print(',');
    Serial.print((encDir==-1)?1:0); Serial.print(',');
    Serial.print((int)oledFlip);  Serial.print(',');
    Serial.print((int)EEPROM.read(EE_RST)); Serial.print(',');
    Serial.print((int)fillPeriodIdx); Serial.print(',');
    Serial.println((int)outMode);
    return;
  }

  // Q : factory reset
  if (sBuf[0]=='Q' && sBuf[1]==0){
    uint8_t ee[EE_IMAGE_SIZE];
    EEPROM.get(0, ee);
    setDefaultSettings(ee);
    EEPROM.put(0, ee);  // one block write (one page swap on the LGT8F)
    Serial.println(F("OK")); return;
  }
}

// ---------------- setup -----------------
void setup() {
  serialInit();

  // pins
  pinMode(13, INPUT);
  pinMode(11, INPUT);
  pinMode(5, OUTPUT);
  pinMode(6, OUTPUT);
  pinMode(7, OUTPUT);
  pinMode(8, OUTPUT);
  pinMode(9, OUTPUT);
  pinMode(10, OUTPUT);
  pinMode(14, OUTPUT);
  pinMode(15, OUTPUT);
  pinMode(16, OUTPUT);
  pinMode(17, OUTPUT);  // A3 LED6

  i2cGuardBegin();  // free a stuck I2C bus, I2C calls give up after 25 ms
  Wire.begin();
  Wire.setClock(400000L);  // Fast I2C (400 kHz)
  u8x8.begin();
  u8x8.setFont(u8x8_font_chroma48medium8_r);
  u8x8.clear();
  oledCheckGuard();

  // Saved pattern words and settings, read as one block. Everything below uses this RAM copy,
  // so the module also starts with the defaults where settings can't be saved (reads 0xFF).
  uint8_t ee[EE_IMAGE_SIZE];
  EEPROM.get(0, ee);
  ch1_step = word(ee[1], ee[2]);
  ch2_step = word(ee[3], ee[4]);
  ch3_step = word(ee[5], ee[6]);
  ch4_step = word(ee[7], ee[8]);
  ch5_step = word(ee[9], ee[10]);
  ch6_step = word(ee[11], ee[12]);

  // first-run defaults
  if (ee[EE_SIG_ADDR] != EE_SIG_VAL) {
    // initialize current pattern to first entry of bank1 base
    const uint16_t* p = &bnk1_ptn[0][0];
    ch1_step = pgm_read_word(&p[0]);
    ch2_step = pgm_read_word(&p[1]);
    ch3_step = pgm_read_word(&p[2]);
    ch4_step = pgm_read_word(&p[3]);
    ch5_step = pgm_read_word(&p[4]);
    ch6_step = pgm_read_word(&p[5]);
    ee[EE_SIG_ADDR] = EE_SIG_VAL;
    setDefaultSettings(ee);
    storeSteps(ee);
    EEPROM.put(0, ee);  // one block write (one page swap on the LGT8F)
  }

  // load config/state
  // Encoder direction and panel orientation: the shared module setup byte is the truth. Where
  // none is saved yet, a setup saved by an older Stitch (EE_OLED_ROT / EE_ENC_DIR) moves into it
  // once, so existing modules keep theirs. Without either, the build's start values apply
  // (ENCODER_REVERSED / ROTATE_PANEL, see ModuleSetup.h).
  uint8_t m = msLoad();
  if ((EEPROM.read(MS_ADDR) & 0xFC) != MS_TAG && (ee[EE_OLED_ROT] | ee[EE_ENC_DIR])) {
    m = (ee[EE_OLED_ROT] ? MS_PANEL : 0) | (ee[EE_ENC_DIR] ? MS_ENC : 0);
    EEPROM.update(MS_ADDR, MS_TAG | m);
  }
  oledFlip = (m & MS_PANEL) ? 1 : 0; applyOLEDflip(oledFlip);
  encDir   = (m & MS_ENC) ? -1 : +1;
  clkSource= ee[EE_CLK_SRC];
  bpm      = constrain(ee[EE_TEMPO],60,240);
  genre    = constrain(ee[EE_GENRE],0,4);
  mode     = constrain(ee[EE_MODE],0,1);
  repeat   = constrain(ee[EE_REPEAT],0,4);
  fillin   = ee[EE_FILLIN]?1:0;
  sw       = constrain(ee[EE_SW],0,4);
  rstAction= constrain(ee[EE_RST],0,3);   // runtime starts with default
  fillPeriodIdx = constrain(ee[EE_FPER],0,4);
  outMode  = constrain(ee[EE_OMODE],0,2);
  menuTimeoutSec = constrain(ee[EE_TIMEOUT],1,30);

  // Timer2: trigger-length tick (CTC); its interrupt is on only while a trigger is high
  TCCR2A = _BV(WGM21);
  TCCR2B = T2_CS_BITS;
  OCR2A = T2_OCR;
  TIMSK2 = 0;

  // PCINT for CLK/RESET (PINB)
  PCICR |= _BV(PCIE0);
  PCMSK0 |= _BV(CLK_PB_BIT) | _BV(RST_PB_BIT);

  if (clkSource == CLK_INT) internalClockStart(); else internalClockStop();

  // EncoderButton
  encBtn.useQuadPrecision(false);
  encBtn.setDebounceInterval(10);
  encBtn.setEncoderHandler(onRotate);
  encBtn.setEncoderPressedHandler(onRotatePressed);
  encBtn.setClickHandler(onClick);

  // Secret menu on boot-hold
  pinMode(12, INPUT_PULLUP);
  unsigned long t0 = millis();
  while (digitalRead(12) == LOW) {
    if (millis() - t0 >= SECRET_MENU_BOOT_HOLD_MS) {
      secretMenuActive = true;
      secretIndex = 0;
      secretEncOld = encBtn.position();
      drawSecretMenu(0);
      break;
    }
  }

  // Seed LFSR (A0/A1 drive LEDs, so reading them gave the same seed every power-up)
  uint16_t seed = (uint16_t)chipRandomSeed();
  if (seed == 0) seed = 0xACE1;  // ensure non-zero
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) { lfsr = seed; }  // the CLK/RST interrupts already use it

  uiDirty = true;
  lastUIActivityMs = millis();
}

// ---------- encoder helpers ----------
static inline bool isMenuItem(uint8_t e) {
  if (e < ENC_MODE || e > ENC_LAST) return false;
  if (mode == 0 && (e == ENC_STYLE)) return false; // style only in AUTO
  return true;
}
static inline void wrapToValid() {
  if (enc >= STEP_MIN && enc <= STEP_MAX) return;
  if (enc < ENC_MODE) enc = ENC_MODE;
  if (enc > ENC_LAST) enc = ENC_MODE;
  if (!isMenuItem(enc)) {
    uint8_t tries = 0;
    while (!isMenuItem(enc) && tries++ < 13) {
      enc++;
      if (enc > ENC_LAST) enc = ENC_MODE;
    }
  }
}
static inline void stepEnc(int incRaw) {
  unsigned long now = millis();
  if ((now - lastEncHandledMs) < ENC_RATE_MS) return;
  lastEncHandledMs = now;
  int inc = incRaw * (encDir > 0 ? +1 : -1);
  if (enc >= STEP_MIN && enc <= STEP_MAX) {
    int v = (int)enc + inc;
    if (v < STEP_MIN) v = ENC_LAST;
    if (v > STEP_MAX) v = ENC_MODE;
    enc = (uint8_t)v;
  } else {
    int v = (int)enc + inc;
    if (v < ENC_MODE) v = STEP_MAX;
    if (v > ENC_LAST) v = STEP_MIN;
    enc = (uint8_t)v;
    if (enc >= ENC_MODE && enc <= ENC_LAST) wrapToValid();
  }
  uiDirty = true;
}

// ---------------- loop -----------------
void loop() {
  #if DEBUG
  if (dbg) {
    if (dbg_rst_evt != 255) {
      Serial.print(F("D:RST action="));
      Serial.println((int)dbg_rst_evt);
      dbg_rst_evt = 255;
    }
  }
  #endif

  encBtn.update();

  // enter secret menu by long-hold during runtime
  static bool rtWasPressed = false;
  static unsigned long rtStart = 0;
  bool p = encBtn.isPressed();
  if (p && !rtWasPressed) { rtStart = millis(); }
  if (p && !secretMenuActive && (millis() - rtStart) >= SECRET_MENU_RUNTIME_HOLD_MS) {
    secretMenuActive = true;
    secretIndex = 0;
    secretEncOld = encBtn.position();
    drawSecretMenu(0);
  }
  rtWasPressed = p;

  if (secretMenuActive) { secretMenuLoop(); return; }

  serialPoll();

  // idle toggle for timeout bar
  hideUI = (millis() - lastUIActivityMs) >= (unsigned long)menuTimeoutSec * 1000UL;

  // The RST actions, the steps, the AUTO wrap bookkeeping and the end of the triggers all run
  // in the interrupts now (they were delayed here by OLED updates); the flags ask for a redraw.
  if (rstActionFlag) {
    rstActionFlag = 0;
    uiDirty = true;
  }

  if (resetEdgeFlag) {
    // step_count is already 0 (set in the interrupt). Setting it here again undid any step
    // that came in between, e.g. while an OLED update was running.
    resetEdgeFlag = 0;
    uiDirty = true;
  }

  if (stepEdgeFlag) {
    stepEdgeFlag = 0;
    // caret now updates EVERY step (not only on wrap)
    uiDirty = true;
  }

  if (uiDirty && (long)(millis() - nextOledMs) >= 0 && !oledPaused()) {
    uiDirty = false;
    OLED_display();
    oledCheckGuard();  // I2C timeout: re-init, 1 s pause, redraw afterwards
    nextOledMs = millis() + OLED_INTERVAL_MS;
  }

  // Deferred EEPROM writes (avoid blocking during clock processing)
  if (eepromDirty && (millis() - lastEepromWriteMs) >= EEPROM_WRITE_DELAY_MS) {
    save_data();
  }
}

// --------- bottom menu build/draw ----------
static inline const __FlashStringHelper* genreLabelF() {
  switch (genre) {
    case 0: return F("TC");
    case 1: return F("DB");
    case 2: return F("HS");
    case 3: return F("HF");
    default: return F("GE");
  }
}
static inline const __FlashStringHelper* repTokenF() {
  switch (repeat) { case 0: return F("4"); case 1: return F("8"); case 2: return F("16"); case 3: return F("32"); default: return F("ET"); }
}
static inline const __FlashStringHelper* swTokenF() {
  switch (sw) { case 0: return F("2"); case 1: return F("4"); case 2: return F("8"); case 3: return F("16"); default: return F("ET"); }
}
static inline char rinChar(uint8_t a) { return (a==RIN_RESET)?'R':(a==RIN_FILL)?'F':(a==RIN_GEN)?'G':'M'; }

static inline const char* outModeStr(uint8_t m){
  switch (m){ case OUT_GAT: return "GAT"; case OUT_FF: return "FF"; default: return "TRG"; }
}

uint8_t bottomItemCount() { return (mode==1) ? 13 : 11; }
uint8_t bottomItemIdAt(uint8_t idx) {
  if (mode==1){
    static const uint8_t a[13] = { ENC_MODE,ENC_RESET,ENC_STYLE,ENC_FILLIN,ENC_FPER,ENC_CLK,ENC_BPM,ENC_REP,ENC_SW,ENC_RIN,ENC_GEN,ENC_MUT,ENC_OMODE };
    return a[idx];
  }
  static const uint8_t b[11] = { ENC_MODE,ENC_RESET,ENC_CLK,ENC_BPM,ENC_REP,ENC_SW,ENC_RIN,ENC_GEN,ENC_MUT,ENC_FILLIN,ENC_OMODE };
  return b[idx];
}
uint8_t bottomItemWidthCh(uint8_t id) {
  switch (id) {
    case ENC_MODE:  return 4;   // "MODE"
    case ENC_RESET: return 5;   // "RESET"
    case ENC_STYLE: return 8;   // "STYLE:xx"
    case ENC_FILLIN:return 6;   // "FILL:Y/N"
    case ENC_FPER:  return 7;   // "F-EV:n"
    case ENC_CLK:   return 5;   // "CLK:E/I"
    case ENC_BPM:   return (bpm < 100) ? 7 : 8;  // "BPM:xxx"
    case ENC_REP:   return 6;   // "REP:xx"
    case ENC_SW:    return 5;   // "SW:xx"
    case ENC_RIN:   return 5;   // "IN:X"
    case ENC_GEN:   return 3;
    case ENC_MUT:   return 3;
    case ENC_OMODE: return 7;   // "OUT:TRG"
    default:        return 3;
  }
}
uint8_t buildItemLabel(uint8_t id, char* out) {
  switch (id) {
    case ENC_MODE:  strcpy(out, "MODE"); return 4;
    case ENC_RESET: strcpy(out, "RESET"); return 5;
    case ENC_STYLE: {
      strcpy(out, "STYLE:");
      const __FlashStringHelper* p = genreLabelF();
      char b[3]; strcpy_P(b, (PGM_P)p);
      out[6] = b[0]; out[7] = b[1]; out[8]=0; return 8;
    }
    case ENC_FILLIN: { sprintf(out,"FILL:%c", fillin?'Y':'N'); return 6; }
    case ENC_FPER:   { uint8_t per=fillPeriodFromIdx(fillPeriodIdx); sprintf(out,"F-EV:%u", per); return (uint8_t)strlen(out); }
    case ENC_CLK:    { sprintf(out,"CLK:%c",(clkSource==CLK_EXT)?'E':'I'); return 5; }
    case ENC_BPM:    { sprintf(out,"BPM:%u",(unsigned)bpm); return (uint8_t)strlen(out); }
    case ENC_REP:    { const __FlashStringHelper* p=repTokenF(); char b[3]; strcpy_P(b,(PGM_P)p);
                       if (b[1]) sprintf(out,"REP:%c%c",b[0],b[1]); else sprintf(out,"REP:%c",b[0]); return (uint8_t)strlen(out); }
    case ENC_SW:     { const __FlashStringHelper* p=swTokenF(); char b[3]; strcpy_P(b,(PGM_P)p);
                       if (b[1]) sprintf(out,"SW:%c%c",b[0],b[1]); else sprintf(out,"SW:%c",b[0]); return (uint8_t)strlen(out); }
    case ENC_RIN:    { sprintf(out,"IN:%c", rinChar(rstAction)); return 5; }
    case ENC_GEN:    strcpy(out,"GEN"); return 3;
    case ENC_MUT:    strcpy(out,"MUT"); return 3;
    case ENC_OMODE:  { sprintf(out,"OUT:%s", outModeStr(outMode)); return (uint8_t)strlen(out); }
  }
  out[0]=0; return 0;
}
void drawBottomMenu() {
  uint8_t N = bottomItemCount();
  int total = 0, selL = 0, selR = 0;
  char buf[10];
  for (uint8_t i=0;i<N;i++){
    uint8_t id = bottomItemIdAt(i);
    uint8_t w  = buildItemLabel(id, buf);
    if (id == enc) { selL = total; selR = total + w; }
    total += w; if (i != N-1) total += 1;
  }
  if (selL < menuScrollCol) menuScrollCol = selL;
  if (selR > (menuScrollCol + 16)) menuScrollCol = selR - 16;
  if (menuScrollCol < 0) menuScrollCol = 0;
  int maxScroll = (total > 16) ? (total - 16) : 0;
  if (menuScrollCol > maxScroll) menuScrollCol = maxScroll;

  u8x8.setCursor(0, 7);
  int pos = 0;
  for (uint8_t i=0;i<N;i++){
    uint8_t id = bottomItemIdAt(i);
    uint8_t w  = buildItemLabel(id, buf);
    for (uint8_t k=0;k<w;k++,pos++){
      if (pos >= menuScrollCol && pos < menuScrollCol + 16) {
        u8x8.setInverseFont((id == enc) ? 1 : 0);
        u8x8.write(buf[k]);
      }
    }
    if (i != N-1) {
      if (pos >= menuScrollCol && pos < menuScrollCol + 16) {
        u8x8.setInverseFont(0); u8x8.write(' ');
      }
      pos++;
    }
  }
  u8x8.setInverseFont(0);
  for (int c=(total - menuScrollCol); c<16; c++) u8x8.write(' ');
}

// ---------------- OLED/UI ----------------
void drawGrid() {
  for (uint8_t r=0;r<6;r++){
    u8x8.setCursor(0, r);
    for (uint8_t c=0;c<16;c++){
      if (oledBusFailed()) return;  // I2C timeout: give up this frame (display guard)
      uint8_t idx = r*16 + c + 1;
      uint8_t bitIndex = 15 - c;
      uint8_t v = 0;
      switch (r) {
        case 0: v = bitRead(ch1_step, bitIndex); break;
        case 1: v = bitRead(ch2_step, bitIndex); break;
        case 2: v = bitRead(ch3_step, bitIndex); break;
        case 3: v = bitRead(ch4_step, bitIndex); break;
        case 4: v = bitRead(ch5_step, bitIndex); break;
        default: v = bitRead(ch6_step, bitIndex); break;
      }
      if (idx == enc) u8x8.setInverseFont(1); else u8x8.setInverseFont(0);
      u8x8.write(v ? '*' : '.');
    }
  }
  u8x8.setInverseFont(0);
}
void drawCaret() {
  u8x8.setCursor(0, 6);
  for (uint8_t c=0;c<16;c++) {
    if (oledBusFailed()) return;
    u8x8.write((c == (step_count - 1)) ? '^' : ' ');
  }
}

// Draw bottom-row idle bar/status
void drawIdleBar(){
  u8x8.setInverseFont(0);
  u8x8.setCursor(0,7);

  if (mode==0){ // status in MAN mode
    char s[17];
    sprintf(s,"BPM:%03u CLK:%c",(unsigned)bpm,(clkSource==CLK_EXT)?'E':'I');
    for (uint8_t i=strlen(s); i<16; ++i) s[i]=' ';
    s[16]=0; u8x8.print(s); return;
  }

  const uint16_t rmax = (repeat<=3)? (4u<<repeat) : 0u; // 0=endless
  const uint8_t  segs = (sw<=3)? (uint8_t)(2u<<sw) : 0u;
  int repeat_done;  // copy of the global (16-bit, changed by the step interrupt)
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) { repeat_done = ::repeat_done; }

  if (rmax==0 || segs==0){
    char s[17]; sprintf(s,"SW:ET FILL:%c", fillin?'Y':'N');
    for (uint8_t i=strlen(s); i<16; ++i) s[i]=' ';
    s[16]=0; u8x8.print(s); return;
  }

  uint8_t filled = (uint8_t)((repeat_done * 16UL) / rmax);
  uint8_t segW   = 16/segs;
  for (uint8_t c=0;c<16;c++){
    char ch = (c < filled) ? '#' : '.';
    if (((c % segW) == segW-1) && c!=15) ch='|'; // segment boundary
    if (c==14 && fillin){
      uint8_t per = fillPeriodFromIdx(fillPeriodIdx);
      if (per && ((repeat_done+1) % per)==0) ch='F'; // next cycle is fill
    }
    if (c==15) ch='S'; // switch boundary marker
    u8x8.write(ch);
  }
}

void OLED_display() {
  drawGrid();
  if (oledBusFailed()) return;  // I2C timeout: the caller re-initialises the display
  drawCaret();
  if (oledBusFailed()) return;
  if (hideUI) drawIdleBar(); else drawBottomMenu();
}

// ------------- preset loaders (consolidated) -------------
void loadPreset(uint8_t bank, uint8_t idx, bool isFill){
  const uint16_t* p = nullptr;
  uint8_t offset = isFill ? 6 : 0;
  switch (bank){
    case 0: p = &bnk1_ptn[idx][offset]; break;
    case 1: p = &bnk2_ptn[idx][offset]; break;
    case 2: p = &bnk3_ptn[idx][offset]; break;
    default: p = &bnk4_ptn[idx][offset]; break;
  }
  ch1_step=pgm_read_word(&p[0]); ch2_step=pgm_read_word(&p[1]); ch3_step=pgm_read_word(&p[2]);
  ch4_step=pgm_read_word(&p[3]); ch5_step=pgm_read_word(&p[4]); ch6_step=pgm_read_word(&p[5]);
}
// Convenience wrappers
inline void loadPresetBase(uint8_t bank, uint8_t idx) { loadPreset(bank, idx, false); }
inline void loadPresetFill(uint8_t bank, uint8_t idx) { loadPreset(bank, idx, true); }

// ------------- save/pattern ops -------------
static inline void markDirty() {
  eepromDirty = true;
  lastEepromWriteMs = millis();
}

// Settings and pattern live at EEPROM addresses 0..EE_TIMEOUT. They are changed in a
// RAM copy and written with one EEPROM.put(): on the LGT8F one flash page swap
// (~46 ms freeze) instead of one per changed byte.
static void storeSteps(uint8_t *ee) {
  uint16_t steps[6];
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {  // the interrupts change the patterns in AUTO mode
    steps[0] = ch1_step; steps[1] = ch2_step; steps[2] = ch3_step;
    steps[3] = ch4_step; steps[4] = ch5_step; steps[5] = ch6_step;
  }
  for (uint8_t i = 0; i < 6; i++) {
    ee[1 + i * 2] = highByte(steps[i]);
    ee[2 + i * 2] = lowByte(steps[i]);
  }
}

static void setDefaultSettings(uint8_t *ee) {
  ee[EE_OLED_ROT] = 0;
  ee[EE_ENC_DIR] = 0;
  ee[EE_CLK_SRC] = CLK_EXT;
  ee[EE_TEMPO] = 120;
  ee[EE_GENRE] = 0;
  ee[EE_MODE] = 0;
  ee[EE_REPEAT] = 2;
  ee[EE_FILLIN] = 1;
  ee[EE_SW] = 0;
  ee[EE_RST] = RIN_RESET;
  ee[EE_FPER] = 2;
  ee[EE_OMODE] = OUT_TRG;
  ee[EE_TIMEOUT] = 5;
}

void save_data() {
  uint8_t ee[EE_IMAGE_SIZE];
  EEPROM.get(0, ee);
  storeSteps(ee);
  ee[EE_GENRE]   = genre;
  ee[EE_MODE]    = mode;
  ee[EE_REPEAT]  = repeat;
  ee[EE_FILLIN]  = fillin?1:0;
  ee[EE_SW]      = sw;
  ee[EE_TEMPO]   = bpm;
  ee[EE_CLK_SRC] = clkSource;
  ee[EE_FPER]    = fillPeriodIdx;
  ee[EE_OMODE]   = outMode;
  EEPROM.put(0, ee);
  eepromDirty = false;  // clear flag after write
}

// --------- AUTO change logic -------------
void change_step() {
  if (genre == 4) {
    genRandomPattern(ch1_step,ch2_step,ch3_step,ch4_step,ch5_step,ch6_step);
    return;
  }
  uint8_t idx;
  if (genre==0){ if (sw_done >= sw_max) change_bnk1 = fastRandom8() & 7; idx = change_bnk1; }
  else if (genre==1){ if (sw_done >= sw_max) change_bnk2 = fastRandom8() & 7; idx = change_bnk2; }
  else if (genre==2){ if (sw_done >= sw_max) change_bnk3 = fastRandom8() & 7; idx = change_bnk3; }
  else { if (sw_done >= sw_max) change_bnk4 = fastRandom8() & 7; idx = change_bnk4; }
  loadPresetBase(genre, idx);
}

// Algorithmic fill flavors (for genre=4); banks 0..3 use preset FILL set.
static inline void makeFillFromBase() {
  ch2_step = (uint16_t)(ch2_step | (ch2_step >> 1) | (ch2_step << 15));  // denser hats
  ch3_step ^= (uint16_t)((1u<<11)|(1u<<3));                               // snare flip
  ch4_step ^= (uint16_t)(ch4_step >> 2);                                  // light roll
  if (fastRandomChance(30)) ch5_step |= (uint16_t)((1u<<15)|(1u<<7));     // accents
}
static inline void makeFillFromBase2() {
  ch2_step ^= (uint16_t)((ch2_step<<1) | (ch2_step>>15)); // shift hats
  ch3_step |= (uint16_t)((1u<<12)|(1u<<2));               // ghost snare
  ch4_step ^= (uint16_t)((ch4_step>>1) & 0x3333u);        // alt roll
  if (fastRandomChance(25)) ch5_step ^= (uint16_t)(0x00F0u);  // transient burst
}
void fillin_step() {
  if (genre == 4) { // generative style -> mutate/expand
    static bool alt=false;
    if (!alt) makeFillFromBase();
    else      makeFillFromBase2();
    alt = !alt;
  } else {
    // banks 0..3 handled at wrap (preset FILL for one cycle)
  }
}

// --------- EncoderButton handlers ---------
static void hardResetSequencerLikeISR() {
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {  // also the outputs: a step must not come in between
    step_count = 0;
    outBits = 0;
    trigActiveMask = 0;
    writeOutputsFast(0);
    writeLEDsFast(0);
    repeat_done = 0;
    sw_done = 0;
  }
  uiDirty = true;
}
void onRotate(EncoderButton& eb) {
  lastUIActivityMs = millis(); hideUI = false;
  stepEnc(eb.increment());
}
void onRotatePressed(EncoderButton& eb) {
  lastUIActivityMs = millis(); hideUI = false;
  int inc = eb.increment();
  unsigned long now = millis();
  if ((now - lastEncHandledMs) < ENC_RATE_MS) return;
  lastEncHandledMs = now;
  if (enc == ENC_BPM) {
    int newBpm = (int)bpm + inc * (encDir > 0 ? +1 : -1);
    newBpm = constrain(newBpm, 60, 240);
    if (newBpm != (int)bpm) { bpm = (uint16_t)newBpm; markDirty(); recalcTimer1(); }
    uiDirty = true;
  } else stepEnc(inc);
}
void onClick(EncoderButton& eb) {
  lastUIActivityMs = millis(); hideUI = false;

  // Patterns, AUTO state and the LFSR are shared with the step/RST interrupts. The longest
  // action (GEN) keeps interrupts off for ~0.2 ms; a clock edge in that time waits.
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
  if (enc >= STEP_MIN && enc <= STEP_MAX) {
    uint8_t col = (enc - 1) % 16;
    uint8_t bitIndex = 15 - col;
    uint16_t bit = (1U << bitIndex);
    if (enc <= 16)      ch1_step ^= bit;
    else if (enc <= 32) ch2_step ^= bit;
    else if (enc <= 48) ch3_step ^= bit;
    else if (enc <= 64) ch4_step ^= bit;
    else if (enc <= 80) ch5_step ^= bit;
    else                ch6_step ^= bit;
    markDirty();
  } else {
    if (enc == ENC_MODE) {
      mode = (mode==0)?1:0; markDirty();
      if (mode==1) change_step();
      wrapToValid();
    } else if (enc == ENC_RESET) {
      hardResetSequencerLikeISR();
    } else if (enc == ENC_STYLE && mode==1) {
      genre = (genre+1); if (genre>4) genre=0; markDirty();
      if (genre==4) genRandomPattern(ch1_step,ch2_step,ch3_step,ch4_step,ch5_step,ch6_step);
    } else if (enc == ENC_FILLIN) {
      fillin = !fillin; markDirty();
    } else if (enc == ENC_FPER) {
      fillPeriodIdx = (fillPeriodIdx + 1) % 5; markDirty();
    } else if (enc == ENC_CLK) {
      clkSource = (clkSource==CLK_EXT)?CLK_INT:CLK_EXT; markDirty();
      if (clkSource==CLK_INT) internalClockStart(); else internalClockStop();
    } else if (enc == ENC_BPM) {
      bpm = 120; markDirty(); recalcTimer1();
    } else if (enc == ENC_REP) {
      repeat++; if (repeat>4) repeat=0; markDirty();
    } else if (enc == ENC_SW) {
      sw++; if (sw>4) sw=0; markDirty();
    } else if (enc == ENC_RIN) {
      rstAction = (rstAction + 1) & 0x03; // live only, not persisted
    } else if (enc == ENC_GEN) {
      genRandomPattern(ch1_step,ch2_step,ch3_step,ch4_step,ch5_step,ch6_step);
      markDirty();
    } else if (enc == ENC_MUT) {
      mutatePatternAll();
      markDirty();
    } else if (enc == ENC_OMODE) {
      outMode = (outMode + 1) % 3; markDirty();
    }
  }
  }
  uiDirty = true;
}

// ---------------- Secret menu ----------------
bool secretRedraw = false;  // the display guard skipped the menu: draw it after the pause
static void secretShowOK(uint16_t ms) {
  if (!oledPaused()) {
    u8x8.clear(); u8x8.setCursor(5,3); u8x8.print(F("OK"));
    oledCheckGuard();
  }
  delay(ms);
}
void secretMenuLoop() {
  if (secretRedraw && !oledPaused()) drawSecretMenu(0);
  long now = encBtn.position();
  long d = now - secretEncOld;
  if (d != 0) {
    int step = (d > 0) ? +1 : -1;
    secretEncOld = now;
    switch (secretIndex) {
      case 0: { oledFlip = (step>0)?1:0; saveModuleSetup(); applyOLEDflip(oledFlip);} break;  // the jacks swap with it
      case 1: { encDir = (step>0)?+1:-1; saveModuleSetup();} break;
      case 2: { clkSource = (step>0)?CLK_INT:CLK_EXT; EEPROM.update(EE_CLK_SRC,clkSource);
                if (clkSource==CLK_INT) internalClockStart(); else internalClockStop(); } break;
      case 3: { int v = (int)EEPROM.read(EE_RST) + step; if (v<0) v=3; if (v>3) v=0; EEPROM.update(EE_RST,(uint8_t)v); } break;
      case 4: { int v = (int)menuTimeoutSec + step; v = constrain(v,1,30); menuTimeoutSec = (uint8_t)v; EEPROM.update(EE_TIMEOUT,menuTimeoutSec); } break;
      case 5: /* SAVE/EXIT hold */ break;
      case 6: /* FACT hold */ break;
    }
    drawSecretMenu(0);
  }

  bool p = encBtn.isPressed();
  if (p && !secWasPressed) { secPressStart = millis(); }
  if (!p && secWasPressed) {  // short press -> next item
    secretIndex = (secretIndex + 1) % 7;
    drawSecretMenu(0);
  }
  secWasPressed = p;

  if (p) {
    unsigned long held = millis() - secPressStart;
    if (secretIndex == 6 && held >= SECRET_MENU_FACTORY_HOLD_MS) {
      EEPROM.update(EE_OLED_ROT,0);
      EEPROM.update(EE_ENC_DIR,0);
      EEPROM.update(EE_CLK_SRC,CLK_EXT);
      EEPROM.update(EE_TEMPO,120);
      EEPROM.update(EE_GENRE,0);
      EEPROM.update(EE_MODE,0);
      EEPROM.update(EE_REPEAT,2);
      EEPROM.update(EE_FILLIN,1);
      EEPROM.update(EE_SW,0);
      EEPROM.update(EE_RST,RIN_RESET);
      EEPROM.update(EE_FPER,2);
      EEPROM.update(EE_OMODE,OUT_TRG);
      EEPROM.update(EE_TIMEOUT,5);
      secretShowOK(500);
      secretMenuActive=false; uiDirty=true; return;
    }
    if (secretIndex == 5 && held >= SECRET_MENU_SAVE_HOLD_MS) {
      EEPROM.update(EE_FPER, fillPeriodIdx);
      EEPROM.update(EE_OMODE, outMode);
      EEPROM.update(EE_TIMEOUT, menuTimeoutSec);
      secretShowOK(400);
      secretMenuActive=false; uiDirty=true; return;
    }
  }
}
void drawSecretMenu(uint8_t) {
  secretRedraw = true;
  if (oledPaused()) return;  // display guard pause: secretMenuLoop() draws it afterwards
  u8x8.clear();
  u8x8.setInverseFont(secretIndex == 0);
  u8x8.setCursor(0, 0); u8x8.print(F("ROT ")); u8x8.print(oledFlip?F("180"):F("0"));
  u8x8.setInverseFont(secretIndex == 1);
  u8x8.setCursor(0, 1); u8x8.print(F("ENC ")); u8x8.print(encDir==-1?F("CC"):F("CW"));
  u8x8.setInverseFont(secretIndex == 2);
  u8x8.setCursor(0, 2); u8x8.print(F("CLK ")); u8x8.print(clkSource==CLK_EXT?F("EX"):F("IN"));
  u8x8.setInverseFont(secretIndex == 3);
  u8x8.setCursor(0, 3); u8x8.print(F("RIN ")); u8x8.print(rinChar(EEPROM.read(EE_RST)));
  u8x8.setInverseFont(secretIndex == 4);
  u8x8.setCursor(0, 4); u8x8.print(F("TMO ")); u8x8.print((unsigned)menuTimeoutSec); u8x8.print(F("s"));
  u8x8.setInverseFont(secretIndex == 5);
  u8x8.setCursor(0, 5); u8x8.print(F("SAVE(Hold)"));
  u8x8.setInverseFont(secretIndex == 6);
  u8x8.setCursor(0, 6); u8x8.print(F("FACT(Hold)"));
  u8x8.setInverseFont(0);
  secretRedraw = oledCheckGuard();  // I2C timeout: draw again after the pause
}

// --------------- ISRs -----------------
static inline bool getStepHit(uint8_t ch, uint8_t sc) {
  uint8_t bi = 16 - sc;
  switch (ch) {
    case 0: return bitRead(ch1_step, bi);
    case 1: return bitRead(ch2_step, bi);
    case 2: return bitRead(ch3_step, bi);
    case 3: return bitRead(ch4_step, bi);
    case 4: return bitRead(ch5_step, bi);
    default: return bitRead(ch6_step, bi);
  }
}
static inline void handleStepEdgeISR() {
  step_count++;
  if (step_count > 16) { step_count = 1; wrappedEdge = 1; }

  if (outMode == OUT_TRG) {
    uint8_t newMask = outBits;
    uint8_t wasActive = trigActiveMask;
    for (uint8_t ch=0; ch<6; ch++){
      if (getStepHit(ch, step_count)) {
        newMask |= (1 << ch);
        trigActiveMask |= (1 << ch);
        trigTicks[ch] = TRIG_TICKS;  // 10 ms pulse, ended by the Timer2 interrupt
      }
    }
    if (!wasActive && trigActiveMask) trigTimerStart();  // tick in phase with this step
    outBits = newMask;
    writeOutputsFast(newMask);
    writeLEDsFast(newMask);
  } else if (outMode == OUT_GAT) {
    // gate = exact hit mask for this step
    uint8_t gateMask = 0;
    for (uint8_t ch=0; ch<6; ch++) if (getStepHit(ch, step_count)) gateMask |= (1 << ch);
    outBits = gateMask;
    trigActiveMask = 0; // no scheduled offs
    writeOutputsFast(gateMask);
    writeLEDsFast(gateMask);
  } else { // OUT_FF
    // flip-flop: toggle on each hit; persists until next hit
    uint8_t newMask = outBits;
    for (uint8_t ch=0; ch<6; ch++){
      if (getStepHit(ch, step_count)) newMask ^= (1 << ch);
    }
    outBits = newMask;
    trigActiveMask = 0;
    writeOutputsFast(newMask);
    writeLEDsFast(newMask);
  }

  stepEdgeFlag = 1;
}
static inline void handleResetEdgeISR() {
  step_count = 0;
  outBits = 0; trigActiveMask = 0;
  writeOutputsFast(0); writeLEDsFast(0);
  resetEdgeFlag = 1;
}
// RST jack Fill / Gen / Mut (also serial X, G, U). Interrupts off.
static void runRstAction(uint8_t a) {
  if (a == RIN_FILL)      fillin_step();
  else if (a == RIN_GEN)  genRandomPattern(ch1_step, ch2_step, ch3_step, ch4_step, ch5_step, ch6_step);
  else if (a == RIN_MUT)  mutatePatternAll();
}
// AUTO repeat / switch / fill bookkeeping when a 16-step cycle starts. It used to run in the
// loop after the step-1 outputs had been written, and OLED updates delayed it (sometimes past
// step 2). It now runs in the interrupt right after the step-1 outputs: same order, no delay,
// so step 1 still plays the previous pattern and step 2 the new one, as with a fast loop.
static void autoWrapISR() {
  if (!wrappedEdge) return;
  wrappedEdge = 0;

  // bounds from tokens
  switch (repeat){ case 0: repeat_max=4; break; case 1: repeat_max=8; break; case 2: repeat_max=16; break; case 3: repeat_max=32; break; default: repeat_max=10000; break; }
  switch (sw)    { case 0: sw_max=2;   break; case 1: sw_max=4;  break; case 2: sw_max=8;  break; case 3: sw_max=16; break; default: sw_max=255; break; }

  // revert preset FILL -> BASE
  if (fillActive && genre<=3){
    uint8_t idx = (genre==0)?change_bnk1:(genre==1)?change_bnk2:(genre==2)?change_bnk3:change_bnk4;
    loadPresetBase(genre, idx);
    fillActive = false;
  }

  if (mode == 1) {
    repeat_done++;

    if (repeat_done >= repeat_max) {
      sw_done++;
      repeat_done = 0;
      change_step();
      if (sw_done >= sw_max) sw_done = 0;
    } else {
      if (fillin){
        uint8_t per = fillPeriodFromIdx(fillPeriodIdx); // 1/2/4/8/16
        if (per>0 && (repeat_done % per)==0){
          if (genre <= 3){
            uint8_t idx = (genre==0)?change_bnk1:(genre==1)?change_bnk2:(genre==2)?change_bnk3:change_bnk4;
            loadPresetFill(genre, idx);
            fillActive = true;
          } else {
            fillin_step();
          }
        }
      }
    }
  }
}
ISR(PCINT0_vect) {
  static uint8_t lastB = PINB;
  uint8_t b       = PINB;
  uint8_t changed = b ^ lastB;
  uint8_t rising  = (~lastB) & b;

  if (changed) {
    // Use mapped pins for CLK/RST based on OLED rotation
    if (rising & _BV(mapClkPin())) handleStepEdgeISR();
    if (rising & _BV(mapRstPin())) {
      if (rstAction == RIN_RESET) {
        handleResetEdgeISR();
      } else {
        runRstAction(rstAction);  // GEN/MUT/FILL (was deferred to the loop)
        rstActionFlag = 1;        // redraw
      }
      #if DEBUG
      dbg_rst_evt = rstAction;
      #endif
    }
    autoWrapISR();  // after the RST action: the order the loop used
  }
  lastB = b;
}
ISR(TIMER1_COMPA_vect) {
  if (clkSource == CLK_INT) {
    handleStepEdgeISR();
    autoWrapISR();
  }
}
// TRG mode: end each channel's trigger after TRIG_TICKS ticks (10 ms), whatever the loop does.
// As in the old loop code, triggers are only switched off while the mode is TRG (after a switch
// to GAT/FF the next step takes over the outputs). The tick stops when no trigger is left.
ISR(TIMER2_COMPA_vect) {
  uint8_t active = trigActiveMask, ended = 0;
  uint8_t bit = 1;
  for (uint8_t ch=0; ch<6; ch++, bit <<= 1){
    if (!(active & bit)) continue;
    if (trigTicks[ch] && --trigTicks[ch]) continue;
    ended |= bit;
  }
  if (ended && outMode == OUT_TRG) {
    uint8_t newMask = outBits & ~ended;
    outBits = newMask;
    trigActiveMask = active & ~ended;
    writeOutputsFast(newMask);
    writeLEDsFast(newMask);
  }
  if (!trigActiveMask) TIMSK2 &= ~_BV(OCIE2A);
}
