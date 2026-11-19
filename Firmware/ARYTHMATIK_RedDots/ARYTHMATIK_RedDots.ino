#include <Arduino.h>
#include <EEPROM.h>
#include <arythmatik.h> // The real hardware abstraction library by Adam Wonak

// Bring `arythmatik::OUTPUT_COUNT` (and friends) into scope without the
// `modulove::` prefix.
using namespace modulove;

// Instantiate the core hardware class from the modulove namespace
modulove::Arythmatik module;

// Forward declarations for EncoderButton callbacks (EncoderButton class itself
// comes in transitively via <arythmatik.h>).
void onEncoderClick(EncoderButton& eb);
void onEncoderTurn(EncoderButton& eb);
void onEncoderLongPress(EncoderButton& eb);
void reseedDots();
void loadSettings();
void saveSettings();

// --- Cosmological Engine States ---
enum CosmicEpoch { PRIMORDIAL_COCOON, THE_CLIFF, QUASI_STAR_PEAK, COSMIC_DECAY };
CosmicEpoch currentEpoch = PRIMORDIAL_COCOON;

volatile unsigned long masterClockCount = 0;
volatile bool clockTriggered = false;
volatile bool resetTriggered = false;
volatile bool encoderClickFlag = false;
volatile bool encoderLongPressFlag = false;
// Pending encoder ticks since handleMenuInput() last consumed them. Updated
// only from the EncoderButton turn callback, which fires once per detent.
int pendingEncoderTicks = 0;

// True while user is in the settings/config overlay. Outside config mode the
// starfield is rendered fullscreen and the encoder is mostly inert.
bool configMode = false;

// Dual Concurrent Timing Engines
float timeAccumulatorA = 0;
float timeAccumulatorB = 0;

// --- Configurable Output Modes ---
enum OutputMode { MODE_TRIGGER, MODE_GATE, MODE_FLIPFLOP };
OutputMode channelModes[arythmatik::OUTPUT_COUNT] = {MODE_TRIGGER, MODE_TRIGGER, MODE_GATE, MODE_GATE, MODE_FLIPFLOP, MODE_FLIPFLOP};
const char* modeNames[] = {"TRIG", "GATE", "F-FLIP"};

// --- Pattern Engine for outs 1-3 ---
// GRIDS: outs 1-3 driven by Mutable Instruments Grids drum-map corner
//        patterns (BD/SD/HH), epoch picks which corner.
// RANDOM: outs 1-3 fall back to the original epoch-driven random generator
//        (same logic as outs 4-6).
// Outs 4-6 always use the random generator regardless of engine.
enum Engine { ENGINE_GRIDS, ENGINE_RANDOM };
Engine currentEngine = ENGINE_GRIDS;
const char* engineNames[] = {"GRDS", "RAND"};
uint8_t gridsStep = 0;   // 0..31, advances on each stepA event

// --- Menu & Parameter States ---
// NUM_PARAMS is a sentinel for modulo cycling; must remain last.
enum MenuParameter { PARAM_SPEED_A, PARAM_SPEED_B, PARAM_MUTATION, PARAM_CH_SELECT, PARAM_CH_MODE, PARAM_ENGINE, PARAM_ROTATE, NUM_PARAMS };
MenuParameter currentParam = PARAM_SPEED_A;

int clockDivisorA = 4;   
int clockDivisorB = 6;   
int mutationPercent = 0; 
int selectedChannel = 0; 

// Physical Output Tracking
bool channelHardwareStates[arythmatik::OUTPUT_COUNT] = {false, false, false, false, false, false};
const unsigned long TRIGGER_DURATION = 15; 
unsigned long triggerTurnOffTime[arythmatik::OUTPUT_COUNT] = {0, 0, 0, 0, 0, 0};
unsigned long gateTurnOffTime[arythmatik::OUTPUT_COUNT] = {0, 0, 0, 0, 0, 0};

// Visual Starfield Dots
struct RedDot { int x; int y; int radius; bool active; };
RedDot cosmicDots[12];

