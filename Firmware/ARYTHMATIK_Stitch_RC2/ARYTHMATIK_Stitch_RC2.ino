// STITCH RC2: fork of the A-RYTH-MATIK Stitch firmware with switchable CLK/RST jacks.
// Clock modes (secret menu CLK, serial K0..3): SL = CLK/RST inputs (slave), MA = clock out on CLK
// and reset out on RST (master), OC = clock out on both jacks, M7 = clock out on CLK and track 7
// (gate) on RST. Hardware validation pending.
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
 * - MANUAL edit + AUTO with 4 user banks (EEPROM, web editor) + GE generative style
 * - Per-track length 1..16 steps (polyrhythm); all tracks restart together every RB bars
 * - Fill system (periodic 1/2/4/8/16, one-shot via RST=Fill)
 * - GEN/MUT one-shots + RST jack live override (Reset/Fill/Gen/Mut)
 * - Secret menu: ROT/ENC/CLK/RIN defaults + SAVE(Hold)/FACT(Hold)
 *   ROT (panel upside down: display, jacks) and ENC (encoder direction) are the module setup
 *   shared with the other firmwares (ModuleSetup.h, EEPROM byte 1000)
 * - Serial @115200 mini protocol:
 *     V?                           -> V=STITCH-USR2 (protocol version, for the web editor)
 *     P?                           -> P=h1,h2,h3,h4,h5,h6,h7,LLLLLLL  (current pattern CH1..CH7,
 *                                     L = track length - 1 in hex, one digit per track)
 *     P=h1,...,h6[,h7[,LLLLLLL]]   -> load current pattern + save
 *     Ybp?                         -> Ybp=h1,...,h7,LLLLLLL  user preset p (0..7) of bank b (0..3)
 *     Ybp=h1,...,h7,LLLLLLL        -> write user preset (transport stopped, else STOP FIRST)
 *     C?                           -> C=bpm,clk,mode,style,fill,rep,sw,enc,oled,rst,fper,out
 *     B###                         -> BPM 60..240
 *     K0..3                        -> Clock 0=SL,1=MA,2=OC,3=M7
 *     M0/1                         -> Mode  0=MAN,1=AUTO
 *     S0..4                        -> Style U1..U4 (user banks), GE (generative)
 *     F0/1                         -> Fill enable
 *     R0..4                        -> Repeat token (4/8/16/32/ET)
 *     W0..4                        -> Switch span (2/4/8/16/ET)
 *     E0/1                         -> Encoder dir 0=CW,1=CCW
 *     O0/1                         -> OLED flip 0/180
 *     N0..3                        -> Default RST jack action (persisted)
 *     T0/1/2                       -> Output mode TRG/GAT/FF
 *     G / U                        -> one-shot Generate / Mutate
 *     D0 / D1                      -> Debug off/on (no output: DEBUG is 0)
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
#define LEDCLK_PD_BIT 4 // D4: CLK LED (D22 on the PCB), follows the CLK signal
// LED4/LED5 share D0/D1 with the USB serial. After the boot window without an editor the UART
// is released (serialWindowCheck) and writeLEDsFast() then drives them too.
static volatile uint8_t ledsOnSerialPins = 0;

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
#define EE_SIG_VAL  0xA8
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
#define EE_PPQN 29
#define EE_PULSE 30
#define EE_RBAR 31
#define EE_IMAGE_SIZE 32  // bytes 0..EE_TIMEOUT, saved as one block
// 33..38 CH7 + gate7, 39 F-EV tag (see setup/save_data)
// User banks: 4 banks x 8 presets, written by the web editor (serial Y command).
// One preset = 18 bytes: CH1..CH7 words (high byte first) + 4 bytes of track lengths
// (one nibble per track, length - 1, CH1 in the high nibble of the first byte).
#define EE_UB_TAG_ADDR 40   // 0x5B once the user banks were initialised
#define EE_UB_TAG      0x5B
#define EE_CUR_LEN     41   // 41..44: track lengths of the current pattern
#define EE_UB_BASE     48   // 48..623: user presets
#define UB_BANKS       4
#define UB_PRESET_SIZE 18
#define STYLE_GE       UB_BANKS  // generative style, after the user banks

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
#define DEBUG 0
#if DEBUG
bool dbg = false;                    // serial D1/D0
volatile uint8_t dbg_rst_evt = 255;  // last RST action seen (0..3), 255 = none
#endif

// ---------- idle timeout bar (bottom line) ----------
uint8_t menuTimeoutSec = 5;  // configurable timeout (bar view) - saved in secret menu
unsigned long lastUIActivityMs = 0;
bool hideUI = false;
// During playback, the progress bar is the default view. Encoder interaction temporarily
// restores the live menu; the configured UI timeout returns to the progress bar.
bool liveMenuOverride = false;

// ---------- deferred EEPROM writes (performance optimization) ----------
bool eepromDirty = false;
bool setupDirty = false;
uint8_t defaultRstAction = 0;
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

// Four supported clock modes only: SL, MA, OC, M7.
enum ClockSrc { CLK_EXT = 0, CLK_INT = 1, CLK_ONLY = 2, CLK_MASTER7 = 3 };
static inline bool usesInternal(uint8_t m) { return m==CLK_INT || m==CLK_ONLY || m==CLK_MASTER7; }
static inline bool usesResetInput(uint8_t m) { return m==CLK_EXT; }
volatile uint8_t clockPhase=0, clockPulse=0, resetPulse=0;
volatile bool transportRunning=false;
volatile bool startResetPending=false;
volatile uint8_t ppqnIndex=2, pulseMs=5, resetBars=1;
volatile uint16_t gate7LongMs=120, gate7ShortMs=30, gate7Ticks=0;
volatile bool gate7UseLong=true;
// The seven tracks, CH1..CH7 (bit 15 = step 1). Shared with the interrupts: the loop changes
// them only inside ATOMIC_BLOCK, which is also a compiler barrier.
uint16_t chs[7] = { 0x8888, 0x0808, 0xCCCC, 0x2222, 0x0000, 0x0000, 0x2222 };
#define ch1_step chs[0]
#define ch2_step chs[1]
#define ch3_step chs[2]
#define ch4_step chs[3]
#define ch5_step chs[4]
#define ch6_step chs[5]
#define ch7_step chs[6]
volatile uint8_t clkSource = CLK_EXT;
static inline void gate7Off() { PORTB &= ~_BV(mapRstPin()); gate7Ticks=0; }
static inline void gate7Hit() {
  if (clkSource != CLK_MASTER7 || !transportRunning) return;
  PORTB |= _BV(mapRstPin());
  gate7Ticks = (gate7UseLong ? gate7LongMs : gate7ShortMs) * 2; // Timer2: 0.5 ms ticks
  TIMSK2 |= _BV(OCIE2A);
}

const uint8_t ppqnValues[] = {1,2,4,8,16,24};
volatile uint16_t barSteps=0;
static uint8_t lastB;
static inline void startPulseTimer() {
  if (!(TIMSK2 & _BV(OCIE2A))) { TCNT2=0; TIFR2=_BV(OCF2A); TIMSK2 |= _BV(OCIE2A); }
}
static inline void clockOutPulse(uint8_t mode) {
  clockPulse=pulseMs*2;
  uint8_t mask=_BV(mapClkPin());
  if(mode==CLK_ONLY) { resetPulse=clockPulse; mask |= _BV(mapRstPin()); }
  PORTB |= mask; PORTD |= _BV(LEDCLK_PD_BIT); startPulseTimer();
}
static inline void resetOutPulse() { resetPulse=pulseMs*2; PORTB |= _BV(mapRstPin()); startPulseTimer(); }
static inline void markDirty();

volatile uint16_t bpm = 120;

// Output mode
enum OutMode : uint8_t { OUT_TRG = 0, OUT_GAT = 1, OUT_FF = 2 };
volatile uint8_t outMode = OUT_TRG;

// The module setup: oledFlip (panel upside down) and encDir (encoder reversed) are kept in the
// shared byte, the secret menu and the serial commands O and E change it.
static void saveModuleSetup();

// step engine
volatile uint8_t step_count = 1;  // 1..16 (the 16-step bar: fills, REP, SW, BLD, progress bar)
// Polyrhythm: every track loops over its own length (1..16 steps). trackCur = index last played
// (255 = before the first step). All tracks start together after a reset and every RB bars.
volatile uint8_t trackLen[7] = {16,16,16,16,16,16,16};
volatile uint8_t trackCur[7] = {255,255,255,255,255,255,255};
volatile uint8_t rbBars = 0;  // bars since the last realignment
volatile uint8_t wrappedEdge = 0;
volatile uint8_t stepEdgeFlag = 0;
volatile uint8_t resetEdgeFlag = 0;
volatile uint8_t outBits = 0;  // CH1..CH6 mask
volatile uint8_t trigTicks[6];   // TRG: Timer2 ticks until the trigger ends
volatile uint8_t trigActiveMask = 0;

// ----------------- UI / Menu -------------------
int8_t  encDir = +1;  // +1 normal / -1 reverse
uint8_t mode   = 0;   // 0=MANUAL, 1=AUTO
uint8_t enc    = 112;  // selection index

// step selector range
const uint8_t STEP_MIN = 1;
const uint8_t STEP_MAX = 112;

// menu item IDs (bottom row)
const uint8_t ENC_MODE   = 113;   // MODE
const uint8_t ENC_RESET  = 114;   // RESET (hard)
const uint8_t ENC_STYLE  = 115;   // STYLE:xx (AUTO only)
// ENC_FILLIN (116) retired: F-EV:0 now disables fills.
const uint8_t ENC_CLK    = 117;  // CLK:E/I
const uint8_t ENC_BPM    = 118;  // BPM:xxx
const uint8_t ENC_REP    = 119;  // REP:xx/ET
const uint8_t ENC_SW     = 120;  // SW:xx/ET
const uint8_t ENC_GEN    = 121;  // GEN
const uint8_t ENC_MUT    = 122;  // MUT
const uint8_t ENC_RIN    = 123;  // IN:X  (RST input action, live override)
const uint8_t ENC_FPER   = 124;  // F-EV:n (fill period)
const uint8_t ENC_OMODE  = 125;  // OUT:TRG/GAT/FF
const uint8_t ENC_PPQN=126, ENC_PULSE=127, ENC_RBAR=128;
const uint8_t ENC_RUN=129, ENC_GATE7=130;
const uint8_t ENC_BLD=131;   // BLD:n  kick build-up (n = 2/4/8 bars)
const uint8_t ENC_LAST=ENC_BLD;

int16_t menuScrollCol = 0;

