// CLOCK DIVIDER: channel n fires on every n-th clock (/1 .. /16), each channel counting its own
// clocks. Cursor 0..5 = the channels (click = edit the division), then PLAY, BPM, RESET, BACK.

static void drawClockDivider() {
  const PatchworkSettings &st = settings;
  uint8_t fired = firedMask, c = curs;
  hLine45();
  if (!ui.editing) {
    bool ch = c < 6;
    numAt(0, 48, ch ? c + 1 : 0, channelIndexText, ch);
    numAt(32, 48, stepCount + 1, stepIndexText, false);
    printAtP(64, 48, unselectedText, false);
  }
  drawBar(P_DIV);
  for (uint8_t i = 0; i < 6; i++) {
    uint8_t x = (i % 3) * 22 + 40, y = (i < 3) ? 10 : 32;
    channelCircle(x, y, 9, fired & (1 << i), st.div[i]);
    if (i == c) D.drawCircle(x, y, 11, WHITE);
  }
}