// --- Mutable Instruments Grids drum-map corner patterns ---
// Each node = 3 voices (BD, SD, HH) × 32 steps × 1 byte (weight 0-255).
// Indexed directly as `node[voice * 32 + step]`. Odd-numbered step slots
// are naturally zero in the source data — those are rests at 32-PPQN.
// Source: pichenettes/eurorack grids/resources.cc, GPLv3, (c) Émilie Gillet.
// We use only the 4 extreme corners of the 5x5 drum_map[][] grid:
//   node_10 -> (X=0,   Y=0)   straight / driving      -> THE_CLIFF
//   node_22 -> (X=255, Y=255) syncopated / chaotic    -> PRIMORDIAL_COCOON
//   node_24 -> (X=255, Y=0)   afro / polymetric       -> QUASI_STAR_PEAK
//   node_11 -> (X=0,   Y=255) sparse / hip-hop        -> COSMIC_DECAY
const uint8_t PROGMEM grids_node_10[96] = {
    145,0,0,0,0,0,109,0, 0,0,0,0,255,0,109,0, 72,0,218,0,0,0,0,0, 36,0,0,0,182,0,0,0,
    0,0,127,0,159,0,127,0, 159,0,191,0,223,0,63,0, 255,0,95,0,31,0,95,0, 31,0,8,0,63,0,8,0,
    255,0,0,0,145,0,0,0, 182,0,109,0,109,0,109,0, 218,0,0,0,72,0,0,0, 182,0,72,0,182,0,36,0
};
const uint8_t PROGMEM grids_node_11[96] = {
    255,0,0,0,0,0,0,0, 0,0,0,0,0,0,0,0, 255,0,0,0,218,0,72,36, 0,0,182,0,0,0,145,109,
    0,0,127,0,0,0,42,0, 212,0,0,212,0,0,212,0, 0,0,0,0,42,0,0,0, 255,0,0,0,170,170,127,85,
    145,0,109,109,218,109,72,0, 145,0,72,0,218,0,109,0, 182,0,109,0,255,0,72,0, 182,109,36,109,255,109,109,0
};
const uint8_t PROGMEM grids_node_22[96] = {
    255,0,0,0,42,0,0,0, 212,0,0,0,8,0,212,0, 170,0,0,0,85,0,0,0, 212,0,8,0,127,0,8,0,
    255,0,85,0,0,0,0,0, 226,0,85,0,0,0,198,0, 0,0,141,0,56,0,0,0, 170,0,28,0,0,0,113,0,
    113,0,56,0,255,0,0,0, 85,0,56,0,226,0,0,0, 0,0,170,0,0,0,141,0, 28,0,28,0,198,0,28,0
};
const uint8_t PROGMEM grids_node_24[96] = {
    170,0,0,0,0,255,0,0, 198,0,0,0,0,28,0,0, 141,0,0,0,0,226,0,0, 56,0,0,113,0,85,0,0,
    255,0,0,0,0,113,0,0, 85,0,0,0,0,226,0,0, 141,0,0,8,0,170,56,56, 198,0,0,56,0,141,28,0,
    255,0,0,0,0,191,0,0, 159,0,0,0,0,223,0,0, 95,0,0,0,0,63,0,0, 127,0,0,0,0,31,0,0
};
// Indexed by CosmicEpoch enum. Lives in PROGMEM so the pointer table also
// costs flash, not RAM. Read with pgm_read_word() then pgm_read_byte().
const uint8_t* const PROGMEM epochGridsNode[] = {
    grids_node_22,   // PRIMORDIAL_COCOON
    grids_node_10,   // THE_CLIFF
    grids_node_24,   // QUASI_STAR_PEAK
    grids_node_11    // COSMIC_DECAY
};

// --- Real libModulove Hardware Callbacks ---
// NOTE: libModulove's PCINT0_vect fires BOTH handlers on any edge of D11 or D13,
// so each handler must filter by reading its own pin and only act on the rising edge.
void onClockInput() {
    if (digitalRead(CLK_PIN) == HIGH) clockTriggered = true;
}

