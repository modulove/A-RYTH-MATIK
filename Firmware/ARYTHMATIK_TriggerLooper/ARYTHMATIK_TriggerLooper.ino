// SPDX-FileCopyrightText: 2026 s0ca
// SPDX-License-Identifier: MIT

/*
 * Trigger Looper for the A-RYTH-MATIK (beta)
 *
 * Six-track trigger looper by Mathias (s0ca): https://github.com/s0ca/A-RYTH-MATIK_CFW
 * (Trigger Looper v1.1.2). Brought to the A-RYTH-MATIK firmware collection:
 * - one .hex for the Arduino Nano and LGT8F328P boards (LGT8F_Compat.h)
 * - the module setup shared by all firmware: encoder direction and panel orientation
 *   (ModuleSetup.h, hold the button at power-on)
 * - the internal clock and the ratchets on Timer1 compares: exact to the microsecond
 * - all outputs and LEDs switched together by port writes
 * - pattern saves as one block, timed between two steps on the LGT8F328P
 */
#include "LGT8F_Compat.h"  // instead of <EEPROM.h>: Nano + LGT8F328P from one .hex
#include "ModuleSetup.h"    // encoder direction and panel orientation, saved for the whole module
#include <Encoder.h>
#include <Wire.h>
#include <avr/interrupt.h>
#include <string.h>
#include <util/atomic.h>

#include "InternalClock.h"
#include "PageOled.h"
#include "PatternStorage.h"
#include "RatchetPlayback.h"
#include "TriggerLooper.h"

#define FW_VERSION "beta b3"

// Pins, the same on the ATmega328P and the LGT8F328P. CLK = D13 (PB5) and RST = D11 (PB3), swapped
// for an upside-down panel. OUT1-6 = D5 D6 D7 (PD5-7) D8 D9 D10 (PB0-2), their LEDs A0 A1 A2
// (PC0-2) D0 D1 (PD0-1) A3 (PC3), the clock LED D4 (PD4), the button D12 (PB4).
constexpr uint8_t buttonMask = _BV(PB4);
constexpr uint8_t clockLedMask = _BV(PD4);
uint8_t clockMask = _BV(PB5);
uint8_t recordMask = _BV(PB3);
uint8_t ms;  // module setup: MS_ENC, MS_PANEL (ModuleSetup.h)
constexpr uint8_t clockLedTicks = 10;
constexpr uint8_t debounceTicks = 5;
constexpr uint16_t longPressTicks = 600;
constexpr uint16_t clearTicks = 2000;
constexpr uint8_t stepsPerPage = 16;

enum class ClockMenu : uint8_t {
  Patterns, Source, Tempo, Rst, Transport, EditTrack, UndoOverdub, ClearAll, Exit,
  EditTempo, EditSteps,
  RatchetHits, RatchetSpread, RatchetCurve, PatternSwitch, PatternCopy, PatternLengthA, PatternLengthB,
  PatternFill, PatternBack, EditLength, EditFill, LiveMute, Closed
};
enum class RstMode : uint8_t { Fill, Reset, Switch };
constexpr uint8_t clockMenuItems = static_cast<uint8_t>(ClockMenu::Exit) + 1;
constexpr uint8_t patternMenuItems =
    static_cast<uint8_t>(ClockMenu::PatternBack) - static_cast<uint8_t>(ClockMenu::PatternSwitch) + 1;

Encoder encoder(3, 2);  // clockwise counts up on a normal module; the module setup reverses it
PageOled display;
TriggerLooper looper;
PatternStorage patternStorage;
InternalClock internalClock;
RatchetPlayback playback;
TriggerLooper::Pattern noteBanks[2] = {};
RatchetGrid ratchetBanks[2];

// The ISRs own timing and recording. The UI accesses the looper atomically.
volatile bool displayDirty = true;
volatile uint8_t dirtyBanks = 0;
uint8_t activeBank = 0;
uint8_t patternLengths[2] = {TriggerLooper::DefaultLength, TriggerLooper::DefaultLength};
bool switchQueued = false;
bool fillQueued = false;
bool resetQueued = false;
RstMode rstMode = RstMode::Fill;
uint8_t activeFillTracks = 0;
uint8_t fillTracks = TriggerLooper::AllTracks;
uint8_t fillEditTrack = 0;
uint8_t mutedTracks = 0;
uint8_t lastInputs;
uint8_t activeOutputs = 0;
uint32_t lastStepAt = 0;  // micros() of the last step
uint32_t clockLeft = 0;   // internal clock: Timer1 ticks from OCR1B to the next step
uint8_t clockLedRemaining = 0;
uint8_t buttonDebounce = 0;
uint16_t holdTicks = 0;
bool buttonDown = false;
bool useInternalClock = false;
bool transportRunning = true;
bool menuOpenedOnPress = false;
ClockMenu clockMenu = ClockMenu::Closed;
uint8_t editStep = 0;
uint8_t editLength = TriggerLooper::DefaultLength;
uint8_t editLengthBank = 0;
TriggerLooper::Steps patternBeforeEdit = 0;
TriggerLooper::Steps patternBeforeOverdub = 0;
TriggerLooper::Steps undoSteps = 0;
uint8_t undoTrack = 0;
uint8_t undoBank = 0;
uint8_t ratchetsBeforeEdit[TriggerLooper::StepCount];
TriggerLooper::Mode modeAtPress = TriggerLooper::Play;
uint8_t stepAtPress = 0;
bool displayReady = false;
long encoderPosition = 0;
uint32_t lastDraw = 0;
uint8_t nextDisplayPage = PageOled::PageCount;

struct DisplayFrame {
  TriggerLooper looper;
  TriggerLooper::Pattern notes;
  ClockMenu menu;
  bool internal;
  bool running;
  uint8_t bpm;
  uint8_t editStep;
  uint8_t patternLength;
  uint8_t patternLengths[2];
  uint8_t editLength;
  uint8_t editLengthBank;
  uint8_t undoTrackNumber;
  uint8_t undoBank;
  uint8_t bank;
  bool switchQueued;
  bool fillQueued;
  bool resetQueued;
  RstMode rstMode;
  uint8_t activeFillTracks;
  uint8_t fillTracks;
  uint8_t fillEditTrack;
  uint8_t mutedTracks;
  Ratchet ratchet;
};
DisplayFrame displayFrame;

