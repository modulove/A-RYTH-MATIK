// Snowfall: the snow. Flakes, wind and gusts in fixed point, the events for the outputs (a flake
// appears, a flake leaves at the bottom, left or right), and drawing into one 8-pixel page of the
// display. No hardware access, so the same code also runs on a computer.
#pragma once

#include <stdint.h>
#ifdef __AVR__
#include <avr/pgmspace.h>
#else
#define PROGMEM
#define pgm_read_byte(p) (*(const uint8_t *)(p))
#endif

namespace snow {

constexpr uint8_t Width = 128;
constexpr uint8_t Height = 64;
constexpr uint8_t MaxFlakes = 96;
constexpr int16_t Parked = -32768;  // flake not in use (the number of flakes was turned down)
constexpr int16_t WindMax = 128;    // 1/256 px per tick: 0.5 px per tick = 50 px/s
constexpr uint8_t SizeMixes = 5;
constexpr int16_t XOffset = 64;     // x is stored 64 px to the right: -64..191 px fit in 16 bits
constexpr uint8_t Seen = 0x80;      // in Flake::vy: the flake has been on the screen

// Shapes, small to big: a dot, 2x2, a plus (3x3), a star (5x5). The fall speed gives the shape:
// bigger flakes fall faster.
enum Shape : uint8_t { Dot, Small, Plus, Star };

// The events, one per output: where flakes leave the screen, and new flakes.
enum Event : uint8_t { BottomLeft, BottomMiddle, BottomRight, LeftEdge, RightEdge, NewFlake, Events };

struct Flake {
  uint16_t x;  // 1/256 px, XOffset added
  int16_t y;   // 1/256 px, centre of the shape; Parked = not in use
  uint8_t vy;  // fall speed in 1/256 px per tick (bits 0-6), Seen (bit 7)
  uint8_t ph;  // wobble phase
};

inline Shape shapeOf(uint8_t vy) {
  vy &= 0x7F;
  return vy < 36 ? Dot : vy < 52 ? Small : vy < 68 ? Plus : Star;
}

namespace tables {
// Fall speed of each shape: base + 0..span (1/256 px per tick). At 100 ticks/s a dot needs about
// 6 s from top to bottom, a star about 2 s.
const uint8_t speedBase[4] PROGMEM = { 22, 36, 52, 68 };
const uint8_t speedSpan[4] PROGMEM = { 13, 15, 15, 14 };
// Sideways wobble: small flakes flutter more.
const uint8_t wobble[4] PROGMEM = { 56, 44, 32, 24 };
// How much of the wind moves each shape, in quarters.
const uint8_t windQuarters[4] PROGMEM = { 4, 4, 3, 3 };
// Size mixes: share of dots, small and plus flakes out of 128 (cumulative); the rest are stars.
const uint8_t mix[SizeMixes][3] PROGMEM = {
  { 109, 128, 128 },  // 0 fine: 85 % dots, 15 % small
  { 77, 115, 128 },   // 1
  { 51, 96, 122 },    // 2 (default) 40 / 35 / 20 / 5 %
  { 26, 70, 109 },    // 3
  { 6, 38, 90 },      // 4 huge: 30 % stars
};
// One period of a sine, 32 steps, -127..127.
const int8_t sine[32] PROGMEM = {
  0, 25, 49, 71, 90, 106, 117, 125, 127, 125, 117, 106, 90, 71, 49, 25,
  0, -25, -49, -71, -90, -106, -117, -125, -127, -125, -117, -106, -90, -71, -49, -25
};
// Pixels of each shape as (dx, dy) around the centre.
const int8_t pixels[] PROGMEM = {
  0, 0,                                                      // dot
  0, 0, 1, 0, 0, 1, 1, 1,                                    // small
  0, 0, -1, 0, 1, 0, 0, -1, 0, 1,                            // plus
  0, 0, -1, 0, 1, 0, -2, 0, 2, 0, 0, -1, 0, 1, 0, -2, 0, 2,  // star: a plus with long arms,
  -1, -1, 1, -1, -1, 1, 1, 1,                                //       and the diagonals
};
const uint8_t pixelStart[5] PROGMEM = { 0, 1, 5, 10, 23 };
}  // namespace tables

class Sky {
 public:
  Flake flakes[MaxFlakes];
  uint8_t count = 40;       // flakes in use; turned down, the extra ones finish their fall first
  int16_t wind = 0;         // -WindMax..WindMax, positive blows to the right
  uint8_t gustAmount = 48;  // 0..WindMax: how far gusts move the wind away from the set wind
  uint8_t sizeMix = 2;      // 0..SizeMixes-1
  int16_t gust = 0;         // the gusts' part of the wind right now

