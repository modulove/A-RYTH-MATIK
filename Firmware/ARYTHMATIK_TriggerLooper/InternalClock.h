// SPDX-FileCopyrightText: 2026 s0ca
// SPDX-License-Identifier: MIT

#pragma once

#include <stdint.h>

// Internal tempo, four steps per beat. The steps are played by Timer1 compare B (the sketch),
// which counts in 0.5 us ticks: each step is scheduled from the previous one, so the tempo is
// exact and never drifts.
class InternalClock {
 public:
  static constexpr uint8_t MinBpm = 40;
  static constexpr uint8_t MaxBpm = 240;

  struct Tempo {
    explicit Tempo(uint8_t bpm = 120)
        : bpm(bpm), stepMicros(15000000UL / bpm), stepTicks(30000000UL / bpm) {}

    uint8_t bpm;
    uint32_t stepMicros;
    uint32_t stepTicks;  // Timer1 ticks of 0.5 us
  };

  Tempo tempo;
};