void onResetInput() {
    if (digitalRead(RST_PIN) == HIGH) resetTriggered = true;
}

void onEncoderClick(EncoderButton& eb) {
    encoderClickFlag = true;
}

// Fired once per detent. eb.increment() is only delta-correct inside this
// handler — polling it from loop() returns the last delta forever.
void onEncoderTurn(EncoderButton& eb) {
    pendingEncoderTicks += eb.increment();
}

// Fires at the long-press threshold (default 750ms) without waiting for
// release. Toggles config mode; click handler does NOT also fire because the
// library disambiguates long vs short releases internally.
void onEncoderLongPress(EncoderButton& eb) {
    encoderLongPressFlag = true;
}

// Re-randomize starfield dots within the currently-visible starfield rect.
// Width depends on whether the config-mode menu panel is overlaying the right
// portion of the screen.
void reseedDots() {
    int xMax = configMode ? 72 : 124;
    for (int i = 0; i < 12; i++) {
        cosmicDots[i] = { (int)random(4, xMax), (int)random(14, 54), (int)random(1, 4), false };
    }
}

// --- EEPROM persistence ---
// Bump EEPROM_MAGIC whenever the Settings layout changes; the magic mismatch
// makes the next boot fall back to compiled-in defaults instead of loading
// garbage.
const uint16_t EEPROM_MAGIC = 0xD076u;   // bump on layout change (was 0xD075)
const int EEPROM_ADDR = 0;

struct Settings {
    uint16_t magic;
    int clockDivisorA;
    int clockDivisorB;
    int mutationPercent;
    OutputMode channelModes[arythmatik::OUTPUT_COUNT];
    bool rotatePanel;
    Engine engine;
};

void loadSettings() {
    Settings s;
    EEPROM.get(EEPROM_ADDR, s);
    if (s.magic != EEPROM_MAGIC) return;   // first boot / schema bump
    clockDivisorA   = s.clockDivisorA;
    clockDivisorB   = s.clockDivisorB;
    mutationPercent = s.mutationPercent;
    for (int i = 0; i < arythmatik::OUTPUT_COUNT; i++) channelModes[i] = s.channelModes[i];
    module.config.RotatePanel = s.rotatePanel;
    currentEngine = s.engine;
}

void saveSettings() {
    Settings s;
    s.magic           = EEPROM_MAGIC;
    s.clockDivisorA   = clockDivisorA;
    s.clockDivisorB   = clockDivisorB;
    s.mutationPercent = mutationPercent;
    for (int i = 0; i < arythmatik::OUTPUT_COUNT; i++) s.channelModes[i] = channelModes[i];
    s.rotatePanel     = module.config.RotatePanel;
    s.engine          = currentEngine;
    EEPROM.put(EEPROM_ADDR, s);   // EEPROM.put only writes bytes that differ
}

void setup() {
    // Compiled-in defaults. loadSettings() may overwrite these from EEPROM.
    // RotatePanel MUST be set before module.Init() since the library bakes
    // the I/O pin mapping at init time.
    module.config.RotatePanel = true;
    loadSettings();

    // 1. Initialize Adam Wonak's Hardware Layer
    module.Init();

    // 2. Attach native hardware interrupt handlers via libModulove
    module.AttachClockHandler(onClockInput);
    module.AttachResetHandler(onResetInput);

    // 3. Register encoder callbacks: short click cycles params (config mode
    //    only), turn edits the selected param's value, long press toggles
    //    config mode and saves on exit.
    module.eb.setClickHandler(onEncoderClick);
    module.eb.setEncoderHandler(onEncoderTurn);
    module.eb.setLongPressHandler(onEncoderLongPress);

    // Seed generator
    randomSeed(analogRead(A0) + analogRead(A1));
    reseedDots();   // boots in main (fullscreen) mode
}

