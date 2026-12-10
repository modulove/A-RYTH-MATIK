/*
 * Fireworks for the A-RYTH-MATIK
 *
 * Rockets rise and burst: peony, ring, willow and crackle shells. The show plays the outputs:
 *   OUT 1    a rocket goes up: high while it rises
 *   OUT 2-4  a burst in the left, middle or right third of the sky
 *   OUT 5    a crackle spark pops
 *   OUT 6    every burst
 * Bigger bursts give longer gates. CLK: free, launch (each clock can send a rocket up), step (each
 * clock moves the show on) or quantize (the gates wait for the next clock). RST: clear the sky,
 * replay the same show, or start the finale.
 * Turn = rate (how often rockets go up). Click = menu: turn to choose, click to change, click again
 * when done.
 *
 * One .hex for Arduino Nano and LGT8F328P boards (LGT8F_Compat.h); encoder direction and panel
 * orientation from the module setup (ModuleSetup.h, hold the button at power-on).
 */

#include "LGT8F_Compat.h"  // instead of <EEPROM.h>: Nano + LGT8F328P from one .hex
#include "ModuleSetup.h"    // encoder direction and panel orientation, saved for the whole module
#include <Encoder.h>
#include <Wire.h>
#include <string.h>
#include <util/atomic.h>

#include "Fireworks.h"
#include "PageOled.h"

#define FW_VERSION "beta b1"

// Pins, the same on the ATmega328P and the LGT8F328P: OUT1-6 = D5 D6 D7 (PD5-7) D8 D9 D10 (PB0-2),
// their LEDs A0 A1 A2 (PC0-2) D0 D1 (PD0-1) A3 (PC3), the clock LED D4 (PD4), the button D12 (PB4),
// CLK = D13 (PB5) and RST = D11 (PB3), swapped for an upside-down panel.
constexpr uint8_t buttonMask = _BV(PB4);
constexpr uint8_t clockLedMask = _BV(PD4);
uint8_t clockMask = _BV(PB5);
uint8_t resetMask = _BV(PB3);

constexpr uint8_t tickMs = 20;  // the show moves in steps of 20 ms
constexpr uint16_t bootMs = 1500;
constexpr uint16_t holdMs = 600;
constexpr uint16_t rateShownMs = 2000;
constexpr uint16_t menuIdleMs = 10000;
constexpr uint16_t replaySeed = 0x5EED;

// ---------- settings ----------
enum ClockMode : uint8_t { Free, LaunchOnClock, Step, Quantize, ClockModes };
enum ResetMode : uint8_t { Clear, Replay, FinaleOnReset, ResetModes };

struct Settings {
  uint8_t rate = 4;                   // 1..fw::Rates
  uint8_t shells = fw::MixedShells;   // fw::Shells
  uint8_t sizes = fw::MixedSizes;     // fw::Sizes
  uint8_t gate = 4;                   // 1..8: the burst gates times gate/4
  uint8_t gap = 1;                    // index into gapMs
  uint8_t clock = Free;               // ClockMode
  uint8_t step = 3;                   // Step mode: steps of 20 ms per clock, 1..32
  uint8_t reset = Clear;              // ResetMode
};
struct SettingsRecord {
  uint8_t tag;
  Settings settings;
  uint8_t check;
};
constexpr int settingsAddress = 0;
constexpr uint8_t settingsTag = 0x47;

// Gate of a small, medium and large burst at gate 4, in ms.
const uint8_t burstBaseMs[3] PROGMEM = { 20, 50, 100 };
constexpr uint8_t crackleMs = 5;
// Shortest time an output stays low before it can fire again.
const uint8_t gapMs[] PROGMEM = { 2, 5, 10, 20, 50, 100 };
constexpr uint8_t gapChoices = sizeof gapMs;

Settings settings;
bool settingsChanged;
bool saveDue;
uint32_t saveAskedAt;

// ---------- hardware ----------
Encoder encoder(3, 2);  // clockwise counts up on a normal module; the module setup reverses it
PageOled display;
fw::Show show;
uint8_t ms;  // module setup: MS_ENC, MS_PANEL

