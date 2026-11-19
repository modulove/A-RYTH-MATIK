/*
 * Twin Paradox - relativistic dual-clock prototype for A-RYTH-MATIK
 *
 * Two clocks share a master beat but each completes its cycle in a different
 * number of beats (DurRef and DurTrav).  At LCM(DurRef, DurTrav) beats they
 * coincide ("MEET").  On every beat there are two probabilistic rolls:
 *
 *   TravProb  - chance the traveler clock picks a new cycle length
 *   SwapProb  - chance the two twins swap identities (which one is travelling)
 *
 * IO mapping:
 *   CLK in  -> external master beat (one rising edge = one beat)
 *   RST in  -> reset beat counter to zero
 *   OUT1    -> TWIN1 gate (pulse at start of twin1 cycle)
 *   OUT2    -> TWIN2 gate (pulse at start of twin2 cycle)
 *   OUT3    -> MEET pulse (both twin cycles align)
 *   OUT4    -> SYNC pulse (every beat)
 *   OUT5    -> TRAVEL pulse (traveler cycle changed this beat)
 *   OUT6    -> SWAP pulse (twin identities flipped this beat)
 *
 * Clock source (encoder param `ClkSrc`):
 *   AUTO  - external clock when present, internal BPM when absent
 *   INT   - internal BPM only, CLK input ignored
 *   EXT   - external only; no beats fire if CLK is silent
 *
 * Autodetection: an external clock is "present" if a rising edge has been
 * seen on CLK within the last EXT_TIMEOUT_MS.  In AUTO mode, the internal
 * BPM clock takes over within that window if the external clock stops.
 *
 * Encoder turn  -> change the selected parameter value
 * Encoder click -> cycle selected parameter:
 *                    BPM / DurRef / DurTrav / TravProb / SwapProb / ClkSrc
 *
 * Build: same as the Fate sketch. Sketchbook = .../02_WORK/Arduino/.
 */

#include "arythmatik.h"

using namespace modulove;

Arythmatik hw;

static const uint8_t  kNumOutputs    = 6;
static const uint32_t GATE_LEN_MS    = 15;
static const uint8_t  TRAV_MIN_DUR   = 2;
static const uint8_t  TRAV_MAX_DUR   = 8;
// External clock is considered lost after this gap without a rising edge.
// 2 seconds tolerates tempos down to ~30 BPM with a comfortable margin.
static const uint32_t EXT_TIMEOUT_MS = 2000;

// Serial / web debug
// NOTE: on ARYTHMATIK, Serial uses D0/D1 which are LED_CH4/LED_CH5 on the
// panel - those two LEDs will flicker while serial is active. Gate outputs
// (D8/D9) are unaffected.
static const uint32_t STATE_INTERVAL_MS = 100;
static uint32_t last_state_ms = 0;
static char     serial_buf[48];
static uint8_t  serial_idx    = 0;
static bool     telemetry_on  = true;

// Parameters
static uint8_t  bpm        = 120;   //  40..240
static uint8_t  dur_ref    = 4;     //   1..16  reference cycle length, beats
static uint8_t  dur_trav   = 5;     //   1..16  traveler cycle length, beats
static uint8_t  trav_prob  = 32;    //   0..255 per-beat probability to retravel
static uint8_t  swap_prob  = 16;    //   0..255 per-beat probability to swap

enum ClockSource { CLK_AUTO, CLK_INT, CLK_EXT, CLK_SOURCE_COUNT };
static ClockSource clock_source = CLK_AUTO;

// State
static bool      twin_swapped     = false;
static uint8_t   current_dur_trav = 5;
static uint32_t  beat_count       = 0;
static uint32_t  last_beat_ms     = 0;
static uint8_t   t1_phase         = 0;
static uint8_t   t2_phase         = 0;
static uint8_t   t1_dur           = 4;
static uint8_t   t2_dur           = 5;

// External clock tracking
static bool      ext_ever_seen    = false;
static uint32_t  last_ext_clock_ms = 0;
static bool      ext_was_active   = false;

