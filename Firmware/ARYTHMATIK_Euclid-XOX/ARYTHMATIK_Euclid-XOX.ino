/**
 * @file ARYTHMATIK_Euclid-XOX.ino
 * @author Modulove & friends; XOX idea and first version: Joaquin Contreras Soto (jkocontreras)
 * @brief 6CH Eurorack (HAGIWO) euclidean Rhythm Generator with XOX step programming
 * @version Euclid XOX beta b1
 * @date 2026-12-03
 *
 * @copyright Copyright (c) 2025
 *
 * Euclid XOX is Euclid beta b3 (real Euclidean rhythms over LIMIT, the module setup, LGT8F328P
 * support, the small clock interrupt) plus the ideas of the community fork "EUCLID + XOX" by
 * Joaquin Contreras Soto (github.com/jkocontreras/A-RYTH-MATIK, branch eucli-xox):
 * - XOX: the last item of a channel's menu is a step editor. The first change turns the channel
 *   into a drawn pattern, starting from the Euclidean one that played. OFFSET still rotates it,
 *   changing HITS (or RANDOM changing the hits) turns it back into a Euclidean pattern.
 * - Mute mode (menu M): click = mute mode, turn = choose a channel, click = mute / unmute, hold =
 *   back. Hold on M mutes all (MUTE screen), a click unmutes all. Hold on a channel mutes it.
 * - The working state is saved by itself 10 s after the last change and comes back at power-up,
 *   XOX patterns included. The 20 slots keep the XOX patterns too (compact 40-byte format); slots
 *   of Euclid (EUCLID10) are converted at the first start.
 * - Display: full-screen step editor, XOX channels marked, mute stickers, the BPM in the empty
 *   left column, every ring's length while LIMIT is edited.
 *
 * Usage:
 *
 *  Connect clock source to the CLK input and each output will output triggers according to settings set in the UI
 * 
 * Features:
 * - Interactive OLED menu for control and visualization.
 * - Rotary encoder for parameter adjustments and easy menu navigation.
 * - Reset through dedicated input and button press (Also possible individually per channel)
 * - Random auto advance, Save / Load State
 *
 * Hardware:
 * - Clock input (CLK) for timing triggers.
 * - Input: Clock (CLK), Reset (RST) and Rotary Encoder (with Button).
 * - Output: 6 Trigger Channels with LED indicators + CLK LED
 *
 * Encoder:
 * - Short press: Toggle between menue options (right side) & left menue options (channel options)
 * - rotate CW: dial in individual channel values for Hits, Offset, Limit. Reset channel, randomize channel, probability, XOX steps
 * - rotate CCW: quick access menue for sequence Reset & Mute
 * - Hold while powering on: module setup (ENCODER normal / reversed, PANEL normal / upside down)
 *
 * Boards:
 * - One .hex for the Arduino Nano (ATmega328P) and LGT8F328P Nano boards:
 *   build for "Arduino Nano", the chip is detected at power-up (LGT8F_Compat.h).
 * - Building with the lgt8fx core (Board "LGT8F328") also works (32 MHz).
 *
 */

#include <avr/pgmspace.h>
#include <FastGPIO.h>
#include "EncoderLite.h"  // EncoderButton with a smaller update() (no float library)
#include <util/atomic.h>
#include "LGT8F_Compat.h"  // instead of <EEPROM.h>: Nano + LGT8F328P from one .hex
#include "ModuleSetup.h"  // encoder direction and panel orientation, saved for the whole module
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include <Wire.h>

// Configuration flags
//#define ENCODER_REVERSED   // start with the encoder reversed (until a module setup is saved)
//#define ROTATE_PANEL       // start with the panel upside down (until a module setup is saved)

// The display library adds its own splash logo (about 1.5 KB) unless SSD1306_NO_SPLASH is set,
// as the release builds do. A plain Arduino IDE build can be too big for LGT8F328P boards
// (29,696 bytes); an Arduino Nano has room for it.

#define NUM_MEMORY_SLOTS 20
#define NUM_PRESETS 20

// Board pins; an upside-down panel is handled at run time (ms & MS_PANEL)
#define RESET FastGPIO::Pin<11>
#define CLK FastGPIO::Pin<13>
#define OUTPUT1 FastGPIO::Pin<5>
#define OUTPUT2 FastGPIO::Pin<6>
#define OUTPUT3 FastGPIO::Pin<7>
#define OUTPUT4 FastGPIO::Pin<8>
#define OUTPUT5 FastGPIO::Pin<9>
#define OUTPUT6 FastGPIO::Pin<10>
#define LED1 FastGPIO::Pin<14>
#define LED2 FastGPIO::Pin<15>
#define LED3 FastGPIO::Pin<16>
#define LED4 FastGPIO::Pin<0>
#define LED5 FastGPIO::Pin<1>
#define LED6 FastGPIO::Pin<17>
#define CLK_LED FastGPIO::Pin<4>

// Additional Pins
const byte ENCODER_PIN1 = 2;
const byte ENCODER_PIN2 = 3;
const byte ENCODER_SW_PIN = 12;

//#define DEBUG  // Uncomment for enabling debug print to serial monitoring output. Note: this affects performance and locks LED 4 & 5 on HIGH.
int debug = 0;  // ToDo: rework the debug feature (enable in menue?)

// Top level menu for selecting a channel or global settings.
enum TopMenu {
  MENU_CH_1,
  MENU_CH_2,
  MENU_CH_3,
  MENU_CH_4,
  MENU_CH_5,
  MENU_CH_6,
  MENU_RANDOM_ADVANCE,
  MENU_RAND,
  MENU_SAVE,
  MENU_LOAD,
  MENU_PRESET,
  MENU_TEMPO,
  MENU_ALL_RESET,
  MENU_ALL_MUTE,
  MENU_LAST
};

// Enum for individual channel settings.
enum Setting {
  SETTING_TOP_MENU,
  SETTING_HITS,
  SETTING_OFFSET,
  SETTING_LIMIT,
  SETTING_RESET,
  SETTING_RANDOM,
  SETTING_PROB,
  SETTING_XOX,  // step editor: turn = cursor, click = step on / off, hold = back
  SETTING_LAST
};

// For debug / UI
#define FIRMWARE_MAGIC "EUCXOX01"
#define LEGACY_MAGIC "EUCLID10"     // Euclid's settings: its slots are converted at the first start
#define FIRMWARE_MAGIC_ADDRESS 0  // Store firmware magic (read with debug fw!)

// OLED
#define OLED_ADDRESS 0x3C
#define SCREEN_WIDTH 128
#define SCREEN_HEIGHT 64

// EEPROM: magic at 0, 20 slots of 40 bytes from 20, the last used slot at 820, the autosaved
// working state at 824 (mark, 40 bytes, check byte), the module setup at 1000 (ModuleSetup.h).
#define EEPROM_START_ADDRESS 20
#define CONFIG_SIZE (sizeof(Config))
#define LAST_USED_SLOT_ADDRESS (EEPROM_START_ADDRESS + NUM_MEMORY_SLOTS * CONFIG_SIZE)
#define AUTOSAVE_ADDRESS (LAST_USED_SLOT_ADDRESS + 4)
#define AUTOSAVE_MARK 0xA7
#define AUTOSAVE_MS 10000  // the working state is saved 10 s after the last change
#define LEGACY_SLOT_SIZE (sizeof(LegacySlot))
#define LEGACY_LAST_USED_ADDRESS (EEPROM_START_ADDRESS + NUM_MEMORY_SLOTS * LEGACY_SLOT_SIZE)

// Timing
bool trg_in = false, old_trg_in = false, rst_in = false, old_rst_in = false;

volatile byte playing_step[6] = { 0 };  // advanced by the clock interrupts

// display Menu and UI
// Select settings menu and channel menu
TopMenu selected_menu = MENU_CH_1;
Setting selected_setting = SETTING_TOP_MENU;
byte selected_preset = 0;
byte selected_slot = 0;
bool disp_refresh = true;
bool force_refresh = true;
unsigned long last_refresh = 0;
bool allMutedFlag = false;
bool internalClock = false;
bool showOverlay = false;
// Value badge: after a change of HITS / OFFSET / LIMIT the edited channel's circle shows the new
// value for a moment (3 bytes of RAM).
const uint16_t VALUE_BADGE_MS = 1000;
bool valueBadge = false;
uint16_t valueBadgeStart;
bool muteMode = false;     // menu M: turning moves muteCursor, a click mutes / unmutes that channel
uint8_t muteCursor = 0;
uint8_t xoxCursor = 0;     // step editor cursor: the step as it plays (0 .. length-1)
bool settingsDirty = false;  // a change waits for the autosave
uint16_t changedAt;          // millis() of the last change

int tempo = 120;                // beats per minute.
int period = 60000 / tempo / 4;  // one minute in ms divided by tempo divided by 4 for 16th note period.
// BPM derived from the external clock pulses
int externalBPM = 0;

// drawing tables in flash (RAM is the tightest resource of this firmware)
// Top left corner of each channel's circle.
const byte pgm_graph_x[6] PROGMEM = { 0, 40, 80, 15, 55, 95 }, pgm_graph_y[6] PROGMEM = { 0, 0, 0, 32, 32, 32 };
#define GX(k) (pgm_read_byte(&pgm_graph_x[k]))
#define GY(k) (pgm_read_byte(&pgm_graph_y[k]))

