/*
 * Arythmatik: Quantum Clock Divider / Sequencer Firmware with Negative Time / Time dillation
 *
 * 6-channel x 32-step sequencer with physics-flavored chaos plus a rock-solid
 * divider layer so it can actually drive a patch:
 *
 *   - Quantum Tunneling: chance to step backward instead of forward (global)
 *   - Mutation:          chance for each step's state to flip on RST COLLAPSE
 *   - Time Dilation:     RST DILATE loads max temporal mass; clock then divides
 *                        by 8, 7, 6, ... back to 1 over the next 8 beats
 *
 *   Per channel:
 *     - Mode:   TRIG / GATE / FLIPFLOP
 *     - Lock:   LOCK = immune to mutation AND tunneling (use as clock anchor)
 *               FREE = full quantum behavior on this channel
 *     - Preset: loads /2, /4, /8, /16, /32, E(k,n), or RAND into the channel
 *
 * IO mapping:
 *   CLK in  -> advance one step (or 1/N step while temporal mass is engaged)
 *   RST in  -> COLLAPSE: reset to step 0, mutate FREE channels, fire step 0
 *              DILATE:   load max temporal mass (no reset)
 *   OUT1..6 -> per-channel trigger / gate / flip-flop
 *
 * Default patch:
 *   CH1 = /4  locked TRIG   (kick on quarters)
 *   CH2 = /2  locked TRIG   (hat on 8ths)
 *   CH3 = /16 locked TRIG   (bar pulse / chord change)
 *   CH4 = RND unlocked GATE
 *   CH5 = RND unlocked FLIP
 *   CH6 = RND unlocked FLIP
 *
 * Encoder: click toggles SELECT_PARAM <-> EDIT_PARAM.
 *          Rotate in SELECT moves the cursor through 21 params.
 *          Rotate in EDIT changes the selected param's value.
 *
 * Param order: 0..2 globals (Tunnel, Mutate, RstMode), then per channel
 *              CH1 mode/lock/preset, CH2 mode/lock/preset, ..., CH6.
 */

#include <Arduino.h>
#include <arythmatik.h>

using namespace modulove;

Arythmatik am;

// --- Sequence state ---------------------------------------------------------
const int NUM_STEPS = 32;
const int NUM_CHANNELS = 6;
bool sequence[NUM_CHANNELS][NUM_STEPS];

int currentStep = 0;     // FREE channels follow this (subject to tunneling)
int monotonicStep = 0;   // LOCKED channels follow this (always +1, no tunneling)
int tunnelingProbability = 15;
int mutationAmount = 20;

// --- Time Dilation ----------------------------------------------------------
enum RstMode { COLLAPSE, DILATE };
RstMode rstMode = COLLAPSE;
int temporalMass = 0;
int clockDivCounter = 0;

// --- Per-channel config -----------------------------------------------------
enum OutMode { TRIG, GATE, FLIPFLOP };
OutMode channelModes[NUM_CHANNELS]  = {TRIG, TRIG, TRIG, GATE, FLIPFLOP, FLIPFLOP};
bool    channelLocked[NUM_CHANNELS] = {true, true, true, false, false, false};

enum Preset {
  PRESET_NONE,      // no-op slot
  PRESET_DIV2,
  PRESET_DIV4,
  PRESET_DIV8,
  PRESET_DIV16,
  PRESET_DIV32,
  PRESET_EUC_3_8,   // tresillo; only euclidean kept for flash budget
  PRESET_RANDOM,
  PRESET_COUNT
};
Preset channelPreset[NUM_CHANNELS] = {
  PRESET_DIV4, PRESET_DIV2, PRESET_DIV16,
  PRESET_RANDOM, PRESET_RANDOM, PRESET_RANDOM
};

bool flipFlopStates[NUM_CHANNELS] = {false};
unsigned long triggerTimers[NUM_CHANNELS] = {0};
const int TRIGGER_DURATION = 20;

// --- UI state ---------------------------------------------------------------
enum UIState { SELECT_PARAM, EDIT_PARAM };
UIState uiState = SELECT_PARAM;
int selectedParam = 0;
const int NUM_GLOBAL_PARAMS = 3;                                  // 0..2
const int MAX_PARAMS = NUM_GLOBAL_PARAMS + NUM_CHANNELS * 3;      // 3 + 18 = 21