// All outputs and their LEDs change at the same moment: three port writes. Called from the
// interrupts only (and from setup() before they run), so the read-modify-writes are safe.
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

void clockLed(bool on) {
  if (on) {
    PORTD |= clockLedMask;
  } else {
    PORTD &= ~clockLedMask;
  }
}

// Ratchets and trigger ends: Timer1 compare A fires when the next output changes.
void scheduleRatchets(uint32_t now) {
  if (!playback.active()) {
    TIMSK1 &= ~_BV(OCIE1A);
    return;
  }
  int32_t wait = playback.nextDue() - (now - playback.startTime());
  if (wait < 8) {
    wait = 8;
  } else if (wait > 16000) {
    wait = 16000;  // Timer1 wraps after 32.8 ms: a later change is reached in parts
  }
  OCR1A = TCNT1 + uint16_t(wait) * 2;
  TIFR1 = _BV(OCF1A);
  TIMSK1 |= _BV(OCIE1A);
}

// Internal clock: each step is scheduled from the previous compare, so the tempo never drifts.
// A step further away than Timer1's 32.8 ms wrap is reached in parts of at least 8 ms.
void scheduleClockPart() {
  const uint16_t part = clockLeft > 0xC000 ? 0x8000 : uint16_t(clockLeft);
  OCR1B += part;
  clockLeft -= part;
}

void startInternalClock() {
  OCR1B = TCNT1;
  clockLeft = internalClock.tempo.stepTicks;
  scheduleClockPart();
  TIFR1 = _BV(OCF1B);
  TIMSK1 |= _BV(OCIE1B);
}

void stopInternalClock() {
  TIMSK1 &= ~_BV(OCIE1B);
}

void preserveUndoSteps(uint8_t track, TriggerLooper::Steps steps) {
  if (activeBank == undoBank && track == undoTrack) {
    undoSteps &= ~steps;
  }
}

void markBankDirty(uint8_t bank) {
  dirtyBanks |= uint8_t(1) << bank;
}

bool editingRatchet(ClockMenu item) {
  return item >= ClockMenu::RatchetHits && item <= ClockMenu::RatchetCurve;
}

uint8_t availableFillTracks() {
  const uint8_t bank = activeBank ^ 1;
  const uint8_t length = patternLengths[bank];
  if (!fillTracks || (fillTracks != TriggerLooper::AllTracks && length != patternLengths[activeBank])) {
    return 0;
  }
  const TriggerLooper::Steps mask = UINT32_MAX >> (TriggerLooper::StepCount - length);
  for (uint8_t track = 0; track < TriggerLooper::TrackCount; ++track) {
    if ((fillTracks & (uint8_t(1) << track)) && (noteBanks[bank][track] & mask)) {
      return fillTracks;
    }
  }
  return 0;
}

void advanceStep(uint32_t now) {
  if (resetQueued) {
    resetQueued = false;
    switchQueued = false;
    fillQueued = false;
    looper.restartOnNextClock();
  }
  if (looper.startsLoopOnNextClock()) {
    if (switchQueued) {
      activeBank ^= 1;
      switchQueued = false;
      fillQueued = false;
    }
    activeFillTracks = fillQueued && looper.mode == TriggerLooper::Play ? availableFillTracks() : 0;
    fillQueued = false;
  }
  TriggerLooper::Pattern& pattern = noteBanks[activeBank];
  const TriggerLooper::Steps previousPattern = pattern[looper.track];
  const TriggerLooper::Steps previousTake = looper.take;
  const uint8_t alternateBank = activeBank ^ 1;
  const uint8_t lengthBank = activeFillTracks == TriggerLooper::AllTracks ? alternateBank : activeBank;
  const uint8_t mask = looper.clock(now, pattern, patternLengths[lengthBank],
                                   &noteBanks[alternateBank], activeFillTracks) & ~mutedTracks;
  if (previousTake && !looper.take) {
    preserveUndoSteps(looper.track, previousTake);
  }
  // The step's triggers go out first, the ratchet timing is worked out after.
  setOutputs(playback.start(now, mask));
  const uint32_t interval = useInternalClock ? internalClock.tempo.stepMicros : looper.clockPeriod();
  playback.plan(looper.step, interval, ratchetBanks[activeBank], &ratchetBanks[alternateBank],
                activeFillTracks);
  scheduleRatchets(now);
  lastStepAt = now;
  if (previousPattern != pattern[looper.track]) {
    markBankDirty(activeBank);
  }
  clockLedRemaining = clockLedTicks;
  displayDirty = true;
}

ISR(PCINT0_vect) {
  const uint8_t inputs = PINB & (clockMask | recordMask);
  const uint8_t changed = inputs ^ lastInputs;
  const uint8_t rising = changed & inputs;
  lastInputs = inputs;

  if (!transportRunning) {
    return;
  }
  if (!useInternalClock && (changed & clockMask)) {
    clockLed(inputs & clockMask);
  }
  if (!rising) {
    return;
  }

  const bool rstRising = rising & recordMask;
  const bool wasPlaying = looper.mode == TriggerLooper::Play;
  if (rstRising && wasPlaying) {
    // Let synchronous reset and switch requests affect a simultaneous step.
    if (rstMode == RstMode::Reset) {
      resetQueued = true;
      displayDirty = true;
    } else if (rstMode == RstMode::Switch &&
               clockMenu != ClockMenu::EditSteps && !editingRatchet(clockMenu)) {
      fillQueued = false;
      switchQueued = true;
      displayDirty = true;
    }
  }

  const uint32_t now = micros();
  if (!useInternalClock && (rising & clockMask)) {
    advanceStep(now);
  }
  if (!rstRising) {
    return;
  }
  // Advance CLK before recording so a coincident hit lands on the new step.
  if (looper.hit(now, noteBanks[activeBank])) {
    displayDirty = true;
  } else if (wasPlaying && rstMode == RstMode::Fill && !activeFillTracks && !switchQueued && availableFillTracks()) {
    fillQueued = true;
    displayDirty = true;
  }
}