void handleMenuInput() {
    // Read the embedded libModulove EncoderButton state
    module.eb.update();

    // Long press toggles config mode in/out. On exit, persist to EEPROM and
    // re-apply display rotation immediately for visual feedback (full I/O
    // re-map needs a power-cycle though — libModulove bakes pin mapping in
    // Init()).
    if (encoderLongPressFlag) {
        encoderLongPressFlag = false;
        configMode = !configMode;
        reseedDots();
        if (!configMode) {
            saveSettings();
            module.display.setRotation(module.config.RotatePanel ? 2 : 0);
        }
    }

    // Click and rotate are inert outside config mode.
    if (!configMode) {
        // Drain any pending ticks so a turn-then-enter-config doesn't apply
        // a stale delta to whatever param happens to be selected.
        encoderClickFlag = false;
        pendingEncoderTicks = 0;
        return;
    }

    // Short click cycles to the next menu parameter (modulo NUM_PARAMS).
    if (encoderClickFlag) {
        encoderClickFlag = false;
        currentParam = (MenuParameter)(((int)currentParam + 1) % NUM_PARAMS);
    }

    // Consume any ticks accumulated by onEncoderTurn() since last loop.
    int knobticks = pendingEncoderTicks;
    pendingEncoderTicks = 0;
    if (knobticks != 0) {
        switch(currentParam) {
            case PARAM_SPEED_A:   clockDivisorA = constrain(clockDivisorA + knobticks, 1, 32); break;
            case PARAM_SPEED_B:   clockDivisorB = constrain(clockDivisorB + knobticks, 1, 32); break;
            case PARAM_MUTATION:  mutationPercent = constrain(mutationPercent + (knobticks * 5), 0, 100); break;
            case PARAM_CH_SELECT: selectedChannel = constrain(selectedChannel + knobticks, 0, 5); break;
            case PARAM_CH_MODE: {
                int idx = (int)channelModes[selectedChannel] + knobticks;
                if (idx < 0) idx = 2;
                if (idx > 2) idx = 0;
                channelModes[selectedChannel] = (OutputMode)idx;
                break;
            }
            case PARAM_ENGINE:
                // Any turn flips between Grids and Random.
                currentEngine = (currentEngine == ENGINE_GRIDS) ? ENGINE_RANDOM : ENGINE_GRIDS;
                break;
            case PARAM_ROTATE:
                // Any turn flips the rotation flag, with live display feedback.
                module.config.RotatePanel = !module.config.RotatePanel;
                module.display.setRotation(module.config.RotatePanel ? 2 : 0);
                break;
            default: break;
        }
    }
}