// -------------- Secret menu state --------------
bool  secretMenuActive = false;
// Live multi-choice editor: changes are staged until the second click.
bool liveEditing=false;
int16_t liveCandidate=0;
uint8_t liveEditItem=0;
uint8_t secretIndex    = 0;  // 0 CLK, 1 PPQ, 2 PW, 3 RB, 4 G7L, 5 G7S, 6 OUT, 7 IN, 8 OLED, 9 ENC, 10 RIN, 11 TIMEOUT, 12 SAVE, 13 FACT
long secretEncOld      = 0;
bool secWasPressed     = false;
unsigned long secPressStart = 0;

// --------------- Patterns/state ---------------
// The step interrupt reads the patterns, and the interrupts also change them (AUTO wrap, RST
// Fill/Gen/Mut) together with the AUTO counters and the LFSR. The loop changes any of them
// only inside ATOMIC_BLOCK (onClick, serial commands), which is also a compiler barrier.

// Track access by index (0 = CH1 .. 6 = CH7).
#define chGet(ch) (chs[ch])
#define chSet(ch,v) (chs[ch]=(v))
// Track lengths packed in 4 bytes: one nibble (length - 1) per track, CH1 = high nibble of byte 0.
static uint8_t lenNib(const uint8_t *l, uint8_t ch) { return (ch & 1) ? (l[ch>>1] & 15) : (l[ch>>1] >> 4); }
static void lensPack(uint8_t *l) {
  for (uint8_t i=0;i<4;i++) l[i]=0xFF;
  for (uint8_t ch=0;ch<7;ch++) {
    uint8_t n=trackLen[ch]-1;
    l[ch>>1] = (ch & 1) ? ((l[ch>>1] & 0xF0) | n) : ((l[ch>>1] & 0x0F) | (n << 4));
  }
}
// Positions after a pattern change: the tracks continue from the current bar position.
static void syncTrackPos() {
  for (uint8_t ch=0;ch<7;ch++) trackCur[ch] = step_count ? (uint8_t)((step_count-1) % trackLen[ch]) : 255;
}
static void lensUnpack(const uint8_t *l) {
  for (uint8_t ch=0;ch<7;ch++) trackLen[ch] = lenNib(l,ch) + 1;
  syncTrackPos();
}
static void lensAll16() { for (uint8_t ch=0;ch<7;ch++) trackLen[ch]=16; syncTrackPos(); }
// Reset: every track starts again from its first step.
static inline void resetTrackPos() { for (uint8_t ch=0;ch<7;ch++) trackCur[ch]=255; rbBars=0; }
static inline uint16_t ubAddr(uint8_t b, uint8_t i) { return EE_UB_BASE + (uint16_t)(b*8+i)*UB_PRESET_SIZE; }

uint8_t genre = 0;               // Active STYLE: 0..3 user banks, 4 = GE
volatile uint8_t pendingGenre = 0; // Selected STYLE, committed at next REP boundary
volatile bool pendingStyle = false;
// Fill enable is represented by fillPeriodIdx != 0.
uint8_t sw = 0;                  // switch span token
int repeat = 2, repeat_max = 16, repeat_done = 0;
int sw_max = 1, sw_done = 0;

uint8_t bankIndex[UB_BANKS] = {};

// RST action (live)
enum RstAction : uint8_t { RIN_RESET = 0, RIN_FILL = 1, RIN_GEN = 2, RIN_MUT = 3 };
uint8_t rstAction = RIN_RESET;             // runtime override (bottom menu)
volatile uint8_t rstActionFlag = 0;        // set by ISR for non-reset actions

// Fill scheduler
uint8_t fillPeriodIdx = 3;  // 0=OFF; 1..5 => 1/2/4/8/16
bool    fillActive = false; // legacy flag, retained for compatibility
static bool autoGenFillActive = false; // AUTO generative fill, one bar
// MANUAL: preserve the exact user-edited pattern, including CH7, while a one-bar fill plays.
static uint16_t manualBase[7] = {};
static bool manualFillActive = false;
// Kick build-up (BLD): kick 8ths for the first half of the bars, 16ths for the second half.
static uint8_t buildSel = 0;               // 0..2 -> 2/4/8 bars (RAM only, default 2)
static volatile uint8_t buildPending = 0;  // armed: starts at the next bar
static volatile uint8_t buildLeft = 0;     // bars still to play, current one included
static uint8_t buildBars = 0;              // length of the running build-up
static uint8_t manualFillBars = 0;  // position (1..F-EV) of the playing bar in the fill window; the fill plays in bar F-EV
static inline void manualSaveBase() { memcpy(manualBase, chs, sizeof(chs)); }
static inline void manualRestoreBase() { memcpy(chs, manualBase, sizeof(chs)); manualFillActive=false; }
// Generative MANUAL fill: short, bounded and channel-aware. Runs once per
// requested fill, not at every step. Uses the existing 16-bit LFSR.
// Defined below the LFSR function to avoid adding a second RNG.
static inline void manualApplyFill();

static inline uint8_t fillPeriodFromIdx(uint8_t i) { return i ? (uint8_t)(1u << (i-1)) : 0; }

// ========== PRESETS ==========
// The presets are user memories in EEPROM (EE_UB_BASE), edited with the web editor.
// Track order in EEPROM and on the serial line: CH1..CH7.
//   CH1 kick | CH2 snare | CH3 short hat | CH4 alternate kick | CH5 alternate snare
//   CH6 alternate short hat | CH7 long snare/accents
static const uint16_t DEFAULT_PATTERN[7] PROGMEM = { 0x8888, 0x0808, 0x2222, 0, 0, 0, 0 };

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
static void configureClockIO();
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
void onLongClick(EncoderButton& eb);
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

// Generative fill (MANUAL and AUTO): preserve the user's exact seven-channel pattern. Only add
// a few randomized end-of-bar accents to snares and short hats. CH1/CH4
// kicks and CH7 long hat remain unchanged. No extra pattern tables/RAM.
// Length is random: SHORT = last 4 steps (13-16), LONG = last 8 steps (9-16, a bit denser).
// Bit 0 = step 16, so mask 3 covers steps 13-16 and mask 7 covers steps 9-16.
static inline void manualApplyFill() {
  manualSaveBase();
  uint8_t r=fastRandom8();
  const uint8_t m = (r & 0x80) ? 7 : 3;   // 50% long, 50% short
  // Snare 2: one or two ghost notes in the fill window (one more in a long fill).
  ch2_step |= (uint16_t)(1u << (r & m));
  if (r & 0x20) ch2_step |= (uint16_t)(1u << ((r >> 2) & m));
  if (m == 7) ch2_step |= (uint16_t)(1u << (fastRandom8() & m));
  // Alternate snare 5: occasional, complementary last-beat accent.
  r=fastRandom8();
  if (r & 0x80) ch5_step |= (uint16_t)((1u << (r & m)) & ~ch2_step);
  // Short hat 3: a variable two-hit roll near the bar ending (three hits in a long fill).
  r=fastRandom8();
  ch3_step |= (uint16_t)(1u << (r & m));
  ch3_step |= (uint16_t)(1u << ((r >> 3) & m));
  if (m == 7) ch3_step |= (uint16_t)(1u << (fastRandom8() & m));
  // Alternate short hat 6: one accent that avoids hat 3 if possible.
  r=fastRandom8();
  ch6_step |= (uint16_t)((1u << (r & m)) & ~ch3_step);
  manualFillActive=true;
}

// -------- GEN + MUT (compact musical) --------
// Generative routing: CH1 kick, CH2 snare, CH3 short hat,
// CH4 alternate kick, CH5 long-hat accents, CH6 alternate short hat.
// Masks use bit 15 as step 1 and bit 0 as step 16.
static const uint16_t GEN_KICK_ANCHORS = 0x8888u; // steps 1,5,9,13
static const uint16_t GEN_SNARE_ANCHORS = 0x0808u; // steps 5,13
static inline uint16_t genSparseLongHat() {
  // 0..2 isolated accents, never adjacent; no dense long-hat rolls.
  uint16_t m = 0;
  if (fastRandomChance(65)) m |= (uint16_t)(1u << (fastRandom8() & 15));
  if (fastRandomChance(30)) {
    uint8_t pos = fastRandom8() & 15;
    uint16_t bit = (uint16_t)(1u << pos);
    uint16_t adjacent = (uint16_t)((m << 1) | (m >> 1) | (m << 15) | (m >> 15));
    if (!(adjacent & bit) && !(m & bit)) m |= bit;
  }
  return m;
}
#define a ch1_step
#define b ch2_step
#define c ch3_step
#define d ch4_step
#define e ch5_step
#define f ch6_step
static void genRandomPattern() {
  // CH1 main kick, steady 4/4 anchor with optional syncopation.
  a = GEN_KICK_ANCHORS;
  if (fastRandomChance(32)) a |= (1u << 13);
  if (fastRandomChance(22)) a |= (1u << 1);
  // CH3 short hats, primarily offbeat or eighth-note subdivisions.
  c = 0x2222u;
  for (uint8_t i=0;i<16;i+=2) if (fastRandomChance(38)) c |= (uint16_t)(1u << (15-i));
  // CH6 alternate short hats, sparse and offset from CH3.
  f = 0;
  for (uint8_t i=0;i<16;i++) if (!(c & (1u << i)) && fastRandomChance(24)) f |= (uint16_t)(1u << i);
  // CH4 alternate kick, low-density syncopations.
  d = 0;
  for (uint8_t i=0;i<16;i++) if (!(a & (1u << i)) && fastRandomChance(12)) d |= (uint16_t)(1u << i);
  // CH7 inherits the sparse long-hat role, CH5 becomes alternate snare.
  ch7_step = genSparseLongHat();
  e = (uint16_t)(0x2020u & ~b);
  // CH2 snare on beats 2 and 4, with occasional ghost hits.
  b = GEN_SNARE_ANCHORS;
  if (fastRandomChance(26)) b |= (1u << 2);
  if (fastRandomChance(18)) b |= (1u << 10);
  e &= ~b;
  lensAll16();
}
#undef a
#undef b
#undef c
#undef d
#undef e
#undef f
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
static inline void mutateGE() {
  // CH1 is the immutable kick track: MUT must never alter its bitmask.
  mutateMask(ch2_step, ch2_step);  // the snare hits already there are kept; MUT only adds ghosts
  mutateMask(ch3_step, 0);
  mutateMask(ch4_step, 0);
  ch4_step &= (uint16_t)~ch1_step;  // alternate kick never doubles the main kick
  mutateMask(ch5_step,0);
  ch5_step &= ~ch2_step;
  if (fastRandomChance(35)) ch7_step = genSparseLongHat();
  mutateMask(ch6_step, 0);
}

