// Drawing helpers, menu items and the edit box. Included once, from ARYTHMATIK_Patchwork.ino.

#define D hw.display

char txt[10];  // a number or an option being drawn (flash texts are printed straight from flash)

// Cursor at (x, y) for a text of len characters. sel = highlighted: inverted, in a box 1 px larger
// than the text.
static void textAt(uint8_t x, uint8_t y, uint8_t len, bool sel) {
  if (sel) {
    D.fillRect((int16_t)x - 1, (int16_t)y - 1, len * 6 + 1, 9, WHITE);
    D.setTextColor(BLACK);
  } else {
    D.setTextColor(WHITE);
  }
  D.setCursor(x, y);
}

static void printAt(uint8_t x, uint8_t y, const char *s, bool sel) {
  textAt(x, y, strlen(s), sel);
  D.print(s);
}

static void printAtP(uint8_t x, uint8_t y, const char *p, bool sel) {
  textAt(x, y, strlen_P(p), sel);
  D.print((const __FlashStringHelper *)p);
}

// Number and a text after it (from flash) into txt.
static void numText(uint16_t v, const char *sufP) {
  utoa(v, txt, 10);
  strcat_P(txt, sufP);
}

static void numAt(uint8_t x, uint8_t y, uint16_t v, const char *sufP, bool sel) {
  numText(v, sufP);
  printAt(x, y, txt, sel);
}

static void hLine45() {
  D.drawFastHLine(0, 45, 128, WHITE);
}

static void readPage(uint8_t p, PageDef &d) {
  memcpy_P(&d, &PAGES[p], sizeof d);
}

// The byte a number item changes.
static uint8_t *valPtr(uint8_t id) {
  uint8_t t = eucTrack, c = curs;
  switch (id) {
    case I_PAGE: return (uint8_t *)&seqPage;
    case I_LEN: return &settings.seqLen;
    case I_OFF: return &settings.seqOff;
    case I_EL: return &settings.eucLen;
    case I_ES: return &settings.eucSteps[t];
    case I_EH: return &settings.eucHits[t];
    case I_ER: return &settings.eucRot[t];
    case I_RCH: return &settings.ranCh;
    case I_BPM: return &settings.bpm;
    case I_PROB: return &settings.ranProb[c];
    default: return &settings.div[c];
  }
}

static uint8_t numHi(uint8_t id) {
  uint8_t n = settings.eucSteps[eucTrack];
  switch (id) {
    case I_ES: return settings.eucLen;
    case I_EH: return n;
    case I_ER: return n - 1;
    default: return pgm_read_byte(&itemHi[id]);
  }
}

// Value of an item (number or option) into txt.
static void itemValue(uint8_t id) {
  const char *p;
  const PatchworkSettings &s = settings;
  switch (id) {
    case I_PLAY: p = paused ? pauseText : playText; break;
    case I_RESET: p = (const char *)pgm_read_ptr(&resetOptions[s.resetMode]); break;
    case I_BACK: p = backText; break;
    case I_MUTE: p = (s.eucMute & (1 << eucTrack)) ? eucMuteText : eucLiveText; break;
    case I_RMODE: p = s.ranMode ? ranModeOption2 : ranModeOption1; break;
    case I_CLK: p = s.clkInt ? clkOptionInt : clkOptionExt; break;
    case I_OUT: p = s.gate ? outOptionGate : outOptionTrig; break;
    case I_BOOT: p = (const char *)pgm_read_ptr(&bootOptions[s.boot]); break;
    case I_SAVE: p = ui.dirty ? pendingText : savedText; break;
    case I_BPM:
      if (!s.clkInt) {  // CLK in: the incoming tempo
        uint16_t b = extBpm();
        if (b) {
          utoa(b, txt, 10);
        } else {
          strcpy_P(txt, unselectedText);
        }
        return;
      }
      // fall through
    default:
      utoa(*valPtr(id), txt, 10);
      return;
  }
  strcpy_P(txt, p);
}

// The edit box (instead of the menu bar): name, bar of the range, the value big.
static void drawEditBox() {
  uint8_t id = editId;
  strcpy_P(txt, (const char *)pgm_read_ptr(&itemNames[id]));
  if (id >= I_PROB) {  // the channel
    char *e = txt + strlen(txt);
    e[0] = ' ';
    e[1] = '1' + curs;
    e[2] = 0;
  }
  printAt(1, 48, txt, true);
  uint8_t v = *valPtr(id), lo = pgm_read_byte(&itemLo[id]), hi = numHi(id);
  D.drawRect(0, 58, 66, 6, WHITE);
  if (hi > lo) D.fillRect(2, 60, (uint16_t)(v - lo) * 62 / (hi - lo), 2, WHITE);
  char *b = txt;
  if (id == I_DIV) *b++ = '/';
  utoa((id == I_PROB) ? v * 10 : v, b, 10);
  if (id == I_PROB) strcat_P(txt, PSTR("%"));
  if (id == I_PAGE) strcat_P(txt, PSTR("/8"));
  D.setTextSize(2);
  D.setTextColor(WHITE);
  D.setCursor(128 - 12 * strlen(txt), 48);
  D.print(txt);
  D.setTextSize(1);
}

// Menu bar of a mode page (or the edit box while a number is edited).
static void drawBar(uint8_t p) {
  if (ui.editing) {
    D.fillRect(0, 46, 128, 18, BLACK);
    drawEditBox();
    return;
  }
  PageDef d;
  readPage(p, d);
  for (uint8_t i = 0; i < d.n; i++) {
    uint8_t id = pgm_read_byte(&d.ids[i]);
    itemValue(id);
    if (id < I_PROB) strcat_P(txt, (const char *)pgm_read_ptr(&itemSuffixes[id]));
    printAt(pgm_read_byte(&d.xs[i]), (i + 3 >= d.n) ? 57 : 48, txt, curs == d.first + i);
  }
}

// Turn while editing: change the number (the internal tempo faster when turned fast).
static void editValue(int16_t inc, uint16_t dt) {
  uint8_t id = editId;
  uint8_t *v = valPtr(id);
  if (id == I_BPM) inc *= (dt < 50) ? 5 : (dt < 110) ? 2 : 1;
  int16_t n = (int16_t)*v + inc;
  int16_t lo = pgm_read_byte(&itemLo[id]), hi = numHi(id);
  if (n < lo) n = lo;
  if (n > hi) n = hi;
  PatchworkSettings &s = settings;
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {  // the clock sees the new value and its consequences at once
    *v = n;
    if (s.seqLen + s.seqOff > 8) {  // the loop must fit into the 8 pages
      if (id == I_OFF) {
        s.seqLen = 8 - s.seqOff;
      } else {
        s.seqOff = 8 - s.seqLen;
      }
    }
    fixTracks();
  }
  if (id == I_BPM) applyTempo();
  if (id != I_PAGE) settingsChanged();  // PAGE is a jump: not saved
}
