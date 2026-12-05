#pragma once

#include <stdint.h>

class InternalClock {
 public:
  static constexpr uint8_t MinBpm = 40;
  static constexpr uint8_t MaxBpm = 240;

  struct Tempo {
    explicit Tempo(uint8_t bpm = 120) : bpm(bpm), stepMicros(15000000UL / bpm) {}

    uint8_t bpm;
    uint32_t stepMicros;
  };

  Tempo tempo;

  void reset() {
    phase = 0;
  }

  // Called every millisecond. Keep the fractional remainder between 16ths.
  bool tick() {
    constexpr uint16_t MillisecondsPerMinute = 60000;
    constexpr uint8_t StepsPerBeat = 4;
    phase += uint16_t(tempo.bpm) * StepsPerBeat;
    if (phase < MillisecondsPerMinute) {
      return false;
    }
    phase -= MillisecondsPerMinute;
    return true;
  }

 private:
  uint16_t phase = 0;
};
