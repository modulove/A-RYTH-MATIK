// SPDX-FileCopyrightText: 2026 s0ca
// SPDX-License-Identifier: MIT

// Trigger Router for the A-RYTH-MATIK, by Mathias (s0ca):
// https://github.com/s0ca/A-RYTH-MATIK_CFW (Trigger Router).
// Beta for the Modulove beta page: one .hex for Arduino Nano and LGT8F328P boards
// (LGT8F_Compat.h), the module setup (ModuleSetup.h: encoder direction, upside-down panel),
// the display bus guard.

#include "LGT8F_Compat.h"  // first: chip detection, EEPROM, I2C guard
#include "ModuleSetup.h"

#include <Arduino.h>
#include <Encoder.h>
#include <Wire.h>
#include <avr/interrupt.h>
#include <util/atomic.h>

#include "PageOled.h"
#include "TriggerRouter.h"

#define FW_VERSION "beta b1"

constexpr uint8_t clockPin = 13;
constexpr uint8_t resetPin = 11;
constexpr uint8_t buttonPin = 12;
constexpr uint8_t clockLedPin = 4;
constexpr uint8_t outputPins[] = {5, 6, 7, 8, 9, 10};
constexpr uint8_t ledPins[] = {A0, A1, A2, 0, 1, A3};
constexpr uint8_t inputMask = _BV(PB5) | _BV(PB3);
// CLK and RST swap on an upside-down panel (module setup)
uint8_t clockMask = _BV(PB5);
uint8_t resetMask = _BV(PB3);
uint8_t ms = 0;  // module setup: MS_ENC, MS_PANEL (ModuleSetup.h)
constexpr uint16_t timerTicksPerUs = F_CPU / 8 / 1000000UL;
constexpr uint16_t pulseTicks = 3000 * timerTicksPerUs;
constexpr uint16_t retriggerTicks = 250 * timerTicksPerUs;
constexpr int16_t compareLeadTicks = 8 * timerTicksPerUs;
constexpr uint8_t maxQueuedHits = 8;
static_assert(timerTicksPerUs > 0 && pulseTicks < INT16_MAX, "Timer1 pulse timing must fit a signed timer delta");
constexpr uint8_t debounceMs = 6;
constexpr uint16_t holdMs = 600;
constexpr uint8_t refreshMs = 40;
constexpr uint8_t settingsRows = 5;
constexpr uint8_t allPages = 0xff;
constexpr uint8_t homeModePage = _BV(2);
constexpr uint8_t homeOutputPage = _BV(4);
constexpr uint8_t homeDetailsPage = _BV(5);
constexpr uint8_t settingsPromptPage = _BV(1);
constexpr uint8_t settingsFieldPages = 0x7c;  // Rows 2 through 6.
constexpr uint8_t switchRoutePage = _BV(3);

using Mode = TriggerRouter::Mode;

Encoder encoder(3, 2);
PageOled display;
TriggerRouter router;
volatile uint8_t dirtyPages = allPages;

enum class PulsePhase : uint8_t { Idle, High, Gap };

struct Pulse {
  PulsePhase phase = PulsePhase::Idle;
  uint8_t queued = 0;
  uint16_t highSince = 0;
  uint16_t deadline = 0;
};

// The timing ISRs own the pulse state. The UI accesses the router atomically.
uint8_t lastInputs = 0;
Pulse pulses[TriggerRouter::OutputCount];

enum class Screen : uint8_t { Home, ModeSettings };

struct Panel {
  volatile Screen screen = Screen::Home;  // Also read by the input ISR.
  bool editing = false;
  uint8_t field = 0;
};

Panel panel;
Panel framePanel;
TriggerRouter frameRouter;
bool displayReady = false;
uint8_t framePages = 0;
uint32_t lastDraw = 0;
long encoderPosition = 0;
bool rawPressed = false;
bool stablePressed = false;
uint32_t buttonChangedAt = 0;
uint32_t pressedAt = 0;

void writeOutput(uint8_t index, uint8_t level) {
  const uint8_t board = msOut(index, ms);  // OUT1-3 and OUT4-6 swap upside down
  digitalWrite(outputPins[board], level);
  digitalWrite(ledPins[board], level);
}

