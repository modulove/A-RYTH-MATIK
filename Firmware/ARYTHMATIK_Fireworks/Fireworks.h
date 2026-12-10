// Fireworks: the show. Rockets, bursts and sparks in fixed point, the events for the outputs, and
// drawing into one 8-pixel page of the display. No hardware access, so the same code also runs on a
// computer.
//
// Units: positions in 1/64 px, speeds in 1/64 px per tick, one tick = 20 ms (50 per second).
#pragma once

#include <stdint.h>
#ifdef __AVR__
#include <avr/pgmspace.h>
#else
#define PROGMEM
#define pgm_read_byte(p) (*(const uint8_t *)(p))
#endif

namespace fw {

constexpr uint8_t Width = 128;
constexpr uint8_t Height = 64;
constexpr uint8_t MaxParticles = 100;
constexpr uint8_t MaxRockets = 6;
constexpr uint8_t Rates = 10;
constexpr int16_t Off = -32768;  // rocket slot not in use

// Shell kinds. Mixed (setting only) picks one at random for every rocket.
enum Kind : uint8_t { Peony, Ring, Willow, Crackler, Kinds };
enum Shells : uint8_t { MixedShells, PeonyShells, RingShells, WillowShells, CrackleShells, ShellChoices };
enum Sizes : uint8_t { SmallSizes, MixedSizes, LargeSizes, SizeChoices };

// The events, one per output. events[Launch] = the rocket's rise time in ticks; the bursts and
// Bang = the burst's size, 1 small .. 3 large; Crackle = 1.
enum Event : uint8_t { Launch, BurstLeft, BurstMiddle, BurstRight, Crackle, Bang, Events };

constexpr uint8_t Popped = 0x08;  // in Particle::kind: a crackle spark that has popped

struct Particle {
  int16_t x, y;
  int8_t vx, vy;
  uint8_t life;  // ticks left; 0 = not in use
  uint8_t kind;  // Kind, plus Popped
};

struct Rocket {
  int16_t x, y;  // y == Off: not in use
  int8_t vx, vy;
  uint8_t kind, size;
};

namespace tables {
const int8_t sine[64] PROGMEM = {
  0, 12, 25, 37, 49, 60, 71, 81, 90, 98, 106, 112, 117, 122, 125, 126,
  127, 126, 125, 122, 117, 112, 106, 98, 90, 81, 71, 60, 49, 37, 25, 12,
  0, -12, -25, -37, -49, -60, -71, -81, -90, -98, -106, -112, -117, -122, -125, -126,
  -127, -126, -125, -122, -117, -112, -106, -98, -90, -81, -71, -60, -49, -37, -25, -12
};
// Mean ticks between two launches, rate 1..10: one every 4 s .. four a second.
const uint8_t launchGap[Rates] PROGMEM = { 200, 150, 110, 85, 65, 50, 38, 28, 20, 14 };
// Small, medium, large bursts: sparks and their speed (the burst's radius is about speed / 4 px).
const uint8_t burstCount[3] PROGMEM = { 18, 28, 40 };
const uint8_t burstSpeed[3] PROGMEM = { 52, 74, 96 };
// Life of a spark of each kind: base + 0..span ticks.
const uint8_t lifeBase[4] PROGMEM = { 50, 45, 110, 38 };
const uint8_t lifeSpan[4] PROGMEM = { 20, 10, 30, 14 };
}  // namespace tables

class Show {
 public:
  Particle particles[MaxParticles];
  Rocket rockets[MaxRockets];
  uint8_t rate = 4;              // 1..Rates: how often rockets go up
  uint8_t shells = MixedShells;  // Shells
  uint8_t sizes = MixedSizes;    // Sizes
  bool autoLaunch = true;        // false: rockets go up only on launch()

  // Starts the show from `seed`: the same seed and settings give the same show.
  void begin(uint16_t seed) {
    rng = seed ? seed : 0xACE1;
    frame = 0;
    clear();
    nextLaunch = 10;
  }

  // Everything in the sky is gone at once.
  void clear() {
    for (uint8_t i = 0; i < MaxParticles; ++i) {
      particles[i].life = 0;
    }
    for (uint8_t r = 0; r < MaxRockets; ++r) {
      rockets[r].y = Off;
    }
    finaleLeft = 0;
  }

