// SPDX-FileCopyrightText: 2026 s0ca
// SPDX-License-Identifier: MIT

// Patch Responder for the A-RYTH-MATIK, by Mathias (s0ca):
// https://github.com/s0ca/A-RYTH-MATIK_CFW (Patch Responder V1).
// Beta for the Modulove beta page: one .hex for Arduino Nano and LGT8F328P boards
// (LGT8F_Compat.h), the module setup (ModuleSetup.h: upside-down panel), the display bus guard.

#include "LGT8F_Compat.h"  // first: chip detection, EEPROM, I2C guard
#include "ModuleSetup.h"

#include <Adafruit_SSD1306.h>
#include <Arduino.h>
#include <Wire.h>
#include <avr/interrupt.h>
#include <util/atomic.h>

#include "PatchResponder.h"

#define FW_VERSION "beta b1"

constexpr uint8_t clockPin = 13;
constexpr uint8_t returnPin = 11;
constexpr uint8_t buttonPin = 12;
constexpr uint8_t clockLedPin = 4;
constexpr uint8_t outputPins[] = {5, 6, 7, 8, 9, 10};
constexpr uint8_t ledPins[] = {A0, A1, A2, 0, 1, A3};
constexpr uint8_t inputMask = _BV(PB5) | _BV(PB3);
// CLK and RST swap on an upside-down panel (module setup)
uint8_t clockMask = _BV(PB5);
uint8_t returnMask = _BV(PB3);
uint8_t ms = 0;  // module setup: MS_PANEL (ModuleSetup.h)
constexpr uint16_t serviceTicks = F_CPU / 8 / 4000;
constexpr uint8_t oledAddress = 0x3c;
constexpr uint8_t debounceMs = 20;
constexpr uint8_t refreshMs = 40;
constexpr uint16_t bootHoldMs = 2000;

PatchResponder responder;
Adafruit_SSD1306 display(128, 64, &Wire, -1);
uint8_t lastInputs = 0;
uint8_t drivenOutputs = 0;
bool displayReady = false;
bool bootScreenActive = false;
uint32_t bootShownAt = 0;
bool rawPressed = false;
bool stablePressed = false;
uint32_t buttonChangedAt = 0;
uint32_t lastDraw = 0;
PatchResponder::State drawnState = PatchResponder::State::Idle;
uint8_t drawnStep = 0xff;

void driveOutputs() {
  const uint8_t desired = responder.outputs();
  const uint8_t changed = desired ^ drivenOutputs;
  if (!changed) {
    return;
  }
  for (uint8_t index = 0; index < sizeof(outputPins); ++index) {
    const uint8_t mask = _BV(index);
    if (changed & mask) {
      const uint8_t level = (desired & mask) ? HIGH : LOW;
      const uint8_t board = msOut(index, ms);  // OUT1-3 and OUT4-6 swap upside down
      digitalWrite(outputPins[board], level);
      digitalWrite(ledPins[board], level);
    }
  }
  drivenOutputs = desired;
}

ISR(PCINT0_vect) {
  const uint8_t inputs = PINB & inputMask;
  const uint8_t changed = inputs ^ lastInputs;
  const uint8_t rising = changed & inputs;
  lastInputs = inputs;

  if (changed & clockMask) {
    digitalWrite(clockLedPin, (inputs & clockMask) ? HIGH : LOW);
  }
  if (rising) {
    const uint32_t now = micros();
    if (rising & returnMask) {
      responder.onReturn(now);
    }
    if (rising & clockMask) {
      responder.onClock(now, inputs & returnMask);
    }
    driveOutputs();
  }
}

ISR(TIMER1_COMPA_vect) {
  if (responder.state() == PatchResponder::State::Idle && !drivenOutputs) {
    return;
  }
  responder.update(micros(), PINB & returnMask);
  driveOutputs();
}

void updateButton(uint32_t now) {
  const bool pressed = digitalRead(buttonPin) == LOW;
  if (pressed != rawPressed) {
    rawPressed = pressed;
    buttonChangedAt = now;
  }
  if (stablePressed != rawPressed && now - buttonChangedAt >= debounceMs) {
    stablePressed = rawPressed;
    if (stablePressed) {
      ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
        responder.acknowledge(PINB & returnMask);
      }
    }
  }
}

void showBootScreen() {
  display.clearDisplay();
  display.setCursor(19, 24);
  display.print(F("PATCH RESPONDER"));
  for (uint8_t step = 0; step < 6; ++step) {
    const uint8_t x = 38 + 9 * step;
    if (0b101001 & (1 << step)) {
      display.fillRect(x, 40, 7, 7, SSD1306_WHITE);
    } else {
      display.drawRect(x, 40, 7, 7, SSD1306_WHITE);
    }
  }
  display.setCursor(102, 56);
  display.print(F("s0ca"));
  display.setCursor(0, 56);
  display.print(F(FW_VERSION));
  const __FlashStringHelper* chip = chipName();
  display.setCursor((display.width() - strlen_P(reinterpret_cast<PGM_P>(chip)) * 6) / 2, 4);
  display.print(chip);
  i2cGuardShow(display);
  bootShownAt = millis();
  bootScreenActive = true;
}