// Latched event markers for the display
static bool last_meet   = false;
static bool last_travel = false;
static bool last_swap   = false;

static uint32_t gate_off_ms = 0;

// Parameter cursor
enum Param {
  PARAM_BPM,
  PARAM_DUR_REF,
  PARAM_DUR_TRAV,
  PARAM_TRAV_PROB,
  PARAM_SWAP_PROB,
  PARAM_CLK_SRC,
  PARAM_COUNT
};
static Param  selected = PARAM_BPM;
static bool   dirty    = true;

static void onBeat();
static void onEncoderClick(EncoderButton &eb);
static void onEncoderRotate(EncoderButton &eb);
static void onEncoderPressedRotate(EncoderButton &eb);
static void applyTPDelta(int dir, int multiplier);
static void redraw();
static void serialPoll();
static void serialPrintHello();
static void maybeReportState();

// Acceleration: time of last rotation event.
static uint32_t last_rotate_ms = 0;

// Per-param "fine" step size — multiplied by acceleration factor on plain
// rotate, or by 10 on press+rotate.  ClkSrc is an enum so its step is
// always +/-1.
static const int FINE_STEPS[] = {
  2,   // PARAM_BPM
  1,   // PARAM_DUR_REF
  1,   // PARAM_DUR_TRAV
  8,   // PARAM_TRAV_PROB
  8,   // PARAM_SWAP_PROB
  1,   // PARAM_CLK_SRC
};

// --- small math helpers -----------------------------------------------------
static uint8_t gcd_u8(uint8_t a, uint8_t b) {
  while (b) { uint8_t t = b; b = a % b; a = t; }
  return a;
}
static uint16_t lcm_u8(uint8_t a, uint8_t b) {
  if (a == 0 || b == 0) return 1;
  return (uint16_t)a * b / gcd_u8(a, b);
}

static uint8_t pickNewTravDur() {
  uint8_t v = current_dur_trav;
  for (uint8_t i = 0; i < 8; i++) {
    v = (uint8_t)random(TRAV_MIN_DUR, TRAV_MAX_DUR + 1);
    if (v != current_dur_trav) return v;
  }
  return v;
}

// --- clock source resolution ------------------------------------------------
static bool ext_clock_present() {
  if (!ext_ever_seen) return false;
  return (millis() - last_ext_clock_ms) < EXT_TIMEOUT_MS;
}

static bool ext_clock_active() {
  switch (clock_source) {
    case CLK_INT:  return false;
    case CLK_EXT:  return true;
    case CLK_AUTO: return ext_clock_present();
    default:       return false;
  }
}

static const __FlashStringHelper* clockSourceLabel(ClockSource s) {
  switch (s) {
    case CLK_AUTO: return F("AUT");
    case CLK_INT:  return F("INT");
    case CLK_EXT:  return F("EXT");
    default:       return F("---");
  }
}

// --- core loop --------------------------------------------------------------
void setup() {
  hw.config.RotatePanel    = false;
  hw.config.ReverseEncoder = false;
  hw.Init();

  hw.eb.setClickHandler(onEncoderClick);
  hw.eb.setEncoderHandler(onEncoderRotate);
  //hw.eb.setPressedEncoderHandler(onEncoderPressedRotate);

  randomSeed(analogRead(A7));
  last_beat_ms     = millis();
  current_dur_trav = dur_trav;
  t1_dur           = dur_ref;
  t2_dur           = dur_trav;
  Serial.begin(115200);
  serialPrintHello();
  redraw();
}

