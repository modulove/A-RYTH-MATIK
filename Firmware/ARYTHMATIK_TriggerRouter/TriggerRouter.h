// SPDX-FileCopyrightText: 2026 s0ca
// SPDX-License-Identifier: MIT

#pragma once

#include <stdint.h>

class TriggerRouter {
 public:
  enum class Mode : uint8_t { Groups, Steps, Interval, Switch, Random, Count };

  static constexpr uint8_t OutputCount = 6;
  static constexpr uint8_t MaxSteps = 16;
  static constexpr uint8_t MaxGroup = 16;
  static constexpr uint8_t MaxWeight = 16;
  static constexpr uint16_t MinThresholdMs = 5;
  static constexpr uint16_t MaxThresholdMs = 1000;
  static constexpr uint16_t ThresholdIncrementMs = 5;

  Mode mode = Mode::Groups;
  uint8_t groups[OutputCount] = {2, 1, 3, 0, 0, 0};
  uint8_t weights[OutputCount] = {1, 1, 1, 1, 1, 1};
  uint8_t steps[MaxSteps] = {1, 2, 3, 4, 5, 6};
  uint8_t length = 6;
  uint8_t switchOutputs = OutputCount;
  uint8_t switchOutput = 1;
  uint8_t lastOutput = 0;
  bool hasPlayed = false;
  bool hasInterval = false;
  bool avoidRepeat = true;

  void selectMode(Mode nextMode) {
    mode = nextMode;
    reset();
  }

  void reset() {
    groupOutput = 0;
    groupHits = 0;
    step = 0;
    switchOutput = 1;
    hasPlayed = false;
    hasInterval = false;
    havePreviousClock = false;
  }

  void onReset() {
    if (mode == Mode::Switch) {
      switchOutput = switchOutput == switchOutputs ? 1 : switchOutput + 1;
    } else {
      reset();
    }
  }

  void setGroup(uint8_t index, uint8_t hits) {
    if (groups[index] == hits) {
      return;
    }
    groups[index] = hits;
    groupOutput = 0;
    groupHits = 0;
  }

  void setLength(uint8_t newLength) {
    length = newLength;
    if (step >= length) {
      step = 0;
    }
  }

  void setSwitchOutputs(uint8_t count) {
    switchOutputs = count;
    if (switchOutput > count) {
      switchOutput = 1;
    }
  }

  uint16_t thresholdMs(uint8_t index) const {
    return thresholdsUs[index] / 1000UL;
  }

  void setThresholdMs(uint8_t index, uint16_t milliseconds) {
    thresholdsUs[index] = uint32_t(milliseconds) * 1000UL;
  }

  uint16_t lastIntervalMs() const {
    return lastIntervalUs / 1000UL;
  }

  uint8_t nextOutput() const {
    switch (mode) {
      case Mode::Groups: {
        const uint8_t output = nextGroup();
        return output == OutputCount ? 0 : output + 1;
      }
      case Mode::Steps:
        return steps[step];
      case Mode::Switch:
        return switchOutput;
      default:
        return 0;
    }
  }

  uint8_t onClock(uint32_t now) {
    uint8_t output = 0;
    if (mode == Mode::Interval) {
      output = intervalOutput(now);
    } else if (mode == Mode::Random) {
      output = randomOutput(now);
    } else {
      output = nextOutput();
      if (mode == Mode::Groups && output) {
        groupOutput = output - 1;
        if (++groupHits == groups[groupOutput]) {
          groupOutput = nextGroupIndex(groupOutput);
          groupHits = 0;
        }
      } else if (mode == Mode::Steps && ++step == length) {
        step = 0;
      }
    }
    lastOutput = output;
    hasPlayed = true;
    return output;
  }

  void expirePreviousClock(uint32_t now) {
    if (havePreviousClock && uint32_t(now - previousClock) >= IntervalTimeoutUs) {
      havePreviousClock = false;
    }
  }

 private:
  static constexpr uint32_t IntervalTimeoutUs = 10000000UL;
  static constexpr uint32_t InitialRandomState = 0xA341316CUL;
  uint32_t randomState = InitialRandomState;
  bool randomSeeded = false;
  uint32_t previousClock = 0;
  uint32_t lastIntervalUs = 0;
  uint32_t thresholdsUs[OutputCount - 1] = {35000, 70000, 120000, 200000, 350000};
  bool havePreviousClock = false;
  uint8_t groupOutput = 0;
  uint8_t groupHits = 0;
  uint8_t step = 0;

  static uint8_t nextGroupIndex(uint8_t index) {
    return index == OutputCount - 1 ? 0 : index + 1;
  }

  uint8_t nextGroup() const {
    uint8_t candidate = groupOutput;
    for (uint8_t checked = 0; checked < OutputCount; ++checked) {
      if (groups[candidate]) {
        return candidate;
      }
      candidate = nextGroupIndex(candidate);
    }
    return OutputCount;
  }

  uint8_t intervalOutput(uint32_t now) {
    expirePreviousClock(now);
    const uint32_t elapsed = now - previousClock;
    hasInterval = havePreviousClock;
    previousClock = now;
    havePreviousClock = true;
    if (!hasInterval) {
      return OutputCount;
    }
    lastIntervalUs = elapsed;
    for (uint8_t i = 0; i < OutputCount - 1; ++i) {
      if (elapsed < thresholdsUs[i]) {
        return i + 1;
      }
    }
    return OutputCount;
  }

  uint8_t randomOutput(uint32_t now) {
    uint8_t total = 0;
    for (uint8_t weight : weights) {
      total += weight;
    }
    if (!total) {
      return 0;
    }

    uint8_t excluded = 0;
    if (avoidRepeat && hasPlayed && lastOutput) {
      const uint8_t previousWeight = weights[lastOutput - 1];
      if (previousWeight == total) {
        return lastOutput;  // A single enabled output still plays every hit.
      }
      excluded = lastOutput;
      total -= previousWeight;
    }

    if (!randomSeeded) {
      randomState ^= now;
      if (!randomState) {
        randomState = InitialRandomState;
      }
      randomSeeded = true;
    }
    randomState ^= randomState << 13;
    randomState ^= randomState >> 17;
    randomState ^= randomState << 5;
    // Scale the high 16 bits into the available weight range.
    uint8_t ticket = ((randomState >> 16) * total) >> 16;
    for (uint8_t index = 0; index < OutputCount; ++index) {
      if (index + 1 == excluded) {
        continue;
      }
      if (ticket < weights[index]) {
        return index + 1;
      }
      ticket -= weights[index];
    }
    return 0;
  }
};