void drawInterface() {
    // Utilize the internal Adafruit display instance embedded inside the libModulove class
    module.display.clearDisplay();
    module.display.setTextSize(1);
    module.display.setTextColor(SSD1306_WHITE);

    // Title Banner (epoch name + engine tag) — always visible
    module.display.setCursor(2, 0);
    module.display.print("EP:");
    switch(currentEpoch) {
        case PRIMORDIAL_COCOON: module.display.print("ION COCOON"); break;
        case THE_CLIFF:         module.display.print("THE CLIFF"); break;
        case QUASI_STAR_PEAK:   module.display.print("QUASI-PEAK"); break;
        case COSMIC_DECAY:      module.display.print("CSM DECAY"); break;
    }
    // Engine tag pushed flush right in fullscreen, hidden under CFG marker
    // in config mode.
    if (configMode) {
        module.display.setCursor(108, 0);
        module.display.print("CFG");
    } else {
        module.display.setCursor(104, 0);
        module.display.print(engineNames[currentEngine]);
    }
    module.display.drawFastHLine(0, 9, 128, SSD1306_WHITE);

    // Starfield renderer — width follows configMode (fullscreen vs. left half).
    for (int i = 0; i < 12; i++) {
        if (cosmicDots[i].active) {
            module.display.drawCircle(cosmicDots[i].x, cosmicDots[i].y, cosmicDots[i].radius, SSD1306_WHITE);
            if (cosmicDots[i].radius > 2) module.display.drawPixel(cosmicDots[i].x, cosmicDots[i].y, SSD1306_WHITE);
        } else if (currentEpoch != COSMIC_DECAY && random(0, 100) < 3) {
            module.display.drawPixel(cosmicDots[i].x, cosmicDots[i].y, SSD1306_WHITE);
        }
    }

    if (configMode) {
        // Vertical divider and right-side parameter menu (7 rows at 7px stride).
        module.display.drawFastVLine(76, 10, 54, SSD1306_WHITE);

        int cursorIndicatorY = 11 + ((int)currentParam * 7);
        module.display.setCursor(79, cursorIndicatorY);
        module.display.print(">");

        module.display.setCursor(87, 11); module.display.print("DA:"); module.display.print(clockDivisorA);
        module.display.setCursor(87, 18); module.display.print("DB:"); module.display.print(clockDivisorB);
        module.display.setCursor(87, 25); module.display.print("MU:"); module.display.print(mutationPercent);
        module.display.setCursor(87, 32); module.display.print("CH:"); module.display.print(selectedChannel + 1);
        module.display.setCursor(87, 39); module.display.print(modeNames[channelModes[selectedChannel]]);
        module.display.setCursor(87, 46); module.display.print(engineNames[currentEngine]);
        module.display.setCursor(87, 53); module.display.print("RT:"); module.display.print(module.config.RotatePanel ? "ON" : "OFF");

        // Compact bottom monitor (3px tall) in the left starfield half only.
        for (int i = 0; i < arythmatik::OUTPUT_COUNT; i++) {
            int x = 2 + (i * 12);
            if (channelHardwareStates[i]) module.display.fillRect(x, 60, 9, 3, SSD1306_WHITE);
            else                          module.display.drawRect(x, 60, 9, 3, SSD1306_WHITE);
        }
    } else {
        // Fullscreen mode: wider monitor blocks spread across full width.
        for (int i = 0; i < arythmatik::OUTPUT_COUNT; i++) {
            int x = 2 + (i * 21);
            if (channelHardwareStates[i]) module.display.fillRect(x, 57, 18, 5, SSD1306_WHITE);
            else                          module.display.drawRect(x, 57, 18, 5, SSD1306_WHITE);
        }
    }

    module.display.display();
}

