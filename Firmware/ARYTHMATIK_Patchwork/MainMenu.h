// Main menu: the six pages. Turn = highlight, click = open. It shows where you came from.

static void drawMainMenu() {
  printAtP(0, 0, headerText, false);
  // right of the header: the clock (INT and its tempo, or EXT and the incoming tempo)
  itemValue(I_BPM);
  uint8_t n = strlen(txt);
  printAtP(98 - 6 * n, 0, settings.clkInt ? clkOptionInt : clkOptionExt, false);
  itemValue(I_BPM);
  strcat_P(txt, sufB);
  printAt(128 - 6 * (n + 1), 0, txt, false);
  for (uint8_t i = 0; i < 6; i++) {
    uint8_t y = 14 + i * 8;
    bool sel = curs == i;
    if (sel) D.fillRect(0, y - 1, 128, 8, WHITE);  // the whole row
    D.setTextColor(sel ? BLACK : WHITE);
    D.setCursor(2, y);
    D.print((const __FlashStringHelper *)pgm_read_ptr(&mainMenuOptions[i]));
  }
}
