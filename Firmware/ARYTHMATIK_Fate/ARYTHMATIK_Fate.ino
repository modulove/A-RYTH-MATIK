/*
 * Fate clone - gate-mode prototype for A-RYTH-MATIK
 *
 * Visual language adapted from the Geodesics Fate panel (Fate-DM.svg in
 * 01_IN/): big "FATE" title, two circles for the two events, parameter
 * bars below.  Circles fill while their gate is high; when fate is altered
 * on a given clock, an X is drawn between the circles to indicate the
 * swap routing.
 *
 * IO mapping (no analog available on A-RYTH-MATIK):
 *   CLK  in  -> Fate clock
 *   RST  in  -> reset step counter + zero stats
 *   OUT1 out -> Event 1 routed (post-fate)
 *   OUT2 out -> Event 2 routed (post-fate)
 *   OUT3 out -> Event 1 raw pattern (for A/B visual on scope)
 *   OUT4 out -> Event 2 raw pattern
 *   OUT5 out -> Trigger out (fires every clock)
 *   OUT6 out -> "Fate altered" indicator gate
 *
 * Encoder turn -> adjust selected param.  Click -> toggle param selection.
 *
 * Build:
 *   - Set Arduino IDE sketchbook to <repo>/02_WORK/Arduino/  so that the
 *     bundled libModulove under libraries/ is picked up automatically.
 *   - Board: "Arduino Nano" (or LGT8F328P clone), Processor "ATmega328P
 *     (Old Bootloader)" for stock A-RYTH-MATIK kits.
 */

#include "arythmatik.h"

using namespace modulove;

Arythmatik hw;

// A-RYTH-MATIK ships with 6 outputs. We define this locally so the sketch
// does not depend on libModulove exposing arythmatik::OUTPUT_COUNT at file
// scope (older versions don't).
static const uint8_t kNumOutputs = 6;

// 16-step gate patterns standing in for Event 1 / Event 2 CV inputs.
static const uint16_t PATTERN_A = 0b1010101010101010;
static const uint16_t PATTERN_B = 0b1001001000100010;

static uint8_t  step          = 0;
static uint32_t clock_count   = 0;
static uint32_t altered_count = 0;

// Last clock's results, latched for display while the gate is high.
static bool last_a            = false;
static bool last_b            = false;
static bool last_ev1          = false;
static bool last_ev2          = false;
static bool last_altered      = false;

static uint32_t gate_off_ms   = 0;
static const uint32_t GATE_LEN_MS = 20;

// Serial / web debug
// NOTE on ARYTHMATIK: Serial uses Arduino pins D0/D1, which are wired to
// LED_CH4 and LED_CH5 on the panel. Those two LEDs will flicker whenever
// serial data is moving. Actual gate outputs (D8/D9) are unaffected.
static const uint32_t STATE_INTERVAL_MS = 100;
static uint32_t last_state_ms = 0;
static char     serial_buf[48];
static uint8_t  serial_idx    = 0;
static bool     telemetry_on  = true;

// Parameters
static uint8_t free_will      = 128;   // 0..255  ->  0..100% alter probability
static int8_t  choices_depth  = 0;     // -128..127  ->  bias

enum Param { PARAM_FREEWILL, PARAM_DEPTH };
static Param selected = PARAM_FREEWILL;
static bool  dirty    = true;

static void onClockRising();
static void onEncoderClick(EncoderButton &eb);
static void onEncoderRotate(EncoderButton &eb);
static void onEncoderPressedRotate(EncoderButton &eb);
static void applyFateDelta(int step);
static void redraw();
static void serialPoll();
static void serialPrintHello();
static void maybeReportState();

// Acceleration: time of last rotation event used to scale step on fast turns.
static uint32_t last_rotate_ms = 0;