void loop() {
  hw.ProcessInputs();

  if (hw.rst.State() == DigitalInput::STATE_RISING) {
    beat_count = 0;
    last_beat_ms = millis();
    last_meet = last_travel = last_swap = false;
    dirty = true;
  }

  // --- external clock detection
  if (hw.clk.State() == DigitalInput::STATE_RISING) {
    last_ext_clock_ms = millis();
    if (!ext_ever_seen) { ext_ever_seen = true; dirty = true; }
    // If external is the active source (per current mode), drive a beat now.
    if (ext_clock_active()) {
      last_beat_ms = millis();   // keep internal phase aligned for handover
      onBeat();
    }
  }

  // --- internal BPM clock (only when external isn't actively driving)
  const bool ext_active_now = ext_clock_active();
  if (ext_active_now != ext_was_active) {
    // Mode transition: restart internal phase so we don't burst beats.
    last_beat_ms = millis();
    ext_was_active = ext_active_now;
    dirty = true;
  }

  if (!ext_active_now) {
    const uint16_t beat_period_ms = (uint16_t)(60000UL / (bpm == 0 ? 1 : bpm));
    if ((int32_t)(millis() - last_beat_ms) >= (int32_t)beat_period_ms) {
      last_beat_ms += beat_period_ms;
      onBeat();
    }
  }

  // Encoder rotation is handled in onEncoderRotate(), registered with
  // eb.setEncoderHandler() in setup().  Polling eb.increment() from loop()
  // does not work: it returns the cumulative count and stays non-zero
  // between rotations, causing the param to slam to its limit.

  // --- gate timeout
  if (gate_off_ms != 0 && (int32_t)(millis() - gate_off_ms) >= 0) {
    for (uint8_t i = 0; i < kNumOutputs; i++) hw.outputs[i].Low();
    gate_off_ms = 0;
    last_meet = last_travel = last_swap = false;
    dirty = true;
  }

  if (dirty) {
    redraw();
    dirty = false;
  }

  serialPoll();
  if (telemetry_on) maybeReportState();
}

static void onBeat() {
  beat_count++;

  if ((uint8_t)random(256) < trav_prob) {
    current_dur_trav = pickNewTravDur();
    last_travel = true;
    hw.outputs[4].High();
  }
  if ((uint8_t)random(256) < swap_prob) {
    twin_swapped = !twin_swapped;
    last_swap = true;
    hw.outputs[5].High();
  }

  t1_dur = twin_swapped ? current_dur_trav : dur_ref;
  t2_dur = twin_swapped ? dur_ref          : current_dur_trav;

  t1_phase = (uint8_t)((beat_count - 1) % t1_dur);
  t2_phase = (uint8_t)((beat_count - 1) % t2_dur);

  if (t1_phase == 0) hw.outputs[0].High();
  if (t2_phase == 0) hw.outputs[1].High();
  last_meet = (t1_phase == 0 && t2_phase == 0);
  if (last_meet) hw.outputs[2].High();
  hw.outputs[3].High();   // SYNC every beat

  gate_off_ms = millis() + GATE_LEN_MS;
  if (gate_off_ms == 0) gate_off_ms = 1;
  dirty = true;

  if (telemetry_on) {
    Serial.println(F("EV beat"));
    if (last_meet)   Serial.println(F("EV meet"));
    if (last_travel) Serial.println(F("EV travel"));
    if (last_swap)   Serial.println(F("EV swap"));
  }
}

static void onEncoderClick(EncoderButton &eb) {
  selected = (Param)((uint8_t)(selected + 1) % (uint8_t)PARAM_COUNT);
  dirty = true;
}

// Plain rotate with acceleration: faster turns multiply the per-param step.
//   slow / careful single turn  -> x1
//   steady turn  (~7 / sec)     -> x3
//   rapid spin                  -> x6
static void onEncoderRotate(EncoderButton &eb) {
  int raw = eb.increment();
  if (raw == 0) return;
  int dir = (raw > 0) ? +1 : -1;

  uint32_t now = millis();
  uint32_t dt  = now - last_rotate_ms;
  last_rotate_ms = now;
  int mult = (dt <  60) ? 6 :
             (dt < 150) ? 3 : 1;

  applyTPDelta(dir, mult);
}

// Press + rotate: navigate selected param.  6 params is too many to cycle
// by clicking; hold the button and spin to scroll through them quickly.
static void onEncoderPressedRotate(EncoderButton &eb) {
  int raw = eb.increment();
  if (raw == 0) return;
  int dir = (raw > 0) ? +1 : -1;
  int next = (int)selected + dir;
  if (next < 0)                       next = (int)PARAM_COUNT - 1;
  if (next >= (int)PARAM_COUNT)       next = 0;
  selected = (Param)next;
  dirty = true;
  // Reset accel timer so the next plain rotate starts fresh.
  last_rotate_ms = 0;
}