void pulseHigh(uint8_t index, Pulse& pulse) {
  writeOutput(index, HIGH);
  pulse.phase = PulsePhase::High;
  pulse.highSince = TCNT1;
  pulse.deadline = pulse.highSince + (pulse.queued ? retriggerTicks : pulseTicks);
}

void pulseLow(uint8_t index, Pulse& pulse) {
  writeOutput(index, LOW);
  pulse.phase = PulsePhase::Gap;
  pulse.deadline = TCNT1 + retriggerTicks;
}

// Timer1 runs freely. Every armed deadline is within half its 16-bit range.
void armPulseTimer() {
  const uint16_t now = TCNT1;
  int16_t earliest = INT16_MAX;
  for (const Pulse& pulse : pulses) {
    if (pulse.phase != PulsePhase::Idle) {
      const int16_t remaining = static_cast<int16_t>(pulse.deadline - now);
      if (remaining < earliest) {
        earliest = remaining;
      }
    }
  }
  if (earliest == INT16_MAX) {
    TIMSK1 &= ~_BV(OCIE1A);
    return;
  }
  const uint16_t target = now + (earliest > 0 ? earliest : 0);
  OCR1A = target;
  TIFR1 = _BV(OCF1A);
  // The target may have passed while scanning outputs or clearing the flag.
  if (static_cast<int16_t>(target - TCNT1) < compareLeadTicks) {
    OCR1A = TCNT1 + compareLeadTicks;
  }
  TIMSK1 |= _BV(OCIE1A);
}

void triggerOutput(uint8_t index) {
  Pulse& pulse = pulses[index];
  if (pulse.phase == PulsePhase::Idle) {
    pulseHigh(index, pulse);
  } else if (pulse.queued < maxQueuedHits) {
    ++pulse.queued;
    if (pulse.phase == PulsePhase::High && pulse.queued == 1) {
      if (uint16_t(TCNT1 - pulse.highSince) >= retriggerTicks) {
        pulseLow(index, pulse);
      } else {
        pulse.deadline = pulse.highSince + retriggerTicks;
      }
    }
  }
  armPulseTimer();
}

ISR(TIMER1_COMPA_vect) {
  for (uint8_t index = 0; index < TriggerRouter::OutputCount; ++index) {
    Pulse& pulse = pulses[index];
    if (pulse.phase == PulsePhase::Idle || static_cast<int16_t>(TCNT1 - pulse.deadline) < 0) {
      continue;
    }
    if (pulse.phase == PulsePhase::High) {
      pulseLow(index, pulse);
    } else if (pulse.queued) {
      --pulse.queued;
      pulseHigh(index, pulse);
    } else {
      pulse.phase = PulsePhase::Idle;
    }
  }
  armPulseTimer();
}

ISR(TIMER1_OVF_vect) {
  // Discard a stale Interval reference even if CLK is silent through a micros() wrap.
  if (router.mode == Mode::Interval) {
    router.expirePreviousClock(micros());
  }
}

ISR(PCINT0_vect) {
  const uint8_t inputs = PINB & inputMask;
  const uint8_t changed = inputs ^ lastInputs;
  const uint8_t rising = changed & inputs;
  lastInputs = inputs;

  if (changed & clockMask) {
    digitalWrite(clockLedPin, (inputs & clockMask) ? HIGH : LOW);
  }
  // Apply a coincident reset or switch before routing the CLK edge.
  if (rising & resetMask) {
    router.onReset();
  }
  if (rising & clockMask) {
    const uint8_t output = router.onClock(micros());
    if (output) {
      triggerOutput(output - 1);
    }
  }
  if (rising && panel.screen == Screen::Home) {
    dirtyPages |= homeOutputPage;
    if (router.mode == Mode::Interval) {
      dirtyPages |= homeDetailsPage;
    }
  } else if ((rising & resetMask) && panel.screen == Screen::ModeSettings && router.mode == Mode::Switch) {
    dirtyPages |= switchRoutePage;
  }
}