unsigned long lastInteractionTime = 0;
const unsigned long UI_TIMEOUT = 3000;
float phase = 0.0;

// --- Forward decls ----------------------------------------------------------
void mutateSequence();
void advanceTime();
void fireChannels();
void updateUI();
void writeDivN(int ch, int n);
void writeEuclidean(int ch, int k, int n);
void writeRandom(int ch);
void applyPreset(int ch, Preset p);
const char* presetLabel(Preset p);
static void onEncoderClick(EncoderButton &eb);
static void onEncoderRotate(EncoderButton &eb);

// --- Pattern writers --------------------------------------------------------
void writeDivN(int ch, int n) {
  for (int s = 0; s < NUM_STEPS; s++) sequence[ch][s] = (n > 0) && (s % n == 0);
}

// Even-distribution euclidean: k pulses across n positions, then tile to 32.
void writeEuclidean(int ch, int k, int n) {
  bool pat[NUM_STEPS] = {false};
  if (k > 0 && n > 0) {
    for (int i = 0; i < k; i++) {
      int pos = (i * n) / k;
      if (pos < NUM_STEPS) pat[pos] = true;
    }
  }
  for (int s = 0; s < NUM_STEPS; s++) sequence[ch][s] = pat[s % n];
}

void writeRandom(int ch) {
  for (int s = 0; s < NUM_STEPS; s++) sequence[ch][s] = random(2);
}

void applyPreset(int ch, Preset p) {
  switch (p) {
    case PRESET_DIV2:     writeDivN(ch, 2);  break;
    case PRESET_DIV4:     writeDivN(ch, 4);  break;
    case PRESET_DIV8:     writeDivN(ch, 8);  break;
    case PRESET_DIV16:    writeDivN(ch, 16); break;
    case PRESET_DIV32:    writeDivN(ch, 32); break;
    case PRESET_EUC_3_8:  writeEuclidean(ch, 3, 8); break;
    case PRESET_RANDOM:   writeRandom(ch);          break;
    case PRESET_NONE:
    default:              /* keep current */        break;
  }
}

const char* presetLabel(Preset p) {
  switch (p) {
    case PRESET_NONE:    return "-";
    case PRESET_DIV2:    return "/2";
    case PRESET_DIV4:    return "/4";
    case PRESET_DIV8:    return "/8";
    case PRESET_DIV16:   return "/16";
    case PRESET_DIV32:   return "/32";
    case PRESET_EUC_3_8: return "E3/8";
    case PRESET_RANDOM:  return "RAND";
    default:             return "?";
  }
}

// --- Setup ------------------------------------------------------------------
void setup() {
  am.Init();

  am.display.setTextSize(1);
  am.display.setTextColor(1);

  am.eb.setClickHandler(onEncoderClick);
  am.eb.setEncoderHandler(onEncoderRotate);

  randomSeed(analogRead(A0));

  // Apply default presets for each channel.
  for (int c = 0; c < NUM_CHANNELS; c++) {
    applyPreset(c, channelPreset[c]);
  }
}

// --- Mutation: skips locked channels ---------------------------------------
void mutateSequence() {
  for (int c = 0; c < NUM_CHANNELS; c++) {
    if (channelLocked[c]) continue;
    for (int s = 0; s < NUM_STEPS; s++) {
      if (random(100) < mutationAmount) {
        sequence[c][s] = !sequence[c][s];
      }
    }
  }
}

// Fire all channels for the *current* step counters (no advance).
void fireChannels() {
  for (int i = 0; i < NUM_CHANNELS; i++) {
    int step = channelLocked[i] ? monotonicStep : currentStep;
    bool isActive = sequence[i][step];

    if (isActive) {
      if (channelModes[i] == TRIG) {
        am.outputs[i].High();
        triggerTimers[i] = millis();
      } else if (channelModes[i] == GATE) {
        am.outputs[i].High();
      } else if (channelModes[i] == FLIPFLOP) {
        flipFlopStates[i] = !flipFlopStates[i];
        if (flipFlopStates[i]) am.outputs[i].High();
        else am.outputs[i].Low();
      }
    } else {
      if (channelModes[i] == GATE) {
        am.outputs[i].Low();
      }
    }
  }
}