void toggleClockSource() {
  useInternalClock = !useInternalClock;
  stopInternalClock();
  looper.resetClockTiming();
  playback.reset();
  setOutputs(0);

  const bool startNow = transportRunning && useInternalClock && !looper.started;
  const bool clockLedOn = startNow || (transportRunning && !useInternalClock && (PINB & clockMask));
  clockLed(clockLedOn);
  if (startNow) {
    clockLedRemaining = clockLedTicks;
    advanceStep(micros());
  }
  if (transportRunning && useInternalClock) {
    startInternalClock();  // a running loop goes on with the next step, one step from now
  }
}

void toggleTransport() {
  transportRunning = !transportRunning;
  if (!transportRunning) {
    looper.rewind();
    stopInternalClock();
    clockLedRemaining = 0;
    playback.reset();
    fillQueued = false;
    resetQueued = false;
    activeFillTracks = 0;
    setOutputs(0);
    clockLed(false);
  } else if (useInternalClock) {
    clockLed(true);
    advanceStep(micros());
    startInternalClock();
  }
}

void clearTrack(uint8_t track) {
  preserveUndoSteps(track, UINT32_MAX);
  if (noteBanks[activeBank][track]) {
    noteBanks[activeBank][track] = 0;
    markBankDirty(activeBank);
  }
  for (uint8_t& setting : ratchetBanks[activeBank].data[track]) {
    if (setting) {
      setting = 0;
      markBankDirty(activeBank);
    }
  }
}

void undoOverdub() {
  if (!undoSteps) {
    return;
  }
  noteBanks[undoBank][undoTrack] &= ~undoSteps;
  const uint8_t audibleBank = activeBank ^ bool(activeFillTracks & (uint8_t(1) << undoTrack));
  if (audibleBank == undoBank && looper.started && (undoSteps & TriggerLooper::stepBit(looper.step))) {
    setOutputs(playback.cancelTrack(undoTrack));
  }
  undoSteps = 0;
  markBankDirty(undoBank);
  clockMenu = ClockMenu::Closed;
}

void clearAllPatterns() {
  uint8_t outputs = activeOutputs;
  for (uint8_t track = 0; track < TriggerLooper::TrackCount; ++track) {
    clearTrack(track);
    if (!(activeFillTracks & (uint8_t(1) << track))) {
      outputs = playback.cancelTrack(track);
    }
  }
  setOutputs(outputs);
}

bool viewingPatterns(ClockMenu item) {
  return (item >= ClockMenu::PatternSwitch && item <= ClockMenu::PatternBack) ||
         item == ClockMenu::EditLength;
}

void selectOtherPattern() {
  fillQueued = false;
  if (!looper.started || !transportRunning) {
    activeBank ^= 1;
    switchQueued = false;
  } else {
    switchQueued = !switchQueued;
  }
  clockMenu = ClockMenu::Closed;
}

void copyPattern() {
  switchQueued = false;
  const uint8_t destination = activeBank ^ 1;
  memcpy(noteBanks[destination], noteBanks[activeBank], sizeof(TriggerLooper::Pattern));
  ratchetBanks[destination] = ratchetBanks[activeBank];
  patternLengths[destination] = patternLengths[activeBank];
  if (undoBank == destination) {
    undoSteps = 0;
  }
  markBankDirty(destination);
  clockMenu = ClockMenu::Closed;
}

void finishStepEdit() {
  if (noteBanks[activeBank][looper.track] != patternBeforeEdit ||
      memcmp(ratchetsBeforeEdit, ratchetBanks[activeBank].data[looper.track], sizeof ratchetsBeforeEdit) != 0) {
    markBankDirty(activeBank);
  }
  clockMenu = ClockMenu::Closed;
}