uint8_t fieldCount(const TriggerRouter& view) {
  switch (view.mode) {
    case Mode::Groups:   return TriggerRouter::OutputCount;
    case Mode::Steps:    return view.length + 1;
    case Mode::Interval: return TriggerRouter::OutputCount - 1;
    case Mode::Random:   return TriggerRouter::OutputCount + 1;
    default:             return 2;
  }
}

uint8_t firstSettingsField(uint8_t selectedField) {
  return selectedField < settingsRows ? 0 : selectedField - settingsRows + 1;
}

uint8_t selectedSettingsPage(uint8_t selectedField) {
  return _BV(selectedField - firstSettingsField(selectedField) + 2);
}

long wrapPosition(long position, uint8_t count) {
  const long remainder = position % count;
  return remainder < 0 ? remainder + count : remainder;
}

void editValue(long delta) {
  const uint8_t field = panel.field;
  switch (router.mode) {
    case Mode::Groups:
      router.setGroup(field, constrain(router.groups[field] + delta, 0L, TriggerRouter::MaxGroup));
      break;
    case Mode::Steps:
      if (field == 0) {
        router.setLength(constrain(router.length + delta, 1L, TriggerRouter::MaxSteps));
      } else {
        const uint8_t index = field - 1;
        router.steps[index] = constrain(router.steps[index] + delta, 0L, TriggerRouter::OutputCount);
      }
      break;
    case Mode::Interval: {
      const uint16_t increment = TriggerRouter::ThresholdIncrementMs;
      const uint16_t minValue = field == 0 ? TriggerRouter::MinThresholdMs
                                          : router.thresholdMs(field - 1) + increment;
      const uint16_t maxValue = field == TriggerRouter::OutputCount - 2 ? TriggerRouter::MaxThresholdMs
                                                                       : router.thresholdMs(field + 1) - increment;
      const uint16_t value = constrain(router.thresholdMs(field) + delta * increment, minValue, maxValue);
      router.setThresholdMs(field, value);
      break;
    }
    case Mode::Switch:
      if (field == 0) {
        router.setSwitchOutputs(constrain(router.switchOutputs + delta, 1L, TriggerRouter::OutputCount));
      } else {
        router.switchOutput = wrapPosition(router.switchOutput - 1 + delta, router.switchOutputs) + 1;
      }
      break;
    case Mode::Random:
      if (field == 0) {
        router.avoidRepeat = delta > 0;
      } else {
        const uint8_t index = field - 1;
        router.weights[index] = constrain(router.weights[index] + delta, 0L, TriggerRouter::MaxWeight);
      }
      break;
    default:
      break;
  }
}

void updateEncoder() {
  const long position = encoder.read() / 4;
  if (position == encoderPosition) {
    return;
  }
  // clockwise: up; the module setup can reverse it
  const long delta = (ms & MS_ENC) ? encoderPosition - position : position - encoderPosition;
  encoderPosition = position;
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    if (panel.screen == Screen::Home) {
      const long mode = static_cast<uint8_t>(router.mode) + delta;
      const Mode selected = static_cast<Mode>(wrapPosition(mode, static_cast<uint8_t>(Mode::Count)));
      if (selected != router.mode) {
        router.selectMode(selected);
        dirtyPages |= homeModePage | homeOutputPage | homeDetailsPage;
      }
    } else if (panel.editing) {
      editValue(delta);
      if (panel.field == 0 && router.mode == Mode::Steps) {
        // Length changes can reveal or hide rows.
        dirtyPages |= settingsFieldPages;
      } else {
        dirtyPages |= selectedSettingsPage(panel.field);
        if (panel.field == 0 && router.mode == Mode::Switch) {
          dirtyPages |= switchRoutePage;
        }
      }
    } else {
      const uint8_t previousField = panel.field;
      panel.field = constrain(panel.field + delta, 0L, fieldCount(router) - 1);
      if (panel.field != previousField) {
        if (firstSettingsField(previousField) != firstSettingsField(panel.field)) {
          dirtyPages |= settingsFieldPages;
        } else {
          dirtyPages |= selectedSettingsPage(previousField) | selectedSettingsPage(panel.field);
        }
      }
    }
  }
}