// Outputs and clock: shared with the interrupts.
volatile uint8_t activeOutputs;
volatile uint16_t gateLeft[fw::Events];  // ms until the gate ends
volatile uint8_t lowFor[fw::Events];     // ms since the gate ended (up to 255)
volatile uint16_t burstMs[3];            // burst gates, from the settings
volatile uint8_t gapLimit;
volatile uint8_t clockMode;
volatile uint8_t stepTicks;
volatile uint8_t pendingTicks;           // Step mode: steps the clock asked for
volatile uint8_t launchRequests;         // Launch mode: clocks that may send a rocket up
volatile uint8_t pending[fw::Events];    // Quantize: waiting events (see fw::Event)
volatile bool resetRequested;
volatile uint8_t clockLedLeft;
uint8_t lastInputs;

// All outputs and their LEDs change at the same moment: three port writes. Called with the
// interrupts off (from the interrupts, or in an ATOMIC_BLOCK), so the read-modify-writes are safe.
void setOutputs(uint8_t mask) {
  if (mask == activeOutputs) {
    return;
  }
  activeOutputs = mask;
  // Upside-down panel: its OUT1-3 are the board's OUT4-6 and the other way round.
  const uint8_t board = (ms & MS_PANEL) ? uint8_t((mask << 3 | mask >> 3) & 0x3F) : mask;
  PORTD = (PORTD & 0x1C) | uint8_t(board << 5) | ((board >> 3) & 0x03);  // OUT1-3, LED4-5
  PORTB = (PORTB & 0xF8) | (board >> 3);                                 // OUT4-6
  PORTC = (PORTC & 0xF0) | (board & 0x07) | ((board >> 2) & 0x08);       // LED1-3, LED6
}

// Gate length in ms of output o for an event value (fw::Event).
uint16_t gateFor(uint8_t o, uint8_t value) {
  if (o == fw::Launch) {
    return value * tickMs;  // as long as the rocket rises
  }
  if (o == fw::Crackle) {
    return crackleMs;
  }
  return burstMs[value - 1];
}

// A gate on output o, unless the output is still high or has not been low for the gap yet.
// Interrupts off.
void startGate(uint8_t o, uint8_t value) {
  const uint8_t bit = uint8_t(1) << o;
  if ((activeOutputs & bit) || lowFor[o] < gapLimit) {
    return;
  }
  gateLeft[o] = gateFor(o, value);
  lowFor[o] = 0;
  setOutputs(activeOutputs | bit);
}

void clockLed(bool on) {
  if (on) {
    PORTD |= clockLedMask;
  } else {
    PORTD &= ~clockLedMask;
  }
}

// Every millisecond: gate ends, the gap counters and the clock LED.
ISR(TIMER2_COMPA_vect) {
  uint8_t mask = activeOutputs;
  for (uint8_t o = 0; o < fw::Events; ++o) {
    if (gateLeft[o]) {
      if (--gateLeft[o] == 0) {
        mask &= ~(uint8_t(1) << o);
      }
    } else if (lowFor[o] < 255) {
      ++lowFor[o];
    }
  }
  setOutputs(mask);
  if (clockLedLeft && --clockLedLeft == 0) {
    clockLed(false);
  }
}

// CLK and RST, rising edges.
ISR(PCINT0_vect) {
  const uint8_t inputs = PINB & (clockMask | resetMask);
  const uint8_t rising = (inputs ^ lastInputs) & inputs;
  lastInputs = inputs;
  if (rising & resetMask) {
    // Clocks before the reset no longer count; those after it play the new show.
    resetRequested = true;
    pendingTicks = 0;
    launchRequests = 0;
    memset((void *)pending, 0, sizeof pending);
  }
  if (rising & clockMask) {
    clockLed(true);
    clockLedLeft = 10;
    if (clockMode == Step) {
      pendingTicks = pendingTicks > 255 - stepTicks ? 255 : pendingTicks + stepTicks;
    } else if (clockMode == LaunchOnClock) {
      if (launchRequests < 8) {
        ++launchRequests;
      }
    } else if (clockMode == Quantize) {
      for (uint8_t o = 0; o < fw::Events; ++o) {
        if (pending[o]) {
          startGate(o, pending[o]);
          pending[o] = 0;
        }
      }
    }
  }
}