void scanButton() {
  const bool pressed = !(PINB & buttonMask);
  if (pressed == buttonDown) {
    buttonDebounce = 0;
    if (pressed && holdTicks < clearTicks) {
      ++holdTicks;
    }
    return;
  }
  if (++buttonDebounce < debounceTicks) {
    return;
  }
  buttonDebounce = 0;
  buttonDown = pressed;

  if (pressed) {
    holdTicks = 0;
    menuOpenedOnPress = false;
    modeAtPress = looper.mode;
    if (looper.mode == TriggerLooper::Record && looper.overdub) {
      // Remember the timing of the tap, then wait to distinguish it from Stop.
      stepAtPress = looper.quantizedStep(micros());
    } else if (looper.hit(micros(), noteBanks[activeBank])) {
      displayDirty = true;
    }
    return;
  }

  // Ignore the release of a recording tap across the loop boundary or of the
  // press-and-turn used to open the menu.
  if (modeAtPress != looper.mode || menuOpenedOnPress) {
    return;
  }
  if (looper.mode == TriggerLooper::Armed) {
    looper.overdub = false;
    looper.mode = TriggerLooper::Play;
    displayDirty = true;
  } else if (looper.mode == TriggerLooper::Record && looper.overdub) {
    if (holdTicks >= longPressTicks) {
      looper.overdub = false;
      looper.mode = TriggerLooper::Play;
      const TriggerLooper::Steps added = noteBanks[activeBank][looper.track] & ~patternBeforeOverdub;
      if (added) {
        undoTrack = looper.track;
        undoBank = activeBank;
        undoSteps = added;
        markBankDirty(activeBank);
      }
      displayDirty = true;
    } else if (looper.addHit(stepAtPress, noteBanks[activeBank])) {
      displayDirty = true;
    }
  } else if (looper.mode == TriggerLooper::Play) {
    if (clockMenu == ClockMenu::LiveMute) {
      if (holdTicks >= longPressTicks) {
        clockMenu = ClockMenu::Closed;
      } else {
        const uint8_t bit = uint8_t(1) << looper.track;
        mutedTracks ^= bit;
        if (mutedTracks & bit) {
          setOutputs(playback.cancelTrack(looper.track));
        }
      }
    } else if (clockMenu == ClockMenu::Patterns) {
      clockMenu = ClockMenu::PatternSwitch;
    } else if (clockMenu == ClockMenu::PatternSwitch) {
      selectOtherPattern();
    } else if (clockMenu == ClockMenu::PatternCopy) {
      if (holdTicks >= longPressTicks) {
        copyPattern();
      }
    } else if (clockMenu == ClockMenu::PatternLengthA || clockMenu == ClockMenu::PatternLengthB) {
      editLengthBank = clockMenu == ClockMenu::PatternLengthB ? 1 : 0;
      editLength = patternLengths[editLengthBank];
      clockMenu = ClockMenu::EditLength;
    } else if (clockMenu == ClockMenu::EditLength) {
      if (patternLengths[editLengthBank] != editLength) {
        patternLengths[editLengthBank] = editLength;
        markBankDirty(editLengthBank);
      }
      clockMenu = editLengthBank ? ClockMenu::PatternLengthB : ClockMenu::PatternLengthA;
    } else if (clockMenu == ClockMenu::PatternFill) {
      fillEditTrack = 0;
      clockMenu = ClockMenu::EditFill;
    } else if (clockMenu == ClockMenu::EditFill) {
      if (holdTicks >= longPressTicks) {
        clockMenu = ClockMenu::PatternFill;
      } else {
        fillTracks ^= uint8_t(1) << fillEditTrack;
      }
    } else if (clockMenu == ClockMenu::PatternBack) {
      clockMenu = ClockMenu::Patterns;
    } else if (clockMenu == ClockMenu::Source) {
      toggleClockSource();
    } else if (clockMenu == ClockMenu::Tempo) {
      clockMenu = ClockMenu::EditTempo;
    } else if (clockMenu == ClockMenu::EditTempo) {
      clockMenu = ClockMenu::Tempo;
    } else if (clockMenu == ClockMenu::Rst) {
      rstMode = rstMode == RstMode::Fill ? RstMode::Reset :
                rstMode == RstMode::Reset ? RstMode::Switch : RstMode::Fill;
    } else if (clockMenu == ClockMenu::Transport) {
      toggleTransport();
    } else if (clockMenu == ClockMenu::EditTrack) {
      switchQueued = false;
      editStep = 0;
      patternBeforeEdit = noteBanks[activeBank][looper.track];
      memcpy(ratchetsBeforeEdit, ratchetBanks[activeBank].data[looper.track], sizeof ratchetsBeforeEdit);
      clockMenu = ClockMenu::EditSteps;
    } else if (clockMenu == ClockMenu::EditSteps || editingRatchet(clockMenu)) {
      if (holdTicks >= longPressTicks) {
        finishStepEdit();
      } else if (clockMenu == ClockMenu::EditSteps) {
        const TriggerLooper::Steps step = TriggerLooper::stepBit(editStep);
        noteBanks[activeBank][looper.track] ^= step;
        preserveUndoSteps(looper.track, step);
      } else if (clockMenu == ClockMenu::RatchetHits) {
        clockMenu = ClockMenu::RatchetSpread;
      } else if (clockMenu == ClockMenu::RatchetSpread) {
        clockMenu = ClockMenu::RatchetCurve;
      } else {
        clockMenu = ClockMenu::EditSteps;
      }
    } else if (clockMenu == ClockMenu::UndoOverdub) {
      undoOverdub();
    } else if (clockMenu == ClockMenu::ClearAll) {
      if (holdTicks >= clearTicks) {
        clearAllPatterns();
        clockMenu = ClockMenu::Closed;
      }
    } else if (clockMenu == ClockMenu::Exit) {
      clockMenu = ClockMenu::Closed;
    } else if (holdTicks >= clearTicks) {
      clearTrack(looper.track);
      if (!(activeFillTracks & (uint8_t(1) << looper.track))) {
        setOutputs(playback.cancelTrack(looper.track));
      }
    } else if (transportRunning) {
      switchQueued = false;
      fillQueued = false;
      resetQueued = false;
      looper.overdub = holdTicks >= longPressTicks;
      if (looper.overdub) {
        patternBeforeOverdub = noteBanks[activeBank][looper.track];
      }
      looper.mode = TriggerLooper::Armed;
    }
    displayDirty = true;
  }
}

// Ratchets and trigger ends, at their exact time (see scheduleRatchets()).
ISR(TIMER1_COMPA_vect) {
  const uint32_t now = micros() + 4;  // micros() counts in 4 us: never wake up just short of a change
  setOutputs(playback.update(now));
  scheduleRatchets(now);
}

// Internal clock steps (see startInternalClock()).
ISR(TIMER1_COMPB_vect) {
  if (!transportRunning || !useInternalClock) {
    stopInternalClock();
    return;
  }
  if (clockLeft) {
    scheduleClockPart();
    return;
  }
  clockLeft = internalClock.tempo.stepTicks;
  scheduleClockPart();
  clockLed(true);
  advanceStep(micros());
}

// Every millisecond: the button and the clock LED.
ISR(TIMER2_COMPA_vect) {
  if (clockLedRemaining && --clockLedRemaining == 0 && useInternalClock) {
    clockLed(false);
  }
  scanButton();
}

// On the LGT8F328P every EEPROM write stops the whole chip for about 46 ms (a flash page swap):
// clock, triggers and inputs included. A save there waits until no trigger or ratchet plays and
// the next step is at least 60 ms away, or the clock stands still; after 2 s it goes ahead. The
// ATmega328P writes its EEPROM while the interrupts go on, so it saves at once.
bool saveWindow() {
  if (!IS_LGT) {
    return true;
  }
  bool quiet;
  uint32_t since;
  uint32_t interval;
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    quiet = !playback.active();
    since = micros() - lastStepAt;
    interval = !transportRunning ? 0 : useInternalClock ? internalClock.tempo.stepMicros : looper.clockPeriod();
  }
  if (interval == 0 || since > 2 * interval + 100000) {
    return quiet;  // stopped, or no clock coming in
  }
  return quiet && since + 60000 <= interval;
}

