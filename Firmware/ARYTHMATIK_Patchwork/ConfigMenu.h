// CONFIG: CLK (INT / EXT), BPM (internal tempo; with EXT the row shows the incoming tempo), OUT
// (TRIG / GATE), BOOT (page at power-up), SAVE (saves at once: OK = all saved, ... = saves in 3 s),
// BACK. The outputs are silent on this page.

static void drawConfigMenu() {
  for (uint8_t i = 0; i < 6; i++) {
    uint8_t y = i * 9;
    bool sel = curs == i;
    if (sel) D.fillRect(0, (int16_t)y - 1, 128, 9, WHITE);  // the whole row
    D.setTextColor(sel ? BLACK : WHITE);
    D.setCursor(1, y);
    D.print((const __FlashStringHelper *)pgm_read_ptr(&configMenuOptions[i]));
    if (i < 5) {
      itemValue(pgm_read_byte(&cfgIds[i]));
      D.setCursor(64, y);
      D.print(txt);
    }
  }
  if (ui.editing) {
    D.fillRect(0, 46, 128, 18, BLACK);
    hLine45();
    drawEditBox();
  }
}