void updateButton(uint32_t now) {
  const bool pressed = digitalRead(buttonPin) == LOW;
  if (pressed != rawPressed) {
    rawPressed = pressed;
    buttonChangedAt = now;
  }
  if (rawPressed == stablePressed || now - buttonChangedAt < debounceMs) {
    return;
  }
  stablePressed = rawPressed;
  if (stablePressed) {
    pressedAt = buttonChangedAt;
    return;
  }

  const bool held = buttonChangedAt - pressedAt >= holdMs;
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    if (held) {
      if (panel.screen == Screen::ModeSettings) {
        panel.screen = Screen::Home;
        panel.editing = false;
        dirtyPages = allPages;
      }
    } else if (panel.screen == Screen::ModeSettings) {
      panel.editing = !panel.editing;
      dirtyPages |= settingsPromptPage | selectedSettingsPage(panel.field);
    } else {
      panel.screen = Screen::ModeSettings;
      panel.field = 0;
      dirtyPages = allPages;
    }
  }
}

const __FlashStringHelper* modeName(Mode mode) {
  switch (mode) {
    case Mode::Groups:   return F("GROUPS");
    case Mode::Steps:    return F("STEPS");
    case Mode::Interval: return F("INTERVAL");
    case Mode::Random:   return F("RANDOM");
    default:             return F("SWITCH");
  }
}

void printOutput(uint8_t output) {
  if (output) {
    display.print(output);
  } else {
    display.print('-');
  }
}

void drawHome(uint8_t row) {
  switch (row) {
    case 0:
      display.print(F("TRIGGER ROUTER"));
      break;
    case 2:
      display.print(F("< "));
      display.print(modeName(frameRouter.mode));
      display.print(F(" >"));
      break;
    case 4:
      display.print(F("Last: "));
      printOutput(frameRouter.hasPlayed ? frameRouter.lastOutput : 0);
      if (frameRouter.mode != Mode::Interval && frameRouter.mode != Mode::Random) {
        display.print(F("   Next: "));
        printOutput(frameRouter.nextOutput());
      }
      break;
    case 5:
      if (frameRouter.mode == Mode::Interval) {
        display.print(F("Gap: "));
        if (frameRouter.hasInterval) {
          display.print(frameRouter.lastIntervalMs());
          display.print(F(" ms"));
        } else {
          display.print('-');
        }
      } else if (frameRouter.mode == Mode::Switch) {
        display.print(F("RST: next output"));
      } else if (frameRouter.mode == Mode::Random) {
        display.print(F("RST: clear last"));
      } else {
        display.print(F("RST: restart"));
      }
      break;
    case 6:
      display.print(F("Turn: mode"));
      break;
    case 7:
      display.print(F("Click: settings"));
      break;
    default:
      break;
  }
}

void drawField(uint8_t field) {
  const bool selected = field == framePanel.field;
  display.print(selected ? (framePanel.editing ? '*' : '>') : ' ');
  switch (frameRouter.mode) {
    case Mode::Groups:
      display.print(F("OUT "));
      display.print(field + 1);
      display.print(F(" hits: "));
      display.print(frameRouter.groups[field]);
      break;
    case Mode::Steps:
      if (field == 0) {
        display.print(F("Length: "));
        display.print(frameRouter.length);
      } else {
        display.print(F("Step "));
        display.print(field);
        display.print(F(": "));
        if (frameRouter.steps[field - 1]) {
          display.print(F("OUT "));
        }
        printOutput(frameRouter.steps[field - 1]);
      }
      break;
    case Mode::Interval:
      display.print(F("OUT "));
      display.print(field + 1);
      display.print(F(" below "));
      display.print(frameRouter.thresholdMs(field));
      display.print(F("ms"));
      break;
    case Mode::Switch:
      display.print(field == 0 ? F("Outputs: ") : F("Route: OUT "));
      display.print(field == 0 ? frameRouter.switchOutputs : frameRouter.switchOutput);
      break;
    case Mode::Random:
      if (field == 0) {
        display.print(frameRouter.avoidRepeat ? F("No repeat: ON") : F("No repeat: OFF"));
      } else {
        display.print(F("OUT "));
        display.print(field);
        display.print(F(" weight: "));
        display.print(frameRouter.weights[field - 1]);
      }
      break;
    default:
      break;
  }
}

