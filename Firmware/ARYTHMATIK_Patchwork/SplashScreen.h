// Start screen (1.5 s, drawn by the main loop: the clock and the outputs already run).

// The dots of the original splash screen: x, y, radius. They appear one after another. The small
// one is lower than in the original (110, 6): the detected chip is shown top right.
const uint8_t splashDots[6][3] PROGMEM = {
  { 10, 12, 9 }, { 18, 39, 7 }, { 116, 22, 5 }, { 89, 26, 8 }, { 61, 16, 13 }, { 42, 48, 12 }
};

const char splashScreenText[] PROGMEM = "PATCHWORK";
const char splashBetaText[] PROGMEM = "beta b1";
const char splashCreditText[] PROGMEM = "by J.Str\x81" "ber";  // \x81 = u umlaut in the display font

// Returns the dot that has just appeared (its channel LED lights), 6 = all there.
static uint8_t drawSplash(uint16_t t) {
  uint8_t k = (t < 6 * 110) ? t / 110 : 6;
  for (uint8_t i = 0; i <= k && i < 6; i++) {
    D.fillCircle(pgm_read_byte(&splashDots[i][0]), pgm_read_byte(&splashDots[i][1]),
                 pgm_read_byte(&splashDots[i][2]), WHITE);
  }
  const char *chip = (const char *)chipName();  // the detected chip, top right, on black: it
  D.setTextColor(WHITE, BLACK);                   // may cut into the big dot
  D.setCursor(128 - strlen_P(chip) * 6, 0);
  D.print((const __FlashStringHelper *)chip);
  printAtP(56, 37, splashCreditText, false);
  printAtP(62, 47, splashBetaText, false);
  printAtP(62, 57, splashScreenText, false);
  return k;
}