// ---------- settings: apply, load, save ----------
void applySettings() {
  show.rate = settings.rate;
  show.shells = settings.shells;
  show.sizes = settings.sizes;
  show.autoLaunch = settings.clock != LaunchOnClock;
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    for (uint8_t s = 0; s < 3; ++s) {
      const uint16_t len = pgm_read_byte(&burstBaseMs[s]) * settings.gate / 4;
      burstMs[s] = len < 3 ? 3 : len;
    }
    gapLimit = pgm_read_byte(&gapMs[settings.gap]);
    if (clockMode != settings.clock) {
      pendingTicks = 0;
      launchRequests = 0;
      memset((void *)pending, 0, sizeof pending);
    }
    clockMode = settings.clock;
    stepTicks = settings.step;
  }
}

uint8_t checksum(const Settings &s) {
  uint8_t sum = 0x5A;
  const uint8_t *p = reinterpret_cast<const uint8_t *>(&s);
  for (uint8_t i = 0; i < sizeof s; ++i) {
    sum = (sum << 1 | sum >> 7) ^ p[i];
  }
  return sum;
}

void loadSettings() {
  SettingsRecord record;
  EEPROM.get(settingsAddress, record);
  const Settings &s = record.settings;
  if (record.tag != settingsTag || record.check != checksum(s) || s.rate < 1 || s.rate > fw::Rates ||
      s.shells >= fw::ShellChoices || s.sizes >= fw::SizeChoices ||
      s.gate < 1 || s.gate > 8 || s.gap >= gapChoices || s.clock >= ClockModes || s.step < 1 ||
      s.step > 32 || s.reset >= ResetModes) {
    return;  // nothing saved yet, or another firmware's data: the defaults
  }
  settings = s;
}

// On the LGT8F328P every EEPROM write stops the whole chip for about 46 ms (a flash page swap), so
// a save waits until no gate is open (at most 2 s). The ATmega328P saves at once.
void saveSettingsWhenQuiet() {
  if (!saveDue || (IS_LGT && activeOutputs && millis() - saveAskedAt < 2000)) {
    return;
  }
  saveDue = false;
  SettingsRecord record;
  record.tag = settingsTag;
  record.settings = settings;
  record.check = checksum(settings);
  EEPROM.put(settingsAddress, record);
}

// ---------- menu ----------
enum Item : uint8_t {
  Rate, Shells, Size, Gate, Gap, Clock, StepSize, Reset, Finale, Info, Back, Items
};
const char itemNames[Items][10] PROGMEM = {
  "Rate", "Shells", "Size", "Gate", "Gap", "Clock", "Step size", "Reset",
  "Finale!", "Info", "Back"
};
const char shellNames[fw::ShellChoices][8] PROGMEM = { "mixed", "peony", "ring", "willow", "crackle" };
const char sizeNames[fw::SizeChoices][6] PROGMEM = { "small", "mixed", "large" };
const char clockNames[ClockModes][7] PROGMEM = { "free", "launch", "step", "quant" };
const char resetNames[ResetModes][7] PROGMEM = { "clear", "replay", "finale" };
constexpr uint8_t menuRows = 5;  // display rows 1-5

bool menuOpen;
bool editing;
uint8_t menuItem;
uint8_t menuTop;
uint32_t menuUsedAt;
uint32_t rateShownUntil;

long encoderPosition;
bool displayReady;
uint32_t displayRetryAt;
uint8_t nextPage;
bool booting = true;
uint32_t bootEnd;
uint32_t lastTick;
uint16_t frames;
uint8_t fps;
uint32_t fpsStart;
uint16_t freeRam;

int8_t clampStep(int16_t value, int16_t low, int16_t high) {
  return value < low ? low : value > high ? high : value;
}

