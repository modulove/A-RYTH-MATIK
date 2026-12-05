#pragma once

#include "RatchetGrid.h"

class RatchetPlayback {
 public:
  void reset() {
    pending = 0;
    high = 0;
  }

  bool active() const {
    return pending != 0;
  }

  uint8_t cancelTrack(uint8_t track) {
    const uint8_t bit = uint8_t(1) << track;
    pending &= ~bit;
    high &= ~bit;
    return high;
  }

  uint8_t start(uint32_t now, uint8_t mask, uint8_t step, uint32_t interval,
                const RatchetGrid& grid, const RatchetGrid* fill = nullptr, uint8_t fillTracks = 0) {
    startedAt = now;
    const uint8_t previousHigh = high;
    pending = mask;
    high = mask & ~previousHigh;

    if (!fill) {
      fillTracks = 0;
    }
    for (uint8_t track = 0; track < TriggerLooper::TrackCount; ++track) {
      const uint8_t bit = uint8_t(1) << track;
      if (!(mask & bit)) {
        continue;
      }
      const RatchetGrid& settings = (fillTracks & bit) ? *fill : grid;
      const Ratchet ratchet = settings.get(track, step);
      uint8_t hits = ratchet.hits;
      uint32_t spacing = 0;
      if (hits > 1) {
        const uint32_t window = interval / 4 * ratchet.quarters;
        const uint32_t capacity = window / MinSpacing;
        if (hits > capacity) {
          hits = capacity ? uint8_t(capacity) : 1;
        }
        spacing = window / hits;
      }

      Channel& channel = channels[track];
      channel.gap = spacing;
      channel.gapDecrease = 0;
      channel.width = TriggerWidth;
      if (hits > 1) {
        uint32_t shortestGap = spacing;
        if (ratchet.accelerating && hits > 2) {
          const uint32_t headroom = spacing - MinSpacing;
          const uint32_t halfSpacing = spacing / 2;
          const uint32_t swing = headroom < halfSpacing ? headroom : halfSpacing;
          channel.gapDecrease = 2 * swing / (hits - 2);
          const uint32_t variation = channel.gapDecrease * (hits - 2);
          channel.gap += (variation + 1) / 2;
          shortestGap = channel.gap - variation;
        }
        if (shortestGap / 2 < TriggerWidth) {
          channel.width = shortestGap / 2;
        }
      }

      // If an early CLK edge cut a high pulse, leave a low interval first.
      const bool startsHigh = high & bit;
      channel.due = startsHigh ? channel.width : TimerResolution;
      channel.remaining = startsHigh ? hits - 1 : hits;
    }
    return high;
  }

  uint8_t update(uint32_t now) {
    const uint32_t elapsed = now - startedAt;
    for (uint8_t track = 0; track < TriggerLooper::TrackCount; ++track) {
      const uint8_t bit = uint8_t(1) << track;
      Channel& channel = channels[track];
      if (!(pending & bit) || elapsed < channel.due) {
        continue;
      }
      if (high & bit) {
        high &= ~bit;
        if (channel.remaining) {
          channel.due += channel.gap - channel.width;
          if (channel.remaining > 1) {
            channel.gap -= channel.gapDecrease;
          }
        } else {
          pending &= ~bit;
        }
      } else {
        high |= bit;
        --channel.remaining;
        channel.due += channel.width;
      }
    }
    return high;
  }

 private:
  static constexpr uint16_t MinSpacing = 750;
  static constexpr uint16_t TimerResolution = 250;
  static constexpr uint16_t TriggerWidth = 10000;

  struct Channel {
    uint32_t due;
    uint32_t gap;
    uint32_t gapDecrease;
    uint16_t width;
    uint8_t remaining;
  };
  Channel channels[TriggerLooper::TrackCount] = {};
  uint32_t startedAt = 0;
  uint8_t pending = 0;
  uint8_t high = 0;
};
