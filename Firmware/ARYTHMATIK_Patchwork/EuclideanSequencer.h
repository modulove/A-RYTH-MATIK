// EUCLIDEAN SEQ: one Euclidean rhythm per channel. Left the six tracks, right the polygon of the
// track selected. Cursor 0..5 = the tracks (click = select), then L, S, H, R, MUTE, BPM, RESET,
// BACK. LENGTH = the cycle: every LENGTH steps all tracks start again.

// Integer sin LUT for 0..90 deg, scaled 0..127 (no float maths).
const int8_t sinLut[91] PROGMEM = {
  0, 2, 4, 7, 9, 11, 13, 15, 18, 20,
  22, 24, 26, 29, 31, 33, 35, 37, 39, 41,
  43, 46, 48, 50, 52, 54, 56, 58, 60, 62,
  63, 65, 67, 69, 71, 73, 75, 76, 78, 80,
  82, 83, 85, 87, 88, 90, 91, 93, 94, 96,
  97, 99, 100, 101, 103, 104, 105, 107, 108, 109,
  110, 111, 112, 113, 114, 115, 116, 117, 118, 119,
  119, 120, 121, 121, 122, 123, 123, 124, 124, 125,
  125, 125, 126, 126, 126, 127, 127, 127, 127, 127,
  127
};

static int8_t fastSinDeg(int16_t deg) {  // deg -90 .. 360
  if (deg < 0) deg += 360;
  if (deg >= 360) deg -= 360;
  bool neg = deg >= 180;
  if (neg) deg -= 180;
  if (deg > 90) deg = 180 - deg;
  int8_t v = pgm_read_byte(&sinLut[deg]);
  return neg ? -v : v;
}

#define POLY_X 97  // centre of the graphics area right of the line
#define POLY_Y 21
#define POLY_R 14

// Corner i of a polygon with n corners, corner 0 at the top (as the original).
static void corner(uint8_t i, uint8_t n, int16_t &x, int16_t &y) {
  int16_t a = (int16_t)(360u * i / n) - 90;
  x = POLY_X + (int16_t)POLY_R * fastSinDeg(a + 90) / 127;
  y = POLY_Y + (int16_t)POLY_R * fastSinDeg(a) / 127;
}

// The steps of track ch as a polygon, its current step cur marked.
static void drawPolygon(uint8_t ch, uint8_t steps, uint8_t cur) {
  if (steps == 1) {
    D.fillCircle(POLY_X, POLY_Y, 3, WHITE);
    return;
  }
  if (steps == 2) {
    D.drawFastHLine(POLY_X - 5, POLY_Y, 11, WHITE);
    for (uint8_t i = 0; i < 2; i++) {
      uint8_t x = POLY_X - 5 + 10 * i;
      bool active = eucHit(ch, i);
      if (i == cur) {
        D.fillCircle(x, POLY_Y, 2, WHITE);
        if (!active) D.fillCircle(x, POLY_Y, 1, BLACK);
      } else if (active) {
        D.fillCircle(x, POLY_Y, 1, WHITE);
      }
    }
    return;
  }
  int16_t x, y, x2, y2;
  for (uint8_t i = 0; i < steps; i++) {
    corner(i, steps, x, y);
    corner(i + 1, steps, x2, y2);
    D.drawLine(x, y, x2, y2, WHITE);
  }
  for (uint8_t i = 0; i < steps; i++) {
    corner(i, steps, x, y);
    bool active = eucHit(ch, i);
    if (i == cur) {
      D.fillCircle(x, y, 3, WHITE);
      if (active) {
        D.fillCircle(x, y, 2, BLACK);
        D.fillCircle(x, y, 1, WHITE);
      } else {
        D.fillCircle(x, y, 1, BLACK);
      }
    } else if (active) {
      D.fillCircle(x, y, 2, WHITE);
    } else {
      D.drawCircle(x, y, 1, WHITE);
    }
  }
}

// A channel circle with its number: filled while it fires.
static void channelCircle(uint8_t x, uint8_t y, uint8_t r, bool on, uint8_t label) {
  if (on) {
    D.fillCircle(x, y, r, WHITE);
  } else {
    D.drawCircle(x, y, r, WHITE);
  }
  numText(label, emptyText);
  D.setTextColor(on ? BLACK : WHITE);
  D.setCursor(x - (label > 9 ? 6 : 2), y - 3);
  D.print(txt);
}

static void drawEuclidean() {
  const PatchworkSettings &st = settings;
  uint8_t fired = firedMask, t = eucTrack;
  for (uint8_t ch = 0; ch < 6; ch++) {
    uint8_t x = (ch % 3) * 19 + 9, y = (ch < 3) ? 12 : 31;
    if (!(st.eucMute & (1 << ch))) channelCircle(x, y, 7, fired & (1 << ch), ch + 1);  // muted: no circle
    if (ch == t || ch == curs) D.drawCircle(x, y, 9, WHITE);  // selected or under the cursor
  }
  D.drawFastVLine(64, 0, 45, WHITE);
  uint8_t n = st.eucSteps[t], s = stepCount;
  while (s >= n) s -= n;
  drawPolygon(t, n, s);
  hLine45();
  drawBar(P_EUC);
}