  // One rocket now, of the kind and size the settings choose.
  void launch(uint8_t *events) {
    launchRocket(events, pickKind(), pickSize());
  }

  // A quick barrage of medium and large shells, a pause, then one large peony.
  void finale() {
    finaleLeft = 8;
    finaleWait = 1;
  }

  // One step (20 ms). For every event that happened, events[e] is raised (see Event).
  void tick(uint8_t *events) {
    ++frame;
    if (finaleLeft) {
      if (--finaleWait == 0) {
        const bool last = finaleLeft == 1;
        if (launchRocket(events, last ? Peony : pickKind(), last ? 2 : 1 + (rand8() & 1))) {
          finaleWait = finaleLeft == 2 ? 45 : 6 + rand8() % 7;  // a pause before the last one
          --finaleLeft;
        } else {
          finaleWait = 1;  // no rocket free: the next tick
        }
      }
    } else if (autoLaunch) {
      if (nextLaunch) {
        --nextLaunch;
      } else {
        launch(events);
        const uint8_t gap = pgm_read_byte(&tables::launchGap[rate - 1]);
        nextLaunch = gap / 2 + rand16() % gap;
      }
    }

    for (uint8_t r = 0; r < MaxRockets; ++r) {
      Rocket &k = rockets[r];
      if (k.y == Off) {
        continue;
      }
      k.x += k.vx;
      k.y += k.vy;
      ++k.vy;  // gravity
      if (k.vy >= -6) {  // nearly at the top: burst
        burst(events, k);
        k.y = Off;
      }
    }

    for (uint8_t i = 0; i < MaxParticles; ++i) {
      Particle &p = particles[i];
      if (!p.life) {
        continue;
      }
      --p.life;
      const uint8_t kind = p.kind & 7;
      // Air drag (dithered, so slow sparks don't drift off sideways) and gravity.
      const uint8_t shift = kind == Willow ? 3 : 4;
      const uint8_t dither = (frame + i * 5) & ((1 << shift) - 1);
      p.vx -= (p.vx + dither) >> shift;
      p.vy -= (p.vy + dither) >> shift;
      ++p.vy;
      p.x += p.vx;
      p.y += p.vy;
      if (p.x < 0 || p.x >= Width * 64 || p.y >= Height * 64) {
        p.life = 0;
        continue;
      }
      if (kind == Crackler && p.life == 4) {
        p.kind |= Popped;
        note(events, Crackle, 1);
      }
    }
  }

  // Draws everything that reaches into the page whose top row is `top` (0, 8, .. 56) into
  // `columns` (128 bytes, bit 0 = top row of the page).
  void drawPage(uint8_t *columns, uint8_t top) const {
    Page page = { columns, top };
    for (uint8_t i = 0; i < MaxParticles; ++i) {
      const Particle &p = particles[i];
      if (!p.life) {
        continue;
      }
      const int16_t px = p.x >> 6;
      const int16_t py = p.y >> 6;
      if (py < int16_t(top) - 7 || py > int16_t(top) + 14) {
        continue;
      }
      if (p.kind & Popped) {  // a crackle: a small flash
        page.plot(px, py);
        page.plot(px - 1, py);
        page.plot(px + 1, py);
        page.plot(px, py - 1);
        page.plot(px, py + 1);
        continue;
      }
      if ((p.life <= 10 && ((frame + i) & 3)) || (p.life <= 22 && ((frame ^ i) & 1))) {
        continue;  // burning out: flicker, then the last sparkles
      }
      page.plot(px, py);
      page.plot((p.x - p.vx * 3) >> 6, (p.y - p.vy * 3) >> 6);  // a streak while it is fast
      if ((p.kind & 7) == Willow) {
        page.plot((p.x - p.vx * 6) >> 6, (p.y - p.vy * 6) >> 6);
      }
    }
    for (uint8_t r = 0; r < MaxRockets; ++r) {
      const Rocket &k = rockets[r];
      if (k.y == Off) {
        continue;
      }
      page.plot(k.x >> 6, k.y >> 6);
      for (uint8_t t = 1; t <= 3; ++t) {  // a sparkling trail
        if ((frame + t) % 3) {
          page.plot((k.x - k.vx * 2 * t) >> 6, (k.y - k.vy * 2 * t) >> 6);
        }
      }
    }
  }