  // Starts the snow from `seed`: the same seed and settings give the same snowfall. With `fill`
  // the screen starts full, otherwise empty, and the snow falls in.
  void begin(uint16_t seed, bool fill) {
    rng = seed ? seed : 0xACE1;
    gust = 0;
    gustTarget = 0;
    gustLeft = 0;
    blow = wind;
    for (uint8_t i = 0; i < MaxFlakes; ++i) {
      flakes[i].y = Parked;
      if (fill && i < count) {
        spawn(flakes[i], true);
      }
    }
  }

  // Empties the screen; new snow falls in from the top.
  void clear() {
    for (uint8_t i = 0; i < MaxFlakes; ++i) {
      flakes[i].y = Parked;
    }
  }

  // One physics step (10 ms). For every event that happened, events[e] is raised to the size of
  // the biggest flake that caused it (shape + 1); 0 = nothing happened.
  void tick(uint8_t *events) {
    if (gustLeft == 0) {
      gustLeft = 100 + rand8() + rand8() + (rand8() >> 1);  // a new gust after 1-7 s
      gustTarget = gustAmount ? int16_t(rand16() % (2 * gustAmount + 1)) - gustAmount : 0;
    } else {
      --gustLeft;
    }
    // Eased towards the target, at least one step per tick: about half a second for most of the way.
    const int16_t d = gustTarget - gust;
    gust += d / 48 ? d / 48 : (d > 0) - (d < 0);
    blow = wind + gust;
    if (blow > WindMax) blow = WindMax;
    if (blow < -WindMax) blow = -WindMax;
    int16_t windOf[4];
    for (uint8_t s = 0; s < 4; ++s) {
      windOf[s] = windFor(Shape(s));
    }

    for (uint8_t i = 0; i < MaxFlakes; ++i) {
      Flake &f = flakes[i];
      if (f.y == Parked) {
        if (i < count) {
          spawn(f, false);
        }
        continue;
      }
      const Shape s = shapeOf(f.vy);
      f.ph += 2 + (i & 3);
      const int8_t w = pgm_read_byte(&tables::sine[f.ph >> 3]);
      f.x += windOf[s] + ((w * int16_t(pgm_read_byte(&tables::wobble[s]))) >> 8);
      f.y += f.vy & 0x7F;
      const int16_t px = int16_t(f.x >> 8) - XOffset;
      const int16_t cy = f.y >> 8;
      if (!(f.vy & Seen)) {
        if (cy >= -2 && px >= -2 && px <= Width + 1) {  // comes into view
          f.vy |= Seen;
          note(events, NewFlake, s);
        } else if (px < -48 || px > Width + 47 || cy >= Height - 1) {
          gone(f, i);  // blown away before it was ever seen: quietly
        }
        continue;
      }
      if (px < -3) {
        note(events, LeftEdge, s);
        gone(f, i);
      } else if (px > Width + 2) {
        note(events, RightEdge, s);
        gone(f, i);
      } else if (cy >= Height - 1) {
        const uint8_t x = px < 0 ? 0 : px > Width - 1 ? Width - 1 : px;
        note(events, Event((x * 3) >> 7), s);  // left, middle or right third of the ground
        gone(f, i);
      }
    }
  }

