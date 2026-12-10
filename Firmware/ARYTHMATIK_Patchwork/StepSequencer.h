// STEP SEQ: 8 pages x 6 channels x 16 steps. The grid shows the page playing.
// Cursor 0..95 = the cells (row = channel), then PAGE, LEN, OFF, PLAY, BPM, RESET, BACK.

#define RECT_WIDTH 8
#define RECT_HEIGHT 7

static void drawStepSequencer() {
  uint8_t pg = seqPage, s = stepCount, c = curs;
  const uint16_t *rows = settings.seq[pg - 1];
  for (uint8_t row = 0; row < 6; row++) {
    uint16_t bits = rows[row];
    uint8_t y = row * RECT_HEIGHT;
    for (uint8_t col = 0, x = 0; col < 16; col++, x += RECT_WIDTH, bits >>= 1) {
      if (bits & 1) {  // on: a bead
        D.fillRoundRect(x, y, RECT_WIDTH + 1, RECT_HEIGHT, 3, WHITE);
      } else {  // off: a small corner
        D.drawFastVLine(x + RECT_WIDTH, y + 2, RECT_HEIGHT - 4, WHITE);
        D.drawFastHLine(x + 3, y + RECT_HEIGHT, RECT_WIDTH - 5, WHITE);
      }
    }
  }
  if (c < 96) {  // the cursor: a hole in a bead, a dot in an empty cell
    uint8_t mx = (c & 15) * RECT_WIDTH, my = (c >> 4) * RECT_HEIGHT;
    bool on = rows[c >> 4] & ((uint16_t)1 << (c & 15));
    D.fillRoundRect(mx + 1, my + 1, RECT_WIDTH - 1, RECT_HEIGHT - 1, 3, on ? WHITE : BLACK);
    D.fillRoundRect(mx + 2, my + 2, RECT_WIDTH - 3, RECT_HEIGHT - 3, 2, on ? BLACK : WHITE);
  }
  D.drawFastVLine(0, 0, 41, BLACK);
  D.fillRect(0, 42, 128, 3, BLACK);
  for (uint8_t x = 32; x < 128; x += 32) D.drawFastVLine(x, 43, 2, WHITE);  // bars
  D.fillRect(s * RECT_WIDTH + 2, 43, 4, 2, WHITE);  // the step playing
  drawBar(P_SEQ);
}