void setup() {
  hw.config.RotatePanel    = false;
  hw.config.ReverseEncoder = false;
  // DisableEchoClock exists only in newer libModulove revisions; skip it
  // so the sketch builds against either version of the library.
  hw.Init();

  hw.eb.setClickHandler(onEncoderClick);
  hw.eb.setEncoderHandler(onEncoderRotate);
  //hw.eb.setPressedEncoderHandler(onEncoderPressedRotate);

  randomSeed(analogRead(A7));
  Serial.begin(115200);
  serialPrintHello();
  redraw();
}

void loop() {
  hw.ProcessInputs();

  if (hw.clk.State() == DigitalInput::STATE_RISING) {
    onClockRising();
  }

  if (hw.rst.State() == DigitalInput::STATE_RISING) {
    step = 0;
    clock_count = 0;
    altered_count = 0;
    last_a = last_b = last_ev1 = last_ev2 = last_altered = false;
    dirty = true;
  }

  // Encoder rotation is handled in onEncoderRotate(), registered with
  // eb.setEncoderHandler() in setup().  Polling eb.increment() from loop()
  // does not work: it returns the cumulative count and stays non-zero
  // between rotations, causing the param to slam to its limit.

  if (gate_off_ms != 0 && (int32_t)(millis() - gate_off_ms) >= 0) {
    for (uint8_t i = 0; i < kNumOutputs; i++) hw.outputs[i].Low();
    gate_off_ms = 0;
    // Keep the latched display state for one more frame, then clear.
    last_ev1 = last_ev2 = false;
    last_a = last_b = false;
    dirty = true;
  }

  if (dirty) {
    redraw();
    dirty = false;
  }

  serialPoll();
  if (telemetry_on) maybeReportState();
}

static void onClockRising() {
  const bool a = (PATTERN_A >> (15 - step)) & 1;
  const bool b = (PATTERN_B >> (15 - step)) & 1;
  step = (step + 1) & 0x0F;
  clock_count++;

  int threshold = (int)free_will + (choices_depth / 2);
  threshold = constrain(threshold, 0, 255);
  const uint8_t roll = (uint8_t)random(256);
  const bool alter = (roll < (uint8_t)threshold);

  const bool ev1 = alter ? b : a;
  const bool ev2 = alter ? a : b;

  if (ev1)   hw.outputs[0].High();
  if (ev2)   hw.outputs[1].High();
  if (a)     hw.outputs[2].High();
  if (b)     hw.outputs[3].High();
             hw.outputs[4].High();   // Trigger out, every clock
  if (alter) hw.outputs[5].High();

  last_a       = a;
  last_b       = b;
  last_ev1     = ev1;
  last_ev2     = ev2;
  last_altered = alter;
  if (alter) altered_count++;

  gate_off_ms = millis() + GATE_LEN_MS;
  if (gate_off_ms == 0) gate_off_ms = 1;
  dirty = true;

  if (telemetry_on) {
    Serial.println(F("EV clock"));
    if (alter) Serial.println(F("EV alter"));
  }
}

static void onEncoderClick(EncoderButton &eb) {
  selected = (selected == PARAM_FREEWILL) ? PARAM_DEPTH : PARAM_FREEWILL;
  dirty = true;
}

// Plain rotate with acceleration: faster turns multiply the step.
//   slow / careful single turn  -> 1
//   steady turn (~ 7 / sec)     -> 3
//   rapid spin                  -> 6
static void onEncoderRotate(EncoderButton &eb) {
  int raw = eb.increment();
  if (raw == 0) return;
  int dir = (raw > 0) ? +1 : -1;

  uint32_t now = millis();
  uint32_t dt  = now - last_rotate_ms;
  last_rotate_ms = now;
  int mult = (dt <  60) ? 6 :
             (dt < 150) ? 3 : 1;

  applyFateDelta(dir * mult);
}

// Press + rotate: coarse jump (x10) for fast traversal of the value range.
static void onEncoderPressedRotate(EncoderButton &eb) {
  int raw = eb.increment();
  if (raw == 0) return;
  int dir = (raw > 0) ? +1 : -1;
  applyFateDelta(dir * 10);
  // Reset accel timer so a normal rotate just after the press doesn't
  // inherit the press+rotate burst as a "fast spin".
  last_rotate_ms = 0;
}