void drawSettings(uint8_t row) {
  if (row == 0) {
    display.print(modeName(frameRouter.mode));
    display.print(F(" SETTINGS"));
  } else if (row == 1) {
    display.print(framePanel.editing ? F("Click: done") : F("Click: edit"));
  } else if (row == 7) {
    display.print(F("Hold: home"));
  } else {
    const uint8_t firstField = firstSettingsField(framePanel.field);
    const uint8_t field = firstField + row - 2;
    if (field < fieldCount(frameRouter)) {
      drawField(field);
    }
  }
}

void updateDisplay(uint32_t now) {
  if (!displayReady) {
    if (now - lastDraw < 500) {
      return;
    }
    lastDraw = now;
    i2cGuardBegin();  // free the bus if a display brown-out left it stuck, then start again
    Wire.begin();
    displayReady = display.begin();
    if (!displayReady) {
      return;
    }
  }

  const auto boot = display.updateBootScreen(F("TRIGGER ROUTER"), F(FW_VERSION), chipName());
  if (boot != PageOled::BootScreen::Complete) {
    if (boot == PageOled::BootScreen::Failed) {
      displayReady = false;
      lastDraw = now;
    }
    return;
  }

  if (!framePages) {
    if (!dirtyPages || now - lastDraw < refreshMs) {
      return;
    }
    lastDraw = now;
    framePanel = panel;
    ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
      frameRouter = router;
      framePages = dirtyPages;
      dirtyPages = 0;
    }
  }

  uint8_t displayPage = 0;
  while (!(framePages & _BV(displayPage))) {
    ++displayPage;
  }
  display.startPage(displayPage);
  display.setCursor(0, displayPage * 8);
  switch (framePanel.screen) {
    case Screen::Home: drawHome(displayPage); break;
    case Screen::ModeSettings: drawSettings(displayPage); break;
  }
  if (display.sendPage()) {
    framePages &= ~_BV(displayPage);
  } else {
    framePages = 0;
    displayReady = false;
    dirtyPages = allPages;
    lastDraw = now;
  }
}

void setup() {
  // Module setup first: with the button held at power-on its screen opens before anything else.
  SetupOled setupScreen(display);
  ms = moduleSetup(setupScreen);
  if (ms & MS_PANEL) {
    clockMask = _BV(PB3);
    resetMask = _BV(PB5);
  }
  encoderPosition = encoder.read() / 4;  // turns made on the setup screen do not count

  pinMode(clockPin, INPUT);
  pinMode(resetPin, INPUT);
  pinMode(buttonPin, INPUT_PULLUP);
  pinMode(clockLedPin, OUTPUT);
  for (uint8_t i = 0; i < TriggerRouter::OutputCount; ++i) {
    pinMode(outputPins[i], OUTPUT);
    pinMode(ledPins[i], OUTPUT);
    writeOutput(i, LOW);
  }

  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    lastInputs = PINB & inputMask;
    digitalWrite(clockLedPin, (lastInputs & clockMask) ? HIGH : LOW);
    PCIFR = _BV(PCIF0);
    PCMSK0 = inputMask;
    PCICR |= _BV(PCIE0);

    TCCR1A = 0;
    TCCR1B = 0;
    TCNT1 = 0;
    TIFR1 = _BV(OCF1A) | _BV(TOV1);
    TIMSK1 = _BV(TOIE1);
    TCCR1B = _BV(CS11);
  }

  i2cGuardBegin();  // free a stuck display bus; every I2C call gives up after 25 ms
  Wire.begin();
  display.setTextColor(PageOled::White);
  display.setTextSize(1);  // the setup screen may have left it larger
  display.setTextWrap(false);
  display.setFlip(ms & MS_PANEL);
  displayReady = display.begin();
}

void loop() {
  const uint32_t now = millis();
  updateButton(now);
  updateEncoder();
  updateDisplay(now);
}