static void applyTPDelta(int dir, int multiplier) {
  switch (selected) {
    case PARAM_BPM: {
      int step = dir * FINE_STEPS[PARAM_BPM] * multiplier;
      bpm = (uint8_t)constrain((int)bpm + step, 40, 240);
      break;
    }
    case PARAM_DUR_REF: {
      int step = dir * FINE_STEPS[PARAM_DUR_REF] * multiplier;
      dur_ref = (uint8_t)constrain((int)dur_ref + step, 1, 16);
      break;
    }
    case PARAM_DUR_TRAV: {
      int step = dir * FINE_STEPS[PARAM_DUR_TRAV] * multiplier;
      dur_trav = (uint8_t)constrain((int)dur_trav + step, 1, 16);
      current_dur_trav = dur_trav;
      break;
    }
    case PARAM_TRAV_PROB: {
      int step = dir * FINE_STEPS[PARAM_TRAV_PROB] * multiplier;
      trav_prob = (uint8_t)constrain((int)trav_prob + step, 0, 255);
      break;
    }
    case PARAM_SWAP_PROB: {
      int step = dir * FINE_STEPS[PARAM_SWAP_PROB] * multiplier;
      swap_prob = (uint8_t)constrain((int)swap_prob + step, 0, 255);
      break;
    }
    case PARAM_CLK_SRC: {
      // Enum: always single step regardless of multiplier.
      int next = (int)clock_source + dir;
      if (next < 0)                          next = (int)CLK_SOURCE_COUNT - 1;
      if (next >= (int)CLK_SOURCE_COUNT)     next = 0;
      clock_source = (ClockSource)next;
      last_beat_ms = millis();
      break;
    }
    default: break;
  }
  dirty = true;
}

// --- OLED rendering ---------------------------------------------------------
//
//   y=0   TWIN PARADOX b:27 [E]    header + beat count + active source flag
//   y=11  T1[####    ] T2[##   ]   phase bars
//   y=21  meet:13 [MEET][trv][sw]  events
//   y=30  -------------------------
//   y=32 >BPM 120  Src AUT(i)      BPM + ClkSrc on shared row
//   y=42  DurRef 4    DurTrav  5
//   y=52  TravP 12%   SwapP    6%
//
static void drawMiniBar(Adafruit_SSD1306 &d, int16_t x, int16_t y, int16_t w,
                        uint8_t phase, uint8_t total) {
  d.drawRect(x, y, w, 6, SSD1306_WHITE);
  if (total == 0) return;
  int16_t inner = w - 2;
  int16_t seg = inner / total;
  if (seg < 1) seg = 1;
  int16_t mx = x + 1 + phase * seg;
  if (mx + seg > x + w - 1) seg = (x + w - 1) - mx;
  d.fillRect(mx, y + 1, seg, 4, SSD1306_WHITE);
}

static void printPctFromU8(Adafruit_SSD1306 &d, uint8_t v) {
  uint16_t pct = (uint16_t)v * 100 / 255;
  if (pct < 100) d.print(F(" "));
  if (pct <  10) d.print(F(" "));
  d.print(pct);
  d.print(F("%"));
}