static void applyFateDelta(int step) {
  if (selected == PARAM_FREEWILL) {
    free_will = (uint8_t)constrain((int)free_will + step, 0, 255);
  } else {
    choices_depth = (int8_t)constrain((int)choices_depth + step, -128, 127);
  }
  dirty = true;
}

// --- OLED rendering ---------------------------------------------------------
//
// Layout (128 x 64):
//
//   y=0   F A T E              step  [!]       <- size 2 title, step, ALTER
//   y=18
//   y=20      (E1 circle)    (E2 circle)       <- r=10, centres x=32 / x=96
//   y=22      filled = firing this gate
//   y=30      X between circles = fate altered
//   y=42
//   y=46  >FW [============      ]  55%        <- bar 0..100%
//   y=56   CD [-----===---------]  +12%        <- bipolar bar centred
//
static void drawTitle(Adafruit_SSD1306 &d) {
  d.setTextSize(1);
  d.setTextColor(SSD1306_WHITE);
  d.setCursor(0, 0);
  d.print(F("FATE"));

  d.setTextSize(1);
  d.setCursor(64, 0);
  d.print(F("step "));
  if (step < 10) d.print(F(" "));
  d.print(step);

  if (last_altered) {
    d.fillRect(108, 0, 20, 9, SSD1306_WHITE);
    d.setTextColor(SSD1306_BLACK);
    d.setCursor(112, 1);
    d.print(F("ALT"));
    d.setTextColor(SSD1306_WHITE);
  }
}

static void drawEventCircles(Adafruit_SSD1306 &d) {
  const int16_t cy = 30;
  const int16_t r  = 10;
  const int16_t x1 = 32;
  const int16_t x2 = 96;

  // Outline circles for E1 and E2 - always visible.
  d.drawCircle(x1, cy, r, SSD1306_WHITE);
  d.drawCircle(x2, cy, r, SSD1306_WHITE);

  // Fill the circle whose post-fate event is firing.
  if (last_ev1) d.fillCircle(x1, cy, r - 2, SSD1306_WHITE);
  if (last_ev2) d.fillCircle(x2, cy, r - 2, SSD1306_WHITE);

  // Labels positioned above each circle.
  d.setTextSize(1);
  d.setTextColor(SSD1306_WHITE);
  d.setCursor(x1 - 6, cy - r - 9);
  d.print(F("E1"));
  d.setCursor(x2 - 6, cy - r - 9);
  d.print(F("E2"));

  // Swap indicator between the circles.
  if (last_altered) {
    // Cross "X" - the fate was altered, routing swapped.
    d.drawLine(x1 + r + 2, cy - 6, x2 - r - 2, cy + 6, SSD1306_WHITE);
    d.drawLine(x1 + r + 2, cy + 6, x2 - r - 2, cy - 6, SSD1306_WHITE);
  } else if (gate_off_ms != 0) {
    // Two short parallel arrows pointing nowhere == straight pass-through.
    d.drawLine(x1 + r + 4, cy - 3, x2 - r - 4, cy - 3, SSD1306_WHITE);
    d.drawLine(x1 + r + 4, cy + 3, x2 - r - 4, cy + 3, SSD1306_WHITE);
  }

  // Subtle raw-pattern dots below each circle - a/b independent of routing.
  if (last_a) d.fillRect(x1 - 1, cy + r + 3, 2, 2, SSD1306_WHITE);
  if (last_b) d.fillRect(x2 - 1, cy + r + 3, 2, 2, SSD1306_WHITE);
}

