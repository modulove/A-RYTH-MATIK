// SPDX-FileCopyrightText: 2026 s0ca
// SPDX-License-Identifier: MIT

#pragma once

#include <stdint.h>

namespace Collision {

constexpr uint8_t capacity = 32;
constexpr uint8_t clk = 1;
constexpr uint8_t rst = 2;
constexpr uint16_t ticksPerMs = 250;
constexpr uint16_t highTicks = 2 * ticksPerMs;
constexpr uint16_t lowTicks = ticksPerMs;

inline bool before(uint32_t left, uint32_t right) {
  return static_cast<int32_t>(left - right) < 0;
}

inline void increment(uint16_t& count) {
  if (count != UINT16_MAX) {
    ++count;
  }
}

struct Front {
  uint32_t tick;
  uint8_t inputs;
  uint8_t windowMs;
};

struct FrontQueue {
  Front entries[capacity];
  uint8_t head = 0;
  uint8_t size = 0;
  uint8_t peak = 0;

  bool push(Front front) {
    if (size == capacity) {
      return false;
    }
    entries[(head + size) & (capacity - 1)] = front;
    if (++size > peak) {
      peak = size;
    }
    return true;
  }

  Front pop() {
    const Front front = entries[head];
    head = (head + 1) & (capacity - 1);
    --size;
    return front;
  }

  void clear() {
    head = size = 0;
  }
};

struct Event {
  uint32_t first;
  uint16_t window;
  uint8_t input;
  uint8_t outputs;

  uint32_t due() const {
    return first + window;
  }
};

struct Events {
  Event entries[capacity];
  uint8_t size = 0;

  bool accept(Front front) {
    return (!(front.inputs & clk) || acceptOne(front, clk)) &&
           (!(front.inputs & rst) || acceptOne(front, rst));
  }

  uint8_t earliest() const {
    uint8_t next = 0;
    for (uint8_t index = 1; index < size; ++index) {
      if (before(entries[index].due(), entries[next].due()) ||
          (entries[index].due() == entries[next].due() &&
           before(entries[index].first, entries[next].first))) {
        next = index;
      }
    }
    return next;
  }

  void remove(uint8_t index) {
    entries[index] = entries[--size];
  }

  void clear() {
    size = 0;
  }

  static uint8_t isolated(uint8_t input) {
    return (input == clk ? 0x02 : 0x04) | 0x20;
  }

 private:
  bool acceptOne(Front front, uint8_t input) {
    uint8_t match = size;
    for (uint8_t index = 0; index < size; ++index) {
      const Event& event = entries[index];
      if (event.outputs || event.input == input || before(event.due(), front.tick)) {
        continue;
      }
      if (match == size || before(event.first, entries[match].first)) {
        match = index;
      }
    }
    if (match != size) {
      Event& event = entries[match];
      const uint8_t order = event.first == front.tick ? 0 : (event.input == clk ? 0x08 : 0x10);
      event.outputs = 0x21 | order;
      return true;
    }
    if (size == capacity) {
      return false;
    }
    entries[size++] = {front.tick, uint16_t(front.windowMs * ticksPerMs), input, 0};
    return true;
  }
};

struct Recovery {
  uint32_t last = 0;
  uint16_t quietTicks = 0;
  uint16_t count = 0;
  bool active = false;

  void start(uint32_t lastFront, uint8_t windowMs) {
    last = lastFront;
    quietTicks = windowMs * ticksPerMs;
    active = true;
    increment(count);
  }

  bool resume(uint32_t now) {
    if (active && !before(now, last + quietTicks)) {
      active = false;
    }
    return !active;
  }
};

enum class PulseState : uint8_t { Idle, High, Gap };

struct Pulse {
  uint32_t deadline = 0;
  uint32_t nominalStart = 0;
  PulseState state = PulseState::Idle;

  bool skips(uint32_t due) const {
    return state != PulseState::Idle && before(due, nominalStart + highTicks + lowTicks);
  }
};

}