void savePatternIfChanged() {
  static bool waiting = false;
  static uint16_t dirtyAt;
  if (!dirtyBanks) {
    waiting = false;
    return;
  }
  if (!waiting) {
    waiting = true;
    dirtyAt = millis();
  }
  if (!saveWindow() && uint16_t(millis() - dirtyAt) < 2000) {
    return;
  }
  PatternStorage::Record record;
  uint8_t bank;
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    bank = (dirtyBanks & 1) ? 0 : 1;
    PatternStorage::fill(record, noteBanks[bank], ratchetBanks[bank], patternLengths[bank]);
    dirtyBanks &= ~(uint8_t(1) << bank);
  }
  patternStorage.save(record, bank);
  waiting = false;  // another changed bank waits for its own moment
}

void updateEncoder() {
  const long position = encoder.read() / 4;
  if (position == encoderPosition) {
    return;
  }
  const long movementSinceRead = position - encoderPosition;
  encoderPosition = position;

  uint8_t nextBpm = 0;
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    if (looper.mode == TriggerLooper::Play) {
      const long delta = (ms & MS_ENC) ? -movementSinceRead : movementSinceRead;  // clockwise: up
      if (buttonDown) {
        if (clockMenu == ClockMenu::Closed && modeAtPress == TriggerLooper::Play) {
          clockMenu = delta < 0 ? ClockMenu::LiveMute : ClockMenu::Source;
          menuOpenedOnPress = true;
          displayDirty = true;
        } else if (clockMenu == ClockMenu::EditSteps && !menuOpenedOnPress) {
          clockMenu = ClockMenu::RatchetHits;
          menuOpenedOnPress = true;
          displayDirty = true;
        }
      } else if (clockMenu == ClockMenu::Closed || clockMenu == ClockMenu::LiveMute) {
        const int8_t movement = delta % TriggerLooper::TrackCount;
        looper.track = (looper.track + movement + TriggerLooper::TrackCount) %
                       TriggerLooper::TrackCount;
        displayDirty = true;
      } else if (clockMenu == ClockMenu::EditTempo) {
        const long bpm = internalClock.tempo.bpm + delta;
        nextBpm = constrain(bpm, InternalClock::MinBpm, InternalClock::MaxBpm);
      } else if (clockMenu == ClockMenu::EditFill) {
        const int8_t movement = delta % TriggerLooper::TrackCount;
        fillEditTrack = (fillEditTrack + movement + TriggerLooper::TrackCount) % TriggerLooper::TrackCount;
        displayDirty = true;
      } else if (clockMenu == ClockMenu::EditSteps) {
        const uint8_t length = patternLengths[activeBank];
        const int8_t movement = delta % length;
        editStep = (editStep + movement + length) % length;
        displayDirty = true;
      } else if (editingRatchet(clockMenu)) {
        RatchetGrid& settings = ratchetBanks[activeBank];
        const uint8_t previous = settings.data[looper.track][editStep];
        Ratchet setting = settings.get(looper.track, editStep);
        if (clockMenu == ClockMenu::RatchetHits) {
          setting.hits = constrain(setting.hits + delta, 1, 16);
        } else if (clockMenu == ClockMenu::RatchetSpread) {
          setting.quarters = constrain(setting.quarters + delta, 1, 4);
        } else {
          setting.accelerating = delta > 0;
        }
        settings.set(looper.track, editStep, setting);
        if (previous != settings.data[looper.track][editStep]) {
          preserveUndoSteps(looper.track, TriggerLooper::stepBit(editStep));
        }
        displayDirty = true;
      } else if (clockMenu == ClockMenu::EditLength) {
        editLength = constrain(editLength + delta, 1, TriggerLooper::StepCount);
        displayDirty = true;
      } else if (viewingPatterns(clockMenu)) {
        const uint8_t first = static_cast<uint8_t>(ClockMenu::PatternSwitch);
        const int8_t movement = delta % patternMenuItems;
        const uint8_t item = static_cast<uint8_t>(clockMenu) - first;
        clockMenu = static_cast<ClockMenu>(first + (item + movement + patternMenuItems) % patternMenuItems);
        displayDirty = true;
      } else {
        const int8_t movement = delta % clockMenuItems;
        const uint8_t item = static_cast<uint8_t>(clockMenu);
        clockMenu = static_cast<ClockMenu>((item + movement + clockMenuItems) % clockMenuItems);
        displayDirty = true;
      }
    }
  }
  if (nextBpm) {
    // Divide with interrupts enabled, then publish the tempo and period together.
    const InternalClock::Tempo tempo(nextBpm);
    ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
      internalClock.tempo = tempo;
      displayDirty = true;
    }
  }
}

void drawRatchetMenu(ClockMenu item, Ratchet setting, uint8_t track, uint8_t step) {
  display.setCursor(0, 1);
  display.print(F("P"));
  display.print(track + 1);
  display.print(F(" STEP "));
  display.print(step + 1);
  display.drawFastHLine(0, 11, 128, PageOled::White);

  display.setCursor(0, 19);
  display.print(item == ClockMenu::RatchetHits ? '>' : ' ');
  display.print(F(" Hits "));
  display.print(setting.hits);

  display.setCursor(0, 34);
  display.print(item == ClockMenu::RatchetSpread ? '>' : ' ');
  display.print(F(" Spread "));
  display.print(setting.quarters * 25);
  display.print('%');

  display.setCursor(0, 49);
  display.print(item == ClockMenu::RatchetCurve ? '>' : ' ');
  display.print(setting.accelerating ? F(" Accelerating") : F(" Even"));
}

char bankLetter(uint8_t bank) {
  return 'A' + bank;
}