void loop() {
    unsigned long currentMillis = millis();
    
    // Continuously updates standard software digital input pin trackers
    module.ProcessInputs(); 
    handleMenuInput();

    if (resetTriggered) {
        resetTriggered = false;
        masterClockCount = 0; timeAccumulatorA = 0; timeAccumulatorB = 0;
        gridsStep = 0;
        currentEpoch = PRIMORDIAL_COCOON;
        for(int i=0; i<arythmatik::OUTPUT_COUNT; i++) { 
            channelHardwareStates[i] = false; 
            module.outputs[i].Update(LOW); // libModulove direct digital writing structure
        }
    }

    if (clockTriggered) {
        clockTriggered = false;
        masterClockCount++;

        timeAccumulatorA += (1.0 / clockDivisorA);
        timeAccumulatorB += (1.0 / clockDivisorB);

        if (masterClockCount < 150)       currentEpoch = PRIMORDIAL_COCOON;
        else if (masterClockCount < 190)  currentEpoch = THE_CLIFF;
        else if (masterClockCount < 450)  currentEpoch = QUASI_STAR_PEAK;
        else                              currentEpoch = COSMIC_DECAY;

        bool stepA = false; bool stepB = false;
        if (timeAccumulatorA >= 1.0) { stepA = true; timeAccumulatorA -= 1.0; }
        if (timeAccumulatorB >= 1.0) { stepB = true; timeAccumulatorB -= 1.0; }

        // Advance Grids step counter once per Time Engine A pulse.
        if (stepA) gridsStep = (gridsStep + 1) & 31;

        for (int i = 0; i < arythmatik::OUTPUT_COUNT; i++) {
            bool eventTriggeredThisStep = false;
            bool activeClockEnginePulse = (i < 3) ? stepA : stepB;

            // Outs 1-3 use the Grids drum map when ENGINE_GRIDS is selected;
            // outs 4-6 always use the random epoch generator.
            bool useGrids = (currentEngine == ENGINE_GRIDS) && (i < 3);

            if (useGrids) {
                if (stepA) {
                    const uint8_t* node = (const uint8_t*)pgm_read_word(&epochGridsNode[currentEpoch]);
                    uint8_t weight = pgm_read_byte(node + i * 32 + gridsStep);
                    // MU acts as Grids per-voice density: density=MU*2.55,
                    // threshold = 255 - density. Step fires when weight > threshold.
                    int density = (mutationPercent * 255) / 100;
                    int threshold = 255 - density;
                    if (weight > threshold) eventTriggeredThisStep = true;
                }
            } else {
                bool mutated = (random(0, 100) < mutationPercent);

                switch(currentEpoch) {
                    case PRIMORDIAL_COCOON:
                        if (activeClockEnginePulse && (random(0, 100) < 35)) eventTriggeredThisStep = true;
                        break;
                    case THE_CLIFF:
                        if (stepA || stepB) eventTriggeredThisStep = (random(0, 100) < 80);
                        break;
                    case QUASI_STAR_PEAK:
                        if (i % 2 == 0 && stepA && (masterClockCount % (i+2) == 0)) eventTriggeredThisStep = true;
                        if (i % 2 != 0 && stepB && (masterClockCount % (i+1) == 0)) eventTriggeredThisStep = true;
                        break;
                    case COSMIC_DECAY:
                        if (random(0, 1000) < 4) eventTriggeredThisStep = true;
                        break;
                }

                if (mutated && activeClockEnginePulse) {
                    eventTriggeredThisStep = !eventTriggeredThisStep;
                }
            }

            if (eventTriggeredThisStep) {
                cosmicDots[i].active = true; cosmicDots[i+6].active = true;

                if (channelModes[i] == MODE_TRIGGER) {
                    channelHardwareStates[i] = true;
                    triggerTurnOffTime[i] = currentMillis + TRIGGER_DURATION;
                } 
                else if (channelModes[i] == MODE_GATE) {
                    channelHardwareStates[i] = true;
                    unsigned int currentDiv = (i < 3) ? clockDivisorA : clockDivisorB;
                    gateTurnOffTime[i] = currentMillis + (currentDiv * TRIGGER_DURATION * 3);
                } 
                else if (channelModes[i] == MODE_FLIPFLOP) {
                    channelHardwareStates[i] = !channelHardwareStates[i];
                }
            }
            
            // Write using the real hardware abstracted outputs pin collection
            module.outputs[i].Update(channelHardwareStates[i] ? HIGH : LOW);
        }
    }

    // Cooldown verification loops
    for (int i = 0; i < arythmatik::OUTPUT_COUNT; i++) {
        if (channelModes[i] == MODE_TRIGGER && triggerTurnOffTime[i] != 0 && currentMillis >= triggerTurnOffTime[i]) {
            channelHardwareStates[i] = false;
            module.outputs[i].Update(LOW);
            triggerTurnOffTime[i] = 0;
            cosmicDots[i].active = false; cosmicDots[i+6].active = false;
        }
        if (channelModes[i] == MODE_GATE && gateTurnOffTime[i] != 0 && currentMillis >= gateTurnOffTime[i]) {
            channelHardwareStates[i] = false;
            module.outputs[i].Update(LOW);
            gateTurnOffTime[i] = 0;
            cosmicDots[i].active = false; cosmicDots[i+6].active = false;
        }
    }

    // UI Render Tick (Adafruit-friendly rate constraint)
    static unsigned long lastDisplayRefresh = 0;
    if (currentMillis - lastDisplayRefresh > 40) {
        lastDisplayRefresh = currentMillis;
        drawInterface();
    }
}