//Sequence variables
constexpr uint8_t MAX_CHANNELS = 6;
constexpr uint8_t MAX_STEPS = 16;
const int MIN_REFRESH_DURATION = 375;  // 250;  // 125;  // Used by fast inputs like encoder rotation to throttle the display refresh. (3 steps)
volatile unsigned long last_clock_input = 0;

// Gate timing: the clock interrupts play the steps (clockStep()), so gates are
// on time even while the main loop is busy sending a frame to the OLED.
// Timer1 runs free at F_CPU / 256 (16 us per tick at 16 MHz):
// compare A = internal clock, compare B = gates off 10 ms after a step.
const uint16_t GATE_TICKS = F_CPU / 256 / 100;              // 10 ms gate
volatile uint16_t intClockTicks = F_CPU / 256 * 15 / 120;   // 16th note at 120 BPM
volatile uint8_t beatCount = 0;        // steps played; the main loop follows it
volatile unsigned long ledTimer = 0;   // channel LEDs go off 30 ms after a step
uint16_t isrRandom = 1;                // xorshift state for the probability (interrupt only)
uint16_t mainRandom = 1;               // xorshift state for the random mode (main loop only)


// What the clock interrupt plays. updateRythm() (main loop) prepares it and copies it in one
// atomic block, so the interrupt never sees a half-changed pattern and needs no table lookups.
volatile uint16_t stepMask[MAX_CHANNELS];  // bit n = step n has a hit (pattern with offset)
volatile uint8_t stepLimit[MAX_CHANNELS];  // pattern length 1..16
volatile uint8_t stepProb[MAX_CHANNELS];   // probability 0..100
volatile uint8_t muteMask;                 // bit i = channel i muted
#define STEP_ON(ch, step) ((stepMask[ch] >> (step)) & 1)
volatile uint16_t clkPeriodTicks;          // Timer1 ticks between the last two clock edges
uint16_t lastClkTick;

// random assign
const PROGMEM uint8_t hit_occ[MAX_CHANNELS] = { 5, 1, 20, 20, 40, 80 };
const PROGMEM uint8_t off_occ[MAX_CHANNELS] = { 1, 3, 20, 30, 40, 20 };
const PROGMEM uint8_t mute_occ[MAX_CHANNELS] = { 0, 2, 20, 20, 20, 20 };
const PROGMEM uint8_t hit_rng_max[MAX_CHANNELS] = { 6, 5, 8, 4, 4, 6 };
const PROGMEM uint8_t hit_rng_min[MAX_CHANNELS] = { 3, 2, 2, 1, 1, 1 };
const int bar_max[MAX_CHANNELS] PROGMEM = { 2, 4, 6, 8, 12, 16 };  // control

byte bar_now = 1;
byte bar_select = 1;  // ToDo: selected bar needs to be saved as well!
byte step_cnt = 0;

// Display Setup
Adafruit_SSD1306 display(SCREEN_WIDTH, SCREEN_HEIGHT, &Wire, -1);

// Encoder. The direction comes from the module setup (turnIncrement()).
EncoderButton encoder(ENCODER_PIN2, ENCODER_PIN1, ENCODER_SW_PIN);

uint8_t ms;  // module setup: MS_ENC, MS_PANEL (ModuleSetup.h)

// Euclidean Sequencer Configuration with Rhythm Patterns
// This configuration defines parameters for different rhythm presets typical of various music genres.
// Each preset includes settings for hits, offsets, mute, step limit, probability, and genre names.

// The working state, and the format of a slot and of the autosave in EEPROM (40 bytes).
struct Config {
  byte hits[MAX_CHANNELS];         // Number of hits per pattern in each channel
  byte offset[MAX_CHANNELS];       // Step offset for each channel
  byte limit[MAX_CHANNELS];        // Step limit (length) of the pattern for each channel
  byte probability[MAX_CHANNELS];  // Probability of triggering each hit (0-100%)
  uint16_t xox[MAX_CHANNELS];      // drawn pattern per channel, bit j = step j (before OFFSET)
  byte mute;                       // bit i = channel i muted
  byte xoxOn;                      // bit i = channel i plays its drawn pattern
  byte tempo;                      // internal clock, 40..240 BPM
  byte flags;                      // bit 0 = internal clock
};
// The working state, as the autosave writes it in one block: mark, config, check byte.
struct WorkState {
  uint8_t mark;  // AUTOSAVE_MARK
  Config config;
  uint8_t check;  // sum of the config bytes + 0x5A
};
WorkState work;
#define currentConfig work.config
#define MUTED(i) ((currentConfig.mute >> (i)) & 1)
#define IS_XOX(i) ((currentConfig.xoxOn >> (i)) & 1)

// Euclid's slot format (EUCLID10, 46 bytes), only read to convert its slots at the first start.
struct LegacySlot {
  byte hits[MAX_CHANNELS];
  byte offset[MAX_CHANNELS];
  bool mute[MAX_CHANNELS];
  byte limit[MAX_CHANNELS];
  byte probability[MAX_CHANNELS];
  char name[10];
  int tempo;
  bool internalClock;
  byte lastUsedSlot;
  byte selectedPreset;
  bool lastLoadedFromPreset;
};

// Default presets with names and rhythm patterns. All presets start unmuted with
// 100 % probability, so only hits/offset/limit/name/tempo are stored (saves ~400 bytes
// of flash); loadDefaultConfig() expands them to a Config.
// Lengths above 16 are played as 16, offsets wrap within the length (updateRythm()).
struct PresetPattern {
  byte hits[MAX_CHANNELS];
  byte offset[MAX_CHANNELS];
  byte limit[MAX_CHANNELS];
  char name[7];
  byte tempo;
};

const PresetPattern defaultSlots[NUM_PRESETS] PROGMEM = {
  { { 4, 4, 7, 4, 4, 4 }, { 0, 2, 3, 2, 1, 0 }, { 16, 16, 12, 8, 16, 16 }, "Techno", 130 },
  { { 4, 4, 4, 4, 4, 4 }, { 0, 1, 0, 1, 0, 1 }, { 16, 16, 16, 16, 16, 16 }, "Funk", 110 },
  { { 4, 4, 4, 4, 4, 4 }, { 0, 1, 3, 1, 0, 2 }, { 12, 12, 12, 12, 12, 12 }, "Swing", 140 },
  { { 3, 4, 3, 4, 3, 4 }, { 0, 2, 3, 2, 0, 2 }, { 8, 8, 8, 8, 8, 8 }, "Samba", 100 },
  { { 4, 3, 4, 3, 4, 3 }, { 0, 2, 0, 2, 0, 2 }, { 12, 12, 12, 12, 12, 12 }, "Waltz", 90 },
  { { 2, 2, 3, 3, 3, 3 }, { 0, 2, 0, 2, 0, 2 }, { 16, 16, 16, 16, 16, 16 }, "BossaN", 120 },
  { { 7, 7, 7, 7, 7, 7 }, { 0, 2, 4, 6, 8, 10 }, { 12, 12, 12, 12, 12, 12 }, "Bell", 100 },
  { { 2, 2, 3, 1, 2, 1 }, { 0, 1, 0, 2, 1, 0 }, { 24, 18, 24, 21, 16, 30 }, "Gen", 80 },
  { { 4, 4, 4, 4, 4, 4 }, { 0, 1, 0, 2, 0, 3 }, { 16, 16, 16, 16, 16, 16 }, "Gahu", 120 },
  { { 3, 4, 3, 4, 3, 4 }, { 0, 1, 0, 1, 0, 2 }, { 12, 12, 12, 12, 12, 12 }, "Threes", 120 },
  { { 4, 4, 4, 4, 4, 4 }, { 0, 1, 2, 3, 4, 5 }, { 9, 9, 9, 9, 9, 9 }, "Aksak", 120 },  // E(4,9)
  { { 5, 5, 5, 5, 5, 5 }, { 0, 2, 4, 6, 8, 10 }, { 8, 8, 8, 8, 8, 8 }, "Rumba", 120 },
  { { 3, 4, 3, 4, 3, 4 }, { 0, 2, 1, 3, 2, 4 }, { 16, 16, 16, 16, 16, 16 }, "Clave", 120 },
  { { 3, 3, 3, 3, 3, 3 }, { 0, 1, 2, 3, 4, 5 }, { 16, 16, 16, 16, 16, 16 }, "Zarbi", 120 },
  { { 5, 5, 5, 5, 5, 5 }, { 0, 1, 2, 3, 4, 5 }, { 12, 12, 12, 12, 12, 12 }, "Nawkht", 120 },
  { { 4, 4, 4, 4, 4, 4 }, { 0, 1, 0, 1, 0, 1 }, { 16, 16, 16, 16, 16, 16 }, "FumeF", 120 },
  { { 5, 3, 5, 3, 5, 3 }, { 0, 2, 0, 2, 0, 2 }, { 12, 12, 12, 12, 12, 12 }, "Djembe", 120 },
  { { 4, 4, 4, 4, 4, 4 }, { 0, 1, 2, 3, 4, 5 }, { 16, 16, 16, 16, 16, 16 }, "Gahu44", 120 },
  { { 3, 3, 3, 3, 3, 3 }, { 0, 2, 4, 1, 3, 5 }, { 16, 16, 16, 16, 16, 16 }, "Takita", 120 },
  { { 16, 8, 4, 2, 1, 1 }, { 0, 0, 0, 0, 0, 0 }, { 16, 16, 16, 16, 16, 16 }, "ClkDiv", 120 },
};