void drawPatternLength(const DisplayFrame& frame, uint8_t bank, uint8_t y) {
  const bool editing = frame.menu == ClockMenu::EditLength && frame.editLengthBank == bank;
  const ClockMenu item = bank ? ClockMenu::PatternLengthB : ClockMenu::PatternLengthA;
  display.setCursor(0, y);
  display.print(frame.menu == item || editing ? '>' : ' ');
  display.print(F(" Length "));
  display.print(bankLetter(bank));
  display.print(' ');
  if (editing) {
    display.print('[');
  }
  display.print(editing ? frame.editLength : frame.patternLengths[bank]);
  if (editing) {
    display.print(']');
  }
  display.print(F(" steps"));
}

void drawPatternMenu(const DisplayFrame& frame) {
  const char current = bankLetter(frame.bank);
  const char other = bankLetter(frame.bank ^ 1);
  display.setCursor(0, 1);
  display.print(F("PATTERNS A/B"));
  display.drawFastHLine(0, 11, 128, PageOled::White);

  display.setCursor(0, 13);
  display.print(frame.menu == ClockMenu::PatternSwitch ? '>' : ' ');
  if (frame.switchQueued) {
    display.print(F(" Cancel switch "));
  } else {
    display.print(F(" Play "));
  }
  display.print(other);

  display.setCursor(0, 21);
  display.print(frame.menu == ClockMenu::PatternCopy ? '>' : ' ');
  display.print(F(" Copy "));
  display.print(current);
  display.print('>');
  display.print(other);
  display.print(F(" (1 s)"));

  drawPatternLength(frame, 0, 29);
  drawPatternLength(frame, 1, 37);

  display.setCursor(0, 45);
  display.print(frame.menu == ClockMenu::PatternFill ? '>' : ' ');
  display.print(F(" Fill tracks"));

  display.setCursor(0, 53);
  display.print(frame.menu == ClockMenu::PatternBack ? '>' : ' ');
  display.print(F(" Back"));
}

void drawFillMenu(const DisplayFrame& frame) {
  display.setCursor(0, 1);
  display.print(F("FILL TRACKS"));
  display.drawFastHLine(0, 11, 128, PageOled::White);

  for (uint8_t track = 0; track < TriggerLooper::TrackCount; ++track) {
    const uint8_t x = 5 + track * 20;
    display.setCursor(x + 2, 22);
    display.print(track + 1);
    if (frame.fillTracks & (uint8_t(1) << track)) {
      display.drawFastHLine(x + 2, 32, 5, PageOled::White);
    }
    if (track == frame.fillEditTrack) {
      display.drawRect(x, 19, 10, 16, PageOled::White);
    }
  }

  display.setCursor(0, 40);
  if (!frame.fillTracks) {
    display.print(F("Fill off"));
  } else if (frame.fillTracks == TriggerLooper::AllTracks) {
    display.print(F("Full fill"));
  } else if (frame.patternLengths[0] != frame.patternLengths[1]) {
    display.print(F("Needs equal lengths"));
  } else {
    display.print(F("Marked tracks switch"));
  }
  display.setCursor(0, 53);
  display.print(F("Hold to go back"));
}

void drawMenu(const DisplayFrame& frame) {
  const bool editingTempo = frame.menu == ClockMenu::EditTempo;
  const ClockMenu selected = editingTempo ? ClockMenu::Tempo : frame.menu;
  const uint8_t selectedIndex = static_cast<uint8_t>(selected);
  const uint8_t firstItem = selectedIndex < PageOled::PageCount ? 0 : selectedIndex - PageOled::PageCount + 1;
  for (uint8_t row = 0; row < PageOled::PageCount; ++row) {
    const uint8_t y = row * 8;
    if (!display.covers(y, 8)) {
      continue;
    }
    const ClockMenu item = static_cast<ClockMenu>(firstItem + row);
    if (item == selected) {
      display.fillRect(0, y, display.width(), 8, PageOled::White);
      display.setTextColor(0);
    }
    display.setCursor(0, y);
    display.print(item == selected ? '>' : ' ');
    switch (item) {
      case ClockMenu::Patterns:
        display.print(F(" Patterns A/B"));
        break;
      case ClockMenu::Source:
        display.print(F(" Source "));
        display.print(frame.internal ? F("INT") : F("EXT"));
        break;
      case ClockMenu::Tempo:
        display.print(F(" Tempo  "));
        if (editingTempo) {
          display.print('[');
        }
        display.print(frame.bpm);
        if (editingTempo) {
          display.print(']');
        }
        display.print(F(" BPM"));
        break;
      case ClockMenu::Transport:
        display.print(frame.running ? F(" Stop") : F(" Start"));
        break;
      case ClockMenu::Rst:
        display.print(F(" RST "));
        switch (frame.rstMode) {
          case RstMode::Fill:
            display.print(F("Fill"));
            break;
          case RstMode::Reset:
            display.print(F("Reset"));
            break;
          case RstMode::Switch:
            display.print(F("A/B"));
            break;
        }
        break;
      case ClockMenu::EditTrack:
        display.print(F(" Edit track "));
        display.print(frame.looper.track + 1);
        break;
      case ClockMenu::UndoOverdub:
        display.print(F(" Undo overdub "));
        if (frame.undoTrackNumber) {
          display.print(bankLetter(frame.undoBank));
          display.print(frame.undoTrackNumber);
        } else {
          display.print(F("--"));
        }
        break;
      case ClockMenu::ClearAll:
        display.print(F(" Clear "));
        display.print(bankLetter(frame.bank));
        display.print(F(" (2 s)"));
        break;
      case ClockMenu::Exit:
        display.print(F(" Back"));
        break;
      default:
        break;
    }
    display.setTextColor(PageOled::White);
  }
}

// 5 px high glyphs for the track numbers 1-6 (the 5x7 font's digits would touch in the 7-px rows
// of the grid) and the small INT label in front of the tempo. Five rows of 4 bits each, top row
// first, bit 3 = left column; all are 3 px wide except N (4 px).
enum TinyGlyph : uint8_t { TinyI = 6, TinyN, TinyT };
const uint8_t tinyGlyphs[][5] PROGMEM = {
  {4, 12, 4, 4, 14}, {14, 2, 14, 8, 14}, {14, 2, 14, 2, 14}, {10, 10, 14, 2, 2},
  {14, 8, 14, 2, 14}, {14, 8, 14, 10, 14}, {14, 4, 4, 4, 14}, {9, 13, 11, 9, 9}, {14, 4, 4, 4, 4},
};

