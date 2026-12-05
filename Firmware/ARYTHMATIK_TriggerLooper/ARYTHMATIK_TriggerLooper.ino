#include <Arduino.h>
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

// Standard panel orientation, with the Modulove hardware test pinout.
constexpr uint8_t clockPin = 13;
constexpr uint8_t recordPin = 11;
constexpr uint8_t buttonPin = 12;
constexpr uint8_t clockLedPin = 4;
constexpr uint8_t outputPins[] = {5, 6, 7, 8, 9, 10};
constexpr uint8_t ledPins[] = {A0, A1, A2, 0, 1, A3};
constexpr uint8_t clockMask = _BV(PB5);
constexpr uint8_t recordMask = _BV(PB3);
constexpr uint8_t buttonMask = _BV(PB4);
constexpr uint8_t clockLedTicks = 10;
constexpr uint8_t timerTicksPerMs = 4;
constexpr uint8_t debounceTicks = 5;
constexpr uint16_t longPressTicks = 600;
constexpr uint16_t clearTicks = 2000;
constexpr uint8_t stepsPerPage = 16;

enum class ClockMenu : uint8_t {
  Patterns, Source, Tempo, Transport, EditTrack, UndoOverdub, ClearAll, EncoderDirection, Exit,
  EditTempo, EditSteps,
  RatchetHits, RatchetSpread, RatchetCurve, PatternSwitch, PatternCopy, PatternLengthA, PatternLengthB,
  PatternFill, PatternBack, EditLength, EditFill, LiveMute, Closed
};
constexpr uint8_t clockMenuItems = static_cast<uint8_t>(ClockMenu::Exit) + 1;
constexpr uint8_t patternMenuItems =
    static_cast<uint8_t>(ClockMenu::PatternBack) - static_cast<uint8_t>(ClockMenu::PatternSwitch) + 1;

Encoder encoder(3, 2);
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
volatile bool encoderDirectionDirty = false;
bool encoderReversed = false;
uint8_t activeBank = 0;
uint8_t patternLengths[2] = {TriggerLooper::DefaultLength, TriggerLooper::DefaultLength};
bool switchQueued = false;
bool fillQueued = false;
uint8_t activeFillTracks = 0;
uint8_t fillTracks = TriggerLooper::AllTracks;
uint8_t fillEditTrack = 0;
uint8_t mutedTracks = 0;
uint8_t lastInputs;
uint8_t activeOutputs = 0;
uint8_t timerDivider = 0;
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
  uint8_t activeFillTracks;
  uint8_t fillTracks;
  uint8_t fillEditTrack;
  uint8_t mutedTracks;
  bool encoderReversed;
  Ratchet ratchet;
};
DisplayFrame displayFrame;

void setOutputs(uint8_t mask) {
  const uint8_t changed = activeOutputs ^ mask;
  if (!changed) {
    return;
  }
  for (uint8_t i = 0; i < TriggerLooper::TrackCount; ++i) {
    const uint8_t bit = uint8_t(1) << i;
    if (changed & bit) {
      const uint8_t level = (mask & bit) ? HIGH : LOW;
      digitalWrite(outputPins[i], level);
      digitalWrite(ledPins[i], level);
    }
  }
  activeOutputs = mask;
}

void preserveUndoSteps(uint8_t track, TriggerLooper::Steps steps) {
  if (activeBank == undoBank && track == undoTrack) {
    undoSteps &= ~steps;
  }
}

void markBankDirty(uint8_t bank) {
  dirtyBanks |= uint8_t(1) << bank;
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
  const uint32_t interval = useInternalClock ? internalClock.tempo.stepMicros : looper.clockPeriod();
  setOutputs(playback.start(now, mask, looper.step, interval,
                            ratchetBanks[activeBank], &ratchetBanks[alternateBank], activeFillTracks));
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
    digitalWrite(clockLedPin, (inputs & clockMask) ? HIGH : LOW);
  }
  if (!rising) {
    return;
  }

  const uint32_t now = micros();
  // Coincident edges advance CLK first, so an input hit can land on step 1.
  if (!useInternalClock && (rising & clockMask)) {
    advanceStep(now);
  }
  if (rising & recordMask) {
    if (looper.hit(now, noteBanks[activeBank])) {
      displayDirty = true;
    } else if (looper.mode == TriggerLooper::Play && !activeFillTracks && !switchQueued && availableFillTracks()) {
      fillQueued = true;
      displayDirty = true;
    }
  }
}