void changeItem(uint8_t item, int8_t delta) {
  Settings &s = settings;
  switch (item) {
    case Rate: s.rate = clampStep(s.rate + delta, 1, fw::Rates); break;
    case Shells: s.shells = clampStep(s.shells + delta, 0, fw::ShellChoices - 1); break;
    case Size: s.sizes = clampStep(s.sizes + delta, 0, fw::SizeChoices - 1); break;
    case Gate: s.gate = clampStep(s.gate + delta, 1, 8); break;
    case Gap: s.gap = clampStep(s.gap + delta, 0, gapChoices - 1); break;
    case Clock: s.clock = clampStep(s.clock + delta, 0, ClockModes - 1); break;
    case StepSize: s.step = clampStep(s.step + delta, 1, 32); break;
    case Reset: s.reset = clampStep(s.reset + delta, 0, ResetModes - 1); break;
    default: return;
  }
  settingsChanged = true;
  applySettings();
}

void closeMenu() {
  menuOpen = false;
  editing = false;
  if (settingsChanged) {
    settingsChanged = false;
    saveDue = true;
    saveAskedAt = millis();
  }
}

void updateEncoder() {
  const long position = encoder.read() / 4;
  if (position == encoderPosition) {
    return;
  }
  const int8_t delta = clampStep((ms & MS_ENC) ? encoderPosition - position : position - encoderPosition, -8, 8);
  encoderPosition = position;
  if (!menuOpen) {
    changeItem(Rate, delta);  // turning on the show: the rate
    rateShownUntil = millis() + rateShownMs;
    return;
  }
  menuUsedAt = millis();
  if (editing) {
    changeItem(menuItem, delta);
    return;
  }
  menuItem = clampStep(menuItem + delta, 0, Items - 1);
  if (menuItem < menuTop) {
    menuTop = menuItem;
  } else if (menuItem >= menuTop + menuRows) {
    menuTop = menuItem - menuRows + 1;
  }
}

void click() {
  if (!menuOpen) {
    menuOpen = true;
    menuUsedAt = millis();
    return;
  }
  menuUsedAt = millis();
  if (editing) {
    editing = false;
  } else if (menuItem == Back) {
    closeMenu();
  } else if (menuItem == Finale) {
    show.finale();
    closeMenu();  // to watch it
  } else if (menuItem != Info) {
    editing = true;
  }
}

void updateButton() {
  static bool down;
  static bool held;
  static uint32_t changedAt;
  const uint32_t now = millis();
  const bool pressed = !(PINB & buttonMask);
  if (pressed != down && now - changedAt >= 30) {
    down = pressed;
    changedAt = now;
    if (!pressed && !held) {
      click();
    }
    held = false;
  }
  if (down && !held && now - changedAt >= holdMs) {
    held = true;
    if (menuOpen) {
      closeMenu();  // hold: leave the menu from anywhere
    }
  }
  if (menuOpen && now - menuUsedAt >= menuIdleMs) {
    closeMenu();
  }
}

// ---------- display ----------
char *printNumber(char *out, uint16_t value) {
  char digits[6];
  uint8_t n = 0;
  do {
    digits[n++] = '0' + value % 10;
    value /= 10;
  } while (value);
  while (n) {
    *out++ = digits[--n];
  }
  *out = 0;
  return out;
}

void itemValue(uint8_t item, char *out) {
  *out = 0;
  switch (item) {
    case Rate: printNumber(out, settings.rate); break;
    case Shells: strcpy_P(out, shellNames[settings.shells]); break;
    case Size: strcpy_P(out, sizeNames[settings.sizes]); break;
    case Gate:
      out = printNumber(out, burstMs[0]);
      *out++ = '-';
      strcpy_P(printNumber(out, burstMs[2]), PSTR("ms"));
      break;
    case Gap: strcpy_P(printNumber(out, pgm_read_byte(&gapMs[settings.gap])), PSTR("ms")); break;
    case Clock: strcpy_P(out, clockNames[settings.clock]); break;
    case StepSize: printNumber(out, settings.step); break;
    case Reset: strcpy_P(out, resetNames[settings.reset]); break;
    case Info:
      out = printNumber(out, fps);
      *out++ = 'f';
      *out++ = ' ';
      strcpy_P(printNumber(out, freeRam), PSTR("B"));
      break;
  }
}