byte lastUsedSlot = 0;
static_assert(sizeof(Config) == 40 && sizeof(LegacySlot) == 46, "EEPROM formats");
static_assert(AUTOSAVE_ADDRESS + sizeof(WorkState) <= MS_ADDR && MS_ADDR < 1020,
              "the module setup byte must not overlap the settings and must fit the LGT8F EEPROM");

// Reset flag - set in the interrupt, the main loop refreshes the display
volatile bool resetTriggerFlag = false;

// Previous pin states for edge detection in the interrupt
volatile bool prev_clk_state = false;
volatile bool prev_rst_state = false;

static void clockStep();

// CLK / RST pin change interrupt. Kept small on purpose: RAM is so tight in this firmware that a
// deep interrupt (function pointer, divisions, millis()) let the stack run into the display
// buffer and crash the module under fast clocks. BPM and timers are handled in the main loop.
ISR(PCINT0_vect) {
  uint8_t pins = PINB;
  bool clk = pins & (1 << PINB5), rst = pins & (1 << PINB3);  // CLK = pin 13, RST = pin 11
  if (ms & MS_PANEL) {  // upside down: CLK = pin 11, RST = pin 13
    bool t = clk;
    clk = rst;
    rst = t;
  }
  if (rst && !prev_rst_state) {  // reset first: a clock arriving with it plays step 0
    for (uint8_t k = 0; k < MAX_CHANNELS; k++) playing_step[k] = 15;
    resetTriggerFlag = true;
  }
  if (clk && !prev_clk_state) {
    uint16_t t = TCNT1;
    clkPeriodTicks = t - lastClkTick;
    lastClkTick = t;
    if (!internalClock) clockStep();
  }
  prev_clk_state = clk;
  prev_rst_state = rst;
}

// Function to setup pin change interrupts
void setupPinChangeInterrupts() {
  // Disable interrupts during setup
  cli();
  
  // Read initial pin states
  prev_clk_state = (PINB & (1 << PINB5)) != 0;   // Pin 13
  prev_rst_state = (PINB & (1 << PINB3)) != 0;   // Pin 11
  if (ms & MS_PANEL) {  // upside down: CLK = pin 11, RST = pin 13
    bool t = prev_clk_state;
    prev_clk_state = prev_rst_state;
    prev_rst_state = t;
  }

  // Enable Pin Change Interrupt Control Register for Port B
  PCICR |= (1 << PCIE0);  // Enable PCIE0 (Port B)
  
  // PCINT5 (pin 13) & PCINT3 (pin 11): CLK and RST in either panel orientation
  PCMSK0 |= (1 << PCINT5) | (1 << PCINT3);

  // Re-enable interrupts
  sei();
}

void printDebugMessage(const char *message) {
  display.clearDisplay();
  display.setTextSize(1);
  display.setCursor(0, 0);
  display.println(message);
  display.display();
  delay(100);
}

// 0 .. n-1 (replaces Arduino random(), which costs ~300 bytes of flash)
static uint16_t rnd(uint16_t n) {
  mainRandom ^= mainRandom << 7;
  mainRandom ^= mainRandom >> 9;
  mainRandom ^= mainRandom << 8;
  return mainRandom % n;
}

// Length (LIMIT) of a channel, 1..16.
static uint8_t channelLength(uint8_t ch) {
  return constrain(currentConfig.limit[ch], 1, MAX_STEPS);
}

void Random_change(bool includeMute, bool allChannels, byte select_ch = 0) {
  static constexpr uint8_t MAX_RANDOM = 100;
  for (uint8_t k = 0; k < MAX_CHANNELS; k++) {
    if (!allChannels && k != select_ch) continue;

    uint8_t len = channelLength(k);  // hits 0..len, offset 0..len-1
    uint8_t random_value = 1 + rnd(MAX_RANDOM - 1);
    if (pgm_read_byte(&hit_occ[k]) >= random_value) {
      uint8_t lo = pgm_read_byte(&hit_rng_min[k]), hi = pgm_read_byte(&hit_rng_max[k]);
      if (hi > len) hi = len;
      if (lo > hi) lo = hi;
      currentConfig.xoxOn &= ~(1 << k);  // new hits: the channel is Euclidean again
      currentConfig.hits[k] = lo + rnd(hi + 1 - lo);
    }
    if (pgm_read_byte(&off_occ[k]) >= random_value) {
      currentConfig.offset[k] = rnd(len);  // also rotates a drawn pattern
    }
    currentConfig.mute &= ~(1 << k);
    if (includeMute && k > 0 && pgm_read_byte(&mute_occ[k]) >= random_value) currentConfig.mute |= 1 << k;
  }
}

// ---- XOX: drawn patterns ----

// The steps of a length: bits 0 .. len-1.
static uint16_t lenMask(uint8_t len) {
  return 0xFFFF >> (16 - len);
}

// A drawn pattern as it plays: step j plays pattern step (j + rot) % len (as euclidMask()).
static uint16_t rotMask(uint16_t p, uint8_t len, uint8_t rot) {
  p &= lenMask(len);
  return rot ? ((p >> rot) | (p << (len - rot))) & lenMask(len) : p;
}

// Number of set bits (hits of a drawn pattern).
static uint8_t bitCount(uint16_t v) {
  uint8_t n = 0;
  for (; v; v &= v - 1) n++;
  return n;
}

// XOX editor: turn step xoxCursor (as it plays) on / off. The first change starts from the
// Euclidean pattern that played.
void toggleXoxStep(uint8_t ch) {
  uint8_t len = channelLength(ch);
  if (!IS_XOX(ch)) {
    currentConfig.xox[ch] = euclidMask(currentConfig.hits[ch], len, 0);
    currentConfig.xoxOn |= 1 << ch;
  }
  if (xoxCursor >= len) xoxCursor = 0;
  currentConfig.xox[ch] ^= 1 << ((xoxCursor + currentConfig.offset[ch]) % len);
}

// Back to a Euclidean pattern with as many hits as the drawn one had.
void leaveXox(uint8_t ch) {
  if (!IS_XOX(ch)) return;
  currentConfig.hits[ch] = bitCount(currentConfig.xox[ch] & lenMask(channelLength(ch)));
  currentConfig.xoxOn &= ~(1 << ch);
}

// ---- autosave of the working state ----

static uint8_t configCheck(const Config &c) {
  const uint8_t *p = (const uint8_t *)&c;
  uint8_t sum = 0x5A;
  for (uint8_t i = 0; i < sizeof(Config); i++) sum += p[i];
  return sum;
}

// tempo and clock source go into the config (slot save and autosave)
static void packState() {
  currentConfig.tempo = tempo;
  currentConfig.flags = internalClock ? 1 : 0;
}

// A change through the encoder: the autosave follows AUTOSAVE_MS after the last one.
void markChanged() {
  settingsDirty = true;
  changedAt = millis();
}

// Writes the working state as one block (one page swap on the LGT8F328P); nothing when unchanged.
void autosave() {
  packState();
  work.mark = AUTOSAVE_MARK;
  work.check = configCheck(currentConfig);
  EEPROM.put(AUTOSAVE_ADDRESS, work);
}

// Use what was loaded (slot, autosave, converted slot): values in range, tempo and clock source.
void applyConfig() {
  for (uint8_t i = 0; i < MAX_CHANNELS; i++) {
    if (currentConfig.probability[i] > 100) currentConfig.probability[i] = 100;
  }
  tempo = constrain(currentConfig.tempo, 40, 240);
  internalClock = currentConfig.flags & 1;
  if (internalClock) period = 60000 / tempo / 4;
  allMutedFlag = false;
  updateRythm();  // also clamps length, hits and offset
  disp_refresh = true;
}

// Read into the working state; when it is not valid, the caller loads a slot over it.
bool loadAutosave() {
  EEPROM.get(AUTOSAVE_ADDRESS, work);
  if (work.mark != AUTOSAVE_MARK || work.check != configCheck(currentConfig)) return false;
  applyConfig();
  return true;
}

void onOverlayTimeout(EncoderButton &eb) {
  showOverlay = false;
  disp_refresh = true;
}

// The encoder's turn, reversed by the module setup. Both rotation handlers read it here.
static int turnIncrement() {
  int i = encoder.increment();
  return (ms & MS_ENC) ? -i : i;
}

void setup() {
  ms = moduleSetup(display);  // setup screen with the button held at power-on; first, before the display starts

  setupEncoder();
  initIO();
  // Setup pin change interrupts AFTER initIO
  setupPinChangeInterrupts();
  initDisplay();

  // Text splash (a logo bitmap costs about 500 bytes of flash), with the detected chip, so a
  // board swap can be checked at a glance.
  display.clearDisplay();
  display.setTextSize(2);
  display.setCursor(28, 6);
  display.print(F("EUCLID"));
  display.setCursor(46, 26);
  display.print(F("XOX"));
  display.setTextSize(1);
  display.setCursor(43, 45);
  display.print(F("beta b1"));
  display.setCursor(IS_LGT ? 37 : 34, 55);
  display.print(chipName());
  i2cGuardShow(display);
  delay(1200);

  checkAndInitializeSettings();

  // The working state as it was at power-off (autosave), else the last used slot.
  if (!loadAutosave()) {
    lastUsedSlot = EEPROM.read(LAST_USED_SLOT_ADDRESS);
    if (lastUsedSlot >= NUM_MEMORY_SLOTS) lastUsedSlot = 0;
    loadFromEEPROM(lastUsedSlot);
  }
  selected_slot = lastUsedSlot;
  OLED_display();

  // analogRead(A0) gave the same seed on every power-up: A0 drives LED1 low.
  uint32_t seed = chipRandomSeed();
  mainRandom = (uint16_t)seed | 1;  // xorshift states must never be 0

  // Initialize the last external clock time to the current time
  last_clock_input = millis();
  isrRandom = (uint16_t)(seed >> 16) | 1;
  setupGateTimer();
}

