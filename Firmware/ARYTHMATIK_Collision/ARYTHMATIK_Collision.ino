#include <Arduino.h>
#include <Adafruit_GFX.h>
#include <Encoder.h>
#include <Wire.h>
#include <avr/interrupt.h>
#include <util/atomic.h>

#include "Collision.h"

using namespace Collision;

constexpr uint8_t inputMask = _BV(PB5) | _BV(PB3);
constexpr uint8_t outputPins[] = {5, 6, 7, 8, 9, 10};
constexpr uint8_t ledPins[] = {A0, A1, A2, 0, 1, A3};
constexpr uint8_t outputCount = sizeof outputPins;
constexpr uint8_t buttonPin = 12;
constexpr uint8_t oledAddress = 0x3c;
constexpr uint8_t defaultWindow = 20;
constexpr uint8_t minWindow = 2;
constexpr uint8_t maxWindow = 50;
static_assert(F_CPU == 16000000UL, "Collision requires a 16 MHz Nano");

Encoder encoder(3, 2);
volatile uint8_t windowMs = defaultWindow;
volatile uint16_t timerHigh = 0;
uint8_t lastInputs = 0;
uint32_t lastFront = 0;
FrontQueue fronts;
Events events;
Recovery recovery;
Pulse pulses[outputCount];
uint16_t skippedSix = 0;
uint16_t skippedOthers = 0;
uint8_t displayHits = 0;

uint32_t timerNow() {
  uint16_t high = timerHigh;
  uint16_t low = TCNT1;
  if (TIFR1 & _BV(TOV1)) {
    ++high;
    low = TCNT1;
  }
  return (uint32_t(high) << 16) | low;
}

void armTimer(uint32_t target) {
  const uint32_t now = timerNow();
  if (before(target, now + 3)) {
    target = now + 3;
  }
  OCR1A = uint16_t(target);
  TIFR1 = _BV(OCF1A);
  if (static_cast<int16_t>(OCR1A - TCNT1) <= 0) {
    OCR1A = TCNT1 + 3;
  }
  TIMSK1 |= _BV(OCIE1A);
}

void wakeTimer(uint32_t now) {
  if (!(TIMSK1 & _BV(OCIE1A)) || static_cast<int16_t>(OCR1A - uint16_t(now)) > 3) {
    armTimer(now + 3);
  }
}

void overflow() {
  fronts.clear();
  events.clear();
  recovery.start(lastFront, windowMs);
}

void captureInputs() {
  const uint8_t inputs = PINB & inputMask;
  const uint8_t rising = inputs & ~lastInputs;
  const uint32_t tick = rising ? timerNow() : 0;
  if ((inputs ^ lastInputs) & _BV(PB5)) {
    if (inputs & _BV(PB5)) {
      PORTD |= _BV(PD4);
    } else {
      PORTD &= ~_BV(PD4);
    }
  }
  lastInputs = inputs;
  if (!rising) {
    return;
  }
  lastFront = tick;
  if (!recovery.resume(tick)) {
    recovery.last = tick;
    return;
  }
  const uint8_t mask = (rising & _BV(PB5) ? clk : 0) | (rising & _BV(PB3) ? rst : 0);
  if (!fronts.push({tick, mask, windowMs})) {
    overflow();
  }
}

ISR(TIMER1_OVF_vect) {
  ++timerHigh;
}

ISR(PCINT0_vect) {
  captureInputs();
  if (fronts.size || recovery.active) {
    wakeTimer(timerNow());
  }
}

void writeJack(uint8_t index, uint8_t level) {
  digitalWrite(outputPins[index], level);
  digitalWrite(ledPins[index], level);
}

void servicePulseEnds(uint32_t now) {
  for (uint8_t index = 0; index < outputCount; ++index) {
    Pulse& pulse = pulses[index];
    if (pulse.state == PulseState::High && !before(now, pulse.deadline)) {
      digitalWrite(outputPins[index], LOW);
      pulse.deadline = timerNow() + lowTicks + 1;
      pulse.state = PulseState::Gap;
      digitalWrite(ledPins[index], LOW);
    }
  }
}

