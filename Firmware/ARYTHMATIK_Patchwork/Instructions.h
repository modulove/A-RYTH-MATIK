// INSTRUCTIONS: short help. Click = back to the main menu.

static void drawInstructions() {
  D.setTextColor(WHITE);
  D.setCursor(0, 0);
  D.print(F("PATCHWORK    beta b1"));
  D.setCursor(0, 12);
  D.print(F("Turn: move / change"));
  D.setCursor(0, 22);
  D.print(F("Click: select / edit"));
  D.setCursor(0, 32);
  D.print(F("Press+turn: grid row"));
  D.setCursor(0, 42);
  D.print(F("Hold: main menu"));
  printAtP(0, 54, PSTR("Click here -> menu"), true);
}