// The calls of EncoderButton's update() (EncoderLite.h): idle, click, long click, turn, press + turn.
struct EbHandlers : EbNone {
  static const bool hasIdle = true;
  static void idle(EncoderButton &eb) { onOverlayTimeout(eb); }
  static void click(EncoderButton &eb) { onEncoderClicked(eb); }
  static void longClick(EncoderButton &eb) { onEncoderLongClicked(eb); }
  static void encoder(EncoderButton &eb) { onEncoderRotation(eb); }
  static void encoderPressed(EncoderButton &eb) { onEncoderPressedRotation(eb); }
};

void loop() {
  ebUpdate<EbHandlers>(encoder);  // Process Encoder & button updates

  updateRythm();

  if (valueBadge && (uint16_t)millis() - valueBadgeStart >= VALUE_BADGE_MS) {  // badge time is over
    valueBadge = false;
    disp_refresh = true;
  }

  // Internal clock: 16th-note period for the Timer1 interrupt.
  static int tickTempo = 0;
  if (tempo != tickTempo) {
    tickTempo = tempo;
    uint16_t ticks = (uint32_t)(F_CPU / 256) * 15 / tempo;
    ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
      intClockTicks = ticks;
    }
  }

  // Reset is done in the interrupt, only the display follows here.
  if (resetTriggerFlag) {
    resetTriggerFlag = false;
    disp_refresh = true;
  }

  // Follow the steps the clock interrupts have played.
  static uint8_t beatsSeen = 0;
  if (beatsSeen != beatCount) {
    unsigned long now = millis();
    static unsigned long lastBeatMs = 0;
    if (!internalClock) {  // BPM of the external clock (16th notes), from Timer1 ticks
      uint16_t ticks;
      ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
        ticks = clkPeriodTicks;
      }
      // under 1 s between pulses: exact from Timer1 (wraps after 1.05 s); slower shows as 14
      uint32_t bpm = (now - lastBeatMs < 1000 && ticks) ? (uint32_t)(F_CPU / 256) * 15 / ticks : 14;
      if (bpm > 360) bpm = 360;
      externalBPM = bpm;
      period = 60000 / externalBPM / 4;
    }
    lastBeatMs = now;
    ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
      ledTimer = now;
      last_clock_input = now;
    }
  }
  while (beatsSeen != beatCount) {
    beatsSeen++;
    force_refresh = true;
    disp_refresh = true;  // Updates the display where the trigger was entered.
    debug = 0;

    // Random advance mode (mode 6)
    if (selected_menu == MENU_RANDOM_ADVANCE) {  // random mode setting
      step_cnt++;
      if (step_cnt >= 16) {
        bar_now++;
        step_cnt = 0;
        if (bar_now > pgm_read_word(&bar_max[bar_select])) {
          bar_now = 1;
          Random_change(true, true);
        }
      }
    }
  }

  // Channel LEDs stay on for 30 ms (the gates end in the Timer1 interrupt after 10 ms).
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    if (millis() - ledTimer >= 30) {
      LED1::setOutput(0);
      LED2::setOutput(0);
      LED3::setOutput(0);
      LED4::setOutput(0);
      LED5::setOutput(0);
      LED6::setOutput(0);
    }
  }

  // Autosave AUTOSAVE_MS after the last change. On the LGT8F328P every EEPROM write stops the chip
  // for about 46 ms (a flash page swap): there it waits for a moment between two steps (gate over,
  // step less than 40 ms ago), at most 2 s more. The ATmega's EEPROM writes in the background.
  if (settingsDirty && (uint16_t)millis() - changedAt >= AUTOSAVE_MS) {
    bool now = !IS_LGT || !isClockRunning() || (uint16_t)millis() - changedAt >= AUTOSAVE_MS + 2000;
    if (!now) {
      uint16_t since;
      bool gate;
      ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
        gate = TIMSK1 & (1 << OCIE1B);
        since = TCNT1 - (OCR1B - GATE_TICKS);  // Timer1 ticks since the last step (OCR1B = step + gate)
      }
      now = !gate && since < F_CPU / 256 / 25;  // 40 ms
    }
    if (now) {
      settingsDirty = false;
      autosave();
    }
  }

  OLED_display();  // refresh display
}

void setupEncoder() {
  encoder.setDebounceInterval(2);  // Increase debounce interval
  encoder.setMultiClickInterval(20);
  encoder.setRateLimit(100);
  encoder.setIdleTimeout(5000);
  encoder.setLongClickDuration(375);
  // The handlers are called by ebUpdate<EbHandlers>() in loop() (EncoderLite.h).
}

void initIO() {
  RESET::setInput();        // RST
  CLK::setInput();          // CLK
  OUTPUT1::setOutputLow();  // CH1
  OUTPUT2::setOutputLow();  // CH2
  OUTPUT3::setOutputLow();  // CH3
  OUTPUT4::setOutputLow();  // CH4
  OUTPUT5::setOutputLow();  // CH5
  OUTPUT6::setOutputLow();  // CH6
  // LED outputs
  LED1::setOutputLow();     // CH1 LED
  LED2::setOutputLow();     // CH2 LED
  LED3::setOutputLow();     // CH3 LED
  LED4::setOutputLow();     // CH6 LED
  LED5::setOutputLow();     // CH4 LED
  LED6::setOutputLow();     // CH5 LED
  CLK_LED::setOutputLow();  // CLK LED
}

void initDisplay() {
  delay(1000);  // Screen needs a sec to initialize ? How to fix ?
  i2cGuardBegin();  // free a stuck bus; every I2C call gives up after 25 ms instead of hanging
  display.begin(SSD1306_SWITCHCAPVCC, OLED_ADDRESS);
  display.clearDisplay();
  display.setTextSize(1);
  display.setTextColor(WHITE);

  // Display rotation from the module setup. Everything is drawn through Adafruit GFX, so
  // setRotation() turns every screen; it also survives the display re-init of the I2C guard
  // (begin() keeps it), the SSD1306 remap commands would not.
  display.setRotation(ms & MS_PANEL ? 2 : 0);  // 0, or 2 = 180 degrees

#ifdef DEBUG
  // Display the firmware version and basic instructions when debugging
  display.println(F("ARYTHMATIK Euclid"));
  display.println(F("Firmware: v0.1"));
  display.println(F("6CH Euclidean Rhythm"));
  display.display();
  delay(1000);
#endif
}

// Timer1 free-running at F_CPU / 256; compare A = internal clock, compare B = gate end.
void setupGateTimer() {
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    TCCR1A = 0;
    TCCR1B = (1 << CS12);
    OCR1A = TCNT1 + intClockTicks;
    TIFR1 = (1 << OCF1A) | (1 << OCF1B);
    TIMSK1 = (1 << OCIE1A);
  }
}

// 0..99 for the probability check (xorshift16, interrupt only).
static inline __attribute__((always_inline)) uint8_t isrRandom100() {
  isrRandom ^= isrRandom << 7;
  isrRandom ^= isrRandom >> 9;
  isrRandom ^= isrRandom << 8;
  return ((uint16_t)(isrRandom >> 8) * 100) >> 8;
}

// Play one step on all channels. Called from the clock interrupts only; one shared copy, free of
// further calls and lookups, so the interrupt needs little stack.
static void __attribute__((noinline)) clockStep() {
  uint8_t on = 0;
  uint8_t mutes = muteMask;
  for (uint8_t i = 0; i < MAX_CHANNELS; i++) {
    uint8_t st = playing_step[i] + 1;
    if (st >= stepLimit[i]) st = 0;  // step limit reached
    playing_step[i] = st;
    if (STEP_ON(i, st) && !(mutes & (1 << i)) && isrRandom100() < stepProb[i]) on |= 1 << i;
  }
  CLK_LED::setOutput(1);
  if (ms & MS_PANEL) on = (on << 3 | on >> 3) & 0x3F;  // upside down: panel OUT1-3 <-> OUT4-6 (with their LEDs)
  if (on & 0x01) { OUTPUT1::setOutput(1); LED1::setOutput(1); }
  if (on & 0x02) { OUTPUT2::setOutput(1); LED2::setOutput(1); }
  if (on & 0x04) { OUTPUT3::setOutput(1); LED3::setOutput(1); }
  if (on & 0x08) { OUTPUT4::setOutput(1); LED4::setOutput(1); }
  if (on & 0x10) { OUTPUT5::setOutput(1); LED5::setOutput(1); }
  if (on & 0x20) { OUTPUT6::setOutput(1); LED6::setOutput(1); }
  OCR1B = TCNT1 + GATE_TICKS;  // gates off in 10 ms
  TIFR1 = (1 << OCF1B);
  TIMSK1 |= (1 << OCIE1B);
  beatCount++;
}