void drawTiny(uint8_t x, uint8_t y, uint8_t glyph, uint16_t color) {
  for (uint8_t row = 0; row < 5; ++row) {
    const uint8_t bits = pgm_read_byte(&tinyGlyphs[glyph][row]);
    for (uint8_t col = 0; col < 4; ++col) {
      if (bits & (8 >> col)) {
        display.drawPixel(x + col, y + row, color);
      }
    }
  }
}

void drawLoopHeader(const DisplayFrame& frame, bool editingSteps) {
  const TriggerLooper& view = frame.looper;
  display.setCursor(0, 1);
  if (editingSteps) {
    display.print(bankLetter(frame.bank));
    display.print(F(" EDIT P"));
    display.print(view.track + 1);
  } else {
    display.fillRect(0, 0, 55, 9, PageOled::White);
    display.setTextColor(0);
    display.setCursor(1, 1);
    if (frame.activeFillTracks && frame.activeFillTracks != TriggerLooper::AllTracks) {
      display.print(F("A/B"));
    } else {
      display.print(bankLetter(frame.bank ^ (frame.activeFillTracks == TriggerLooper::AllTracks)));
    }
    display.print(' ');
    if (frame.menu == ClockMenu::LiveMute) {
      display.print(F("MUTE"));
    } else if (!frame.running) {
      display.print(F("STOP"));
    } else if (view.mode == TriggerLooper::Record) {
      display.print(view.overdub ? F("DUB") : F("REC"));
    } else if (view.mode == TriggerLooper::Armed) {
      display.print(view.overdub ? F("ARM+") : F("ARM"));
    } else if (frame.resetQueued) {
      display.print(F("RST+"));
    } else if (frame.activeFillTracks) {
      display.print(F("FILL"));
    } else if (frame.switchQueued) {
      display.print(F(">> "));
      display.print(bankLetter(frame.bank ^ 1));
    } else if (frame.fillQueued) {
      display.print(F("FILL+"));
    } else {
      display.print(F("PLAY"));
    }
    display.setTextColor(PageOled::White);
  }
  display.setCursor(56, 1);
  if (editingSteps) {
    display.print(frame.editStep + 1);
  } else if (view.started) {
    display.print(view.step + 1);
  } else {
    display.print(F("--"));
  }
  display.print('/');
  display.print(frame.patternLength);
  if (editingSteps) {
    display.setCursor(104, 1);
    display.print('x');
    display.print(frame.ratchet.hits);
  } else if (frame.internal) {
    // Small INT label, bottom-aligned with the text: keeps the tempo apart from the step counter
    drawTiny(96, 3, TinyI, PageOled::White);
    drawTiny(100, 3, TinyN, PageOled::White);
    drawTiny(105, 3, TinyT, PageOled::White);
    display.setCursor(110, 1);
    display.print(frame.bpm);
  } else {
    display.setCursor(110, 1);
    display.print(F("EXT"));
  }
}

void drawGridFooter(const DisplayFrame& frame) {
  constexpr uint8_t footerY = 56;
  if (!display.covers(footerY, 8)) {
    return;
  }
  if (frame.menu == ClockMenu::LiveMute) {
    display.setCursor(1, footerY);
    display.print(F("Tap: mute  Hold: back"));
  } else if (frame.looper.mode == TriggerLooper::Armed) {
    display.setCursor(25, footerY);
    display.print(F("Tap to cancel"));
  } else if (frame.looper.mode == TriggerLooper::Record) {
    if (frame.looper.overdub) {
      display.setCursor(4, footerY);
      display.print(F("Tap: hit  Hold: save"));
    } else {
      display.setCursor(25, footerY);
      display.print(F("Tap to record"));
    }
  } else {
    display.setCursor(0, footerY);
    display.print(F("<Mute"));
    display.setCursor(37, footerY);
    display.print(F("Hold+turn"));
    display.setCursor(98, footerY);
    display.print(F("Menu>"));
  }
}

void drawDisplayPage(const DisplayFrame& frame) {
  const TriggerLooper& view = frame.looper;
  const bool editingSteps = frame.menu == ClockMenu::EditSteps;
  if (frame.menu != ClockMenu::Closed && frame.menu != ClockMenu::LiveMute && !editingSteps) {
    if (editingRatchet(frame.menu)) {
      drawRatchetMenu(frame.menu, frame.ratchet, view.track, frame.editStep);
    } else if (frame.menu == ClockMenu::EditFill) {
      drawFillMenu(frame);
    } else if (viewingPatterns(frame.menu)) {
      drawPatternMenu(frame);
    } else {
      drawMenu(frame);
    }
    return;
  }
  if (display.covers(1, 8)) {
    drawLoopHeader(frame, editingSteps);
  }

  if (!editingSteps) {
    drawGridFooter(frame);
  }

  constexpr uint8_t gridX = 15;
  constexpr uint8_t cellWidth = 7;
  const uint8_t gridY = editingSteps ? 13 : 11;
  const uint8_t rowHeight = editingSteps ? 8 : 7;
  const uint8_t pageStep = editingSteps ? frame.editStep : view.started ? view.step : 0;
  const uint8_t firstStep = pageStep / stepsPerPage * stepsPerPage;
  const uint8_t lastStep = firstStep + stepsPerPage;
  if (view.started && view.step >= firstStep && view.step < lastStep &&
      !(editingSteps && frame.activeFillTracks)) {
    const uint8_t x = gridX + (view.step - firstStep) * cellWidth;
    if (editingSteps) {
      display.drawFastHLine(x, 10, 5, PageOled::White);
    } else {
      display.drawFastHLine(x, gridY - 1, 5, PageOled::White);
      display.drawFastHLine(x, gridY + TriggerLooper::TrackCount * rowHeight, 5, PageOled::White);
      for (uint8_t track = 0; track < TriggerLooper::TrackCount; ++track) {
        display.drawPixel(x + 2, gridY + track * rowHeight + rowHeight - 1, PageOled::White);
      }
    }
  }
  for (uint8_t track = 0; track < TriggerLooper::TrackCount; ++track) {
    const uint8_t y = gridY + track * rowHeight;
    if (!display.covers(y - 1, rowHeight + 1)) {
      continue;
    }
    if (track == view.track) {
      if (editingSteps) {
        display.setCursor(0, y);
        display.print('>');
      } else {
        display.fillRect(1, y + 1, 2, 5, PageOled::White);
      }
    }
    const bool muted = frame.mutedTracks & (uint8_t(1) << track);
    if (muted) {
      display.fillRect(6, y, 5, 7, PageOled::White);
    }
    drawTiny(7, y + 1, track, muted ? 0 : PageOled::White);
    for (uint8_t step = firstStep; step < lastStep && step < frame.patternLength; ++step) {
      const uint8_t x = gridX + (step - firstStep) * cellWidth;
      const TriggerLooper::Steps bit = TriggerLooper::stepBit(step);
      if (frame.notes[track] & bit) {
        display.fillRect(x, y, 5, 6, PageOled::White);
      } else if (track == view.track && (view.take & bit)) {
        display.drawRect(x, y, 5, 6, PageOled::White);
      } else {
        display.drawPixel(x + 2, y + 3, PageOled::White);
      }
      if (editingSteps && track == view.track && step == frame.editStep) {
        display.drawRect(x - 1, y - 1, cellWidth, 8, PageOled::White);
      }
    }
  }
}