uint32_t serviceEvent(Event& event, uint32_t now) {
  const uint32_t due = event.due();
  uint32_t next = now + 0x7fff;
  if (!event.outputs) {
    event.outputs = Events::isolated(event.input);
  }
  uint8_t startMask = 0;
  for (uint8_t index = 0; index < outputCount; ++index) {
    const uint8_t bit = _BV(index);
    if (!(event.outputs & bit)) {
      continue;
    }
    Pulse& pulse = pulses[index];
    if (pulse.skips(due)) {
      increment(index == 5 ? skippedSix : skippedOthers);
    } else if (pulse.state == PulseState::High ||
               (pulse.state == PulseState::Gap && before(now, pulse.deadline))) {
      if (before(pulse.deadline, next)) {
        next = pulse.deadline;
      }
      continue;
    } else {
      pulse.nominalStart = due;
      pulse.state = PulseState::High;
      startMask |= bit;
    }
    event.outputs &= ~bit;
  }
  if (startMask) {
    PORTD |= (startMask & 0x07) << 5;
    PORTB |= startMask >> 3;
    const uint32_t fallAt = timerNow() + highTicks + 1;
    displayHits |= startMask;
    for (uint8_t index = 0; index < outputCount; ++index) {
      if (startMask & _BV(index)) {
        pulses[index].deadline = fallAt;
        digitalWrite(ledPins[index], HIGH);
      }
    }
  }
  return next;
}

ISR(TIMER1_COMPA_vect) {
  const uint32_t watermark = timerNow();
  captureInputs();
  servicePulseEnds(watermark);
  if (fronts.size && !events.accept(fronts.pop())) {
    overflow();
  }
  recovery.resume(watermark);

  bool armed = false;
  uint32_t target = watermark + 0x7fff;
  if (fronts.size) {
    target = watermark;
    armed = true;
  } else if (events.size) {
    const uint8_t index = events.earliest();
    Event& event = events.entries[index];
    target = event.due() + 1;
    if (!before(watermark, target)) {
      target = serviceEvent(event, watermark);
      if (!event.outputs) {
        events.remove(index);
        target = watermark;
      }
    }
    armed = true;
  }
  if (recovery.active) {
    const uint32_t quietUntil = recovery.last + recovery.quietTicks;
    if (before(quietUntil, target)) {
      target = quietUntil;
    }
    armed = true;
  }
  for (Pulse& pulse : pulses) {
    if (pulse.state == PulseState::Gap && !events.size && !fronts.size &&
        !before(watermark, pulse.deadline)) {
      pulse.state = PulseState::Idle;
    }
    if (pulse.state == PulseState::High ||
        (pulse.state == PulseState::Gap && before(watermark, pulse.deadline))) {
      if (before(pulse.deadline, target)) {
        target = pulse.deadline;
      }
      armed = true;
    }
  }
  if (armed) {
    armTimer(target);
  } else {
    TIMSK1 &= ~_BV(OCIE1A);
  }
}

class CollisionDisplay : public Adafruit_GFX {
 public:
  CollisionDisplay() : Adafruit_GFX(128, 64) {}

  bool begin() {
    Wire.begin();
    Wire.setClock(400000);
    Wire.setWireTimeout(2500, true);
    static const uint8_t init[] = {
      0xae, 0xd5, 0x80, 0xa8, 63, 0xd3, 0, 0x40, 0x8d, 0x14, 0x20, 0,
      0xa1, 0xc8, 0xda, 0x12, 0x81, 0xcf, 0xd9, 0xf1, 0xdb, 0x40, 0xa4, 0xa6, 0xaf
    };
    return send(0, init, sizeof init);
  }