// Internal clock
ISR(TIMER1_COMPA_vect) {
  OCR1A += intClockTicks;
  if (internalClock) clockStep();
}

// End of the 10 ms gate
ISR(TIMER1_COMPB_vect) {
  OUTPUT1::setOutput(0);
  OUTPUT2::setOutput(0);
  OUTPUT3::setOutput(0);
  OUTPUT4::setOutput(0);
  OUTPUT5::setOutput(0);
  OUTPUT6::setOutput(0);
  CLK_LED::setOutput(0);  // Turn off the clock LED, so only on briefly after a clock impulse is received
  TIMSK1 &= ~(1 << OCIE1B);
}

bool isClockRunning() {
  unsigned long last;
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    last = last_clock_input;
  }
  return internalClock || (millis() - last < period);
}

void onEncoderClicked(EncoderButton &eb) {
  if (!isClockRunning()) {
    force_refresh = true;
  }
  disp_refresh = true;  // just in case
  markChanged();

  if (showOverlay) {
    onOverlayTimeout(eb);  // Handle click to exit overlay
  } else {
    switch (selected_menu) {
      // Channel-specific actions
      case MENU_CH_1:
      case MENU_CH_2:
      case MENU_CH_3:
      case MENU_CH_4:
      case MENU_CH_5:
      case MENU_CH_6:
        if (selected_setting == SETTING_XOX) {  // step editor: step on / off
          toggleXoxStep(selected_menu);
          force_refresh = true;
          break;
        }
        // Click should only advance selected setting when a channel top menu is selected.
        selected_setting = static_cast<Setting>(selected_setting + 1);
        if (selected_setting == SETTING_XOX) xoxCursor = 0;
        break;
      // Mode-specific actions
      case MENU_ALL_RESET:
        resetSeq();
        break;
      case MENU_ALL_MUTE:  // MUTE screen: unmute all; else mute mode, where a click mutes / unmutes
        if (allMutedFlag) {
          toggleAllMutes();
        } else if (!muteMode) {
          muteMode = true;
        } else {
          currentConfig.mute ^= 1 << muteCursor;
        }
        break;
      case MENU_RAND:
        Random_change(false, true);
        break;
      case MENU_RANDOM_ADVANCE:
        Random_change(false, false);
        break;
      case MENU_SAVE:
      case MENU_LOAD:
      case MENU_PRESET:
      case MENU_TEMPO:
        showOverlay = !showOverlay;
        break;
    }
  }
}

// now toggles the mute status of the selected channel when in SETTING_TOP_MENU
void onEncoderLongClicked(EncoderButton &eb) {
  if (!isClockRunning()) {
    force_refresh = true;
  }
  disp_refresh = true;
  markChanged();

  // If we're in the parameter settings (Hits, Offset, Limit, etc.) for one of the channels
  if (selected_menu <= MENU_CH_6 && selected_setting != SETTING_TOP_MENU) {
    // back one item; from the step editor straight back to the channel
    selected_setting = selected_setting == SETTING_XOX ? SETTING_TOP_MENU : static_cast<Setting>(selected_setting - 1);
  } else if (showOverlay) {
    // Handle specific overlay actions
    switch (selected_menu) {
      case MENU_PRESET:
        loadFromPreset(selected_preset);
        showOverlay = false;  // Turn off the overlay
        break;
      case MENU_SAVE:
        saveToEEPROM(selected_slot); // Save to selected slot
        showOverlay = false;  // Turn off the overlay
        break;
      case MENU_LOAD:
        loadFromEEPROM(selected_slot);
        showOverlay = false;  // Turn off the overlay
        break;
    }
  } else if (selected_menu == MENU_TEMPO) {
    internalClock = !internalClock;  // Toggle the internal clock state
    showOverlay = true;              // Show overlay to indicate clock state change
    if (internalClock) period = 60000 / tempo / 4;
  } else if (selected_menu == MENU_ALL_MUTE) {  // leave mute mode, else mute all / unmute all
    if (muteMode) {
      muteMode = false;
    } else {
      toggleAllMutes();
    }
  } else if (selected_setting == SETTING_TOP_MENU && selected_menu <= MENU_CH_6) {
    currentConfig.mute ^= 1 << selected_menu;  // Mute the selected channel
  }
}


void onEncoderRotation(EncoderButton &eb) {
  int increment = turnIncrement();  // Get the incremental change (could be negative, positive, or zero)
  if (increment == 0) return;
  disp_refresh = true;
  markChanged();

  int acceleratedIncrement = increment * increment;  // Squaring the increment
  if (increment < 0) acceleratedIncrement = -acceleratedIncrement;

  if (muteMode && selected_menu == MENU_ALL_MUTE) {  // mute mode: choose the channel
    int8_t c = (muteCursor + increment) % MAX_CHANNELS;
    muteCursor = c < 0 ? c + MAX_CHANNELS : c;
    force_refresh = true;
    return;
  }
  if (selected_setting == SETTING_XOX && selected_menu <= MENU_CH_6 && !showOverlay) {  // step editor cursor
    int8_t len = channelLength(selected_menu);
    int8_t c = (xoxCursor + increment) % len;
    xoxCursor = c < 0 ? c + len : c;
    force_refresh = true;
    return;
  }

  // Only handle setting navigation if not all muted and the overlay is not shown.
  if (!allMutedFlag && !showOverlay) {
    handleSettingNavigation(acceleratedIncrement);
    return;
  }

  // Overlay shown menu adjustments.
  if (selected_setting == SETTING_TOP_MENU && showOverlay) {
    switch (selected_menu) {
      case MENU_PRESET:
        // Handle preset selection
        selected_preset = (selected_preset + increment + NUM_PRESETS) % NUM_PRESETS;
        break;

      case MENU_TEMPO:
        // Increment the tempo with the accelerated increment
        tempo += acceleratedIncrement;

        // Ensure the tempo stays within the range of 40 to 240 BPM
        if (tempo < 40) {
          tempo = 40;
        } else if (tempo > 240) {
          tempo = 240;
        }

        // Calculate the period based on the tempo
        period = 60000 / (tempo * 4);
        break;

      case MENU_SAVE:
      case MENU_LOAD:
        // EEPROM slot selection for saving or loading
        selected_slot = (selected_slot + increment + NUM_MEMORY_SLOTS) % NUM_MEMORY_SLOTS;
        break;

      default:
        // If no valid menu is selected, do nothing.
        break;
    }
  }
}

void onEncoderPressedRotation(EncoderButton &eb) {
  int increment = turnIncrement();  // Get the incremental change (could be negative, positive, or zero)
  if (increment == 0) return;
  disp_refresh = true;
  markChanged();

  switch (selected_menu) {
    case MENU_CH_1:
    case MENU_CH_2:
    case MENU_CH_3:
    case MENU_CH_4:
    case MENU_CH_5:
    case MENU_CH_6:
      if (selected_setting == SETTING_TOP_MENU) {
        // Adjust the Hits value for the selected channel to quickly edit the beat/rhythm
        changeHits(selected_menu, increment);
      } else {
        // Handle channel switching when in specific modes
        selected_menu = static_cast<TopMenu>((selected_menu + increment + MENU_LAST) % MENU_LAST);
        // Ensure the selected_menu is within the range of channels
        if (selected_menu > MENU_CH_6) {
          selected_menu = MENU_CH_1;
        }
      }
      break;

    case MENU_RAND:
      // Check rotation direction to call appropriate random change function
      if (increment > 0) {
        Random_change(false, true);  // Rotate CW: Random change without mute
      } else {
        Random_change(true, true);  // Rotate CCW: Random change with mute
      }
      break;

    case MENU_RANDOM_ADVANCE: {
      // Number of bars between re-rolls: one of bar_max[0..5], wraps around (the release went up
      // to bar_select 6 and read past the end of bar_max)
      constexpr int8_t BAR_CHOICES = sizeof(bar_max) / sizeof(bar_max[0]);
      int8_t b = (bar_select + increment) % BAR_CHOICES;
      bar_select = b < 0 ? b + BAR_CHOICES : b;
      break;
    }

    default:
      // Handle other settings or ignore
      if (selected_setting != SETTING_TOP_MENU) {
        selected_menu = static_cast<TopMenu>((selected_menu + increment + MENU_LAST) % MENU_LAST);
        // Ensure the selected_menu is within the range of channels
        if (selected_menu > MENU_CH_6) {
          selected_menu = MENU_CH_1;
        }
      }
      break;
  }
}


// Show the value badge on the selected channel (restarts its time).
void showValueBadge() {
  valueBadge = true;
  valueBadgeStart = millis();
}

// Hits 0..length, stops at the ends.
void changeHits(uint8_t ch, int change) {
  leaveXox(ch);  // a drawn pattern becomes Euclidean again, with its number of hits
  currentConfig.hits[ch] = constrain(currentConfig.hits[ch] + change, 0, channelLength(ch));
  showValueBadge();
}