void updateDisplay() {
  const uint32_t now = millis();
  if (!displayReady) {
    if (now - lastDraw < 250) {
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
  const auto boot = display.updateBootScreen(F("TRIGGER LOOPER"), F(FW_VERSION), chipName());
  if (boot != PageOled::BootScreen::Complete) {
    if (boot == PageOled::BootScreen::Failed) {
      displayReady = false;
      lastDraw = millis();
    }
    return;
  }

  if (nextDisplayPage == PageOled::PageCount) {
    if (!displayDirty || now - lastDraw < 40) {
      return;
    }
    lastDraw = now;
    ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
      displayFrame.looper = looper;
      displayFrame.menu = clockMenu;
      displayFrame.internal = useInternalClock;
      displayFrame.running = transportRunning;
      displayFrame.bpm = internalClock.tempo.bpm;
      displayFrame.editStep = editStep;
      displayFrame.editLength = editLength;
      displayFrame.editLengthBank = editLengthBank;
      displayFrame.patternLengths[0] = patternLengths[0];
      displayFrame.patternLengths[1] = patternLengths[1];
      const bool gridPlaying = clockMenu == ClockMenu::Closed || clockMenu == ClockMenu::LiveMute;
      displayFrame.patternLength = gridPlaying && looper.started ? looper.length : patternLengths[activeBank];
      displayFrame.undoTrackNumber = undoSteps ? undoTrack + 1 : 0;
      displayFrame.undoBank = undoBank;
      displayFrame.bank = activeBank;
      displayFrame.switchQueued = switchQueued;
      displayFrame.fillQueued = fillQueued;
      displayFrame.resetQueued = resetQueued;
      displayFrame.rstMode = rstMode;
      displayFrame.activeFillTracks = activeFillTracks;
      displayFrame.fillTracks = fillTracks;
      displayFrame.fillEditTrack = fillEditTrack;
      displayFrame.mutedTracks = mutedTracks;
      const uint8_t visibleFill = gridPlaying ? activeFillTracks : 0;
      const uint8_t displayBank = activeBank ^ (visibleFill == TriggerLooper::AllTracks);
      memcpy(displayFrame.notes, noteBanks[displayBank], sizeof displayFrame.notes);
      if (visibleFill && visibleFill != TriggerLooper::AllTracks) {
        for (uint8_t track = 0; track < TriggerLooper::TrackCount; ++track) {
          if (visibleFill & (uint8_t(1) << track)) {
            displayFrame.notes[track] = noteBanks[activeBank ^ 1][track];
          }
        }
      }
      displayFrame.ratchet = ratchetBanks[activeBank].get(looper.track, editStep);
      displayDirty = false;
    }
    nextDisplayPage = 0;
  }

  display.startPage(nextDisplayPage);
  drawDisplayPage(displayFrame);
  if (display.sendPage()) {
    ++nextDisplayPage;
  } else {
    displayReady = false;
    displayDirty = true;
    nextDisplayPage = PageOled::PageCount;
    lastDraw = millis();
  }
}

void setup() {
  SetupOled setupScreen(display);
  ms = moduleSetup(setupScreen);  // setup screen with the button held at power-on; first of all
  if (ms & MS_PANEL) {            // upside down: CLK and RST swap
    clockMask = _BV(PB3);
    recordMask = _BV(PB5);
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

  for (uint8_t bank = 0; bank < 2; ++bank) {
    patternLengths[bank] = patternStorage.load(noteBanks[bank], ratchetBanks[bank], bank);
    if (patternStorage.needsMigration(bank)) {
      patternStorage.save(noteBanks[bank], ratchetBanks[bank], bank, patternLengths[bank]);
    }
  }

  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    lastInputs = PINB & (clockMask | recordMask);
    clockLed(lastInputs & clockMask);
    PCIFR = _BV(PCIF0);
    PCMSK0 = clockMask | recordMask;
    PCICR |= _BV(PCIE0);

    // Timer1 runs free at 0.5 us per tick: compare A plays ratchets and trigger ends, compare B
    // the internal clock. Timer2 interrupts every millisecond for the button and the clock LED.
    TCCR1A = 0;
    TCCR1B = _BV(CS11);
    TIMSK1 = 0;
    TCCR2A = _BV(WGM21);
    TCCR2B = _BV(CS22);
    OCR2A = F_CPU / 64 / 1000 - 1;
    TCNT2 = 0;
    TIFR2 = _BV(OCF2A);
    TIMSK2 = _BV(OCIE2A);
  }
}

void loop() {
  savePatternIfChanged();
  updateEncoder();
  updateDisplay();
}