static void redraw() {
  Adafruit_SSD1306 &d = hw.display;
  d.clearDisplay();
  d.setTextSize(1);
  d.setTextColor(SSD1306_WHITE);

  // Header with active clock source flag and external presence indicator.
  d.setCursor(0, 0);
  d.print(F("TWIN PARADOX b:"));
  d.print(beat_count);
  const bool ext_now = ext_clock_active();
  const bool ext_seen = ext_clock_present();
  // Right side header: "[E]" or "[I]" or "[!]" depending on mode/state.
  d.setCursor(114, 0);
  if (clock_source == CLK_EXT && !ext_seen) d.print(F("[!]"));
  else if (ext_now) d.print(F("[E]"));
  else d.print(F("[I]"));

  // Phase bars
  d.setCursor(0, 11);
  d.print(F("T1"));
  drawMiniBar(d, 14, 11, 50, t1_phase, t1_dur);
  d.setCursor(66, 11);
  d.print(F("T2"));
  drawMiniBar(d, 80, 11, 48, t2_phase, t2_dur);

  // Meet countdown + event markers
  d.setCursor(0, 21);
  uint16_t lcm = lcm_u8(t1_dur, t2_dur);
  uint16_t until_meet = lcm - ((beat_count == 0) ? 0 : ((beat_count - 1) % lcm));
  d.print(F("meet:"));
  d.print(until_meet);
  if (last_meet)   { d.setCursor(60,  21); d.print(F("[MEET]")); }
  if (last_travel) { d.setCursor(96,  21); d.print(F("trv")); }
  if (last_swap)   { d.setCursor(116, 21); d.print(F("sw"));  }

  d.drawFastHLine(0, 30, 128, SSD1306_WHITE);

  // Row 1: BPM + ClkSrc
  const int16_t y_bpm = 33;
  d.setCursor(0, y_bpm);
  d.print(selected == PARAM_BPM ? F(">") : F(" "));
  d.print(F("BPM "));
  if (bpm < 100) d.print(F(" "));
  d.print(bpm);

  d.setCursor(60, y_bpm);
  d.print(selected == PARAM_CLK_SRC ? F(">") : F(" "));
  d.print(F("Src "));
  d.print(clockSourceLabel(clock_source));
  // active marker: (i) internal, (e) external, (!) ext requested but absent
  d.setCursor(108, y_bpm);
  if (clock_source == CLK_EXT && !ext_seen) d.print(F("(!)"));
  else if (ext_now) d.print(F("(e)"));
  else              d.print(F("(i)"));

  // Row 2: DurRef + DurTrav
  const int16_t y_durs = 43;
  d.setCursor(0, y_durs);
  d.print(selected == PARAM_DUR_REF ? F(">") : F(" "));
  d.print(F("DurRef"));
  d.setCursor(48, y_durs);
  d.print(dur_ref);

  d.setCursor(66, y_durs);
  d.print(selected == PARAM_DUR_TRAV ? F(">") : F(" "));
  d.print(F("DurTrav"));
  d.setCursor(122, y_durs);
  d.print(dur_trav);

  // Row 3: TravP + SwapP
  const int16_t y_prob = 53;
  d.setCursor(0, y_prob);
  d.print(selected == PARAM_TRAV_PROB ? F(">") : F(" "));
  d.print(F("TravP"));
  d.setCursor(48, y_prob);
  printPctFromU8(d, trav_prob);

  d.setCursor(72, y_prob);
  d.print(selected == PARAM_SWAP_PROB ? F(">") : F(" "));
  d.print(F("SwapP"));
  d.setCursor(110, y_prob);
  printPctFromU8(d, swap_prob);

  d.display();
}

// --- serial protocol --------------------------------------------------------
//
// Outgoing:
//   HELLO twinparadox arythmatik 0.1
//   STATE bpm=N dr=N dt=N tp=N sp=N cs=A|I|E ea=0|1 b=N mi=N swp=0|1
//         t1d=N t2d=N
//   EV beat | EV meet | EV travel | EV swap
//   OK <ack> | ERR <msg>
// Incoming:
//   HELLO? | PING | START | STOP
//   SET bpm <40..240> | SET dr <1..16> | SET dt <1..16>
//   SET tp <0..255>   | SET sp <0..255>
//   SET cs AUTO | SET cs INT | SET cs EXT
//
static void serialPrintHello() {
  Serial.println(F("HELLO twinparadox arythmatik 0.1"));
}