void handleSettingNavigation(int changeDirection) {
  switch (selected_setting) {
    case SETTING_TOP_MENU:                                                                              // Select channel
      selected_menu = static_cast<TopMenu>((selected_menu + changeDirection + MENU_LAST) % MENU_LAST);  // Wrap-around for channel selection
      break;
    case SETTING_HITS:  // Hits
      changeHits(selected_menu, changeDirection);
      break;
    case SETTING_OFFSET: {  // Offset 0..length-1, wraps around within the length (reversed so it rotates in the right direction)
      int8_t len = channelLength(selected_menu);
      int8_t offset = (currentConfig.offset[selected_menu] - changeDirection) % len;
      currentConfig.offset[selected_menu] = offset < 0 ? offset + len : offset;
      showValueBadge();
      break;
    }
    case SETTING_LIMIT:  // Length 1..16, stops at the ends (hits and offset follow in updateRythm())
      currentConfig.limit[selected_menu] = constrain(currentConfig.limit[selected_menu] + changeDirection, 1, MAX_STEPS);
      showValueBadge();
      break;
    case SETTING_RESET:  // Reset channel step
      playing_step[selected_menu] = 0;
      break;
    case SETTING_RANDOM:  // Randomize channel
      Random_change(false, false, selected_menu);
      break;
    case SETTING_PROB:  // Set probability
      currentConfig.probability[selected_menu] = (currentConfig.probability[selected_menu] + changeDirection + 101) % 101;
      break;
  }
}

// A preset from PROGMEM as a Config: unmuted, Euclidean, 100 % probability, external clock.
void loadDefaultConfig(Config *config, int index) {
  if (index >= NUM_PRESETS) index = 0;
  PresetPattern preset;
  memcpy_P(&preset, &defaultSlots[index], sizeof(preset));
  memset(config, 0, sizeof(*config));
  for (uint8_t i = 0; i < MAX_CHANNELS; i++) {
    config->hits[i] = preset.hits[i];
    config->offset[i] = preset.offset[i];
    config->limit[i] = preset.limit[i];
    config->probability[i] = 100;
  }
  config->tempo = constrain(preset.tempo, 40, 240);
  disp_refresh = true;
}

static int slotAddress(uint8_t slot) {
  return EEPROM_START_ADDRESS + slot * CONFIG_SIZE;
}

void saveToEEPROM(uint8_t slot) {
  if (slot >= NUM_MEMORY_SLOTS) return;
  packState();
  EEPROM.put(slotAddress(slot), currentConfig);  // one block (one page swap on the LGT8F328P)
  EEPROM.update(LAST_USED_SLOT_ADDRESS, slot);
  lastUsedSlot = slot;
}

void loadFromEEPROM(uint8_t slot) {
  if (slot >= NUM_MEMORY_SLOTS) return;
  EEPROM.get(slotAddress(slot), currentConfig);
  lastUsedSlot = slot;
  applyConfig();  // garbage data is clamped into range
}

void loadFromPreset(int preset) {
  if (preset >= NUM_PRESETS) preset = 0;
  bool clockSource = internalClock;  // a preset keeps the clock source
  loadDefaultConfig(&currentConfig, preset);
  currentConfig.flags = clockSource;
  selected_preset = preset;
  applyConfig();
}

// First start: the 20 slots get the 20 presets.
void initializeDefaultRhythms() {
  for (uint8_t i = 0; i < NUM_PRESETS && i < NUM_MEMORY_SLOTS; i++) {  // (start-up: the working state is loaded after this)
    loadDefaultConfig(&currentConfig, i);
    EEPROM.put(slotAddress(i), currentConfig);
  }
  EEPROM.update(LAST_USED_SLOT_ADDRESS, 0);
}

// First start after Euclid (EUCLID10): its 46-byte slots become 40-byte slots in place. Slot i
// is read before it is written, and the shorter slot i never reaches slot i + 1 of the old format.
void convertLegacySlots() {
  uint8_t last = EEPROM.read(LEGACY_LAST_USED_ADDRESS);
  for (uint8_t i = 0; i < NUM_MEMORY_SLOTS; i++) {
    LegacySlot old;
    EEPROM.get(EEPROM_START_ADDRESS + i * LEGACY_SLOT_SIZE, old);
    Config &c = currentConfig;  // (start-up: the working state is loaded after this)
    memset(&c, 0, sizeof(c));
    for (uint8_t k = 0; k < MAX_CHANNELS; k++) {
      c.hits[k] = old.hits[k];
      c.offset[k] = old.offset[k];
      c.limit[k] = old.limit[k];
      c.probability[k] = old.probability[k] > 100 ? 100 : old.probability[k];
      if (old.mute[k]) c.mute |= 1 << k;
    }
    c.tempo = constrain(old.tempo, 40, 240);
    c.flags = old.internalClock ? 1 : 0;
    EEPROM.put(slotAddress(i), c);
  }
  EEPROM.update(LAST_USED_SLOT_ADDRESS, last < NUM_MEMORY_SLOTS ? last : 0);
}

// Mute all (MUTE screen) / unmute all. The channels' own mutes stay as they were.
void toggleAllMutes() {
  allMutedFlag = !allMutedFlag;
  muteMode = false;
}

void resetSeq() {
  for (int k = 0; k < MAX_CHANNELS; k++) {
    playing_step[k] = 15;
  }
}

void leftMenu(char c1, char c2, char c3, char c4) {
  int y_base = 30;  // Starting y position
  int y_step = 9;   // Step for each character position in y

  display.setCursor(0, y_base);
  display.print(c1);
  display.setCursor(0, y_base + y_step * 1);
  display.print(c2);
  display.setCursor(0, y_base + y_step * 2);
  display.print(c3);
  display.setCursor(0, y_base + y_step * 3);
  display.print(c4);
}

void rightMenu(char c1, char c2, char c3, char c4) {
  int x_base = 120;  // Starting x position
  int y_step = 9;    // Step for each character position in y

  display.setCursor(x_base, 0);
  display.print(c1);
  display.setCursor(x_base, y_step * 1);
  display.print(c2);
  display.setCursor(x_base, y_step * 2);
  display.print(c3);
  display.setCursor(x_base, y_step * 3);
  display.print(c4);
}

// Menu labels as 4 letters per entry (saves flash compared to a switch per menu)
const char topMenuLabels[] PROGMEM = "RND X   S   L   P   EXT R   M   ";  // MENU_RANDOM_ADVANCE .. MENU_ALL_MUTE
const char modeMenuLabels[] PROGMEM = "RANDSAVELOADPRST*CLKRSETMUTE";    // MENU_RAND .. MENU_ALL_MUTE
const char settingLabels[] PROGMEM = "HITSOFFSLIMIRSETRANDPROB";         // SETTING_HITS .. SETTING_PROB

void leftMenuP(const char *label) {
  leftMenu(pgm_read_byte(label), pgm_read_byte(label + 1), pgm_read_byte(label + 2), pgm_read_byte(label + 3));
}

void drawTopMenuRight(TopMenu select_ch) {
  if (showOverlay) return;  // Exit
  if (select_ch <= MENU_CH_6) {
    rightMenu('1' + select_ch, 'H', 'O', ' ');
    return;
  }
  const char *label = topMenuLabels + 4 * (select_ch - MENU_RANDOM_ADVANCE);
  if (select_ch == MENU_TEMPO && internalClock) label = PSTR("INT ");
  rightMenu(pgm_read_byte(label), pgm_read_byte(label + 1), pgm_read_byte(label + 2), pgm_read_byte(label + 3));
}

// left side menue - Channel Settings
void drawChannelEditMenu(TopMenu select_ch, Setting select_menu) {
  if (showOverlay || select_menu < SETTING_HITS || select_menu > SETTING_PROB) return;  // Exit
  leftMenuP(settingLabels + 4 * (select_menu - SETTING_HITS));
}

// left side menue - Menu Options
void drawModeMenu(TopMenu select_ch) {
  if (showOverlay || select_ch < MENU_RAND || select_ch > MENU_ALL_MUTE) return;  // Exit
  leftMenuP(modeMenuLabels + 4 * (select_ch - MENU_RAND));
}

// First start of this firmware: Euclid's slots are converted, otherwise the slots get the presets.
void checkAndInitializeSettings() {
  char magic[sizeof(FIRMWARE_MAGIC)];
  EEPROM.get(FIRMWARE_MAGIC_ADDRESS, magic);
  if (strncmp(magic, FIRMWARE_MAGIC, sizeof(magic)) == 0) return;
  if (strncmp(magic, LEGACY_MAGIC, sizeof(magic)) == 0) {
    convertLegacySlots();
  } else {
    initializeDefaultRhythms();
  }
  EEPROM.update(AUTOSAVE_ADDRESS, 0);  // no working state saved yet
  EEPROM.put(FIRMWARE_MAGIC_ADDRESS, FIRMWARE_MAGIC);
}

// Rounded rectangle with radius 2 as the GFX library draws it: a rectangle without its four corner
// pixels (drawRoundRect / fillRoundRect cost about 900 bytes of flash with their circle helpers).
static void roundRect(int x, int y, int w, int h, bool fill) {
  if (w < 3 || h < 3) {
    if (w > 0 && h > 0) display.fillRect(x, y, w, h, WHITE);
    return;
  }
  if (fill) {
    display.fillRect(x + 1, y, w - 2, h, WHITE);
  } else {
    display.drawFastHLine(x + 1, y, w - 2, WHITE);
    display.drawFastHLine(x + 1, y + h - 1, w - 2, WHITE);
  }
  display.drawFastVLine(x, y + 1, h - 2, WHITE);
  display.drawFastVLine(x + w - 1, y + 1, h - 2, WHITE);
}