void advanceTime() {
  // Monotonic clock for LOCKED channels always +1.
  monotonicStep = (monotonicStep + 1) % NUM_STEPS;

  // Quantum tunneling for FREE channels.
  if (random(100) < tunnelingProbability) {
    currentStep -= random(1, 4);
    if (currentStep < 0) currentStep += NUM_STEPS;
  } else {
    currentStep = (currentStep + 1) % NUM_STEPS;
  }

  fireChannels();
}

// --- Encoder handlers -------------------------------------------------------
static void onEncoderClick(EncoderButton &eb) {
  lastInteractionTime = millis();
  uiState = (uiState == SELECT_PARAM) ? EDIT_PARAM : SELECT_PARAM;
}

static void onEncoderRotate(EncoderButton &eb) {
  int encDelta = eb.increment();
  if (encDelta == 0) return;
  lastInteractionTime = millis();

  if (uiState == SELECT_PARAM) {
    selectedParam = (selectedParam + encDelta + MAX_PARAMS) % MAX_PARAMS;
    return;
  }

  // EDIT_PARAM
  if (selectedParam == 0) {
    tunnelingProbability = constrain(tunnelingProbability + encDelta * 5, 0, 100);
    return;
  }
  if (selectedParam == 1) {
    mutationAmount = constrain(mutationAmount + encDelta * 5, 0, 100);
    return;
  }
  if (selectedParam == 2) {
    rstMode = (rstMode == COLLAPSE) ? DILATE : COLLAPSE;
    return;
  }

  // Channel sub-params: 3 entries per channel (mode, lock, preset).
  int idx = selectedParam - NUM_GLOBAL_PARAMS;
  int ch = idx / 3;
  int sub = idx % 3;
  if (sub == 0) {
    int mode = (int)channelModes[ch];
    mode = (mode + encDelta + 3) % 3;
    channelModes[ch] = (OutMode)mode;
  } else if (sub == 1) {
    channelLocked[ch] = !channelLocked[ch];
  } else {
    int p = (int)channelPreset[ch];
    p = (p + encDelta + PRESET_COUNT) % PRESET_COUNT;
    channelPreset[ch] = (Preset)p;
    applyPreset(ch, (Preset)p);
  }
}