  uint8_t rand8() {
    return uint8_t(rand16() >> 8);
  }

  // xorshift16: fast on an 8-bit chip.
  uint16_t rand16() {
    rng ^= rng << 7;
    rng ^= rng >> 9;
    rng ^= rng << 8;
    return rng;
  }

 private:
  uint16_t rng = 0xACE1;
  uint8_t frame = 0;
  uint8_t nextLaunch = 10;
  uint8_t nextFree = 0;
  uint8_t finaleLeft = 0;
  uint8_t finaleWait = 0;

  struct Page {
    uint8_t *columns;
    uint8_t top;
    void plot(int16_t x, int16_t y) const {
      const uint8_t row = uint8_t(y - top);
      if (row < 8 && uint16_t(x) < Width) {
        columns[x] |= uint8_t(1) << row;
      }
    }
  };

  static void note(uint8_t *events, Event e, uint8_t value) {
    if (events[e] < value) {
      events[e] = value;
    }
  }

  static int8_t sine(uint8_t a) {
    return pgm_read_byte(&tables::sine[a & 63]);
  }

  Kind pickKind() {
    if (shells != MixedShells) {
      return Kind(shells - 1);
    }
    const uint8_t r = rand8();
    return r < 100 ? Peony : r < 150 ? Ring : r < 200 ? Willow : Crackler;
  }

  uint8_t pickSize() {
    if (sizes != MixedSizes) {
      return sizes == SmallSizes ? 0 : 2;
    }
    const uint8_t r = rand8();
    return r < 90 ? 0 : r < 190 ? 1 : 2;
  }

  bool launchRocket(uint8_t *events, Kind kind, uint8_t size) {
    for (uint8_t r = 0; r < MaxRockets; ++r) {
      Rocket &k = rockets[r];
      if (k.y != Off) {
        continue;
      }
      // From the bottom edge, slightly slanted.
      k.x = int16_t(16 + rand8() % 97) << 6;
      k.y = (Height - 1) << 6;
      k.vx = int8_t(rand8() % 13) - 6;
      k.vy = -int8_t(64 + rand8() % 21);
      k.kind = kind;
      k.size = size;
      note(events, Launch, uint8_t(-k.vy - 6));
      return true;
    }
    return false;  // all rockets are in the air
  }

  // A free spark, or none when all are in the air.
  Particle *alloc() {
    for (uint8_t n = 0; n < MaxParticles; ++n) {
      const uint8_t i = nextFree + n < MaxParticles ? nextFree + n : nextFree + n - MaxParticles;
      if (!particles[i].life) {
        nextFree = i + 1 < MaxParticles ? i + 1 : 0;
        return &particles[i];
      }
    }
    return nullptr;
  }

  void burst(uint8_t *events, const Rocket &k) {
    const int16_t px = k.x >> 6;
    const uint8_t third = px < 0 ? 0 : px > Width - 1 ? 2 : (px * 3) >> 7;
    note(events, Event(BurstLeft + third), k.size + 1);
    note(events, Bang, k.size + 1);
    const uint8_t count = pgm_read_byte(&tables::burstCount[k.size]);
    const uint8_t speed = pgm_read_byte(&tables::burstSpeed[k.size]);
    const uint8_t turn = rand8();
    for (uint8_t n = 0; n < count; ++n) {
      Particle *p = alloc();
      if (!p) {
        return;
      }
      uint8_t angle, s;
      if (k.kind == Ring) {
        angle = turn + uint16_t(n) * 64 / count;
        s = speed;
      } else if (k.kind == Willow) {
        angle = rand8();
        s = speed * 5 / 8 + rand8() % (speed / 4);
      } else {
        angle = rand8();
        s = speed * 3 / 4 + rand8() % (speed / 4 + 1);
      }
      p->x = k.x;
      p->y = k.y;
      p->vx = int8_t((int16_t(s) * sine(angle + 16)) >> 7) + k.vx / 2;
      p->vy = int8_t((int16_t(s) * sine(angle)) >> 7);
      p->life = pgm_read_byte(&tables::lifeBase[k.kind]) + rand8() % (pgm_read_byte(&tables::lifeSpan[k.kind]) + 1);
      p->kind = k.kind;
    }
  }
};

}  // namespace fw
