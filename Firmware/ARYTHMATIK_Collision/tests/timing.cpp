// SPDX-FileCopyrightText: 2026 s0ca
// SPDX-License-Identifier: MIT

#include "../Collision.h"
#include <assert.h>

using namespace Collision;

void testCaptureQueue() {
  FrontQueue queue;
  for (uint8_t index = 0; index < capacity; ++index) {
    assert(queue.push({index, clk, 20}));
  }
  assert(queue.peak == 32);
  assert(!queue.push({32, rst, 20}));
  for (uint8_t index = 0; index < capacity; ++index) {
    assert(queue.pop().tick == index);
    assert(queue.push({uint32_t(100 + index), rst, 5}));
  }
  assert(queue.pop().windowMs == 5);
  queue.clear();
  assert(!queue.size && queue.peak == 32);
}

void testMeetings() {
  Events events;
  assert(events.accept({0, clk | rst, 20}));
  assert(events.size == 1 && events.entries[0].outputs == 0x21);
  events.clear();
  assert(events.accept({32, rst, 20}));
  assert(events.accept({32 + 5000, clk, 5}));
  assert(events.size == 1);
  assert(events.entries[0].due() == 5032 && events.entries[0].outputs == 0x31);
  events.clear();
  assert(events.accept({0, clk, 20}));
  assert(events.accept({5001, rst, 20}));
  assert(events.size == 2);
  assert(Events::isolated(events.entries[0].input) == 0x22);
  assert(Events::isolated(events.entries[1].input) == 0x24);
}

void testBurstAndWindowChange() {
  Events events;
  assert(events.accept({0, clk, 20}));
  assert(events.accept({1000, clk, 20}));
  assert(events.accept({2000, clk, 20}));
  assert(events.accept({2250, rst, 5}));
  assert(events.accept({2500, rst, 5}));
  assert(events.entries[events.earliest()].due() == 5000);
  assert(events.entries[0].outputs == 0x29);
  assert(events.entries[1].outputs == 0x29 && events.entries[1].due() == 6000);
  assert(events.entries[2].outputs == 0 && events.entries[2].due() == 7000);
  events.clear();
  assert(events.accept({0, clk, 20}));
  assert(events.accept({2500, clk, 5}));
  assert(events.accept({3000, rst, 5}));
  assert(events.entries[0].outputs == 0x29 && events.entries[0].due() == 5000);
  assert(events.entries[events.earliest()].due() == 3750);
  events.clear();
  assert(events.accept({0, clk, 5}));
  assert(events.accept({1251, rst, 20}));
  assert(events.size == 2 && events.entries[0].due() == 1250);
}

void testRecoveryAndPulses() {
  Events events;
  for (uint8_t index = 0; index < capacity; ++index) {
    assert(events.accept({index, clk, 20}));
  }
  assert(!events.accept({32, clk, 20}));
  Recovery recovery;
  recovery.start(UINT32_MAX - 100, 20);
  assert(!recovery.resume(10));
  recovery.last = 10;
  assert(!recovery.resume(5009));
  assert(recovery.resume(5010) && recovery.count == 1);

  Pulse pulse;
  assert(!pulse.skips(5000));
  pulse.state = PulseState::High;
  pulse.nominalStart = 5000;
  assert(pulse.skips(5500));
  assert(!pulse.skips(5750));
  pulse.nominalStart = UINT32_MAX - 500;
  assert(pulse.skips(248));
  assert(!pulse.skips(249));

  events.clear();
  assert(events.accept({UINT32_MAX - 1000, clk, 20}));
  assert(events.accept({3999, rst, 20}));
  assert(events.size == 1 && events.entries[0].outputs == 0x29);
}

int main() {
  testCaptureQueue();
  testMeetings();
  testBurstAndWindowChange();
  testRecoveryAndPulses();
}