// Drawing random advance indicator
void drawRandomModeAdvanceSquare(int bar_select, int bar_now, const int *bar_max) {  // Change to const int*
  if (62 - pgm_read_word(&bar_max[bar_select]) * 2 >= 0 && 64 - bar_now * 2 >= 0) {
    roundRect(1, 62 - pgm_read_word(&bar_max[bar_select]) * 2, 6, pgm_read_word(&bar_max[bar_select]) * 2 + 2, false);
    display.fillRect(1, 64 - bar_now * 2, 6, bar_now * 2, WHITE);
  }
}

void drawSelectionIndicator(Setting select_menu) {
  if (showOverlay) return;
  // Right side (top menu, hits, offset): 9 px rows; left side (limit .. prob): 8 px rows.
  if (select_menu <= SETTING_OFFSET) {
    int y = 9 * select_menu;
    display.drawTriangle(113, y, 113, y + 6, 118, y + 3, WHITE);
  } else {
    int y = 34 + 8 * (select_menu - SETTING_LIMIT);
    display.drawTriangle(12, y, 12, y + 7, 7, y + 3, WHITE);
  }
}

void OLED_display() {
  static uint32_t last_refresh = 0;
  uint32_t current_time = millis();

  if (!force_refresh && (!disp_refresh || (current_time - last_refresh < MIN_REFRESH_DURATION))) {
    return;
  }

  disp_refresh = false;
  force_refresh = false;
  last_refresh = current_time;

  display.clearDisplay();

  if (allMutedFlag) {
    drawMuteScreen();
  } else {
    drawMainScreen();
  }

  if (showOverlay) {
    drawOverlay();
  }

  i2cGuardShow(display);  // a stuck display bus no longer freezes the module
}

void drawMuteScreen() {
  display.setTextSize(2);
  display.setCursor((SCREEN_WIDTH - 4 * 12) / 2, (SCREEN_HEIGHT - 2 * 8) / 2);
  display.println(F("MUTE"));
  roundRect((SCREEN_WIDTH - 4 * 12) / 2 - 4, (SCREEN_HEIGHT - 2 * 8) / 2 - 4, 4 * 12 + 8, 2 * 8 + 8, false);
  display.setTextSize(1);
}

void drawMainScreen() {
  if (selected_setting == SETTING_XOX && selected_menu <= MENU_CH_6 && !showOverlay) {
    drawXoxEditor();
    return;
  }
  drawTopMenuRight(selected_menu);
  drawChannelEditMenu(selected_menu, selected_setting);
  drawModeMenu(selected_menu);
  if (!showOverlay && selected_setting == SETTING_TOP_MENU && selected_menu <= MENU_CH_6) drawBpmColumn();

  if (selected_menu == MENU_RANDOM_ADVANCE) {
    drawRandomModeAdvanceSquare(bar_select, bar_now, bar_max);
  }

  drawSelectionIndicator(selected_setting);

  if (selected_setting == SETTING_PROB) {
    drawProbabilityConfig();
  } else {
    drawEuclideanRhythms();
  }
}

void drawOverlay() {
  if (selected_setting == SETTING_TOP_MENU) {
    switch (selected_menu) {
      case MENU_PRESET:
        drawPresetSelection();
        break;
      case MENU_SAVE:
      case MENU_LOAD:
        drawSaveLoadSelection();
        break;
      case MENU_TEMPO:
        drawTempo();
        break;
    }
  }
}

// round(15 * sin(q * 90 / 64 degrees)), q = 0..64: a quarter turn of the 15 px step circle.
const uint8_t pgm_sin15[65] PROGMEM = {
  0, 0, 1, 1, 1, 2, 2, 3, 3, 3, 4, 4, 4, 5, 5, 5, 6, 6, 6, 7, 7, 7, 8, 8, 8, 9, 9, 9, 10, 10, 10, 10,
  11, 11, 11, 11, 12, 12, 12, 12, 12, 13, 13, 13, 13, 13, 14, 14, 14, 14, 14, 14, 14, 14, 15, 15, 15, 15, 15, 15, 15, 15,
  15, 15, 15
};

// 15 + 15 * sin(a), a = angle with 256 = full turn: x (or y) 0..30 on the step circle.
static uint8_t circle15(uint8_t a) {
  uint8_t q = a & 63;
  if (a & 64) q = 64 - q;
  uint8_t r = pgm_read_byte(&pgm_sin15[q]);
  return (a & 128) ? 15 - r : 15 + r;
}

// Position of step i (0..n-1) of an n-step channel: the n steps evenly around a 15 px circle,
// step 0 at the top, clockwise. Low byte x, high byte y (0..30), relative to the circle's top
// left corner. For n = 16 these are exactly the 16 points of the release firmware.
static uint16_t stepXY(uint8_t i, uint8_t n) {
  uint8_t a = ((uint16_t)i * 256 + n / 2) / n;  // angle i / n turn, rounded
  return circle15(a) | (uint16_t)circle15(a + 192) << 8;  // y = 15 - 15 * cos = 15 + 15 * sin(a - 90 degrees)
}

// Mute sticker: a disc with an M in the centre of a ring. filled = muted; outlined = the mute
// mode cursor on a channel that plays.
static void drawMuteSticker(uint8_t gx, uint8_t gy, bool filled) {
  display.fillCircle(gx + 15, gy + 15, 9, filled ? WHITE : BLACK);
  display.drawCircle(gx + 15, gy + 15, 9, WHITE);
  display.setTextColor(filled ? BLACK : WHITE);
  display.setCursor(gx + 13, gy + 12);
  display.print('M');
  display.setTextColor(WHITE);
}

// A number in the centre of a ring; box = dark on a white rounded box (the value badge).
static void drawRingNumber(uint8_t gx, uint8_t gy, uint8_t v, bool box) {
  uint8_t w = v > 9 ? 15 : 9;  // 1 or 2 digits + 2 px each side
  uint8_t bx = gx + 15 - w / 2;
  if (box) {
    roundRect(bx, gy + 10, w, 11, true);
    display.setTextColor(BLACK);
  }
  display.setCursor(bx + 2, gy + 12);
  display.print(v);
  display.setTextColor(WHITE);
}

// The six channel circles: LIMIT dots evenly around the circle (step 0 at the top, clockwise),
// lines connecting the hits and the playing step (filled on a hit). One pass per channel, no
// point buffers (RAM). A drawn (XOX) pattern has a small x at the top left; a muted channel a
// sticker. While LIMIT is edited, every circle shows only its dots and its length.
void drawEuclideanRhythms() {
  if (showOverlay) return;  // Exit
  bool limit = selected_setting == SETTING_LIMIT;
  for (uint8_t k = 0; k < MAX_CHANNELS; k++) {
    uint8_t gx = GX(k), gy = GY(k);
    uint8_t n = currentConfig.limit[k];  // 1..16, kept in range by updateRythm()
    uint16_t mask = stepMask[k];
    bool muted = MUTED(k);
    // value badge on the channel being edited (HITS / OFFSET / LIMIT, or hits by press + turn)
    bool badge = valueBadge && k == selected_menu && selected_setting <= SETTING_LIMIT;

    // Dots, and lines from hit to hit (the last one back to the first)
    uint8_t fx = 0, fy = 0, px = 0, py = 0, hitCount = 0;
    uint16_t bit = 1;
    for (uint8_t j = 0; j < n; j++, bit <<= 1) {
      uint16_t p = stepXY(j, n);
      uint8_t x = gx + (uint8_t)p, y = gy + (p >> 8);
      display.drawPixel(x, y, WHITE);
      if (mask & bit) {
        if (hitCount++ == 0) {
          fx = x;
          fy = y;
        } else if (!limit) {
          display.drawLine(px, py, x, y, WHITE);
        }
        px = x;
        py = y;
      }
    }
    if (!limit) {
      if (hitCount == 1) {  // a single hit: line from the centre
        fx = gx + 15;
        fy = gy + 15;
      }
      if (hitCount) display.drawLine(fx, fy, px, py, WHITE);
    }

    // Playing step. After a reset or a shorter length step 0 comes next: shown on the last step.
    if (!muted) {
      uint8_t ps = playing_step[k];
      if (ps >= n) ps = n - 1;
      uint16_t p = stepXY(ps, n);
      uint8_t x = gx + (uint8_t)p, y = gy + (p >> 8);
      if ((mask >> ps) & 1) {
        display.fillCircle(x, y, 3, WHITE);
      } else {
        display.drawCircle(x, y, 2, WHITE);
      }
    }

    if (IS_XOX(k)) {  // drawn pattern: small x at the top left
      display.drawLine(gx, gy, gx + 3, gy + 3, WHITE);
      display.drawLine(gx + 3, gy, gx, gy + 3, WHITE);
    }

    // The centre: badge, length (LIMIT), mute sticker, or the number of hits above 9
    if (badge) {
      drawRingNumber(gx, gy, selected_setting == SETTING_OFFSET ? currentConfig.offset[k]
                             : limit                            ? n
                                                                : hitCount, true);
    } else if (limit) {
      drawRingNumber(gx, gy, n, false);
    } else if (muted) {
      drawMuteSticker(gx, gy, true);
    } else if (hitCount > 9) {
      display.setCursor(gx + 10, gy + 8);
      display.print(hitCount);
      display.setCursor(gx + 13, gy + 16);
      display.print('H');
    }

    if (muteMode && k == muteCursor) {  // mute mode cursor
      if (muted) {
        display.drawCircle(gx + 15, gy + 15, 11, WHITE);
      } else {
        drawMuteSticker(gx, gy, false);
      }
    }
  }
}