// One menu row (display row 1-5). Only called on that row's page.
void drawMenuRow(uint8_t row) {
  const uint8_t y = row * 8;
  display.fillRect(2, y, 124, 8, 0);
  const uint8_t item = menuTop + row - 1;
  if (item >= Items) {
    return;
  }
  const bool selected = item == menuItem;
  if (selected && !editing) {
    display.fillRect(2, y, 124, 8, 1);
  }
  display.setTextColor(selected && !editing ? 0 : 1);
  display.setCursor(6, y);
  display.print(reinterpret_cast<const __FlashStringHelper *>(itemNames[item]));
  char value[12];
  itemValue(item, value);
  const uint8_t width = strlen(value) * 6;
  const uint8_t x = 123 - width;
  if (selected && editing) {
    display.fillRect(x - 2, y, width + 3, 8, 1);
    display.setTextColor(0);
  }
  display.setCursor(x, y);
  display.print(value);
  display.setTextColor(1);
}

// The rate while it is turned on the show: the top row.
void drawRateRow() {
  display.fillRect(0, 0, 128, 8, 0);
  display.setCursor(0, 0);
  display.print(F("RATE"));
  char value[4];
  printNumber(value, settings.rate);
  display.setCursor(30, 0);
  display.print(value);
  for (uint8_t i = 0; i < fw::Rates; ++i) {
    if (i < settings.rate) {
      display.fillRect(58 + i * 7, 1, 5, 5, 1);
    } else {
      display.drawRect(58 + i * 7, 1, 5, 5, 1);
    }
  }
}

void drawBootPage() {
  display.setCursor((128 - strlen_P(reinterpret_cast<PGM_P>(chipName())) * 6) / 2, 4);
  display.print(chipName());
  display.setCursor(28, 16);
  display.print(F("A-RYTH-MATIK"));
  display.setCursor(37, 26);
  display.print(F("FIREWORKS"));
  display.setCursor(0, 56);
  display.print(F(FW_VERSION));
}

void updateDisplay() {
  const uint32_t now = millis();
  if (!displayReady) {
    if (now - displayRetryAt < 250) {
      return;
    }
    displayRetryAt = now;
    i2cGuardBegin();  // free the bus if a display brown-out left it stuck, then start again
    Wire.begin();
    displayReady = display.begin();
    nextPage = 0;
    if (!displayReady) {
      return;
    }
  }

  display.startPage(nextPage);
  show.drawPage(display.buffer(), display.top());
  if (booting) {
    drawBootPage();
  } else if (menuOpen) {
    if (nextPage >= 1 && nextPage <= menuRows) {
      drawMenuRow(nextPage);
    }
  } else if (nextPage == 0 && int32_t(rateShownUntil - now) > 0) {
    drawRateRow();
  }
  if (!display.sendPage()) {
    displayReady = false;
    displayRetryAt = now;
    return;
  }
  if (++nextPage == PageOled::PageCount) {
    nextPage = 0;
    ++frames;
    if (booting && now >= bootEnd) {
      booting = false;
    }
  }
  if (now - fpsStart >= 1000) {
    fpsStart += 1000;
    fps = frames > 255 ? 255 : frames;
    frames = 0;
    freeRam = unusedRam();
  }
}

// ---------- free RAM: the stack's low-water mark (shown in the menu under Info) ----------
// setup() fills the free RAM with a pattern; what the stack never overwrote is still free.
extern char __heap_start;
void paintFreeRam() {
  char *p = &__heap_start;
  const char *stack = reinterpret_cast<const char *>(SP) - 32;
  while (p < stack) {
    *p++ = 0xA5;
  }
}
uint16_t unusedRam() {
  const char *p = &__heap_start;
  uint16_t n = 0;
  while (p[n] == char(0xA5)) {
    ++n;
  }
  return n;
}