// ---------- helpers ----------
// The Timer1 helpers restore the interrupt state (they are also called inside ATOMIC_BLOCK).
static void recalcTimer1() {
  // OCR1A = F_CPU * 60 / (prescaler * 4 steps/beat * BPM) - 1  (16 MHz: 3750000 / BPM - 1)
  uint32_t ocr = T1_STEP_CONST / (12UL * (uint32_t)bpm);
  if (ocr > 0) ocr--;
  if (ocr < 1UL) ocr = 1UL;
  if (ocr > 65535UL) ocr = 65535UL;
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    OCR1A = (uint16_t)ocr;
  }
}
static void internalClockStart() {
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    TCCR1A = 0; TCCR1B = 0; TCNT1=0; clockPhase=0; TIFR1=_BV(OCF1A);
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
// Reconfigure only the two clock jacks, preserving the six rhythm outputs.
static void configureClockIO() {
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    internalClockStop();
    const uint8_t mask=_BV(CLK_PB_BIT)|_BV(RST_PB_BIT);
    PCMSK0 &= ~mask;
    DDRB &= ~mask;
    PORTB &= ~mask;
    clockPulse=resetPulse=0; gate7Ticks=0; barSteps=0; clockPhase=0;
    step_count=0; wrappedEdge=0; manualFillBars=1; PORTD &= ~_BV(LEDCLK_PD_BIT); resetTrackPos();
    uint8_t outputs=0;
    if (usesInternal(clkSource)) outputs |= _BV(mapClkPin());
    if (!usesResetInput(clkSource)) outputs |= _BV(mapRstPin());
    DDRB |= outputs;
    lastB=PINB; PCIFR=_BV(PCIF0);
    PCMSK0 |= mask & ~outputs;
    PCICR |= _BV(PCIE0);
    transportRunning=false; startResetPending=false;
    outBits=0; trigActiveMask=0;
    writeOutputsFast(0); writeLEDsFast(0);
    TIMSK2 &= ~_BV(OCIE2A);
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
  if (ledsOnSerialPins) {  // UART released: LED4 = D0, LED5 = D1
    if (mapped & (1<<3)) PORTD |= _BV(LED4_PD_BIT); else PORTD &= ~_BV(LED4_PD_BIT);
    if (mapped & (1<<4)) PORTD |= _BV(LED5_PD_BIT); else PORTD &= ~_BV(LED5_PD_BIT);
  }
}

static void saveModuleSetup() { setupDirty=true; markDirty(); }

// ====== tiny serial (pattern + config) ======
static char sBuf[64];
// Serial editor window: the UART runs for SERIAL_WINDOW_MS after power-up (opening the port resets
// the Nano, which restarts the window). If no byte arrives, the UART is released for good and
// D0/D1 drive LED4/LED5. Once the editor has sent anything, the serial stays on until power-off.
static const uint16_t SERIAL_WINDOW_MS = 8000;
static bool serialOn = true;
static bool serialSeen = false;
static inline void serialInit() { Serial.begin(115200); }
static void serialWindowCheck() {
  if (!serialOn || serialSeen || millis() < SERIAL_WINDOW_MS) return;
  Serial.flush();
  Serial.end();
  serialOn = false;
  DDRD |= _BV(LED4_PD_BIT) | _BV(LED5_PD_BIT);  // D0/D1 as outputs
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) { ledsOnSerialPins = 1; writeLEDsFast(outBits); }
}
static inline void printHex4(uint16_t v) {
  if (v < 0x1000) Serial.print('0');
  if (v < 0x100)  Serial.print('0');
  if (v < 0x10)   Serial.print('0');
  Serial.print(v, HEX);
}
// "h1,h2,...[,LLLLLLL]": up to 7 pattern words, then the 7 length digits. Returns the number
// of fields, 0 if the line is malformed.
static uint8_t parseFields(const char* p, uint16_t w[7], uint8_t lens[4]) {
  uint8_t n=0;
  for (;;) {
    uint32_t v = 0; uint8_t digits = 0;
    for (;; p++, digits++) {  // hex digits (own parser: strtoul costs ~460 bytes of flash)
      uint8_t ch = *p, x;
      if (ch >= '0' && ch <= '9') x = ch - '0';
      else { ch |= 0x20; if (ch >= 'a' && ch <= 'f') x = ch - 'a' + 10; else break; }
      v = (v << 4) | x;
    }
    if (!digits || digits > 7 || n >= 8) return 0;
    if (n < 7) w[n] = (uint16_t)v;
    else for (uint8_t ch=0; ch<7; ch++) {  // one hex digit per track, CH1 first
      uint8_t nib = (v >> (4*(6-ch))) & 15;
      if (ch & 1) lens[ch>>1] = (lens[ch>>1] & 0xF0) | nib; else lens[ch>>1] = (lens[ch>>1] & 0x0F) | (nib << 4);
    }
    n++;
    if (*p == 0) return n;
    if (*p++ != ',') return 0;
  }
}
static void printPattern(const uint16_t w[7], const uint8_t lens[4]) {
  for (uint8_t i=0;i<7;i++) { printHex4(w[i]); Serial.print(','); }
  for (uint8_t ch=0;ch<7;ch++) Serial.print(lenNib(lens,ch), HEX);
  Serial.println();
}
static void serialPoll() {
  if (!serialOn || !Serial.available()) return;
  serialSeen = true;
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
    ATOMIC_BLOCK(ATOMIC_RESTORESTATE) { clkSource = constrain(atoi(&sBuf[1]),0,3); configureClockIO(); }
    markDirty();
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
    genre = constrain(v,0,STYLE_GE);
    markDirty();
    Serial.println(F("OK")); return;
  }

  // F0/1 : Fill enable
  if (sBuf[0]=='F'){
    fillPeriodIdx = (sBuf[1]=='1') ? (fillPeriodIdx ? fillPeriodIdx : 3) : 0;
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
    ATOMIC_BLOCK(ATOMIC_RESTORESTATE) { oledFlip = (sBuf[1]=='1')?1:0; configureClockIO(); }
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
    defaultRstAction=(uint8_t)v; markDirty();
    Serial.println(F("OK")); return;
  }

  // V? : protocol version, lets the web editor check the firmware
  if (sBuf[0]=='V' && sBuf[1]=='?'){ Serial.println(F("V=STITCH-USR2")); return; }

  uint16_t w[7]; uint8_t lens[4];
  // P? : dump current pattern (CH1..CH7 + lengths)
  if (sBuf[0]=='P' && sBuf[1]=='?'){
    ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {  // one consistent pattern
      for (uint8_t ch=0;ch<7;ch++) w[ch]=chGet(ch);
      lensPack(lens);
    }
    Serial.print(F("P="));
    printPattern(w, lens);
    return;
  }

  // P=h1,...,h6[,h7[,LLLLLLL]] : set current pattern + save
  if (sBuf[0]=='P' && sBuf[1]=='='){
    ATOMIC_BLOCK(ATOMIC_RESTORESTATE) { w[6]=ch7_step; lensPack(lens); }
    uint8_t n = parseFields(&sBuf[2], w, lens);
    if (n >= 6){
      ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
        for (uint8_t ch=0;ch<7;ch++) chSet(ch, w[ch]);
        lensUnpack(lens);
      }
      save_data(); uiDirty=true;
      Serial.print(F("OK\n"));
    } else Serial.print(F("ERR\n"));
    return;
  }

  // Ybp? / Ybp=... : user preset p (0..7) of bank b (0..3)
  if (sBuf[0]=='Y'){
    uint8_t b=sBuf[1]-'0', i=sBuf[2]-'0';
    if (b >= UB_BANKS || i > 7) { Serial.print(F("ERR\n")); return; }
    uint8_t rec[UB_PRESET_SIZE];
    if (sBuf[3]=='?'){
      EEPROM.get(ubAddr(b,i), rec);
      for (uint8_t ch=0;ch<7;ch++) w[ch]=word(rec[2*ch], rec[2*ch+1]);
      Serial.print('Y'); Serial.print((char)sBuf[1]); Serial.print((char)sBuf[2]); Serial.print('=');
      printPattern(w, &rec[14]);
      return;
    }
    if (sBuf[3]=='='){
      if (transportRunning) { Serial.println(F("STOP FIRST")); return; }
      lens[0]=lens[1]=lens[2]=lens[3]=0xFF;
      if (parseFields(&sBuf[4], w, lens) != 8) { Serial.print(F("ERR\n")); return; }
      for (uint8_t ch=0;ch<7;ch++) { rec[2*ch]=highByte(w[ch]); rec[2*ch+1]=lowByte(w[ch]); }
      for (uint8_t k=0;k<4;k++) rec[14+k]=lens[k];
      EEPROM.put(ubAddr(b,i), rec);
      Serial.print(F("OK\n"));
      return;
    }
    Serial.print(F("ERR\n")); return;
  }

  // C? => full config dump (...,rst,fper,out)
  if (sBuf[0]=='C' && sBuf[1]=='?'){
    Serial.print(F("C="));
    Serial.print((int)bpm);       Serial.print(',');
    Serial.print((int)clkSource); Serial.print(',');
    Serial.print((int)mode);      Serial.print(',');
    Serial.print((int)genre);     Serial.print(',');
    Serial.print((int)(fillPeriodIdx!=0)); Serial.print(',');
    Serial.print((int)repeat);    Serial.print(',');
    Serial.print((int)sw);        Serial.print(',');
    Serial.print((encDir==-1)?1:0); Serial.print(',');
    Serial.print((int)oledFlip);  Serial.print(',');
    Serial.print((int)defaultRstAction); Serial.print(',');
    Serial.print((int)fillPeriodIdx); Serial.print(',');
    Serial.println((int)outMode);
    return;
  }

  // Q : factory reset
  if (sBuf[0]=='Q' && sBuf[1]==0){
    if (transportRunning) { Serial.println(F("STOP FIRST")); return; }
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
  pinMode(4, OUTPUT);   // CLK LED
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
  for (uint8_t i=0;i<6;i++) chs[i] = word(ee[1+2*i], ee[2+2*i]);
  // One-time migration: old CH5 long hats move to CH7, CH5 becomes alternate snare.
  if (EEPROM.read(37)==0x72) {
    ch7_step=word(EEPROM.read(33),EEPROM.read(34));
    gate7LongMs=(uint16_t)EEPROM.read(35)*10;
    if(gate7LongMs<10 || gate7LongMs>500) gate7LongMs=120;
    gate7ShortMs=(uint16_t)EEPROM.read(36)*10;
    if(gate7ShortMs<10 || gate7ShortMs>500) gate7ShortMs=30;
    gate7UseLong=(EEPROM.read(38)!=0);
  } else {
    ch7_step=ch5_step;
    ch5_step=0x0000;
    gate7LongMs=120; gate7ShortMs=30; gate7UseLong=true;
    // Migration is kept in RAM until a safe stopped transport save.
    eepromDirty=true;
  }

  // first-run defaults
  if (ee[EE_SIG_ADDR] != EE_SIG_VAL) {
    // initialize current pattern to first entry of bank1 base
    for (uint8_t ch=0;ch<7;ch++) chSet(ch, pgm_read_word(&DEFAULT_PATTERN[ch]));
    ee[EE_SIG_ADDR] = EE_SIG_VAL;
    setDefaultSettings(ee);
    storeSteps(ee);
    EEPROM.put(0, ee);  // one block write (one page swap on the LGT8F)
  }

  // User banks: on the first start of this firmware every preset gets the default pattern
  // (all tracks 16 steps) until the web editor writes the user's presets.
  if (EEPROM.read(EE_UB_TAG_ADDR) != EE_UB_TAG) {
    uint8_t rec[UB_PRESET_SIZE];
    for (uint8_t ch=0;ch<7;ch++) { uint16_t v=pgm_read_word(&DEFAULT_PATTERN[ch]); rec[2*ch]=highByte(v); rec[2*ch+1]=lowByte(v); }
    for (uint8_t k=14;k<UB_PRESET_SIZE;k++) rec[k]=0xFF;  // lengths 16
    for (uint8_t i=0;i<UB_BANKS*8;i++) EEPROM.put(ubAddr(i>>3,i&7), rec);
    EEPROM.put(EE_CUR_LEN, *(uint8_t(*)[4])&rec[14]);  // current pattern: 16 steps
    EEPROM.update(EE_UB_TAG_ADDR, EE_UB_TAG);
  }
  { uint8_t l[4]; EEPROM.get(EE_CUR_LEN, l); lensUnpack(l); }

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
  // Restore clock mode and migrate legacy values from the six-mode firmware:
  // 0 SL -> 0 SL, 1 MA -> 1 MA, 2 EC -> 0 SL, 3 ER -> 1 MA,
  // 4 OC -> 2 OC, 5 M7 -> 3 M7. Removed modes are no longer selectable.
  uint8_t savedClock = ee[EE_CLK_SRC];
  if (savedClock == 2) savedClock = CLK_EXT;
  else if (savedClock == 3) savedClock = CLK_INT;
  else if (savedClock == 4) savedClock = CLK_ONLY;
  else if (savedClock == 5) savedClock = CLK_MASTER7;
  else if (savedClock > 5) savedClock = CLK_EXT;
  clkSource = savedClock;
  if (ee[EE_CLK_SRC] != clkSource) EEPROM.update(EE_CLK_SRC, clkSource);
  ee[EE_CLK_SRC] = clkSource;
  // First boot of physical-I/O firmware: default to inputs, preserve patterns.
  if (EEPROM.read(32)!=0xC9) { clkSource=CLK_EXT; EEPROM.update(EE_CLK_SRC,CLK_EXT); EEPROM.update(32,0xC9); }
  bpm      = constrain(ee[EE_TEMPO],60,240);
  genre    = constrain(ee[EE_GENRE],0,STYLE_GE);
  mode     = constrain(ee[EE_MODE],0,1);
  repeat   = constrain(ee[EE_REPEAT],0,4);
  // EE_FILLIN is retained only for migration from older firmware.
  sw       = constrain(ee[EE_SW],0,4);
  defaultRstAction=constrain(ee[EE_RST],0,3);
  rstAction=defaultRstAction;   // runtime starts with default
  // EEPROM byte 39 tags the new F-EV 0..5 encoding. Migrate old FILL and F-EV.
  fillPeriodIdx = EEPROM.read(39)==0xF5
      ? constrain(ee[EE_FPER],0,5)
      : (ee[EE_FILLIN] ? constrain(ee[EE_FPER],0,4)+1 : 0);
  outMode  = constrain(ee[EE_OMODE],0,2);
  menuTimeoutSec = constrain(ee[EE_TIMEOUT],1,30); ppqnIndex=constrain(ee[EE_PPQN],0,5); pulseMs=constrain(ee[EE_PULSE],1,10); resetBars=constrain(ee[EE_RBAR],1,32);

  // Timer2: trigger-length tick (CTC); its interrupt is on only while a trigger is high
  TCCR2A = _BV(WGM21);
  TCCR2B = T2_CS_BITS;
  OCR2A = T2_OCR;
  TIMSK2 = 0;

  // PCINT for CLK/RESET (PINB)
  PCICR |= _BV(PCIE0);
  PCMSK0 &= ~(_BV(CLK_PB_BIT) | _BV(RST_PB_BIT));

  configureClockIO();

  // EncoderButton
  encBtn.useQuadPrecision(false);
  encBtn.setDebounceInterval(10);
  encBtn.setEncoderHandler(onRotate);
  encBtn.setEncoderPressedHandler(onRotatePressed);
  encBtn.setClickHandler(onClick);
  encBtn.setLongClickHandler(onLongClick);
  encBtn.setLongClickDuration(1000);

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
  // Keep the six pairs stable in every clock and sequencer mode.
  switch(e) {
    case ENC_MODE: case ENC_STYLE: case ENC_RUN: case ENC_GATE7: case ENC_FPER:
    case ENC_BPM: case ENC_REP: case ENC_SW:
    case ENC_GEN: case ENC_MUT: case ENC_BLD: case ENC_RESET: return true;
    default: return false;
  }
}
static inline void wrapToValid() {
  if (enc >= STEP_MIN && enc <= STEP_MAX) return;
  if (enc < ENC_MODE) enc = ENC_MODE;
  if (enc > ENC_LAST) enc = ENC_MODE;
  if (!isMenuItem(enc)) {
    uint8_t tries = 0;
    while (!isMenuItem(enc) && tries++ < 18) {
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
  if (!inc) return;

  // Follow the visual menu order, then the seven 16-step tracks.
  // The entire selection is circular in both directions.
  uint8_t count = bottomItemCount();
  uint8_t pos = count;
  if (enc >= STEP_MIN && enc <= STEP_MAX) {
    pos = count + enc - STEP_MIN;
  } else {
    for (uint8_t i = 0; i < count; ++i) {
      if (bottomItemIdAt(i) == enc) { pos = i; break; }
    }
  }
  const uint8_t total = count + STEP_MAX;
  int16_t next = (int16_t)pos + inc;
  while (next < 0) next += total;
  while (next >= total) next -= total;
  enc = (next < count) ? bottomItemIdAt((uint8_t)next)
                       : (uint8_t)(STEP_MIN + next - count);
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
  serialWindowCheck();

  // idle toggle for timeout bar
  hideUI = (millis() - lastUIActivityMs) >= (unsigned long)menuTimeoutSec * 1000UL;
  if (hideUI) liveMenuOverride = false;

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
static const char styleNames[STYLE_GE+1][3] = {"U1","U2","U3","U4","GE"};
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

// Six fixed two-item pages, with inapplicable entries omitted in MANUAL/EXT modes.
static const uint8_t mainMenuOrder[12] = {
 ENC_MODE,ENC_STYLE, ENC_BPM,ENC_RUN, ENC_REP,ENC_SW,
 ENC_GATE7,ENC_FPER, ENC_GEN,ENC_MUT, ENC_BLD,ENC_RESET
};
uint8_t bottomItemCount() {
 uint8_t n=0;
 for(uint8_t i=0;i<12;i++) if(isMenuItem(mainMenuOrder[i])) ++n;
 return n;
}
uint8_t bottomItemIdAt(uint8_t idx) {
 for(uint8_t i=0;i<12;i++) if(isMenuItem(mainMenuOrder[i])) {
   if(idx==0) return mainMenuOrder[i];
   --idx;
 }
 return ENC_MODE;
}
uint8_t bottomItemWidthCh(uint8_t id) {
  switch (id) {
    case ENC_GATE7: return 7;
    case ENC_RUN: return transportRunning?7:8;
    case ENC_MODE:  return 4;   // "MODE"
    case ENC_RESET: return 5;   // "RESET"
    case ENC_STYLE: return 8;   // "STYLE:xx"
    case ENC_FPER:  return 7;   // "F-EV:n"
    case ENC_CLK:   return 6;   // "CLK:SL" / "CLK:MA" / "CLK:OC" / "CLK:M7"
    case ENC_BPM:   return (bpm < 100) ? 7 : 8;  // "BPM:xxx"
    case ENC_REP:   return 6;   // "REP:xx"
    case ENC_SW:    return 5;   // "SW:xx"
    case ENC_RIN:   return 5;   // "IN:X"
    case ENC_GEN:   return 3;
    case ENC_MUT:   return 3;
    case ENC_BLD:   return 7;   // "BLD:nn."
    case ENC_OMODE: return 7;   // "OUT:TRG"
    default:        return 3;
  }
}
static __attribute__((noinline)) char* uiCopy(char* d, const char* s) { while ((*d=*s++)) ++d; return d; }
  static __attribute__((noinline)) void uiText(char* out,const char* prefix,const char* value) {
    strcpy(uiCopy(out,prefix),value);
  }
  static __attribute__((noinline)) void uiChars(char* out,const char* prefix,char a,char b) {
    char* p=uiCopy(out,prefix); *p++=a; if(b) *p++=b; *p=0;
  }
  static __attribute__((noinline)) void uiNumber(char* out,const char* prefix,unsigned value,const char* suffix) {
    char* p=uiCopy(out,prefix); utoa(value,p,10); strcpy(p+strlen(p),suffix);
  }
  uint8_t buildItemLabel(uint8_t id, char* out) {
  if(liveEditing && liveEditItem==id) {
    switch(id) {
      case ENC_STYLE: uiText(out,"STYLE:",styleNames[liveCandidate]);return strlen(out);
      case ENC_BPM: uiNumber(out,"BPM:",(unsigned)liveCandidate,""); return strlen(out);
      case ENC_REP: {static const char* t[]={"4","8","16","32","ET"};uiText(out,"REP:",t[liveCandidate]);return strlen(out);}
      case ENC_SW: {static const char* t[]={"2","4","8","16","ET"};uiText(out,"SW:",t[liveCandidate]);return strlen(out);}
      case ENC_FPER: uiNumber(out,"F-EV:",(unsigned)fillPeriodFromIdx(liveCandidate),"");return strlen(out);
      case ENC_BLD: uiNumber(out,"BLD:",2u<<liveCandidate,"");return strlen(out);
    }
  }
  switch (id) {
    case ENC_GATE7: strcpy(out,"GATE7 L/S"); return 9;
    case ENC_RUN: strcpy(out,"RUN ON/OFF"); return 10;
    case ENC_MODE:  strcpy(out,"MODE A/M"); return 8;
    case ENC_RESET: strcpy(out, "RESET"); return 5;
    case ENC_STYLE:  // a dot means queued until the REP boundary
      uiText(out,"STYLE:",styleNames[pendingStyle ? pendingGenre : genre]);
      if (pendingStyle) { out[8]='.'; out[9]=0; }
      return (uint8_t)strlen(out);
    case ENC_FPER:   { uint8_t per=fillPeriodFromIdx(fillPeriodIdx); uiNumber(out,"F-EV:", per,""); return (uint8_t)strlen(out); }
    case ENC_BPM:    { uiNumber(out,"BPM:",(unsigned)bpm,""); return (uint8_t)strlen(out); }
    case ENC_REP:    { const __FlashStringHelper* p=repTokenF(); char b[3]; strcpy_P(b,(PGM_P)p);
                       if (b[1]) uiChars(out,"REP:",b[0],b[1]); else uiChars(out,"REP:",b[0],0); return (uint8_t)strlen(out); }
    case ENC_SW:     { const __FlashStringHelper* p=swTokenF(); char b[3]; strcpy_P(b,(PGM_P)p);
                       if (b[1]) uiChars(out,"SW:",b[0],b[1]); else uiChars(out,"SW:",b[0],0); return (uint8_t)strlen(out); }
    case ENC_GEN:    strcpy(out,"GEN"); return 3;
    case ENC_MUT:    strcpy(out,"MUT"); return 3;
    case ENC_BLD:    { uiNumber(out,"BLD:",2u<<buildSel,(buildPending||buildLeft)?".":""); return (uint8_t)strlen(out); } // dot = armed/running
  }
  out[0]=0; return 0;
}
// 5x7 fixed-width bitmap font, six-pixel pitch; draws only OLED tile row 7.
// This keeps the seven 16-step rows unchanged and needs no full framebuffer.
static const char compactChars[] PROGMEM = " 0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ:/-";
static const uint8_t compactGlyph[][5] PROGMEM = {
  {0x00,0x00,0x00,0x00,0x00},
  {0x3E,0x51,0x49,0x45,0x3E},
  {0x00,0x42,0x7F,0x40,0x00},
  {0x42,0x61,0x51,0x49,0x46},
  {0x41,0x49,0x49,0x49,0x36},
  {0x18,0x14,0x12,0x7F,0x10},
  {0x4F,0x49,0x49,0x49,0x31},
  {0x3E,0x49,0x49,0x49,0x30},
  {0x01,0x71,0x09,0x05,0x03},
  {0x36,0x49,0x49,0x49,0x36},
  {0x06,0x49,0x49,0x49,0x3E},
  {0x7E,0x09,0x09,0x09,0x7E},
  {0x7F,0x49,0x49,0x49,0x36},
  {0x3E,0x41,0x41,0x41,0x41},
  {0x7F,0x41,0x41,0x41,0x3E},
  {0x7F,0x49,0x49,0x49,0x41},
  {0x7F,0x09,0x09,0x09,0x01},
  {0x3E,0x41,0x49,0x49,0x79},
  {0x7F,0x08,0x08,0x08,0x7F},
  {0x00,0x41,0x7F,0x41,0x00},
  {0x30,0x40,0x41,0x3F,0x01},
  {0x7F,0x08,0x14,0x22,0x41},
  {0x7F,0x40,0x40,0x40,0x40},
  {0x7F,0x02,0x0C,0x02,0x7F},
  {0x7F,0x02,0x04,0x08,0x7F},
  {0x3E,0x41,0x41,0x41,0x3E},
  {0x7F,0x09,0x09,0x09,0x06},
  {0x3E,0x41,0x51,0x21,0x5E},
  {0x7F,0x09,0x19,0x29,0x46},
  {0x46,0x49,0x49,0x49,0x31},
  {0x01,0x01,0x7F,0x01,0x01},
  {0x3F,0x40,0x40,0x40,0x3F},
  {0x1F,0x20,0x40,0x20,0x1F},
  {0x3F,0x40,0x38,0x40,0x3F},
  {0x63,0x14,0x08,0x14,0x63},
  {0x03,0x04,0x78,0x04,0x03},
  {0x61,0x51,0x49,0x45,0x43},
  {0x00,0x00,0x36,0x00,0x00},
  {0x40,0x30,0x08,0x06,0x01},
  {0x08,0x08,0x08,0x08,0x08}
};
static void compactDrawText(uint8_t *tiles, uint8_t x, const char *txt, bool focused, uint8_t activeAt) {
  for(uint8_t k=0;txt[k] && x+5<128;k++,x+=6) {
    char c=txt[k]; uint8_t g=0;
    for(uint8_t n=0;n<sizeof(compactChars)-1;n++)
      if((char)pgm_read_byte(&compactChars[n])==c){g=n;break;}
    bool invert = focused;
    // The active choice is individually inverted, including when focused.
    if(k==activeAt) invert=!invert;
    for(uint8_t j=0;j<6;j++) {
      uint8_t bits=(j<5)?pgm_read_byte(&compactGlyph[g][j]):0;
      if(invert) bits=~bits;
      uint8_t px=x+j, tile=px>>3, bit=px&7;
      // U8x8 drawTile expects 8 bytes per tile, one byte per
      // horizontal pixel column, with the 8 vertical pixels in its bits.
      // Store by local X column, not by row.
      for(uint8_t r=0;r<8;r++)
        if(bits&(1<<r)) tiles[tile*8+bit] |= (1<<r);
        else tiles[tile*8+bit] &= ~(1<<r);
    }
  }
}
static uint8_t activeChoicePos(uint8_t item) {
  switch(item) {
    case ENC_MODE: return mode==1?5:7; // MODE A/M
    case ENC_RUN: return transportRunning?4:7; // RUN ON/OFF
    case ENC_GATE7: return gate7UseLong?6:8; // GATE7 L/S
    default: return 255;
  }
}
void drawBottomMenu() {
  uint8_t count=bottomItemCount(),pos=0;
  for(uint8_t i=0;i<count;i++)if(bottomItemIdAt(i)==enc){pos=i;break;}
  uint8_t first=(pos/2)*2;
  uint8_t leftId=bottomItemIdAt(first), rightId=bottomItemIdAt(first+1);
  char left[16],right[16];
  uint8_t leftLen=buildItemLabel(leftId,left);
  uint8_t rightLen=buildItemLabel(rightId,right);
  uint8_t rightX=128-rightLen*6;
  uint8_t tiles[128]={0};
  // 6px spacing. Every full-label pair fits within 128px.
  compactDrawText(tiles,0,left,enc==leftId,activeChoicePos(leftId));
  compactDrawText(tiles,rightX,right,enc==rightId,activeChoicePos(rightId));
  u8x8.setInverseFont(0);
  u8x8.drawTile(0,7,16,tiles);
}

// ---------------- OLED/UI ----------------
void drawGrid() {
  for (uint8_t r=0;r<7;r++){
    u8x8.setCursor(0, r);
    for (uint8_t c=0;c<16;c++){
      if (oledBusFailed()) return;  // I2C timeout: give up this frame (display guard)
      uint8_t idx = r*16 + c + 1;
      uint8_t bitIndex = 15 - c;
      uint8_t v = bitRead(chs[r], bitIndex);
      // Steps past the track length are blank; the playhead follows CH1's own position.
      u8x8.setInverseFont(idx == enc || (r == 0 && c == trackCur[0]));
      u8x8.write(c >= trackLen[r] ? ' ' : v ? '*' : '.');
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

  u8x8.print(F("C:")); u8x8.print(usesInternal(clkSource)?F("O"):F("I")); u8x8.print(F(" R:")); u8x8.print(usesResetInput(clkSource)?F("I"):F("O")); u8x8.print(F(" "));
  if (usesInternal(clkSource)) u8x8.print(transportRunning?F("RUN     "):F("STOP    ")); else u8x8.print(F("EXT     "));
}

// A full-width 8-pixel progress bar replaces the live bottom menu while playing.
// What the bar measures, in order of priority (AUTO):
//   1) time to the next pattern SWITCH (SW span = SW cycles of REP bars each);
//   2) if SW is not set (ET) or does not apply (GEN style): time to the end of REP;
//   3) if REP is ET too: time to the next FILL (F-EV bars); with F-EV off, a 4-bar loop.
// MANUAL has no switches: next FILL, or a 4-bar loop when F-EV is off.
void drawProgressBar(){
  uint8_t stepSnapshot, modeSnapshot, fillIdxSnapshot, genreSnapshot, swSnapshot;
  uint8_t manualBarsSnapshot;
  int repeatDoneSnapshot, swDoneSnapshot, repeatSnapshot;
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    stepSnapshot = step_count;
    modeSnapshot = mode;
    fillIdxSnapshot = fillPeriodIdx;
    genreSnapshot = genre;
    swSnapshot = sw;
    manualBarsSnapshot = manualFillBars;
    repeatDoneSnapshot = repeat_done;
    swDoneSnapshot = sw_done;
    repeatSnapshot = repeat;
  }

  uint32_t doneSteps = (stepSnapshot > 0 ? (uint32_t)(stepSnapshot - 1) : 0);
  uint8_t periodBars = fillIdxSnapshot ? fillPeriodFromIdx(fillIdxSnapshot) : 0;
  uint8_t repBars = 0;   // 0 = ET (REP never ends)
  switch (repeatSnapshot) { case 0: repBars = 4; break; case 1: repBars = 8; break; case 2: repBars = 16; break; case 3: repBars = 32; break; default: break; }
  uint8_t swSpan = 0;    // 0 = ET (no switches)
  switch (swSnapshot) { case 0: swSpan = 2; break; case 1: swSpan = 4; break; case 2: swSpan = 8; break; case 3: swSpan = 16; break; default: break; }

  uint16_t totalBars, elapsedBars;
  if (modeSnapshot == 0) {
    // MANUAL: REP/SW never change the pattern.
    totalBars = periodBars ? periodBars : 4;
    elapsedBars = (uint16_t)((manualBarsSnapshot ? manualBarsSnapshot - 1 : 0) % totalBars);
  } else if (repBars && swSpan && genreSnapshot != STYLE_GE) {
    // 1) next pattern switch. GE rebuilds the pattern at every REP end, so SW does not apply.
    totalBars = (uint16_t)repBars * swSpan;
    elapsedBars = (uint16_t)swDoneSnapshot * repBars + (uint16_t)repeatDoneSnapshot;
  } else if (repBars) {
    // 2) no switches: end of REP.
    totalBars = repBars;
    elapsedBars = (uint16_t)repeatDoneSnapshot;
  } else {
    // 3) REP=ET: next FILL (shared fill-bar counter), else a 4-bar loop.
    totalBars = periodBars ? periodBars : 4;
    elapsedBars = (uint16_t)((manualBarsSnapshot ? manualBarsSnapshot - 1 : 0) % totalBars);
  }
  uint32_t totalSteps = (uint32_t)totalBars * 16UL;
  uint32_t elapsedSteps = (uint32_t)elapsedBars * 16UL + doneSteps;

  if (totalSteps == 0) totalSteps = 16;
  if (elapsedSteps > totalSteps) elapsedSteps = totalSteps;
  uint16_t filled = (uint16_t)((elapsedSteps * 128UL) / totalSteps);
  uint8_t tiles[128];
  for (uint8_t x=0; x<128; x++) {
    // Thin top/bottom rails and a six-pixel-high fill area.
    uint8_t bits = 0x81;
    if (x < filled) bits |= 0x7E;
    if (x == 0 || x == 127) bits = 0xFF;
    tiles[x] = bits;
  }
  u8x8.setInverseFont(0);
  u8x8.drawTile(0,7,16,tiles);
}

void OLED_display() {
  drawGrid();
  if (oledBusFailed()) return;  // I2C timeout: the caller re-initialises the display
  // Row 6 contains CH7; playhead highlights one cell on CH1 only.
  if (transportRunning && !liveMenuOverride) drawProgressBar();
  else if (hideUI) drawIdleBar();
  else drawBottomMenu();
}

// ------------- preset loader -------------
// Loads user preset idx (0..7) of bank (0..3) from EEPROM: CH1..CH7 and the track lengths.
// Called from the interrupts too (AUTO wrap, RST Gen): EEPROM reads only, ~20 us.
void loadPresetBase(uint8_t bank, uint8_t idx){
  uint8_t rec[UB_PRESET_SIZE];
  EEPROM.get(ubAddr(bank,idx), rec);
  for (uint8_t ch=0;ch<7;ch++) chSet(ch, word(rec[2*ch], rec[2*ch+1]));
  lensUnpack(&rec[14]);
}

// ---- GEN / MUT with awareness of the user bank ----
// For one track, count in how many of the bank's 8 presets each step is on (0..8). The counts
// are kept as four bit planes: pl[k] bit s = bit k of the count of step s.
static void bankStats(uint8_t bank, uint8_t ch, uint16_t pl[4]) {
  pl[0]=pl[1]=pl[2]=pl[3]=0;
  for (uint8_t i=0;i<8;i++) {
    uint16_t a=ubAddr(bank,i)+2*ch;
    uint16_t carry=word(EEPROM.read(a), EEPROM.read(a+1));
    for (uint8_t k=0;k<4;k++) { uint16_t t=pl[k]&carry; pl[k]^=carry; carry=t; }
  }
}
static uint8_t statAt(const uint16_t pl[4], uint8_t bit) {
  uint8_t n=0;
  for (uint8_t k=0;k<4;k++) if (bitRead(pl[k],bit)) n |= (uint8_t)(1u<<k);
  return n;
}
// Role rules: the alternate kick never doubles the kick, the alternate snare never doubles the snare.
static inline void applyRoleRules() {
  ch4_step &= (uint16_t)~ch1_step;
  ch5_step &= (uint16_t)~ch2_step;
}
// GEN on a user bank: start from one of its presets (its lengths included), then every step of
// CH2..CH7 follows how often it is used in the bank. A step used in all 8 presets always stays;
// a step that is on in the seed is kept with (n+8)/16, a step that is off is added with n/16.
// CH1 (main kick) stays as in the seed.
static void generateForActiveStyle() {
  if (genre >= STYLE_GE) {
    genRandomPattern();
    return;
  }
  loadPresetBase(genre, fastRandom8() & 7);
  for (uint8_t ch=1;ch<7;ch++) {
    uint16_t pl[4]; bankStats(genre, ch, pl);
    uint16_t m=chGet(ch);
    for (uint8_t st=0; st<trackLen[ch]; st++) {
      uint8_t bit=15-st, n=statAt(pl,bit), r=fastRandom8() & 15;
      if (bitRead(m,bit)) { if (r >= n+8) m &= (uint16_t)~(1u<<bit); }
      else if (r < n) m |= (uint16_t)(1u<<bit);
    }
    chSet(ch,m);
  }
  applyRoleRules();
}
// MUT on a user bank: one or two changes per track (CH2..CH7) on "uncertain" steps, used by
// some presets of the bank but not all. A step moves toward the bank: on with n/8, off with
// (8-n)/8. Steps used by every preset or by none never change. CH1 never changes; CH2 only adds.
static void mutatePatternAll() {
  if (genre >= STYLE_GE) { mutateGE(); return; }
  for (uint8_t ch=1;ch<7;ch++) {
    uint16_t pl[4]; bankStats(genre, ch, pl);
    uint16_t m=chGet(ch);
    uint8_t changes = 1 + (fastRandom8() & 1);
    for (uint8_t c=0;c<changes;c++) {
      for (uint8_t t=0;t<4;t++) {  // up to 4 tries to find an uncertain step
        uint8_t bit = 15 - (fastRandom8() % trackLen[ch]);
        uint8_t n = statAt(pl,bit);
        if (n==0 || n==8) continue;
        uint16_t b=(uint16_t)(1u<<bit);
        uint8_t r=fastRandom8() & 7;
        if (m & b) { if (ch!=1 && r >= n) m &= (uint16_t)~b; }
        else if (r < n) m |= b;
        break;
      }
    }
    chSet(ch,m);
  }
  applyRoleRules();
}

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
    memcpy(steps, (mode==0 && manualFillActive) ? manualBase : chs, sizeof(steps));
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
  ee[EE_FILLIN] = 1; // legacy EEPROM field
  ee[EE_SW] = 0;
  ee[EE_RST] = RIN_RESET;
  ee[EE_FPER] = 3; // F-EV:4
  ee[EE_OMODE] = OUT_TRG;
  ee[EE_TIMEOUT] = 5; ee[EE_PPQN]=2; ee[EE_PULSE]=5; ee[EE_RBAR]=1;
}

void save_data() {
  if (transportRunning) { eepromDirty=true; return; }
  uint8_t ee[EE_IMAGE_SIZE];
  EEPROM.get(0, ee);
  storeSteps(ee);
  ee[EE_GENRE]   = genre;
  ee[EE_MODE]    = mode;
  ee[EE_REPEAT]  = repeat;
  ee[EE_FILLIN]  = fillPeriodIdx!=0; // legacy compatibility
  ee[EE_SW]      = sw;
  ee[EE_TEMPO]   = bpm;
  ee[EE_CLK_SRC] = clkSource; // Secret-menu clock mode persists.
  ee[EE_RST]=defaultRstAction; ee[EE_TIMEOUT]=menuTimeoutSec;
  ee[EE_FPER]    = fillPeriodIdx;
  ee[EE_OMODE]   = outMode; ee[EE_PPQN]=ppqnIndex; ee[EE_PULSE]=pulseMs; ee[EE_RBAR]=resetBars;
  EEPROM.put(0, ee);
  EEPROM.update(39,0xF5); // F-EV zero-off EEPROM format
  EEPROM.update(33,highByte(ch7_step)); EEPROM.update(34,lowByte(ch7_step));
  { uint8_t l[4]; lensPack(l); EEPROM.put(EE_CUR_LEN, l); }
  EEPROM.update(35,(uint8_t)(gate7LongMs/10)); EEPROM.update(36,(uint8_t)(gate7ShortMs/10)); EEPROM.update(37,0x72); EEPROM.update(38,gate7UseLong?1:0);
  if (setupDirty) { EEPROM.update(MS_ADDR, MS_TAG | (oledFlip ? MS_PANEL : 0) | (encDir < 0 ? MS_ENC : 0)); setupDirty=false; }
  eepromDirty = false;  // clear flag after write
}

// --------- AUTO change logic -------------
void change_step() {
  if (genre >= STYLE_GE) {
    genRandomPattern();
    return;
  }
  if (sw_done >= sw_max) {  // SW switch: never the preset that is already playing
    uint8_t n = fastRandom8() & 7;
    bankIndex[genre] = (n == bankIndex[genre]) ? ((n + 1) & 7) : n;
  }
  uint8_t idx = bankIndex[genre];
  loadPresetBase(genre, idx);
}

// Algorithmic fill flavors (for genre=4); banks 0..3 use preset FILL set.
static inline void makeFillFromBase() {
  ch3_step |= (uint16_t)(ch3_step >> 1);          // short-hat roll
  ch6_step |= (uint16_t)(0x1111u & ~ch3_step);    // alternate short-hat accents
  ch4_step |= (uint16_t)(0x0005u & ~ch1_step);    // alternate kick at end
  ch2_step |= 0x0007u;                           // snare roll on last steps
  if (fastRandomChance(30)) ch7_step = genSparseLongHat();
  ch5_step |= (uint16_t)(0x0005u & ~ch2_step);
}
static inline void makeFillFromBase2() {
  ch3_step |= 0x000Fu;                           // short-hat stutter
  ch6_step |= (uint16_t)(0x00A0u & ~ch3_step);    // alternate short hat
  ch4_step |= (uint16_t)(0x0012u & ~ch1_step);    // alternate kick
  ch2_step |= 0x001Fu;                           // stronger snare fill
  if (fastRandomChance(25)) ch7_step = genSparseLongHat();
  ch5_step |= (uint16_t)(0x0015u & ~ch2_step);
}
void fillin_step() {
  if (genre == STYLE_GE) { // generative style -> mutate/expand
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
    trigActiveMask = 0; gate7Off();
    writeOutputsFast(0);
    writeLEDsFast(0);
    PORTD &= ~_BV(LEDCLK_PD_BIT);
    buildLeft = 0;  // a running build-up ends (the base is restored below); an armed one stays
    if (mode==0 && manualFillActive) manualRestoreBase();
    if (mode==1 && autoGenFillActive) { manualRestoreBase(); autoGenFillActive=false; }
    resetTrackPos();
    manualFillBars=1;  // bar 1 of the fill window
    repeat_done = 0;
    sw_done = 0;
    barSteps=0; clockPhase=0; wrappedEdge=0;
    if (usesInternal(clkSource)) { TCNT1=0; TIFR1=_BV(OCF1A); }

  }
  uiDirty = true;
}
static void toggleTransport() {
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    if (!usesInternal(clkSource)) return;
    if (transportRunning) {
      transportRunning=false; liveMenuOverride=false; startResetPending=false; internalClockStop();
      clockPulse=resetPulse=0; gate7Off();
      PORTB &= ~(DDRB & (_BV(CLK_PB_BIT)|_BV(RST_PB_BIT)));
      TIMSK2 &= ~_BV(OCIE2A);
      hardResetSequencerLikeISR();
    } else {
      hardResetSequencerLikeISR();
      transportRunning=true; liveMenuOverride=false;
      if (clkSource==CLK_INT) { startResetPending=true; resetOutPulse(); }
      else internalClockStart();
    }
  }
  uiDirty=true;
}
static bool isMultiChoice(uint8_t e) {
  return e==ENC_STYLE || e==ENC_BPM || e==ENC_REP || e==ENC_SW || e==ENC_FPER || e==ENC_BLD;
}
static void liveStartEdit() {
  liveEditItem=enc; liveEditing=true;
  switch(enc) {
    case ENC_STYLE: liveCandidate=pendingStyle ? pendingGenre : genre; break;
    case ENC_BPM: liveCandidate=bpm; break;
    case ENC_REP: liveCandidate=repeat; break;
    case ENC_SW: liveCandidate=sw; break;
    case ENC_FPER: liveCandidate=fillPeriodIdx; break;
    case ENC_BLD: liveCandidate=buildSel; break;
  }
  uiDirty=true;
}
static void liveRotateEdit(int delta) {
  if(!delta)return;
  int lo=0,hi=4;
  if(liveEditItem==ENC_STYLE)hi=STYLE_GE;
  if(liveEditItem==ENC_BPM){lo=60;hi=240;}
  if(liveEditItem==ENC_FPER)hi=5;
  if(liveEditItem==ENC_BLD)hi=2;
  int v=liveCandidate+delta*(encDir>0?1:-1);
  if(v>hi)v=lo; if(v<lo)v=hi;
  liveCandidate=v; uiDirty=true;
}
static void liveCommitEdit() {
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    switch(liveEditItem) {
      case ENC_STYLE:
        // Stage STYLE; the ISR applies it only at the end of the current REP cycle.
        if (mode==1) {
          pendingGenre=(uint8_t)liveCandidate;
          pendingStyle=(pendingGenre!=genre);
        } else {
          genre=(uint8_t)liveCandidate;
          pendingStyle=false;
        }
        break;
      case ENC_BPM: bpm=liveCandidate; recalcTimer1(); break;
      case ENC_REP: repeat=liveCandidate; break;
      case ENC_SW: sw=liveCandidate; break;
      case ENC_FPER:
        fillPeriodIdx=liveCandidate;
        if (!fillPeriodIdx && mode==0 && manualFillActive) manualRestoreBase();
        if (!fillPeriodIdx && mode==1 && autoGenFillActive) { manualRestoreBase(); autoGenFillActive=false; }
        if (!fillPeriodIdx) manualFillBars=0;
        break;
      case ENC_BLD: {
        // Idle: arm (starts at the next bar). Armed: same length cancels, a new length re-arms.
        // A running build-up is never touched; the new length applies to the next one.
        uint8_t c=(uint8_t)liveCandidate;
        if (!buildLeft) buildPending = (c!=buildSel) ? 1 : !buildPending;
        buildSel=c;
        break;
      }
    }
  }
  liveEditing=false; markDirty(); uiDirty=true;
}
void onRotate(EncoderButton& eb) {
  lastUIActivityMs = millis(); hideUI = false;
  if (transportRunning) liveMenuOverride = true;
  int inc = eb.increment();
  if(liveEditing)liveRotateEdit(inc); else stepEnc(inc);
}
void onRotatePressed(EncoderButton& eb) {
  lastUIActivityMs=millis();hideUI=false;
  if (transportRunning) liveMenuOverride = true;
  int inc=eb.increment();
  if(liveEditing)liveRotateEdit(inc);else stepEnc(inc);
}
// Long press (1..5 s, on release) on a step of the grid: that step becomes the last step of its
// track (track length 1..16). A long press on the step that is already the last one gives the
// track its full 16 steps again. Held 5 s, the secret menu opens instead.
void onLongClick(EncoderButton& eb) {
  if (secretMenuActive || liveEditing || enc < STEP_MIN || enc > STEP_MAX) return;
  lastUIActivityMs=millis(); hideUI=false;
  uint8_t ch=(enc-1)>>4, l=((enc-1)&15)+1;
  if (trackLen[ch]==l) l=16;
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE){ trackLen[ch]=l; syncTrackPos(); }
  markDirty(); uiDirty=true;
}
void onClick(EncoderButton& eb) {
  lastUIActivityMs = millis(); hideUI = false;
  if (transportRunning) liveMenuOverride = true;
  if(liveEditing) {liveCommitEdit();return;}
  if(isMultiChoice(enc)) {liveStartEdit();return;}
  if(enc==ENC_GATE7) {gate7UseLong=!gate7UseLong;markDirty();uiDirty=true;return;}
  

  // Patterns, AUTO state and the LFSR are shared with the step/RST interrupts. The longest
  // action (GEN) keeps interrupts off for ~0.2 ms; a clock edge in that time waits.
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
  if (enc >= STEP_MIN && enc <= STEP_MAX) {
    uint8_t col = (enc - 1) % 16;
    uint8_t bitIndex = 15 - col;
    uint16_t bit = (1U << bitIndex);
    chs[(enc - 1) >> 4] ^= bit;
    markDirty();
  } else {
    if (enc == ENC_MODE) {
      if (mode==0 && manualFillActive) manualRestoreBase();
      if (mode==1 && autoGenFillActive) { manualRestoreBase(); autoGenFillActive=false; }
      manualFillBars=0; buildPending=0; buildLeft=0;
      pendingStyle=false; // Never carry a queued AUTO transition across mode changes.
      mode = (mode==0)?1:0; markDirty();
      if (mode==1) change_step();
      wrapToValid();
    } else if (enc == ENC_RESET) {
      hardResetSequencerLikeISR();
    } else if(enc==ENC_RUN) { toggleTransport();
    } else if (enc == ENC_GEN) {
      generateForActiveStyle();
      markDirty();
    } else if (enc == ENC_MUT) {
      mutatePatternAll();
      markDirty();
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
// Secret menu: 14 items, scrolling 7-line viewport.
static void secretValue(uint8_t i,char *b) {
 switch(i) {
  case 0: { static const char* names[]={"SL","MA","OC","M7"}; uiText(b,"CLK:",names[clkSource]); break; }
  case 1: uiNumber(b,"PPQ:",ppqnValues[ppqnIndex],"");break;
  case 2: uiNumber(b,"PW:",pulseMs,"");break;
  case 3: uiNumber(b,"RB:",resetBars,"");break;
  case 4: uiNumber(b,"G7L:",(unsigned)gate7LongMs,"ms");break;
  case 5: uiNumber(b,"G7S:",(unsigned)gate7ShortMs,"ms");break;
  case 6: uiText(b,"OUT:",outModeStr(outMode));break;
  case 7: uiChars(b,"IN:",rinChar(rstAction),0);break;
  case 8: uiNumber(b,"OLED:",oledFlip?180:0,"");break;
  case 9: uiText(b,"ENC:",encDir<0?"CC":"CW");break;
  case 10: uiChars(b,"RIN:",rinChar(defaultRstAction),0);break;
  case 11: uiNumber(b,"TMO:",menuTimeoutSec,"s");break;
  case 12: strcpy(b,"SAVE (HOLD)");break;
  default: strcpy(b,"FACT (HOLD)");break;
 }
}
void secretMenuLoop() {
 if(secretRedraw && !oledPaused())drawSecretMenu(0);
 long now=encBtn.position(),d=now-secretEncOld;
 if(d) {
   int step=(d>0)?1:-1; secretEncOld=now;
   switch(secretIndex) {
    case 0: ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {clkSource=(clkSource+(step>0?1:3))%4;configureClockIO();}markDirty();break;
    case 1: ppqnIndex=(ppqnIndex+(step>0?1:5))%6;markDirty();break;
    case 2: pulseMs=(uint8_t)constrain((int)pulseMs+step,1,10);markDirty();break;
    case 3: {int v=resetBars;if(step>0)v=(v>=32)?1:v*2;else v=(v<=1)?32:v/2;resetBars=v;markDirty();}break;
    case 4: gate7LongMs=(uint16_t)constrain((int)gate7LongMs+10*step,10,500);markDirty();break;
    case 5: gate7ShortMs=(uint16_t)constrain((int)gate7ShortMs+10*step,10,500);markDirty();break;
    case 6: outMode=(outMode+(step>0?1:2))%3;markDirty();break;
    case 7: rstAction=(rstAction+(step>0?1:3))%4;defaultRstAction=rstAction;markDirty();break;
    case 8: {ATOMIC_BLOCK(ATOMIC_RESTORESTATE){oledFlip=(step>0);configureClockIO();}saveModuleSetup();applyOLEDflip(oledFlip);}break;
    case 9: encDir=(step>0)?1:-1;saveModuleSetup();break;
    case 10: defaultRstAction=(defaultRstAction+(step>0?1:3))%4;markDirty();break;
    case 11: menuTimeoutSec=(uint8_t)constrain((int)menuTimeoutSec+step,1,30);markDirty();break;
   }
   drawSecretMenu(0);
 }
 bool p=encBtn.isPressed();
 if(p && !secWasPressed)secPressStart=millis();
 if(!p && secWasPressed) {secretIndex=(secretIndex+1)%14;drawSecretMenu(0);}
 secWasPressed=p;
 if(p) {
   unsigned long held=millis()-secPressStart;
   if(secretIndex==13 && held>=SECRET_MENU_FACTORY_HOLD_MS) {
     if(transportRunning)return;
      { uint8_t ee[EE_IMAGE_SIZE]; EEPROM.get(0, ee); setDefaultSettings(ee); EEPROM.put(0, ee); }
      EEPROM.update(39,0xF5);
      EEPROM.update(35,12); EEPROM.update(36,3); EEPROM.update(38,1);
      eepromDirty=false;  // a deferred save would write the old RAM values back
     secretShowOK(500);secretMenuActive=false;uiDirty=true;return;
   }
   if(secretIndex==12 && held>=SECRET_MENU_SAVE_HOLD_MS) {
     if(transportRunning)return;
     save_data();secretShowOK(400);secretMenuActive=false;uiDirty=true;return;
   }
 }
}
void drawSecretMenu(uint8_t) {
 secretRedraw=true;
 if(oledPaused())return;
 u8x8.clear();
 uint8_t first=(secretIndex>=7)?secretIndex-6:0;
 char b[17];
 for(uint8_t row=0;row<7;row++) {
   uint8_t i=first+row;if(i>=14)break;
   secretValue(i,b);
   u8x8.setInverseFont(i==secretIndex);
   u8x8.setCursor(0,row);u8x8.print(b);
 }
 u8x8.setInverseFont(0);
 secretRedraw=oledCheckGuard();
}

// --------------- ISRs -----------------
static inline void handleStepEdgeISR() {
  step_count++;
  bool realign = false;
  if (step_count > 16) {
    step_count = 1; wrappedEdge = 1;
    if (++rbBars >= resetBars) { rbBars = 0; realign = true; }  // RB: all tracks restart together
  }
  // Each track advances on its own length (polyrhythm). hits: bit ch = CH(ch+1) plays.
  uint8_t hits = 0;
  for (uint8_t ch=0; ch<7; ch++) {
    uint8_t c = trackCur[ch] + 1;  // 255 + 1 = 0 after a reset
    if (realign || c >= trackLen[ch]) c = 0;
    trackCur[ch] = c;
    if (bitRead(chGet(ch), 15 - c)) hits |= (uint8_t)(1u << ch);
  }

  if (outMode == OUT_TRG) {
    uint8_t newMask = outBits;
    uint8_t wasActive = trigActiveMask;
    for (uint8_t ch=0; ch<6; ch++){
      if (hits & (1 << ch)) {
        newMask |= (1 << ch);
        trigActiveMask |= (1 << ch);
        trigTicks[ch] = TRIG_TICKS;  // 10 ms pulse, ended by the Timer2 interrupt
      }
    }
    if (!wasActive && trigActiveMask && !(TIMSK2 & _BV(OCIE2A))) trigTimerStart();  // tick in phase with this step
    outBits = newMask;
    writeOutputsFast(newMask);
    writeLEDsFast(newMask);
  } else if (outMode == OUT_GAT) {
    // gate = exact hit mask for this step
    uint8_t gateMask = hits & 0x3F;
    outBits = gateMask;
    trigActiveMask = 0; // no scheduled offs
    writeOutputsFast(gateMask);
    writeLEDsFast(gateMask);
  } else { // OUT_FF
    // flip-flop: toggle on each hit; persists until next hit
    uint8_t newMask = outBits;
    newMask ^= hits & 0x3F;
    outBits = newMask;
    trigActiveMask = 0;
    writeOutputsFast(newMask);
    writeLEDsFast(newMask);
  }

  if (hits & 0x40) gate7Hit();
  stepEdgeFlag = 1;
}
static inline void handleResetEdgeISR() {
  step_count = 0;
  barSteps=0; wrappedEdge=0; manualFillBars=1;  // jack reset: bar 1 of the fill window
  resetTrackPos();

  outBits = 0; trigActiveMask = 0; gate7Off();
  writeOutputsFast(0); writeLEDsFast(0);
  resetEdgeFlag = 1;
}
// RST jack Fill / Gen / Mut (also serial X, G, U). Interrupts off.
static void runRstAction(uint8_t a) {
  if (a == RIN_FILL)      fillin_step();
  else if (a == RIN_GEN)  generateForActiveStyle();
  else if (a == RIN_MUT)  mutatePatternAll();
}
// AUTO repeat / switch / fill bookkeeping when a 16-step cycle starts. It used to run in the
// loop after the step-1 outputs had been written, and OLED updates delayed it (sometimes past
// step 2). It now runs in the interrupt right after the step-1 outputs: same order, no delay,
// so step 1 still plays the previous pattern and step 2 the new one, as with a fast loop.
// Build-up bar, called at every bar wrap after the previous fill/build bar was restored (and, in
// AUTO, after change_step()): the pattern is saved again and CH1 is overridden, CH4 muted.
// Returns true while a build-up bar plays: the caller then sets its fill flag and skips the fill.
static bool buildOnWrap() {
  if (buildPending) { buildPending = 0; buildBars = buildLeft = (uint8_t)(2 << buildSel); }
  if (!buildLeft) return false;
  manualSaveBase();
  ch1_step = (buildLeft > (buildBars >> 1)) ? 0xAAAAu : 0xFFFFu;  // 8ths, then 16ths
  ch4_step = 0;
  buildLeft--;
  return true;
}

static void autoWrapISR() {
  if (!wrappedEdge) return;
  wrappedEdge = 0;

  // bounds from tokens
  switch (repeat){ case 0: repeat_max=4; break; case 1: repeat_max=8; break; case 2: repeat_max=16; break; case 3: repeat_max=32; break; default: repeat_max=10000; break; }
  switch (sw)    { case 0: sw_max=2;   break; case 1: sw_max=4;  break; case 2: sw_max=8;  break; case 3: sw_max=16; break; default: sw_max=255; break; }

  // MANUAL: a fill lasts exactly one 16-step cycle, then restore the exact base.
  if (mode == 0) {
    if (manualFillActive) manualRestoreBase();
    // The bar that starts now is bar manualFillBars of the window; the fill plays in the
    // last bar of the window (F-EV=2: end of bar 2, F-EV=4: end of bar 4, ...).
    uint8_t per = fillPeriodIdx ? fillPeriodFromIdx(fillPeriodIdx) : 4; // 4 = idle bar loop
    bool bld = buildOnWrap();
    if (bld) manualFillActive = true;  // restored at the next wrap, like a fill
    if (++manualFillBars > per) manualFillBars = 1;
    if (!bld && fillPeriodIdx && manualFillBars == per) manualApplyFill();
    return; // MANUAL must not switch presets or touch AUTO counters.
  }
  // Restore the exact AUTO base after one bar of generative fill.
  if (autoGenFillActive) {
    manualRestoreBase();
    autoGenFillActive = false;
  }

  if (mode == 1) {
    repeat_done++;

    // REP:ET never ends, so a queued STYLE starts at the next bar instead.
    if (repeat_done >= repeat_max || (pendingStyle && repeat >= 4)) {
      sw_done++;
      repeat_done = 0;
      if (pendingStyle) {
        // Quantized STYLE change: start the new bank on this REP boundary.
        genre=pendingGenre;
        pendingStyle=false;
        sw_done=0; // New STYLE gets a complete SW span.
        change_step();
        eepromDirty=true;
        uiDirty=true;
      } else {
        change_step();
        if (sw_done >= sw_max) sw_done = 0;
      }
    }
    // Fill timing is independent of REP/SW and counts bars from the last start/reset:
    // the fill plays in the last bar of each F-EV window (F-EV=2 -> bars 2,4,6...;
    // F-EV=4 -> bars 4,8,...). The counter is shared with MANUAL. The fill is built after
    // change_step(), on the pattern that will play, so a REP boundary never swallows it.
    uint8_t per = fillPeriodIdx ? fillPeriodFromIdx(fillPeriodIdx) : 4; // 4 = idle bar loop
    bool bld = buildOnWrap();
    if (bld) autoGenFillActive = true;  // restored at the next wrap, like a fill
    if (++manualFillBars > per) manualFillBars = 1;
    if (!bld && fillPeriodIdx && manualFillBars == per) {
      manualApplyFill();
      manualFillActive = false;
      autoGenFillActive = true;
    }
  }
}
ISR(PCINT0_vect) {
  
  uint8_t b       = PINB;
  uint8_t changed = b ^ lastB;
  uint8_t rising  = (~lastB) & b;

  if (changed) {
    // CLK LED follows the external clock input
    if (!usesInternal(clkSource) && (changed & _BV(mapClkPin()))) {
      if (b & _BV(mapClkPin())) PORTD |= _BV(LEDCLK_PD_BIT); else PORTD &= ~_BV(LEDCLK_PD_BIT);
    }
    // Use mapped pins for CLK/RST based on OLED rotation
    if (!usesInternal(clkSource) && (rising & _BV(mapClkPin()))) { handleStepEdgeISR(); }
    if (usesResetInput(clkSource) && (rising & _BV(mapRstPin()))) {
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
  if (usesInternal(clkSource) && transportRunning) {
    if (clockPhase % (48 / ppqnValues[ppqnIndex]) == 0) clockOutPulse(clkSource);
    if (clockPhase % 12 == 0) {
      if(clkSource==CLK_INT && barSteps==0 && step_count!=0) resetOutPulse();
      handleStepEdgeISR(); autoWrapISR();
      if(++barSteps >= 16u*resetBars) barSteps=0;
    }
    if(++clockPhase>=48) clockPhase=0;
    if(clockPulse || resetPulse) TIMSK2 |= _BV(OCIE2A);
  }
}
// TRG mode: end each channel's trigger after TRIG_TICKS ticks (10 ms), whatever the loop does.
// As in the old loop code, triggers are only switched off while the mode is TRG (after a switch
// to GAT/FF the next step takes over the outputs). The tick stops when no trigger is left.
ISR(TIMER2_COMPA_vect) {
  uint8_t clearMask=0;
  if(clockPulse && !--clockPulse) clearMask |= _BV(mapClkPin());
  if(resetPulse && !--resetPulse) clearMask |= _BV(mapRstPin());
  if(gate7Ticks && !--gate7Ticks) clearMask |= _BV(mapRstPin());
  PORTB &= ~clearMask;
  if (clearMask & _BV(mapClkPin())) PORTD &= ~_BV(LEDCLK_PD_BIT);
  if (startResetPending && !resetPulse) { startResetPending=false; if (transportRunning && clkSource==CLK_INT) internalClockStart(); }
  uint8_t active = trigActiveMask, ended = 0;
  uint8_t bit = 1;
  for (uint8_t ch=0; ch<6; ch++, bit <<= 1){
    if (!(active & bit)) continue;
    if (trigTicks[ch] && --trigTicks[ch]) continue;
    ended |= bit;
  }
  if (ended && outMode != OUT_TRG) trigActiveMask &= ~ended;
  if (ended && outMode == OUT_TRG) {
    uint8_t newMask = outBits & ~ended;
    outBits = newMask;
    trigActiveMask = active & ~ended;
    writeOutputsFast(newMask);
    writeLEDsFast(newMask);
  }
  if (!trigActiveMask && !clockPulse && !resetPulse && !gate7Ticks) TIMSK2 &= ~_BV(OCIE2A);
}