void toggleClockSource() {
  useInternalClock = !useInternalClock;
  internalClock.reset();
  looper.resetClockTiming();
  playback.reset();
  setOutputs(0);

  const bool startNow = transportRunning && useInternalClock && !looper.started;
  const bool clockLedOn = startNow || (transportRunning && !useInternalClock && (PINB & clockMask));
  digitalWrite(clockLedPin, clockLedOn ? HIGH : LOW);
  if (startNow) {
    advanceStep(micros());
  }
}

void toggleTransport() {
  transportRunning = !transportRunning;
  if (!transportRunning) {
    looper.rewind();
    internalClock.reset();
    clockLedRemaining = 0;
    playback.reset();
    fillQueued = false;
    activeFillTracks = 0;
    setOutputs(0);
    digitalWrite(clockLedPin, LOW);
  } else if (useInternalClock) {
    digitalWrite(clockLedPin, HIGH);
    advanceStep(micros());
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

bool editingRatchet(ClockMenu item) {
  return item >= ClockMenu::RatchetHits && item <= ClockMenu::RatchetCurve;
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
    } else if (clockMenu == ClockMenu::EncoderDirection) {
      encoderReversed = !encoderReversed;
      encoderDirectionDirty = true;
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
      looper.overdub = holdTicks >= longPressTicks;
      if (looper.overdub) {
        patternBeforeOverdub = noteBanks[activeBank][looper.track];
      }
      looper.mode = TriggerLooper::Armed;
    }
    displayDirty = true;
  }
}

ISR(TIMER1_COMPA_vect) {
  if (++timerDivider == timerTicksPerMs) {
    timerDivider = 0;
    if (clockLedRemaining && --clockLedRemaining == 0 && useInternalClock) {
      digitalWrite(clockLedPin, LOW);
    }
    if (transportRunning && useInternalClock && internalClock.tick()) {
      digitalWrite(clockLedPin, HIGH);
      advanceStep(micros());
    }
    scanButton();
  }
  if (playback.active()) {
    setOutputs(playback.update(micros()));
  }
}

void savePatternIfChanged() {
  if (!dirtyBanks) {
    return;
  }
  TriggerLooper::Pattern pattern;
  RatchetGrid settings;
  uint8_t bank;
  uint8_t length;
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    bank = (dirtyBanks & 1) ? 0 : 1;
    memcpy(pattern, noteBanks[bank], sizeof pattern);
    settings = ratchetBanks[bank];
    length = patternLengths[bank];
    dirtyBanks &= ~(uint8_t(1) << bank);
  }
  patternStorage.save(pattern, settings, bank, length);
}

