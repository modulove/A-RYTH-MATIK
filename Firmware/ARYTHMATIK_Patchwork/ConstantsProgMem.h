// Texts and menu tables in flash. Included once, from ARYTHMATIK_Patchwork.ino.

// main menu
const char headerText[] PROGMEM = "SELECT MODE";

const char mainMenuOption1[] PROGMEM = "1. STEP SEQ";
const char mainMenuOption2[] PROGMEM = "2. EUCLIDEAN SEQ";
const char mainMenuOption3[] PROGMEM = "3. RANDOM TRIGGER";
const char mainMenuOption4[] PROGMEM = "4. CLOCK DIVIDER";
const char mainMenuOption5[] PROGMEM = "5. CONFIG";
const char mainMenuOption6[] PROGMEM = "6. INSTRUCTIONS";

const char *const mainMenuOptions[] PROGMEM = {
  mainMenuOption1, mainMenuOption2, mainMenuOption3,
  mainMenuOption4, mainMenuOption5, mainMenuOption6
};

// reset options
const char resetOption1[] PROGMEM = "RST";
const char resetOption2[] PROGMEM = "NONE";
const char resetOption3[] PROGMEM = "S_RDM";
const char resetOption4[] PROGMEM = "S_BCK";
const char resetOption5[] PROGMEM = "B_RDM";
const char resetOption6[] PROGMEM = "P_RDM";

const char *const resetOptions[] PROGMEM = {
  resetOption1, resetOption2, resetOption3,
  resetOption4, resetOption5, resetOption6
};

const char emptyText[] PROGMEM = "";
const char stepIndexText[] PROGMEM = "S";
const char channelIndexText[] PROGMEM = "CH";
const char unselectedText[] PROGMEM = "--";

const char playText[] PROGMEM = "PLAY";
const char pauseText[] PROGMEM = "PAUSE";
const char backText[] PROGMEM = "BACK";

// config menu
const char configMenuOption0[] PROGMEM = "CLK";
const char configMenuOption1[] PROGMEM = "BPM";
const char configMenuOption2[] PROGMEM = "OUT";
const char configMenuOption3[] PROGMEM = "BOOT";
const char configMenuOption4[] PROGMEM = "SAVE";

const char *const configMenuOptions[] PROGMEM = {
  configMenuOption0, configMenuOption1, configMenuOption2,
  configMenuOption3, configMenuOption4, backText
};

const char clkOptionInt[] PROGMEM = "INT";
const char clkOptionExt[] PROGMEM = "EXT";

const char outOptionTrig[] PROGMEM = "TRIG";
const char outOptionGate[] PROGMEM = "GATE";

const char savedText[] PROGMEM = "OK";
const char pendingText[] PROGMEM = "...";

const char bootOption1[] PROGMEM = "START";
const char bootOption2[] PROGMEM = "SEQ";
const char bootOption3[] PROGMEM = "EUC";
const char bootOption4[] PROGMEM = "RND";
const char bootOption5[] PROGMEM = "DIV";

const char *const bootOptions[] PROGMEM = {
  bootOption1, bootOption2, bootOption3, bootOption4, bootOption5
};

// euclidean sequencer
const char eucMuteText[] PROGMEM = "MUTE";
const char eucLiveText[] PROGMEM = "LIVE";

// random trigger
const char ranModeOption1[] PROGMEM = "ALL";
const char ranModeOption2[] PROGMEM = "SEQ";

// Menu bar: the text after the value of the numbers I_PAGE .. I_BPM.
const char sufPage[] PROGMEM = "/8P";
const char sufLen[] PROGMEM = "LEN";
const char sufOff[] PROGMEM = "OFF";
const char sufL[] PROGMEM = "L";
const char sufH[] PROGMEM = "H";
const char sufR[] PROGMEM = "R";
const char sufB[] PROGMEM = "B";

const char *const itemSuffixes[I_PROB] PROGMEM = {
  sufPage, sufLen, sufOff, sufL, stepIndexText, sufH, sufR, channelIndexText, sufB
};

// Edit box: the names of the numbers I_PAGE .. I_DIV.
const char namePage[] PROGMEM = "PAGE";
const char nameLength[] PROGMEM = "LENGTH";
const char nameOffset[] PROGMEM = "OFFSET";
const char nameSteps[] PROGMEM = "STEPS";
const char nameHits[] PROGMEM = "HITS";
const char nameRotation[] PROGMEM = "ROTATION";
const char nameChannels[] PROGMEM = "CHANNELS";
const char nameTempo[] PROGMEM = "INT TEMPO";
const char nameChance[] PROGMEM = "CHANCE";
const char nameDivide[] PROGMEM = "DIVIDE";

const char *const itemNames[I_NUM_END] PROGMEM = {
  namePage, nameLength, nameOffset, nameLength, nameSteps, nameHits, nameRotation,
  nameChannels, nameTempo, nameChance, nameDivide
};

// Lowest / highest value of the numbers (STEPS, HITS and ROTATION also depend on the track).
const uint8_t itemLo[I_NUM_END] PROGMEM = { 1, 1, 0, 4, 1, 0, 0, 1, MIN_BPM, 0, 1 };
const uint8_t itemHi[I_NUM_END] PROGMEM = { 8, 8, 7, 16, 16, 16, 15, 6, MAX_BPM, 10, 16 };

// Cursor positions of the pages (see PageDef). Bar items: the last three are on the bottom row
// (y 57), the others on the top row (y 48).
const uint8_t seqIds[] PROGMEM = { I_PAGE, I_LEN, I_OFF, I_PLAY, I_BPM, I_RESET, I_BACK };
const uint8_t seqXs[] PROGMEM = { 0, 32, 64, 96, 32, 64, 96 };
const uint8_t eucIds[] PROGMEM = { I_EL, I_ES, I_EH, I_ER, I_MUTE, I_BPM, I_RESET, I_BACK };
const uint8_t eucXs[] PROGMEM = { 0, 24, 48, 72, 96, 32, 64, 96 };
const uint8_t rndIds[] PROGMEM = { I_RCH, I_RMODE, I_PLAY, I_BPM, I_RESET, I_BACK };
const uint8_t rndXs[] PROGMEM = { 24, 64, 96, 32, 64, 96 };
const uint8_t divIds[] PROGMEM = { I_PLAY, I_BPM, I_RESET, I_BACK };
const uint8_t divXs[] PROGMEM = { 96, 32, 64, 96 };
const uint8_t cfgIds[] PROGMEM = { I_CLK, I_BPM, I_OUT, I_BOOT, I_SAVE, I_BACK };

const PageDef PAGES[PAGE_COUNT] PROGMEM = {
  { 6, I_MODE, 0, 0, 0 },             // main menu: the six entries
  { 96, I_CELL, 7, seqIds, seqXs },   // STEP SEQ: 96 cells, then the bar
  { 6, I_TRACK, 8, eucIds, eucXs },   // EUCLIDEAN: 6 tracks
  { 6, I_PROB, 6, rndIds, rndXs },    // RANDOM: 6 channels (only ranCh of them used)
  { 6, I_DIV, 4, divIds, divXs },     // CLOCK DIVIDER: 6 channels
  { 0, 0, 6, cfgIds, 0 },             // CONFIG: the list
  { 1, I_BACK, 0, 0, 0 },             // INSTRUCTIONS: click = back
};