// ---------- the show ----------
// The show's events go to the outputs at once, or in Quantize mode wait for the next clock.
void play(const uint8_t *events) {
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    for (uint8_t o = 0; o < fw::Events; ++o) {
      if (!events[o]) {
        continue;
      }
      if (clockMode == Quantize) {
        if (pending[o] < events[o]) {
          pending[o] = events[o];
        }
      } else {
        startGate(o, events[o]);
      }
    }
  }
}

void updateShow() {
  uint8_t steps;
  uint8_t launches;
  bool reset;
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    reset = resetRequested;
    resetRequested = false;
    steps = pendingTicks;
    pendingTicks = 0;
    launches = launchRequests;
    launchRequests = 0;
  }
  if (reset) {
    if (settings.reset == Replay) {
      show.begin(replaySeed);  // the same show again
    } else if (settings.reset == FinaleOnReset) {
      show.finale();
    } else {
      show.clear();
    }
    lastTick = millis();
  }
  uint8_t events[fw::Events] = {};
  while (launches--) {
    if (show.rand8() % fw::Rates < settings.rate) {  // rate 10: every clock
      show.launch(events);
    }
  }
  if (clockMode == Step) {
    while (steps--) {
      show.tick(events);
    }
    lastTick = millis();
  } else {
    // Every 20 ms one step; after a long pause (a display retry) at most 4 to catch up.
    for (uint8_t n = 0; uint32_t(millis() - lastTick) >= tickMs; ++n) {
      if (n == 4) {
        lastTick = millis();
        break;
      }
      lastTick += tickMs;
      show.tick(events);
    }
  }
  play(events);
}

void setup() {
  paintFreeRam();
  SetupOled setupScreen(display);
  ms = moduleSetup(setupScreen);  // setup screen with the button held at power-on; first of all
  if (ms & MS_PANEL) {            // upside down: CLK and RST swap
    clockMask = _BV(PB3);
    resetMask = _BV(PB5);
  }
  encoderPosition = encoder.read() / 4;  // turns made on the setup screen do not count

  // Inputs: CLK and RST without pull-ups, the button with one. Outputs and LEDs low.
  DDRB &= ~(_BV(PB3) | _BV(PB4) | _BV(PB5));
  PORTB &= ~(_BV(PB3) | _BV(PB5));
  PORTB |= _BV(PB4);
  PORTB &= ~0x07;
  PORTC &= ~0x0F;
  PORTD &= ~(0xE0 | 0x03 | clockLedMask);
  DDRB |= 0x07;
  DDRC |= 0x0F;
  DDRD |= 0xE0 | 0x03 | clockLedMask;

  i2cGuardBegin();  // free a stuck display bus; every I2C call gives up after 25 ms
  Wire.begin();
  display.setTextColor(PageOled::White);
  display.setTextWrap(false);
  display.setFlip(ms & MS_PANEL);
  displayReady = display.begin();

  loadSettings();
  memset((void *)lowFor, 255, sizeof lowFor);
  applySettings();
  show.begin(uint16_t(chipRandomSeed()));
  lastTick = millis();
  fpsStart = lastTick;
  bootEnd = lastTick + bootMs;

  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    lastInputs = PINB & (clockMask | resetMask);
    PCIFR = _BV(PCIF0);
    PCMSK0 = clockMask | resetMask;
    PCICR |= _BV(PCIE0);
    // Timer2 interrupts every millisecond: gate ends and the clock LED.
    TCCR2A = _BV(WGM21);
    TCCR2B = _BV(CS22);
    OCR2A = F_CPU / 64 / 1000 - 1;
    TCNT2 = 0;
    TIFR2 = _BV(OCF2A);
    TIMSK2 = _BV(OCIE2A);
  }
}

void loop() {
  updateShow();
  updateEncoder();
  updateButton();
  updateDisplay();  // one page per pass, so the show and the controls never wait for a frame
  saveSettingsWhenQuiet();
}