void saveEncoderDirectionIfChanged() {
  if (!encoderDirectionDirty) {
    return;
  }
  bool reversed;
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    reversed = encoderReversed;
    encoderDirectionDirty = false;
  }
  PatternStorage::saveEncoderReversed(reversed);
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
      const long delta = encoderReversed ? -movementSinceRead : movementSinceRead;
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
  const uint8_t firstItem = selected == ClockMenu::Exit ? 1 : 0;
  for (uint8_t row = 0; row < PageOled::PageCount; ++row) {
    const uint8_t y = row * 8;
    if (!display.covers(y, 8)) {
      continue;
    }
    const ClockMenu item = static_cast<ClockMenu>(firstItem + row);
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
      case ClockMenu::EncoderDirection:
        display.print(frame.encoderReversed ? F(" Encoder Reverse") : F(" Encoder Normal"));
        break;
      case ClockMenu::Exit:
        display.print(F(" Back"));
        break;
      default:
        break;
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
    } else if (frame.activeFillTracks) {
      display.print(F("FILL"));
    } else if (frame.switchQueued) {
      display.print(F(" >> "));
      display.print(bankLetter(frame.bank ^ 1));
    } else if (frame.fillQueued) {
      display.print(F("FILL+"));
    } else {
      display.print(F("PLAY"));
    }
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
    display.setCursor(86, 1);
    display.print(F("INT "));
    display.print(frame.bpm);
  } else {
    display.setCursor(110, 1);
    display.print(F("EXT"));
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

  constexpr uint8_t gridX = 15;
  constexpr uint8_t cellWidth = 7;
  const uint8_t pageStep = editingSteps ? frame.editStep : view.started ? view.step : 0;
  const uint8_t firstStep = pageStep / stepsPerPage * stepsPerPage;
  const uint8_t lastStep = firstStep + stepsPerPage;
  if (view.started && view.step >= firstStep && view.step < lastStep &&
      !(editingSteps && frame.activeFillTracks)) {
    const uint8_t x = gridX + (view.step - firstStep) * cellWidth;
    if (editingSteps) {
      display.drawFastHLine(x, 10, 5, PageOled::White);
    } else {
      display.drawFastVLine(x + 2, 11, 51, PageOled::White);
    }
  }
  for (uint8_t track = 0; track < TriggerLooper::TrackCount; ++track) {
    const uint8_t y = 13 + track * 8;
    if (!display.covers(y - 1, 9)) {
      continue;
    }
    display.setCursor(0, y);
    display.print(track == view.track ? '>' : ' ');
    const bool muted = frame.mutedTracks & (uint8_t(1) << track);
    if (muted) {
      display.fillRect(6, y, 6, 8, PageOled::White);
      display.setTextColor(0);
    }
    display.print(track + 1);
    if (muted) {
      display.setTextColor(PageOled::White);
    }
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
    displayReady = display.begin();
    if (!displayReady) {
      return;
    }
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
      displayFrame.activeFillTracks = activeFillTracks;
      displayFrame.fillTracks = fillTracks;
      displayFrame.fillEditTrack = fillEditTrack;
      displayFrame.mutedTracks = mutedTracks;
      displayFrame.encoderReversed = encoderReversed;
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
  encoderReversed = PatternStorage::loadEncoderReversed();
  pinMode(clockPin, INPUT);
  pinMode(recordPin, INPUT);
  pinMode(buttonPin, INPUT_PULLUP);
  pinMode(clockLedPin, OUTPUT);
  for (uint8_t track = 0; track < TriggerLooper::TrackCount; ++track) {
    pinMode(outputPins[track], OUTPUT);
    pinMode(ledPins[track], OUTPUT);
    digitalWrite(outputPins[track], LOW);
    digitalWrite(ledPins[track], LOW);
  }

  for (uint8_t bank = 0; bank < 2; ++bank) {
    patternLengths[bank] = patternStorage.load(noteBanks[bank], ratchetBanks[bank], bank);
    if (patternStorage.needsMigration(bank)) {
      patternStorage.save(noteBanks[bank], ratchetBanks[bank], bank, patternLengths[bank]);
    }
  }

  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    lastInputs = PINB & (clockMask | recordMask);
    digitalWrite(clockLedPin, (lastInputs & clockMask) ? HIGH : LOW);
    PCIFR = _BV(PCIF0);
    PCMSK0 = clockMask | recordMask;
    PCICR |= _BV(PCIE0);

    // Service ratchets every 250 us and keep the clock and debounce on 1 ms ticks.
    TCCR1A = 0;
    TCCR1B = 0;
    TCNT1 = 0;
    OCR1A = F_CPU / 8 / (1000 * timerTicksPerMs) - 1;
    TIFR1 = _BV(OCF1A);
    TIMSK1 = _BV(OCIE1A);
    TCCR1B = _BV(WGM12) | _BV(CS11);
  }

  Wire.begin();
#ifdef WIRE_HAS_TIMEOUT
  Wire.setWireTimeout(3000, true);
#endif
  display.setTextColor(PageOled::White);
  display.setTextWrap(false);
}

void loop() {
  saveEncoderDirectionIfChanged();
  savePatternIfChanged();
  updateEncoder();
  updateDisplay();
}