// Step editor (XOX), full screen: the channel's steps as they play, 8 per row, filled = hit. The
// playing step has a small inverted square, the cursor a bar below its cell.
void drawXoxEditor() {
  uint8_t ch = selected_menu, len = channelLength(ch);
  if (xoxCursor >= len) xoxCursor = 0;
  uint16_t mask = stepMask[ch];
  uint8_t ps = playing_step[ch];
  if (ps >= len) ps = len - 1;
  display.setCursor(0, 0);
  display.print(F("CH"));
  display.print(ch + 1);
  display.print(IS_XOX(ch) ? F(" XOX") : F(" EUCLID"));
  if (MUTED(ch)) display.print(F(" (M)"));
  display.setCursor(92, 0);
  display.print(xoxCursor + 1);
  display.print('/');
  display.print(len);
  for (uint8_t i = 0; i < len; i++) {
    uint8_t x = (i & 7) * 16 + 1, y = i < 8 ? 12 : 31;
    if ((mask >> i) & 1) {
      display.fillRect(x, y, 14, 14, WHITE);
    } else {
      display.drawRect(x, y, 14, 14, WHITE);
    }
    if (i == ps) display.fillRect(x + 5, y + 5, 4, 4, INVERSE);
    if (i == xoxCursor) display.fillRect(x, y + 15, 14, 2, WHITE);
  }
  display.setCursor(4, 56);
  display.print(F("click:set  hold:back"));
}

// BPM, vertical in the left column (empty while a channel is selected): the internal tempo or the
// measured external clock ("---" while it is stopped).
void drawBpmColumn() {
  int bpm = internalClock ? tempo : isClockRunning() ? externalBPM : 0;
  char d[3] = { '-', '-', '-' };
  if (bpm > 0) {
    uint8_t i = 0;
    if (bpm >= 100) d[i++] = '0' + bpm / 100;
    if (bpm >= 10) d[i++] = '0' + bpm / 10 % 10;
    d[i++] = '0' + bpm % 10;
    while (i < 3) d[i++] = ' ';
  }
  leftMenu(d[0], d[1], d[2], ' ');
}

void drawProbabilityConfig() {
  if (selected_setting != SETTING_PROB) return;  // Exit early
  for (int ch = 0; ch < MAX_CHANNELS; ch++) {
    int barWidth = 4;
    int maxHeight = 15;
    int margin = 2;

    int bar_x = GX(ch) + 12;
    int bar_y = GY(ch) + 30;

    int barHeight = map(currentConfig.probability[ch], 0, 100, 0, maxHeight);
    int startY = bar_y - barHeight;

    int outerWidth = barWidth + 2 * margin;
    int outerHeight = maxHeight + 2 * margin;
    int outerX = bar_x - margin;
    int outerY = bar_y - maxHeight - margin;

    int text_x = outerX + (outerWidth / 2) - 6;
    int text_y = outerY - 10;

    text_x = constrain(text_x, 0, 128);
    text_y = constrain(text_y, 0, 64);

    display.setCursor(text_x, text_y);
    display.print(currentConfig.probability[ch]);

    roundRect(outerX, outerY, outerWidth, outerHeight, false);
    roundRect(bar_x, startY, barWidth, barHeight, true);
  }
}

//  Display selected slot
void drawSaveLoadSelection() {
  display.setCursor(24, 2);
  display.print(selected_menu == MENU_SAVE ? F("Save to Slot") : F("Load from Slot"));
  display.setCursor(58, 24);
  display.setTextSize(2);
  display.print(selected_slot + 1, DEC);
  display.setTextSize(1);
  display.setCursor(20, SCREEN_HEIGHT - 10);
  display.print(selected_menu == MENU_SAVE ? F("long PRESS Save") : F("long PRESS Load"));
}

void drawPresetSelection() {
  char presetName[sizeof(PresetPattern::name)];
  memcpy_P(&presetName, &defaultSlots[selected_preset].name, sizeof(presetName));
  display.setCursor(24, 2);
  display.println(F("Select Preset"));
  display.setCursor(24, 24);
  display.setTextSize(2);
  display.print(presetName);
  display.setTextSize(1);
  display.setCursor(10, SCREEN_HEIGHT - 10);
  display.print(F("long PRESS to LOAD"));
}

void drawTempo() {
  int16_t x1 = 10, y1 = 10;
  uint16_t w = 108, h = 44;  // Increased width and height
  uint16_t b = 4;
  uint16_t b2 = 8;

  // Clear screen underneath and draw the rectangle
  //display.fillRect(x1 - b, y1 - b, w + b2, h + b2, BLACK);
  //display.drawRoundRect(x1, y1, w, h, 2, WHITE);

  if (internalClock) {
    display.setCursor(x1 + 12, 8);
    display.print(F("Dial in Tempo"));

    // Calculate the width of the filled portion based on the tempo
    // Integer math: this was the only float use and pulled ~1 KB of float code in.
    int filledWidth = (long)(tempo - 40) * (w - 22) / (240 - 40);  // margin on each side

    // Draw the rounded rectangle
    roundRect(x1 + 10, y1 + h / 2 - 5, w - 20, 10, false);

    // Draw the filled portion
    roundRect(x1 + 11, y1 + h / 2 - 3, filledWidth, 6, true);

    display.setCursor(12, 45);
    display.print(F("40"));

    display.setCursor(50, 45);
    display.print(tempo);

    display.setCursor(95, 45);
    display.print(F("240"));

  } else {
    if (externalBPM == 0) {
      display.setCursor((SCREEN_WIDTH - 12 * 6) / 2, 10);
      display.setTextSize(1);
      display.print(F("Patch CLK or"));
      display.setCursor((SCREEN_WIDTH - 14 * 6) / 2, y1 + h / 2 - 6);
      display.print(F("long press for"));
      display.setCursor((SCREEN_WIDTH - 8 * 6) / 2, y1 + h / 2 + 8);
      display.print(F("INT CLK"));
    } else {
      display.setCursor(40, 10);
      display.print(F("Ext BPM"));
      display.setCursor(55, 35);
      //display.setTextSize(2);
      display.print(externalBPM, DEC);
      display.setTextSize(1);
    }
  }
}

// Euclidean rhythm E(hits, len) as a step mask, bit j = step j (len 1..16), rotated by rot
// (0..len-1): step j plays step (j + rot) % len of the pattern. Bjorklund's algorithm as given by
// Toussaint: start with `hits` groups "1" and `len - hits` groups "0", then append one remainder
// group to each leading group until at most one remainder group is left. All groups of a kind are
// equal, so each kind is kept as one bit pattern (first step in the highest bit) with its length and
// count: integer only, no arrays, no recursion. For len 16 these are the patterns of the release
// firmware's 16-step table. hits > len plays every step.
static uint16_t euclidMask(uint8_t hits, uint8_t len, uint8_t rot) {
  if (hits == 0) return 0;
  uint16_t a = 1, b = 0;                         // leading group, remainder group
  uint8_t la = 1, lb = 1;                        // their lengths
  uint8_t ca = hits < len ? hits : len, cb = len - ca;  // their counts
  while (cb > 1) {
    uint16_t ab = ((unsigned)a << lb) | b;  // leading group followed by a remainder group
    uint8_t lab = la + lb;
    if (ca > cb) {  // leading groups left over: they are the new remainder
      uint8_t left = ca - cb;
      ca = cb;
      cb = left;
      b = a;
      lb = la;
    } else {
      cb -= ca;
    }
    a = ab;
    la = lab;
  }
  uint16_t p = 0;  // the pattern, step 0 in bit len - 1
  while (ca--) p = ((unsigned)p << la) | a;
  if (cb) p = ((unsigned)p << lb) | b;
  // Rotate by rot and turn round (bit j = step j), one bit per step.
  uint16_t top = 1u << (len - 1), in = top >> rot, out = 1, mask = 0;
  for (uint8_t j = len; j; j--) {
    if (p & in) mask |= out;
    out <<= 1;
    in >>= 1;
    if (!in) in = top;
  }
  return mask;
}

void updateRythm() {
  uint16_t m[MAX_CHANNELS];
  uint8_t lim[MAX_CHANNELS], pr[MAX_CHANNELS], mutes = 0;
  for (uint8_t i = 0; i < MAX_CHANNELS; ++i) {
    // Keep the settings in range: length 1..16, hits 0..length, offset 0..length-1. This also
    // clamps what was loaded (slots saved by the release firmware, presets with lengths above 16)
    // and what follows a shorter length.
    uint8_t len = channelLength(i);
    uint8_t hits = currentConfig.hits[i] < len ? currentConfig.hits[i] : len;
    uint8_t offset = currentConfig.offset[i] % len;
    currentConfig.limit[i] = len;
    currentConfig.hits[i] = hits;
    currentConfig.offset[i] = offset;
    m[i] = IS_XOX(i) ? rotMask(currentConfig.xox[i], len, offset) : euclidMask(hits, len, offset);
    lim[i] = len;
    pr[i] = currentConfig.probability[i];
  }
  mutes = allMutedFlag ? 0x3F : currentConfig.mute;
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    for (uint8_t i = 0; i < MAX_CHANNELS; ++i) {
      stepMask[i] = m[i];
      stepLimit[i] = lim[i];
      stepProb[i] = pr[i];
    }
    muteMask = mutes;
  }
}