  // Draws the flakes that reach into the page whose top row is `top` (0, 8, .. 56) into `columns`
  // (128 bytes, bit 0 = top row of the page).
  void drawPage(uint8_t *columns, uint8_t top) const {
    for (uint8_t i = 0; i < MaxFlakes; ++i) {
      const Flake &f = flakes[i];
      if (f.y == Parked) {
        continue;
      }
      const int16_t cy = f.y >> 8;
      const int16_t cx = int16_t(f.x >> 8) - XOffset;
      if (cy + 2 < top || cy - 2 >= top + 8 || cx < -2 || cx > Width + 1) {
        continue;
      }
      const Shape s = shapeOf(f.vy);
      const uint8_t end = pgm_read_byte(&tables::pixelStart[s + 1]);
      for (uint8_t k = pgm_read_byte(&tables::pixelStart[s]); k < end; ++k) {
        const uint8_t row = uint8_t(cy + int8_t(pgm_read_byte(&tables::pixels[2 * k + 1])) - top);
        const uint16_t column = uint16_t(cx + int8_t(pgm_read_byte(&tables::pixels[2 * k])));
        if (row < 8 && column < Width) {
          columns[column] |= uint8_t(1) << row;
        }
      }
    }
  }

  uint8_t rand8() {
    return uint8_t(rand16() >> 8);
  }

  // xorshift16: fast on an 8-bit chip, plenty for snow.
  uint16_t rand16() {
    rng ^= rng << 7;
    rng ^= rng >> 9;
    rng ^= rng << 8;
    return rng;
  }

 private:
  uint16_t rng = 0xACE1;
  int16_t gustTarget = 0;
  uint16_t gustLeft = 0;
  int16_t blow = 0;  // set wind + gust, this tick

  int16_t windFor(Shape s) const {
    return blow * int8_t(pgm_read_byte(&tables::windQuarters[s])) / 4;
  }

  static void note(uint8_t *events, Event e, Shape s) {
    if (events[e] <= s) {
      events[e] = s + 1;
    }
  }

  void gone(Flake &f, uint8_t i) {
    if (i < count) {
      spawn(f, false);
    } else {
      f.y = Parked;
    }
  }

  // A new flake. It comes in over the top, or in wind over the side the wind comes from, as often
  // as snow crosses each edge: so the screen stays evenly full at any wind. `anywhere`: somewhere
  // on the screen (a full screen to start with).
  void spawn(Flake &f, bool anywhere) {
    const uint8_t r = rand8() >> 1;
    const uint8_t *m = tables::mix[sizeMix];
    const Shape s = r < pgm_read_byte(&m[0])   ? Dot
                    : r < pgm_read_byte(&m[1]) ? Small
                    : r < pgm_read_byte(&m[2]) ? Plus
                                               : Star;
    f.vy = pgm_read_byte(&tables::speedBase[s]) + rand8() % (pgm_read_byte(&tables::speedSpan[s]) + 1);
    f.ph = rand8();
    int16_t px;
    if (anywhere) {
      px = rand8() >> 1;
      f.y = int16_t(rand16() % (Height * 256));
      f.vy |= Seen;
    } else {
      const int16_t w = windFor(s);
      const uint16_t side = w < 0 ? -w : w;
      if (side && rand16() % (side + 2 * f.vy) < side) {  // the side: snow crossing it ~ wind
        f.y = int16_t(rand8() % (Height - 4)) << 8;
        px = w > 0 ? -3 - (rand8() & 15) : Width + 2 + (rand8() & 15);
      } else {  // the top: up to half a screen above, so flakes don't arrive in rows
        f.y = -int16_t(3 * 256) - int16_t(rand16() % (Height / 2 * 256));
        px = rand8() >> 1;
      }
    }
    f.x = uint16_t(uint16_t(px + XOffset) << 8) | rand8();  // unsigned: 16-bit int on the AVR
  }
};

}  // namespace snow