  void update(bool diagnostics) {
    if (!remaining) {
      if (!page) {
        const uint32_t now = millis();
        if (booting && bootDrawn) {
          if (now - lastFrame < 1400) {
            return;
          }
          booting = false;
        } else if (!booting && now - lastFrame < 80) {
          return;
        }
        lastFrame = now;
        showDiagnostics = diagnostics;
        shownWindow = windowMs;
        ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
          overflowCount = recovery.count;
          sixCount = skippedSix;
          otherCount = skippedOthers;
          peak = fronts.peak;
          recovering = recovery.active;
          hits = displayHits;
          displayHits = 0;
        }
      }
      drawPage();
      const uint8_t address[] = {0x21, 0, 127, 0x22, page, page};
      ready = send(0, address, sizeof address);
      remaining = sizeof pixels;
      return;
    }
    constexpr uint8_t block = 16;
    ready = send(0x40, pixels + sizeof pixels - remaining, block);
    remaining -= block;
    if (!remaining) {
      page = (page + 1) & 7;
      if (!page && booting) {
        bootDrawn = true;
        lastFrame = millis();
      }
    }
  }

  void drawPixel(int16_t x, int16_t y, uint16_t color) override {
    if (x >= 0 && x < 128 && y >= page * 8 && y < page * 8 + 8) {
      const uint8_t bit = _BV(y & 7);
      if (color) {
        pixels[x] |= bit;
      } else {
        pixels[x] &= ~bit;
      }
    }
  }

  bool ready = false;

 private:
  uint8_t pixels[128] = {};
  uint8_t page = 0;
  uint8_t remaining = 0;
  uint8_t peak = 0;
  uint8_t hits = 0;
  uint8_t shownWindow = defaultWindow;
  uint16_t overflowCount = 0;
  uint16_t sixCount = 0;
  uint16_t otherCount = 0;
  uint32_t lastFrame = 0;
  bool recovering = false;
  bool booting = true;
  bool bootDrawn = false;
  bool showDiagnostics = false;

  static bool send(uint8_t control, const uint8_t* data, uint8_t count) {
    Wire.beginTransmission(oledAddress);
    Wire.write(control);
    Wire.write(data, count);
    return Wire.endTransmission() == 0;
  }

  void drawPage() {
    memset(pixels, 0, sizeof pixels);
    if (booting) {
      drawBoot();
    } else if (showDiagnostics) {
      drawDiagnostics();
    } else {
      drawHome();
    }
  }

  bool covers(uint8_t first, uint8_t last) const {
    return first < page * 8 + 8 && last >= page * 8;
  }

  void textAt(uint8_t x, uint8_t y, const __FlashStringHelper* label,
              uint8_t size = 1, uint8_t color = 1) {
    setTextSize(size);
    setTextColor(color);
    setCursor(x, y);
    print(label);
  }

  void numberAt(uint8_t x, uint8_t y, uint16_t value, uint8_t size = 1) {
    setTextSize(size);
    setTextColor(1);
    setCursor(x, y);
    print(value);
  }

  void drawBoot() {
    if (covers(3, 10)) {
      drawFastHLine(3, 3, 13, 1);
      drawFastVLine(3, 3, 8, 1);
      drawFastHLine(112, 3, 13, 1);
      drawFastVLine(124, 3, 8, 1);
    }
    if (covers(8, 28)) {
      drawFastHLine(17, 26, 22, 1);
      drawLine(38, 26, 63, 11, 1);
      drawLine(64, 11, 89, 26, 1);
      drawFastHLine(89, 26, 22, 1);
      fillCircle(63, 11, 3, 1);
    }
    if (covers(34, 49)) {
      textAt(10, 34, F("COLLISION"), 2);
    }
    if (covers(54, 61)) {
      drawFastHLine(17, 57, 25, 1);
      textAt(52, 54, F("s0ca"));
      drawFastHLine(86, 57, 25, 1);
    }
  }

  void drawHeader(const __FlashStringHelper* title) {
    if (covers(3, 13)) {
      textAt(4, 3, title);
      fillRoundRect(85, 1, 39, 11, 2, 1);
      textAt(93, 3, recovering ? F("WAIT") : (overflowCount ? F("OVF") : F("LIVE")), 1, 0);
      drawFastHLine(4, 13, 120, 1);
    }
  }

  void drawHome() {
    drawHeader(F("COLLISION"));
    if (covers(18, 41)) {
      numberAt(5, 18, shownWindow, 3);
      textAt(shownWindow < 10 ? 25 : 43, 32, F("ms"));
      textAt(70, 19, F("FENETRE"));
      drawRect(70, 31, 54, 7, 1);
      const uint8_t width = 1 + (shownWindow - minWindow) * 51 / (maxWindow - minWindow);
      fillRect(71, 33, width, 3, 1);
    }
    if (covers(46, 61)) {
      for (uint8_t index = 0; index < outputCount; ++index) {
        const uint8_t x = 4 + 20 * index;
        const bool active = hits & _BV(index);
        if (active) {
          fillRoundRect(x, 46, 19, 16, 3, 1);
        } else {
          drawRoundRect(x, 46, 19, 16, 3, 1);
        }
        setTextColor(!active);
        setTextSize(1);
        setCursor(x + 7, 51);
        print(index + 1);
      }
    }
  }

  void drawDiagnostics() {
    drawHeader(F("DIAGNOSTIC"));
    if (covers(17, 24)) {
      textAt(4, 17, F("OVF"));
      numberAt(94, 17, overflowCount);
    }
    if (covers(28, 35)) {
      textAt(4, 28, F("6 SKIP"));
      numberAt(94, 28, sixCount);
    }
    if (covers(39, 46)) {
      textAt(4, 39, F("1-5 SKIP"));
      numberAt(94, 39, otherCount);
    }
    if (covers(50, 57)) {
      textAt(4, 50, F("FILE MAX"));
      numberAt(94, 50, peak);
    }
  }
};

