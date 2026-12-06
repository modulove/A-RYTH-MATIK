// RANDOM TRIGGER: on every clock each channel fires with its chance (ALL), or only the channel
// whose turn it is (SEQ, one channel per clock). The height of a circle is its chance.
// Cursor 0..CH-1 = the channels (click = edit the chance), then CH, MODE, PLAY, BPM, RESET, BACK.

static void drawRandomTrigger() {
  const PatchworkSettings &st = settings;
  uint8_t fired = firedMask, s = stepCount;
  for (uint8_t i = 0; i < st.ranCh; i++) {
    uint8_t x = 20 * i + 11, y = 36 - st.ranProb[i] * 3;
    channelCircle(x, y, 7, fired & (1 << i), i + 1);
    if (i == curs) {
      D.drawRoundRect(x - 7, 0, 15, 44, 7, WHITE);  // the channel under the cursor
    } else if (y > 8) {
      D.drawFastVLine(x, 0, y - 8, WHITE);
    }
  }
  if (st.ranMode) D.fillRect(20 * s + 9, 43, 5, 2, WHITE);  // SEQ: whose turn it is
  hLine45();
  if (!ui.editing) numAt(0, 48, s + 1, stepIndexText, false);
  drawBar(P_RND);
}