// --- Display ----------------------------------------------------------------
void updateUI() {
  bool isInteracting = (millis() - lastInteractionTime < UI_TIMEOUT);

  am.display.clearDisplay();

  if (isInteracting) {
    // --- EDIT VIEW ---
    am.display.setCursor(0, 0);
    am.display.print(uiState == EDIT_PARAM ? "EDITING" : "SELECTING");
    am.display.setCursor(80, 0);
    am.display.print("P:"); am.display.print(selectedParam);

    am.display.setCursor(0, 16);
    am.display.print("> ");
    if (selectedParam == 0) {
      am.display.print("Tunnel: "); am.display.print(tunnelingProbability); am.display.print("%");
    } else if (selectedParam == 1) {
      am.display.print("Mutate: "); am.display.print(mutationAmount); am.display.print("%");
    } else if (selectedParam == 2) {
      am.display.print("RST: "); am.display.print(rstMode == COLLAPSE ? "COLLAPSE" : "DILATE");
    } else {
      int idx = selectedParam - NUM_GLOBAL_PARAMS;
      int ch = idx / 3;
      int sub = idx % 3;
      am.display.print("CH "); am.display.print(ch + 1); am.display.print(" ");
      if (sub == 0) {
        am.display.print("Mode: ");
        if (channelModes[ch] == TRIG)     am.display.print("TRIG");
        if (channelModes[ch] == GATE)     am.display.print("GATE");
        if (channelModes[ch] == FLIPFLOP) am.display.print("FLIP");
      } else if (sub == 1) {
        am.display.print("Lock: ");
        am.display.print(channelLocked[ch] ? "LOCK" : "FREE");
      } else {
        am.display.print("Pre:  ");
        am.display.print(presetLabel(channelPreset[ch]));
      }
    }

    // Show pattern of whichever channel is being inspected.
    int displayCh = 0;
    if (selectedParam >= NUM_GLOBAL_PARAMS) {
      displayCh = (selectedParam - NUM_GLOBAL_PARAMS) / 3;
    }
    am.display.setCursor(0, 36);
    am.display.print("CH "); am.display.print(displayCh + 1);
    am.display.print(channelLocked[displayCh] ? " [L] " : " [F] ");
    am.display.print(presetLabel(channelPreset[displayCh]));

    int playStep = channelLocked[displayCh] ? monotonicStep : currentStep;
    for (int s = 0; s < NUM_STEPS; s++) {
      int x = s * 4;
      if (sequence[displayCh][s]) {
        am.display.fillRect(x, 50, 3, 10, 1);
      } else {
        am.display.drawLine(x, 55, x + 2, 55, 1);
      }
    }
    am.display.drawRect(playStep * 4, 48, 4, 14, 1);

  } else {
    // --- PERFORMANCE VIEW ---
    // One-line header.
    am.display.setCursor(0, 0);
    am.display.print("T:");  am.display.print(tunnelingProbability);
    am.display.print(" M:"); am.display.print(mutationAmount);
    am.display.print(" S:"); am.display.print(currentStep);

    // Mutated sine waveform, stretched horizontally while temporal mass loaded.
    float timeStretch = max(1, temporalMass);
    phase += (tunnelingProbability * 0.005) + 0.05;
    if (phase > 2 * PI) phase -= 2 * PI;

    for (int x = 0; x < 128; x++) {
      float wave = sin(phase + (x * (0.05 / timeStretch)));
      if (mutationAmount > 0) {
        wave += ((float)random(-100, 100) / 100.0) * (mutationAmount / 100.0);
      }
      int y = 22 + (int)(wave * 8);
      y = constrain(y, 10, 34);
      am.display.drawPixel(x, y, 1);
    }

    // 6-channel grid: locked rows tagged with a leading dot column at x=-1...
    // (we only have 128px wide, NUM_STEPS*4 = 128 — no room left of column 0)
    // Instead, mark locked rows by drawing a small bar at the far right.
    for (int c = 0; c < NUM_CHANNELS; c++) {
      for (int s = 0; s < NUM_STEPS; s++) {
        int x = s * 4;
        int y = 40 + (c * 4);
        if (sequence[c][s]) am.display.fillRect(x, y, 3, 3, 1);
        else am.display.drawPixel(x + 1, y + 1, 1);
      }
      if (channelLocked[c]) {
        am.display.drawPixel(127, 41 + (c * 4), 1);
      }
    }
    // Two playheads: locked vs free.
    am.display.drawLine(monotonicStep * 4, 40, monotonicStep * 4, 51, 1);
    am.display.drawLine(currentStep   * 4, 52, currentStep   * 4, 63, 1);
  }

  am.display.display();
}

// --- Loop -------------------------------------------------------------------
void loop() {
  am.ProcessInputs();   // also calls eb.update() internally

  // Turn off TRIG outputs after their pulse duration.
  unsigned long now = millis();
  for (int i = 0; i < NUM_CHANNELS; i++) {
    if (channelModes[i] == TRIG && triggerTimers[i] > 0) {
      if (now - triggerTimers[i] >= TRIGGER_DURATION) {
        am.outputs[i].Low();
        triggerTimers[i] = 0;
      }
    }
  }

  // RST rising edge.
  if (am.rst.State() == DigitalInput::STATE_RISING) {
    if (rstMode == COLLAPSE) {
      currentStep = 0;
      monotonicStep = 0;
      mutateSequence();   // only mutates FREE channels
      fireChannels();     // fire step 0 immediately (no advance)
    } else { // DILATE
      temporalMass = 8;
      clockDivCounter = 0;
    }
  }

  // CLK rising edge with optional time dilation.
  if (am.clk.State() == DigitalInput::STATE_RISING) {
    if (temporalMass > 0) {
      clockDivCounter++;
      if (clockDivCounter >= temporalMass) {
        clockDivCounter = 0;
        advanceTime();
        temporalMass--;
      }
    } else {
      advanceTime();
    }
  }

  updateUI();
}
