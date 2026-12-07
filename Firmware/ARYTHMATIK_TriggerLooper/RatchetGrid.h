// SPDX-FileCopyrightText: 2026 s0ca
// SPDX-License-Identifier: MIT

#pragma once

#include "TriggerLooper.h"

struct Ratchet {
  uint8_t hits;
  uint8_t quarters;
  bool accelerating;
};

struct RatchetGrid {
  uint8_t data[TriggerLooper::TrackCount][TriggerLooper::StepCount] = {};

  Ratchet get(uint8_t track, uint8_t step) const {
    const uint8_t value = data[track][step];
    return {uint8_t((value & 0x0F) + 1), uint8_t(4 - ((value >> 4) & 3)),
            (value & 0x40) != 0};
  }

  void set(uint8_t track, uint8_t step, Ratchet ratchet) {
    data[track][step] = (ratchet.hits - 1) | ((4 - ratchet.quarters) << 4) |
                        (ratchet.accelerating ? 0x40 : 0);
  }
};