CollisionDisplay display;
long encoderPosition = 0;
bool diagnostics = false;
bool lastButton = HIGH;
bool stableButton = HIGH;
uint32_t buttonChangedAt = 0;

void setup() {
  pinMode(13, INPUT);
  pinMode(11, INPUT);
  pinMode(4, OUTPUT);
  pinMode(buttonPin, INPUT_PULLUP);
  for (uint8_t index = 0; index < outputCount; ++index) {
    pinMode(outputPins[index], OUTPUT);
    pinMode(ledPins[index], OUTPUT);
    writeJack(index, LOW);
  }
  encoderPosition = encoder.read();
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    TCCR1A = 0;
    TCCR1B = 0;
    TCNT1 = 0;
    TIFR1 = _BV(TOV1) | _BV(OCF1A);
    TIMSK1 = _BV(TOIE1);
    TCCR1B = _BV(CS11) | _BV(CS10);
    lastInputs = PINB & inputMask;
    PCMSK0 = inputMask;
    PCIFR = _BV(PCIF0);
    PCICR |= _BV(PCIE0);
  }
  display.ready = display.begin();
}

void loop() {
  const long position = encoder.read();
  const long steps = (position - encoderPosition) / 4;
  if (steps) {
    encoderPosition += steps * 4;
    const long requested = windowMs + steps;
    windowMs = constrain(requested, minWindow, maxWindow);
  }
  const bool button = digitalRead(buttonPin);
  const uint32_t now = millis();
  if (button != lastButton) {
    lastButton = button;
    buttonChangedAt = now;
  } else if (button != stableButton && now - buttonChangedAt >= 20) {
    stableButton = button;
    if (stableButton == LOW) {
      diagnostics = !diagnostics;
    }
  }
  if (display.ready) {
    display.update(diagnostics);
  }
}