static void drawBar(Adafruit_SSD1306 &d,
                    int16_t y, const __FlashStringHelper *label,
                    bool isSelected, int16_t valuePct, bool bipolar) {
  // Cursor + label
  d.setTextSize(1);
  d.setCursor(0, y);
  d.print(isSelected ? F(">") : F(" "));
  d.print(label);

  // Bar geometry
  const int16_t bar_x = 22;
  const int16_t bar_w = 80;
  const int16_t bar_h = 6;
  d.drawRect(bar_x, y, bar_w, bar_h, SSD1306_WHITE);

  if (!bipolar) {
    int16_t fw = (int32_t)(bar_w - 2) * valuePct / 100;
    if (fw < 0) fw = 0;
    d.fillRect(bar_x + 1, y + 1, fw, bar_h - 2, SSD1306_WHITE);
  } else {
    // Centred bar that grows left or right.  centre column = mid of bar.
    const int16_t centre = bar_x + bar_w / 2;
    int16_t fw = (int32_t)((bar_w - 2) / 2) * valuePct / 100;
    if (fw >= 0) d.fillRect(centre, y + 1, fw, bar_h - 2, SSD1306_WHITE);
    else         d.fillRect(centre + fw, y + 1, -fw, bar_h - 2, SSD1306_WHITE);
    d.drawFastVLine(centre, y - 1, bar_h + 2, SSD1306_WHITE);
  }

  // Numeric readout right-aligned.
  d.setCursor(106, y);
  if (valuePct >= 0 && bipolar) d.print(F("+"));
  d.print(valuePct);
}

static void redraw() {
  Adafruit_SSD1306 &d = hw.display;
  d.clearDisplay();
  drawTitle(d);
  drawEventCircles(d);
  drawBar(d, 46, F("FW"), selected == PARAM_FREEWILL,
          (int16_t)map(free_will, 0, 255, 0, 100), false);
  drawBar(d, 56, F("CD"), selected == PARAM_DEPTH,
          (int16_t)map(choices_depth, -128, 127, -100, 100), true);
  d.display();
}

// --- serial protocol --------------------------------------------------------
//
// Outgoing:
//   HELLO fate arythmatik 0.1
//   STATE step=N fw=N dep=N clk=N alt=N lat=0|1 e1=0|1 e2=0|1
//   EV clock | EV alter
//   OK <ack> | ERR <msg>
// Incoming:
//   HELLO? | PING | START | STOP | SET fw <0..255> | SET dep <-128..127>
//
static void serialPrintHello() {
  Serial.println(F("HELLO fate arythmatik 0.1"));
}

static void handleSet(char* args) {
  char* sp = strchr(args, ' ');
  if (!sp) { Serial.println(F("ERR badset")); return; }
  *sp = 0;
  int v = atoi(sp + 1);
  if (strcmp(args, "fw") == 0) {
    free_will = (uint8_t)constrain(v, 0, 255);
    dirty = true;
    Serial.print(F("OK fw="));  Serial.println(free_will);
  } else if (strcmp(args, "dep") == 0) {
    choices_depth = (int8_t)constrain(v, -128, 127);
    dirty = true;
    Serial.print(F("OK dep=")); Serial.println(choices_depth);
  } else {
    Serial.println(F("ERR unknownparam"));
  }
}

static void handleSerialLine(char* line) {
  if (strncmp(line, "HELLO?", 6) == 0)      serialPrintHello();
  else if (strncmp(line, "PING", 4) == 0)   Serial.println(F("OK pong"));
  else if (strncmp(line, "START", 5) == 0)  { telemetry_on = true;  Serial.println(F("OK start")); }
  else if (strncmp(line, "STOP", 4) == 0)   { telemetry_on = false; Serial.println(F("OK stop"));  }
  else if (strncmp(line, "SET ", 4) == 0)   handleSet(line + 4);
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
  Serial.print(F("STATE step=")); Serial.print(step);
  Serial.print(F(" fw="));        Serial.print(free_will);
  Serial.print(F(" dep="));       Serial.print(choices_depth);
  Serial.print(F(" clk="));       Serial.print(clock_count);
  Serial.print(F(" alt="));       Serial.print(altered_count);
  Serial.print(F(" lat="));       Serial.print(last_altered ? 1 : 0);
  Serial.print(F(" e1="));        Serial.print(last_ev1 ? 1 : 0);
  Serial.print(F(" e2="));        Serial.println(last_ev2 ? 1 : 0);
}