void drawCentered(const __FlashStringHelper* label, uint8_t top, uint8_t size) {
  const uint8_t width = strlen_P(reinterpret_cast<PGM_P>(label)) * 6 * size;
  display.setTextSize(size);
  display.setCursor((display.width() - width) / 2, top);
  display.print(label);
}

void drawProgress(uint8_t current, uint8_t completed) {
  constexpr uint8_t markerSize = 8;
  constexpr uint8_t markerGap = 9;
  constexpr uint8_t rowWidth = PatchResponder::stepCount * (markerSize + markerGap) - markerGap;
  const uint8_t left = (display.width() - rowWidth) / 2;
  for (uint8_t marker = 1; marker <= PatchResponder::stepCount; ++marker) {
    const uint8_t x = left + (marker - 1) * (markerSize + markerGap);
    if (marker <= completed) {
      display.fillRect(x, 42, markerSize, markerSize, SSD1306_WHITE);
    } else {
      display.drawRect(x, 42, markerSize, markerSize, SSD1306_WHITE);
      if (marker == current) {
        display.drawRect(x + 1, 43, markerSize - 2, markerSize - 2, SSD1306_WHITE);
      }
    }
  }
}

void drawRunScreen(PatchResponder::State state, uint8_t step) {
  using State = PatchResponder::State;
  if (state == State::Idle) {
    drawCentered(F("READY"), 11, 3);
    drawProgress(0, 0);
    drawCentered(F("Send CLK"), 56, 1);
    return;
  }

  display.setTextSize(4);
  display.setCursor((display.width() - 3 * 6 * 4) / 2, 4);
  display.print(step);
  display.print('/');
  display.print(PatchResponder::stepCount);
  drawProgress(step, state == State::Guard ? step : step - 1);
  drawCentered(state == State::WaitReturn ? F("Waiting for RST") : F("Waiting for RST low"), 56, 1);
}

void drawFaultScreen(PatchResponder::State state, uint8_t step) {
  using State = PatchResponder::State;
  drawCentered(state == State::Missing ? F("NO RETURN") : F("RST HIGH"), 12, 2);
  display.setTextSize(1);
  display.setCursor((display.width() - 6 * 6) / 2, 34);
  display.print(F("Step "));
  display.print(step);
  drawCentered(state == State::Recover ? F("Waiting for RST low") : F("Press to rearm"), 53, 1);
}

void updateDisplay(uint32_t now) {
  using State = PatchResponder::State;
  if (!displayReady || now - lastDraw < refreshMs) {
    return;
  }
  if (bootScreenActive) {
    if (now - bootShownAt < bootHoldMs) {
      return;
    }
    bootScreenActive = false;
  }

  State state;
  uint8_t step;
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    state = responder.state();
    step = responder.step();
  }
  if (state == drawnState && step == drawnStep) {
    return;
  }
  lastDraw = now;
  drawnState = state;
  drawnStep = step;

  display.clearDisplay();
  if (state == State::Missing || state == State::HeldHigh || state == State::Recover) {
    drawFaultScreen(state, step);
  } else {
    drawRunScreen(state, step);
  }
  if (!i2cGuardShow(display)) {
    drawnStep = 0xff;  // not shown (display bus fault): draw again
  }
}

void setup() {
  // Module setup first: with the button held at power-on its screen opens before anything else.
  ms = moduleSetup(display);
  if (ms & MS_PANEL) {
    clockMask = _BV(PB3);
    returnMask = _BV(PB5);
  }

  pinMode(clockPin, INPUT);
  pinMode(returnPin, INPUT);
  pinMode(buttonPin, INPUT_PULLUP);
  pinMode(clockLedPin, OUTPUT);
  for (uint8_t index = 0; index < sizeof(outputPins); ++index) {
    digitalWrite(outputPins[index], LOW);
    digitalWrite(ledPins[index], LOW);
    pinMode(outputPins[index], OUTPUT);
    pinMode(ledPins[index], OUTPUT);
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
    OCR1A = serviceTicks - 1;
    TIFR1 = _BV(OCF1A);
    TIMSK1 = _BV(OCIE1A);
    TCCR1B = _BV(WGM12) | _BV(CS11);
  }

  i2cGuardBegin();  // free a stuck display bus; every I2C call gives up after 25 ms
  Wire.begin();
  Wire.beginTransmission(oledAddress);
  displayReady = Wire.endTransmission() == 0 &&
                 display.begin(SSD1306_SWITCHCAPVCC, oledAddress, false, false);
  if (displayReady) {
    display.setRotation(ms & MS_PANEL ? 2 : 0);
    display.setTextColor(SSD1306_WHITE);
    display.setTextWrap(false);
    showBootScreen();
  }
}

void loop() {
  const uint32_t now = millis();
  updateButton(now);
  updateDisplay(now);
}
