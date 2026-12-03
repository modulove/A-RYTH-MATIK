// EncoderLite.h - EncoderButton::update() without what a firmware does not use.
//
// libEncoderButton's update() is about 1.7 KB: it checks twelve optional callbacks, and its
// floor() pulls in the float library (about 330 bytes) for what is an integer division. Here is
// the same state machine as a template: ebUpdate<H>(eb) does exactly what eb.update() does, with
//   - the callbacks of the firmware called directly (H::name(eb); the ones it does not set stay
//     empty and cost nothing), and
//   - the position read as integer division (floor() of an integer quotient is that quotient).
// The firmware still creates the EncoderButton (hw.eb): pins, interrupts, debouncer and all the
// settings (setDebounceInterval(), setMultiClickInterval(), ...) are the library's own; only
// update() is replaced. The state lives in the library's EncoderButton and Bounce objects (their
// private members are made reachable for this header only), so it costs no RAM.
//
// Checked on the PC: this and the library's update() ran on the same random button and encoder
// input (bounce, clicks, long presses, turns with the button up and down, idle times, millis()
// wrapping) and called the same handlers, in the same order, at the same time, with the same
// internal state afterwards (5 handler sets, 5 million callbacks).
//
// Use: struct Handlers : EbNone { static void encoder(EncoderButton &eb) { ... } };
//      ... in loop(): ebUpdate<Handlers>(hw.eb);
// Not supported (the firmware must not use them): setLongPressHandler(f, true) (repeat),
// enable(false), a position divider other than the default 4.
#pragma once
#define private public
#define protected public
#include <EncoderButton.h>
#undef private
#undef protected

// Handlers a firmware does not define: empty. A firmware sets hasIdle, hasDouble and hasTriple to
// true together with an idle(), doubleClick() or tripleClick() handler: without a double click
// handler the library calls click() for two clicks, and so on for three.
struct EbNone {
  static const bool hasIdle = false;
  static const bool hasDouble = false;
  static const bool hasTriple = false;
  static void changed(EncoderButton &) {}
  static void pressed(EncoderButton &) {}
  static void released(EncoderButton &) {}
  static void click(EncoderButton &) {}
  static void longClick(EncoderButton &) {}
  static void doubleClick(EncoderButton &) {}
  static void tripleClick(EncoderButton &) {}
  static void longPress(EncoderButton &) {}
  static void encoder(EncoderButton &) {}
  static void encoderPressed(EncoderButton &) {}
  static void encoderReleased(EncoderButton &) {}
  static void idle(EncoderButton &) {}
};

// The button level (1 = released): the library reads the pin with digitalRead(); the switch is D12
// = PB4 on the A-RYTH-MATIK.
#ifndef EB_BUTTON_LEVEL
#define EB_BUTTON_LEVEL(b) ((PINB >> 4) & 1)
#endif

// Debouncer::update() of Bounce2 (its default "stable interval" mode), with the pin read above.
// Returns true when the debounced state changed.
static bool ebDebounce(Bounce &b) {
  b.state &= ~Debouncer::CHANGED_STATE;
  bool level = EB_BUTTON_LEVEL(b);
  if (level != ((b.state & Debouncer::UNSTABLE_STATE) != 0)) {
    b.previous_millis = millis();
    b.state ^= Debouncer::UNSTABLE_STATE;
  } else if (millis() - b.previous_millis >= b.interval_millis) {
    if (level != ((b.state & Debouncer::DEBOUNCED_STATE) != 0)) {
      b.previous_millis = millis();
      b.state ^= Debouncer::DEBOUNCED_STATE;  // changeState()
      b.state |= Debouncer::CHANGED_STATE;
      b.durationOfPreviousState = millis() - b.stateChangeLastTime;
      b.stateChangeLastTime = millis();
    }
  }
  return (b.state & Debouncer::CHANGED_STATE) != 0;
}

template <class H>
static void ebUpdate(EncoderButton &e) {
  Bounce &b = *e.bounce;
  uint8_t &st = b.state;
  // button: the debouncer's update, then pressed / released
  if (ebDebounce(b)) {
    if (H::hasIdle) {
      e.lastEventMs = millis();
      e.idleFlagged = false;
    }
    H::changed(e);
    e._buttonState = st & Debouncer::DEBOUNCED_STATE;  // b.read()
    if (!e._buttonState) {  // b.fell(): the state just changed (to low)
      e.previousState = HIGH;
      H::pressed(e);
    } else {  // b.rose()
      if (e.encodingPressed) {
        e.encodingPressed = false;
        e.prevClickCount = 0;
        e.clickCounter = 0;
        H::encoderReleased(e);
      } else {
        if (e.previousState == HIGH) {
          e.clickFired = false;
          e.clickCounter++;
        }
        H::released(e);
      }
      e.previousState = LOW;
    }
  }
  // encoder: rotation, pressed or not
  if ((millis() - e.rateLimitCounter) >= e.rateLimit) {
    long newPosition = e.encoder->read() / e.positionDivider;
    if (newPosition != e.encoderPosition) {
      e.encoderIncrement = (newPosition - e.encoderPosition);
      e.encoderPosition = newPosition;
      if (H::hasIdle) {
        e.idleFlagged = false;
        e.lastEventMs = millis();
      }
      if (e._buttonState == HIGH) {
        e.currentPosition += e.encoderIncrement;
        H::encoder(e);
      } else {
        e.encodingPressed = true;
        e.currentPressedPosition += e.encoderIncrement;
        H::encoderPressed(e);
      }
    }
    e.rateLimitCounter = millis();
  }
  // long press
  if (!e.encodingPressed && !(st & Debouncer::DEBOUNCED_STATE)) {
    if ((millis() - b.stateChangeLastTime) > (e.longClickDuration * (e.longPressCounter + 1))) {
      if (H::hasIdle) e.lastEventMs = millis();
      if (e.longPressCounter == 0) H::longPress(e);
      e.longPressCounter++;
    }
  }
  // click, double click, triple click, long click
  if (!e.clickFired && e._buttonState == HIGH && (millis() - b.stateChangeLastTime) > e.multiClickInterval) {
    e.clickFired = true;
    if (b.durationOfPreviousState > e.longClickDuration) {
      e.clickCounter = 0;
      e.prevClickCount = 1;
      e.longPressCounter = 0;
      H::longClick(e);
    } else {
      e.prevClickCount = e.clickCounter;
      if (H::hasTriple && e.clickCounter == 3) {
        H::tripleClick(e);
      } else if (H::hasDouble && e.clickCounter == 2) {
        H::doubleClick(e);
      } else {
        H::click(e);
      }
      e.clickCounter = 0;
    }
  }
  // idle
  if (H::hasIdle && !e.idleFlagged && e.msSinceLastEvent() > e.idleTimeout) {
    e.idleFlagged = true;
    H::idle(e);
  }
}