static void handleSet(char* args) {
  char* sp = strchr(args, ' ');
  if (!sp) { Serial.println(F("ERR badset")); return; }
  *sp = 0;
  const char* val = sp + 1;
  int v = atoi(val);
  if (strcmp(args, "bpm") == 0) {
    bpm = (uint8_t)constrain(v, 40, 240);
    dirty = true;
    Serial.print(F("OK bpm=")); Serial.println(bpm);
  } else if (strcmp(args, "dr") == 0) {
    dur_ref = (uint8_t)constrain(v, 1, 16);
    dirty = true;
    Serial.print(F("OK dr=")); Serial.println(dur_ref);
  } else if (strcmp(args, "dt") == 0) {
    dur_trav = (uint8_t)constrain(v, 1, 16);
    current_dur_trav = dur_trav;
    dirty = true;
    Serial.print(F("OK dt=")); Serial.println(dur_trav);
  } else if (strcmp(args, "tp") == 0) {
    trav_prob = (uint8_t)constrain(v, 0, 255);
    dirty = true;
    Serial.print(F("OK tp=")); Serial.println(trav_prob);
  } else if (strcmp(args, "sp") == 0) {
    swap_prob = (uint8_t)constrain(v, 0, 255);
    dirty = true;
    Serial.print(F("OK sp=")); Serial.println(swap_prob);
  } else if (strcmp(args, "cs") == 0) {
    if      (val[0] == 'A' || val[0] == 'a') clock_source = CLK_AUTO;
    else if (val[0] == 'I' || val[0] == 'i') clock_source = CLK_INT;
    else if (val[0] == 'E' || val[0] == 'e') clock_source = CLK_EXT;
    last_beat_ms = millis();
    dirty = true;
    Serial.print(F("OK cs=")); Serial.println((int)clock_source);
  } else {
    Serial.println(F("ERR unknownparam"));
  }
}

static void handleSerialLine(char* line) {
  if      (strncmp(line, "HELLO?", 6) == 0) serialPrintHello();
  else if (strncmp(line, "PING", 4)   == 0) Serial.println(F("OK pong"));
  else if (strncmp(line, "START", 5)  == 0) { telemetry_on = true;  Serial.println(F("OK start")); }
  else if (strncmp(line, "STOP", 4)   == 0) { telemetry_on = false; Serial.println(F("OK stop"));  }
  else if (strncmp(line, "SET ", 4)   == 0) handleSet(line + 4);
  else                                       Serial.println(F("ERR unknowncmd"));
}

static void serialPoll() {
  while (Serial.available()) {
    char c = (char)Serial.read();
    if (c == '\n' || c == '\r') {
      if (serial_idx > 0) {
        serial_buf[serial_idx] = 0;
        handleSerialLine(serial_buf);
        serial_idx = 0;
      }
    } else if (serial_idx < sizeof(serial_buf) - 1) {
      serial_buf[serial_idx++] = c;
    }
  }
}

static void maybeReportState() {
  if ((millis() - last_state_ms) < STATE_INTERVAL_MS) return;
  last_state_ms = millis();
  const bool ext_now = ext_clock_active();
  char cs_char = (clock_source == CLK_AUTO) ? 'A'
               : (clock_source == CLK_INT)  ? 'I' : 'E';
  uint16_t lcm = lcm_u8(t1_dur, t2_dur);
  uint16_t until_meet = lcm - ((beat_count == 0) ? 0 : ((beat_count - 1) % lcm));
  Serial.print(F("STATE bpm=")); Serial.print(bpm);
  Serial.print(F(" dr="));       Serial.print(dur_ref);
  Serial.print(F(" dt="));       Serial.print(dur_trav);
  Serial.print(F(" tp="));       Serial.print(trav_prob);
  Serial.print(F(" sp="));       Serial.print(swap_prob);
  Serial.print(F(" cs="));       Serial.print(cs_char);
  Serial.print(F(" ea="));       Serial.print(ext_now ? 1 : 0);
  Serial.print(F(" b="));        Serial.print(beat_count);
  Serial.print(F(" mi="));       Serial.print(until_meet);
  Serial.print(F(" swp="));      Serial.print(twin_swapped ? 1 : 0);
  Serial.print(F(" t1d="));      Serial.print(t1_dur);
  Serial.print(F(" t2d="));      Serial.println(t2_dur);
}
