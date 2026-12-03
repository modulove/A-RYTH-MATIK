#include "LGT8F_Compat.h"  // Nano + LGT8F328P from one .hex (chip setup, EEPROM) - must be the first include
#include "ModuleSetup.h"  // encoder direction and panel orientation, saved for the whole module
/**
 * ARYTHMATIK Ping - physics rhythm generator for the A-RYTH-MATIK (libModulove).
 * Based on https://github.com/shveytank/Arduino_Pong_Game
 *
 * Three physics modes (parameter MODE). Every event fires a 10 ms trigger, OUT6 fires on
 * every event.
 *   PONG      the playable ping-pong game with gravity and bounce (default): 1-3 balls with
 *             different speeds fly through the court.
 *               OUT1 left wall (behind the CPU paddle)   OUT4 CPU paddle
 *               OUT2 right wall (behind your paddle)     OUT5 your paddle
 *               OUT3 top or bottom wall
 *   PENDULUM  a double pendulum, regular at low energy, chaotic at high energy.
 *               OUT1 the upper bob crosses the centre line   OUT4 the lower arm turns back
 *               OUT2 the lower bob crosses the centre line   OUT5 an arm swings over the top
 *               OUT3 the upper arm turns back
 *   ORBIT     1-3 bodies orbit a gravity well, fast near the well and slow far out (Kepler);
 *             each round takes a set number of clock pulses. Gates at 12, 3, 6 and 9 o'clock.
 *               OUT1-OUT4 a body passes the 12, 3, 6, 9 o'clock gate
 *               OUT5 a body passes closest to the well
 *
 * Controls
 *   Turn               PONG: move your paddle (right side). PENDULUM: push the upper arm.
 *                      ORBIT: turn all orbits, 1/16 turn per click.
 *   Click              show the selected parameter; click again for the next one
 *   Press + turn       change the selected parameter
 *   Long press (0.8 s) new start (new random pattern)
 *   CLK in             with a clock (a pulse within the last 2 s) the physics runs
 *                      STEPS/CLK steps per clock pulse, so the rhythms lock to the tempo;
 *                      without a clock it runs 128 steps per second. The centre line (PONG,
 *                      PENDULUM) or the gate lines (ORBIT) are solid while a clock is followed.
 *                      At most 1000 steps per second (PENDULUM 500: a step takes ~0.8 ms).
 *   RST in             restart the current mode (same pattern again; with a clock it
 *                      starts on the next clock pulse, or on the pulse that came up to
 *                      5 ms before the reset)
 *
 * Parameters (saved 3 s after the last change); each mode shows only its own
 *   MODE      PONG / PENDULUM / ORBIT
 *   PONG      GRAVITY 0-9, BOUNCE 50-100%, BALLS 1-3, SPEED 25-300%
 *             (the classic game: GRAVITY 0, BOUNCE 100%, BALLS 1, SPEED 100%)
 *   PENDULUM  ENERGY 0-9, LOWER ARM 50-200% (of the upper arm's length), FRICTION 0-9,
 *             SPEED 25-300%
 *   ORBIT     SHAPE 0-9 (0 = circles), BODIES 1-3, RATIO (round times of the bodies, not
 *             shown with 1 body), ROUND 1-32 CLK (clock pulses per round of body 1), DRIFT 0-9
 *   all       STEPS/CLK 1-96 physics steps per clock pulse (free running: the internal clock
 *             for QUANTIZE ticks every STEPS/CLK steps), QUANTIZE OFF/ON (ON = events wait
 *             for the next clock pulse or internal clock)
 *
 * Timing: physics steps run in the Timer1 compare A interrupt (or on the clock edge in
 * the pin change interrupt), trigger ends in the compare B interrupt, so the speed and the
 * 10 ms pulses do not depend on the display. The main loop only draws. All physics is
 * integer only (PENDULUM and ORBIT also without division).
 *
 * EEPROM: address 0, 17 bytes, one EEPROM.put(): magic 0xB6, then the menu positions of the
 * 16 parameters in Param order. The first six (GRAVITY .. QUANTIZE) have the v2 layout
 * (magic 0xB5, Ping/Pong v2), so those settings are kept; the others start at their defaults.
 */
#include <util/atomic.h>
#include "EncoderLite.h"  // EncoderButton with a smaller update()
#include "src/libmodulove/arythmatik.h"

using namespace modulove;
using namespace arythmatik;

#if (F_CPU % 1000000UL) != 0
#error "Timer values are derived from F_CPU in whole MHz"
#endif

// ---------- types (before the first function: the Arduino IDE puts prototypes there) ----------
enum Param : uint8_t {
  P_GRAVITY, P_BOUNCE, P_BALLS, P_SPEED, P_STEPS, P_QUANT,  // v2 settings, same order
  P_MODE, P_ENERGY, P_ARM, P_FRICTION, P_PSPEED,
  P_SHAPE, P_BODIES, P_RATIO, P_ROUND, P_DRIFT, P_COUNT
};
const uint8_t V2_PARAMS = 6;  // parameters saved by Ping/Pong v2
enum Mode : uint8_t { M_PONG, M_PENDULUM, M_ORBIT, M_COUNT };
const uint8_t OVERLAY_NEW = P_COUNT;  // overlay item for the "NEW SERVE" message

struct Settings {
  uint8_t magic;
  uint8_t p[P_COUNT];  // menu position of each parameter, see paramText()
};

struct Ball {
  int16_t x, y;    // top left pixel of the 2x2 ball in 1/256 px; x relative to the court centre
  int16_t vx, vy;  // 1/256 px per physics step
};

struct Game {      // PONG
  Ball balls[3];
  int16_t cpuY;    // top of the CPU paddle, 1/256 px
  int16_t gravity, launchSpeed, restSpeed, vxBase, cpuSpeed;
  uint16_t bounce256;  // 256 = 100 %
  uint8_t ballCount;
};

// Double pendulum: two equal bobs, upper arm 1, lower arm lam, gravity 1 (time unit sqrt(L/g)).
struct Pendulum {
  uint32_t th[2];            // arm directions from straight down (th[1] = lower arm), 2^21 = 1 turn
  int32_t w[2];              // their angular speeds in rad per time unit, Q16
  int32_t energy;            // energy the swing is held at, Q16 (0 = hanging still)
  int32_t base;              // ENERGY: start energy, and where energy returns to without FRICTION
  int32_t kick;              // speed of a push, Q16
  int16_t h, ht;             // time step h (Q14), and as angle factor for turnBy()
  int16_t lam, ilam, lam2;   // lower arm / upper arm, its inverse, lam^2 / 2 (all Q14)
  int16_t fric;              // energy lost per step, Q21 (0 = no friction)
  uint8_t sides;             // event detectors: side of the centre line, direction of turn
  bool pushed;               // the encoder pushed: take the new energy
};

// Orbits: Kepler motion around the well; each round takes an exact number of steps.
struct Orbit {
  uint16_t cnt[3];           // position in the round (0 = closest to the well), +adv per step
  uint8_t ori[3];            // direction of each orbit's closest point, 1/16 turns
  uint16_t phi[3];           // last direction of each body (0 = 12 o'clock, clockwise)
  uint32_t drift;            // DRIFT rotation so far, 2^32 = 1 turn
  uint16_t per[3];           // round length in counts
  uint32_t k[3];             // 2^32 / per
  uint32_t driftStep;        // DRIFT rotation per step
  uint8_t adv, bodies, ecc;  // counts per step, bodies shown, SHAPE
};

// ---------- parameters ----------
const uint8_t SETTINGS_MAGIC = 0xB6;
const uint8_t SETTINGS_MAGIC_V2 = 0xB5;
const int SETTINGS_ADDR = 0;
const uint16_t SAVE_DELAY_MS = 3000;
const uint16_t OVERLAY_MS = 3000;

const uint8_t PARAM_MAX[P_COUNT] PROGMEM = { 9, 10, 2, 11, 12, 1, M_COUNT - 1, 9, 6, 9, 11, 9, 2, 7, 9, 9 };
// gravity 3, 90%, 2 balls, 100%, 16 steps, off, PONG, energy 7, 100%, no friction, 100%,
// shape 4, 2 bodies, 2:3:4, 4 CLK, no drift
const uint8_t PARAM_DEFAULT[P_COUNT] PROGMEM = { 3, 8, 1, 3, 7, 0, M_PONG, 7, 3, 0, 3, 4, 1, 2, 3, 0 };
const char NAME_GRAVITY[] PROGMEM = "GRAVITY";
const char NAME_BOUNCE[] PROGMEM = "BOUNCE";
const char NAME_BALLS[] PROGMEM = "BALLS";
const char NAME_SPEED[] PROGMEM = "SPEED";
const char NAME_STEPS[] PROGMEM = "STEPS/CLK";
const char NAME_QUANT[] PROGMEM = "QUANTIZE";
const char NAME_MODE[] PROGMEM = "MODE";
const char NAME_ENERGY[] PROGMEM = "ENERGY";
const char NAME_ARM[] PROGMEM = "LOWER ARM";
const char NAME_FRICTION[] PROGMEM = "FRICTION";
const char NAME_SHAPE[] PROGMEM = "SHAPE";
const char NAME_BODIES[] PROGMEM = "BODIES";
const char NAME_RATIO[] PROGMEM = "RATIO";
const char NAME_ROUND[] PROGMEM = "ROUND";
const char NAME_DRIFT[] PROGMEM = "DRIFT";
const char *const PARAM_NAMES[P_COUNT] PROGMEM = {
  NAME_GRAVITY, NAME_BOUNCE, NAME_BALLS, NAME_SPEED, NAME_STEPS, NAME_QUANT, NAME_MODE, NAME_ENERGY,
  NAME_ARM, NAME_FRICTION, NAME_SPEED, NAME_SHAPE, NAME_BODIES, NAME_RATIO, NAME_ROUND, NAME_DRIFT
};
const char MODE_PONG[] PROGMEM = "PONG";
const char MODE_PENDULUM[] PROGMEM = "PENDULUM";
const char MODE_ORBIT[] PROGMEM = "ORBIT";
const char *const MODE_NAMES[M_COUNT] PROGMEM = { MODE_PONG, MODE_PENDULUM, MODE_ORBIT };
const char NEW_PONG[] PROGMEM = "NEW SERVE";
const char NEW_PENDULUM[] PROGMEM = "NEW SWING";
const char NEW_ORBIT[] PROGMEM = "NEW ORBITS";
const char *const NEW_NAMES[M_COUNT] PROGMEM = { NEW_PONG, NEW_PENDULUM, NEW_ORBIT };
// The parameters of each mode in menu order (P_COUNT = end of a shorter list)
const uint8_t MENU_LEN = 8;
const uint8_t MENUS[M_COUNT][MENU_LEN] PROGMEM = {
  { P_MODE, P_GRAVITY, P_BOUNCE, P_BALLS, P_SPEED, P_STEPS, P_QUANT, P_COUNT },
  { P_MODE, P_ENERGY, P_ARM, P_FRICTION, P_PSPEED, P_STEPS, P_QUANT, P_COUNT },
  { P_MODE, P_SHAPE, P_BODIES, P_RATIO, P_ROUND, P_DRIFT, P_STEPS, P_QUANT }
};

// Gravity in 1/256 px per step^2 (a fall over the court height takes 1.4 s .. 0.3 s at 128 steps/s)
const uint8_t GRAVITY_TABLE[10] PROGMEM = { 0, 1, 2, 3, 4, 6, 8, 11, 15, 20 };
// Kick for a ball at rest: sqrt(2 * g * 56 px * 256), it rises about 56 px
const uint16_t LAUNCH_TABLE[10] PROGMEM = { 0, 169, 239, 293, 339, 415, 479, 562, 656, 757 };
const uint8_t STEPS_TABLE[13] PROGMEM = { 1, 2, 3, 4, 6, 8, 12, 16, 24, 32, 48, 64, 96 };

// Pendulum energy for equal arms, Q12 (1 = lifting the upper bob by one arm length;
// above ~2 the lower arm can swing over the top, above ~4 the upper arm)
const uint16_t ENERGY_TABLE[10] PROGMEM = { 246, 614, 1229, 2048, 3277, 4915, 6963, 9830, 13517, 18842 };
const uint8_t ARM_PERCENT[7] PROGMEM = { 50, 67, 80, 100, 125, 150, 200 };
// per LOWER ARM: lam, 1 / lam, lam^2 / 2 (Q14, 2.0 -> 32767); ENERGY scale (2 + lam) / 3 (Q7, the
// pendulum's height); push speed for that energy relative to equal arms (Q7)
const int16_t ARM_CONST[7][3] PROGMEM = {
  { 8192, 32767, 2048 }, { 10977, 24454, 3677 }, { 13107, 20480, 5243 }, { 16384, 16384, 8192 },
  { 20480, 13107, 12800 }, { 24576, 10923, 18432 }, { 32767, 8192, 32767 }
};
const uint8_t ARM_ENERGY[7] PROGMEM = { 107, 114, 119, 128, 139, 149, 171 };
const uint8_t ARM_PUSH[7] PROGMEM = { 145, 139, 134, 128, 121, 115, 105 };
// push speed for each ENERGY with equal arms (both arms swinging through the bottom), Q15
const uint16_t PUSH_TABLE[10] PROGMEM = { 5079, 8024, 11352, 14654, 18537, 22702, 27021, 32105, 37648, 44449 };
// Energy lost per step at SPEED 100 %, Q21: the swing energy halves in 3000 .. 160 steps
const uint16_t FRICTION_TABLE[10] PROGMEM = { 0, 485, 727, 1038, 1454, 2077, 2907, 4153, 5814, 9085 };
// A push: the lower arm gets r times the speed of the upper one (Q5), both scaled by f (Q6)
// so the energy is about the same (exact for equal arms); the 8 shapes mix the two swing modes
const int8_t PUSH_RATIO[8] PROGMEM = { -48, -32, -24, -16, -10, 0, 16, 48 };
const uint8_t PUSH_SCALE[8] PROGMEM = { 128, 143, 139, 128, 117, 101, 79, 53 };
// Orbit: clock pulses per round of body 1, round times of the 3 bodies, DRIFT in
// 1/256 turn per round of body 1, screen radius of each orbit (by number of bodies)
const uint8_t ROUND_TABLE[10] PROGMEM = { 1, 2, 3, 4, 6, 8, 12, 16, 24, 32 };
const uint8_t RATIO_TABLE[8][3] PROGMEM = {
  { 1, 2, 4 }, { 1, 2, 3 }, { 2, 3, 4 }, { 3, 4, 6 }, { 1, 3, 5 }, { 2, 3, 5 }, { 3, 4, 5 }, { 3, 5, 8 }
};
const uint8_t DRIFT_TABLE[10] PROGMEM = { 0, 1, 2, 3, 4, 6, 8, 11, 16, 24 };
const uint8_t ORBIT_RADIUS[3][3] PROGMEM = { { 29 }, { 19, 29 }, { 15, 22, 29 } };
// gate marks at 12, 3, 6 and 9 o'clock: x, y, width, height, then the place of the output number
const uint8_t GATE_MARKS[4][6] PROGMEM = {
  { 62, 0, 5, 3, 69, 0 }, { 95, 30, 3, 5, 100, 29 }, { 62, 61, 5, 3, 69, 56 }, { 31, 30, 3, 5, 24, 29 }
};

// sin, quarter wave in 64 steps, Q14
const uint16_t SIN_Q14[65] PROGMEM = {
  0, 402, 804, 1205, 1606, 2006, 2404, 2801, 3196, 3590, 3981, 4370, 4756,
  5139, 5520, 5897, 6270, 6639, 7005, 7366, 7723, 8076, 8423, 8765, 9102, 9434,
  9760, 10080, 10394, 10702, 11003, 11297, 11585, 11866, 12140, 12406, 12665, 12916, 13160,
  13395, 13623, 13842, 14053, 14256, 14449, 14635, 14811, 14978, 15137, 15286, 15426, 15557,
  15679, 15791, 15893, 15986, 16069, 16143, 16207, 16261, 16305, 16340, 16364, 16379, 16384
};
// 1 / (1 + x) for x = 0 .. 1 in 64 steps, Q14
const uint16_t RECIP_Q14[65] PROGMEM = {
  16384, 16132, 15888, 15650, 15420, 15197, 14980, 14769, 14564, 14364, 14170, 13981,
  13797, 13618, 13443, 13273, 13107, 12945, 12788, 12633, 12483, 12336, 12193, 12053,
  11916, 11782, 11651, 11523, 11398, 11275, 11155, 11038, 10923, 10810, 10700, 10592,
  10486, 10382, 10280, 10180, 10082, 9986, 9892, 9800, 9709, 9620, 9533, 9447,
  9362, 9279, 9198, 9118, 9039, 8962, 8886, 8812, 8738, 8666, 8595, 8525,
  8456, 8389, 8322, 8257, 8192
};
// Kepler: true anomaly (direction seen from the well) for the mean anomaly (time) 0 .. 1/2
// round in 16 steps, 65536 = 1 turn, for SHAPE 1-9 (eccentricity 0.075 per step)
const uint16_t KEPLER[9][17] PROGMEM = {
  { 0, 2384, 4751, 7085, 9374, 11608, 13782, 15893, 17943, 19934, 21871, 23762, 25612, 27429, 29223, 30999, 32768 },  // e = 0.075
  { 0, 2794, 5537, 8187, 10715, 13106, 15356, 17473, 19468, 21354, 23148, 24864, 26518, 28122, 29690, 31235, 32768 },  // e = 0.150
  { 0, 3302, 6489, 9476, 12220, 14715, 16979, 19040, 20930, 22677, 24308, 25846, 27311, 28721, 30092, 31436, 32768 },  // e = 0.225
  { 0, 3943, 7649, 10972, 13879, 16406, 18613, 20563, 22308, 23894, 25355, 26719, 28009, 29244, 30440, 31610, 32768 },  // e = 0.300
  { 0, 4768, 9063, 12684, 15667, 18138, 20221, 22015, 23592, 25007, 26299, 27498, 28627, 29704, 30745, 31762, 32768 },  // e = 0.375
  { 0, 5850, 10780, 14600, 17542, 19869, 21773, 23382, 24779, 26023, 27152, 28197, 29178, 30113, 31015, 31896, 32768 },  // e = 0.450
  { 0, 7294, 12827, 16681, 19452, 21560, 23249, 24658, 25874, 26951, 27927, 28828, 29674, 30480, 31257, 32017, 32768 },  // e = 0.525
  { 0, 9242, 15196, 18862, 21347, 23187, 24641, 25848, 26886, 27805, 28637, 29405, 30127, 30815, 31478, 32127, 32768 },  // e = 0.600
  { 0, 11848, 17819, 21075, 23193, 24738, 25955, 26963, 27830, 28599, 29296, 29941, 30547, 31125, 31683, 32228, 32768 }   // e = 0.675
};

// ---------- timing (Timer1 free-running at F_CPU / 256: 16 us at 16 MHz, 8 us at 32 MHz) ----------
#define T1_TICKS(us) ((uint32_t)(us) * (F_CPU / 1000000UL) / 256)
const uint16_t FREE_STEP_TICKS = T1_TICKS(7813);  // 128 physics steps per second without a clock
const uint16_t PULSE_TICKS = T1_TICKS(10000);     // 10 ms triggers
const uint16_t MIN_STEP_TICKS = T1_TICKS(1000);   // at most 1000 steps per second
const uint16_t PENDULUM_STEP_TICKS = T1_TICKS(2000);  // PENDULUM: at most 500 (a step takes ~0.8 ms)
const uint32_t CLOCK_TIMEOUT_US = 2000000;        // no clock pulse for 2 s = free running
const uint16_t CLOCK_MIN_US = 1000;               // clock edges closer than 1 ms are ignored
const uint16_t RESET_WINDOW_US = 5000;            // a reset up to 5 ms after a clock belongs to that clock
const uint8_t MAX_CATCH_UP = 2;                   // missed steps run on the next clock edge

// ---------- court (pixels; border at x 0/127 and y 0/63) ----------
#define FX(px) ((int16_t)((px)*256))  // pixels -> 1/256 px
#define XR(px) FX((px)-64)            // screen x -> ball x (relative to the centre, keeps int16 in range)
const uint8_t MAX_BALLS = 3;
const uint8_t PADDLE_HEIGHT = 24;
const uint8_t CPU_X = 12;     // paddle columns
const uint8_t PLAYER_X = 115;
const uint8_t PADDLE_MIN = 1;
const uint8_t PADDLE_MAX = 63 - PADDLE_HEIGHT;
const int16_t BALL_X_MIN = XR(1);  // top left of the 2x2 ball inside the border
const int16_t BALL_X_MAX = XR(125);
const int16_t BALL_Y_MIN = FX(1);
const int16_t BALL_Y_MAX = FX(61);
const int16_t CPU_FACE = XR(CPU_X + 1);        // ball x where it touches a paddle
const int16_t PLAYER_FACE = XR(PLAYER_X - 2);
const int16_t V_MAX = FX(4);  // speed limit 4 px per step
const int8_t ENGLISH = 6;     // vertical speed added per pixel the ball hits off the paddle centre

// ---------- pendulum (natural units: arm 1, gravity 1) ----------
const int16_t HOLD_MAX = 492;         // energy hold: speed change per step at most 3 % (Q14)
const int16_t SIXTH = 2731;           // 1/6, Q14
const int32_t W_MAX = 517734;         // speed limit, Q16 (7.9 rad per time unit)
const int32_t AL_MAX = 3145728;       // acceleration limit, Q16 (48)
const int16_t SIDE_THRESHOLD = 160;   // centre line hysteresis, Q14 of the upper arm (1 %)
const int16_t TURN_THRESHOLD = 655;   // turn-back hysteresis, Q16 (0.01 rad per time unit)
const int32_t PUSH_SPEED = 13107;     // speed added per encoder click, Q16 (0.2)
const uint8_t PEND_LENGTH = 27;       // screen length of both arms together (px)
const uint8_t PIVOT_X = 64, PIVOT_Y = 31;

// ---------- orbit ----------
const uint8_t MAX_BODIES = 3;
const uint16_t ECC_STEP_Q14 = 1229;   // eccentricity per SHAPE step (0.075)
const uint8_t WELL_X = 64, WELL_Y = 32;
const uint8_t ORBIT_R0 = 8;           // screen radius that stands for the well's centre

uint8_t ms;                // module setup: MS_ENC, MS_PANEL (ModuleSetup.h)
// CLK in PINB: D13 = PB5 (D11 = PB3 with the panel upside down); RST is the other one
#define clkBit ((ms & MS_PANEL) ? 1 << 3 : 1 << 5)

Arythmatik hw;  // hw.display = OLED, hw.eb = encoder (pins 2, 3, switch 12)

// ---------- physics state: changed in the interrupts, the main loop uses it only inside ATOMIC_BLOCK ----------
static union {  // one mode at a time; applySettings() and serve() set up the running mode
  Game game;
  Pendulum pend;
  Orbit orb;
};
// the PONG variables by their old names
#define balls game.balls
#define cpuY game.cpuY
#define gravity game.gravity
#define launchSpeed game.launchSpeed
#define restSpeed game.restSpeed
#define vxBase game.vxBase
#define cpuSpeed game.cpuSpeed
#define bounce256 game.bounce256
#define ballCount game.ballCount
uint8_t mode;  // running mode
uint8_t stepsPerClock = 16;
bool quantize;
uint16_t rng = 1, serveSeed;     // xorshift16; serveSeed restarts the same pattern on RST
volatile uint8_t playerY = 20;   // top of your paddle (main loop writes, interrupts read)
uint16_t orbitTurn;              // ORBIT: rotation by the encoder (kept on RST)

// timing (interrupt context)
volatile bool clocked;           // following the CLK input
uint32_t lastClockUs;
uint32_t waitLeft;               // ticks still to wait after the next compare A (long step intervals)
uint8_t stepsLeft;               // clocked: steps still due in this clock period
uint8_t tickCount;               // free running: steps since the last internal clock pulse
uint32_t stepQ;                  // clocked: step interval = stepQ + stepR / spreadK ticks
uint8_t stepR, stepAcc, spreadK;
uint8_t pendingHits;             // QUANTIZE: hits waiting for the next clock pulse
volatile uint8_t pulseMask;      // outputs high right now
uint16_t pulseEnd[OUTPUT_COUNT]; // Timer1 time when each output goes low
uint8_t inputPins;               // last PINB, for the edge detection

// ---------- user interface (main loop) ----------
Settings settings;
uint8_t menuItem = P_MODE;  // parameter changed by press + turn
uint8_t overlayItem;        // what the overlay shows
uint16_t overlayUntil;  // millis() & 0xFFFF
bool overlayOn;         // the overlay is up (the 16-bit end time alone would come back after 32.8 s)
bool saveDue;
uint16_t lastEditMs;

// A state struct reached through a pointer the optimiser cannot see through: it then uses short
// pointer accesses (2 bytes of code per byte moved) instead of absolute ones (4 bytes). Saves flash.
static inline void *hideAddress(void *p) {
  asm("" : "+r"(p));
  return p;
}
#define NEAR(type, x) (*(type *)hideAddress(&(x)))

// ---------- random numbers (interrupt context or inside ATOMIC_BLOCK) ----------
static uint16_t rnd16() {
  rng ^= rng << 7;
  rng ^= rng >> 9;
  rng ^= rng << 8;
  return rng;
}

static uint16_t rndBelow(uint16_t n) {  // 0 .. n-1
  return ((uint32_t)rnd16() * n) >> 16;
}

// ---------- integer trigonometry (65536 = one turn, results Q14) ----------
static __attribute__((noinline)) int16_t isin(uint16_t a) {
  uint16_t b = a & 0x3FFF;
  if (a & 0x4000) b = 0x4000 - b;
  uint8_t i = b >> 8, f = (b >> 1) & 0x7F;
  uint16_t s = pgm_read_word(&SIN_Q14[i]);
  if (f) s += (uint16_t)((uint16_t)(pgm_read_word(&SIN_Q14[i + 1]) - s) * f) >> 7;
  return (a & 0x8000) ? -(int16_t)s : (int16_t)s;
}

static int16_t icos(uint16_t a) {
  return isin(a + 0x4000);
}

// ---------- PONG physics (interrupt context or inside ATOMIC_BLOCK) ----------
static int16_t ballSpeed(uint8_t i) {  // horizontal speed: ball 1 x1, ball 2 x1.5, ball 3 x0.75
  if (i == 1) return vxBase + (vxBase >> 1);
  if (i == 2) return vxBase - (vxBase >> 2);
  return vxBase;
}

static uint16_t kickSpeed() {  // vertical speed for a serve or a ball that came to rest
  if (gravity) return ((uint32_t)launchSpeed * (200 + rndBelow(56))) >> 8;  // rises 60-100 % of the court
  return (vxBase >> 1) + rndBelow((vxBase >> 1) + 1);                         // 0.5-1x the base speed
}

static void resetBall(uint8_t i) {
  Ball &b = balls[i];
  b.x = XR(63);
  b.y = FX(8) + rndBelow(FX(24));
  int16_t s = ballSpeed(i);
  b.vx = (rnd16() & 1) ? s : -s;
  if (gravity) {
    b.vy = -(int16_t)rndBelow(launchSpeed / 3 + 1);  // small toss, then it falls
  } else {
    int16_t v = kickSpeed();
    b.vy = (rnd16() & 1) ? v : -v;
  }
}

// Top or bottom wall: keep BOUNCE of the speed, launch again when the ball came to rest.
static void wallBounce(Ball &b, bool top) {
  uint16_t v = b.vy < 0 ? -b.vy : b.vy;
  v = ((uint32_t)v * bounce256) >> 8;
  if (v < (uint16_t)restSpeed && !(top && gravity)) v = kickSpeed();
  b.vy = top ? v : -(int16_t)v;
}

static bool onPaddle(int16_t y, uint8_t top) {
  int8_t by = y >> 8;
  return by + 1 >= top && by <= top + PADDLE_HEIGHT - 1;
}

static void english(Ball &b, uint8_t top) {  // hits off the paddle centre return steeper
  int8_t off = (int8_t)((b.y >> 8) + 1 - top - PADDLE_HEIGHT / 2);
  int16_t vy = b.vy + off * ENGLISH;
  b.vy = constrain(vy, -V_MAX, V_MAX);
}

// One game step. Returns the hits: bit 0..4 = OUT1..OUT5.
static __attribute__((noinline)) uint8_t pingStep() {
  // CPU paddle follows the nearest ball flying towards it
  int16_t target = FX(20), nearest = INT16_MAX;
  for (uint8_t i = 0; i < ballCount; i++) {
    Ball &b = balls[i];
    if (b.vx < 0 && b.x >= CPU_FACE && b.x < nearest) {
      nearest = b.x;
      target = b.y - FX(PADDLE_HEIGHT / 2 - 1);
    }
  }
  int16_t d = target - cpuY;
  d = constrain(d, -cpuSpeed, cpuSpeed);
  int16_t y = cpuY + d;
  cpuY = constrain(y, FX(PADDLE_MIN), FX(PADDLE_MAX));

  uint8_t hits = 0;
  uint8_t cpuTop = cpuY >> 8;
  uint8_t playerTop = playerY;
  for (uint8_t i = 0; i < ballCount; i++) {
    Ball &b = balls[i];
    int16_t vy = b.vy + gravity;
    b.vy = constrain(vy, -V_MAX, V_MAX);
    int16_t oldX = b.x;
    b.x += b.vx;
    b.y += b.vy;
    // paddles only catch balls flying towards their wall, a ball behind a paddle flies back freely
    if (b.vx < 0 && oldX >= CPU_FACE && b.x < CPU_FACE && onPaddle(b.y, cpuTop)) {
      b.x = 2 * CPU_FACE - b.x;
      b.vx = -b.vx;
      english(b, cpuTop);
      hits |= 1 << 3;
    } else if (b.vx > 0 && oldX <= PLAYER_FACE && b.x > PLAYER_FACE && onPaddle(b.y, playerTop)) {
      b.x = 2 * PLAYER_FACE - b.x;
      b.vx = -b.vx;
      english(b, playerTop);
      hits |= 1 << 4;
    }
    if (b.x < BALL_X_MIN) {
      b.x = 2 * BALL_X_MIN - b.x;
      b.vx = -b.vx;
      hits |= 1 << 0;
    } else if (b.x > BALL_X_MAX) {
      b.x = 2 * BALL_X_MAX - b.x;
      b.vx = -b.vx;
      hits |= 1 << 1;
    }
    if (b.y < BALL_Y_MIN) {
      b.y = 2 * BALL_Y_MIN - b.y;
      wallBounce(b, true);
      hits |= 1 << 2;
    } else if (b.y > BALL_Y_MAX) {
      b.y = 2 * BALL_Y_MAX - b.y;
      wallBounce(b, false);
      hits |= 1 << 2;
    }
  }
  return hits;
}

// ---------- PENDULUM physics (interrupt context or inside ATOMIC_BLOCK) ----------
// a * b >> 14 (b Q14) without overflow of the product
static __attribute__((noinline)) int32_t mq(int32_t a, int16_t b) {
#ifdef __AVR__
  // hi = (a >> 16) * b (signed x signed), lo = (a & 0xFFFF) * b (unsigned x signed), both with the
  // hardware multiplier (as in Atmel AVR201); result = hi * 4 + (lo >> 14). About 60 cycles.
  int32_t hi, lo;
  uint8_t z;
  asm(
    "clr   %[z]\n\t"
    "muls  %D[a], %B[b]\n\t"  // hi = ah * b
    "movw  %C[hi], r0\n\t"
    "mul   %C[a], %A[b]\n\t"
    "movw  %A[hi], r0\n\t"
    "mulsu %D[a], %A[b]\n\t"
    "sbc   %D[hi], %[z]\n\t"
    "add   %B[hi], r0\n\t"
    "adc   %C[hi], r1\n\t"
    "adc   %D[hi], %[z]\n\t"
    "mulsu %B[b], %C[a]\n\t"
    "sbc   %D[hi], %[z]\n\t"
    "add   %B[hi], r0\n\t"
    "adc   %C[hi], r1\n\t"
    "adc   %D[hi], %[z]\n\t"
    "mulsu %B[b], %B[a]\n\t"  // lo = al * b
    "movw  %C[lo], r0\n\t"
    "mul   %A[a], %A[b]\n\t"
    "movw  %A[lo], r0\n\t"
    "mul   %B[a], %A[b]\n\t"
    "add   %B[lo], r0\n\t"
    "adc   %C[lo], r1\n\t"
    "adc   %D[lo], %[z]\n\t"
    "mulsu %B[b], %A[a]\n\t"
    "sbc   %D[lo], %[z]\n\t"
    "add   %B[lo], r0\n\t"
    "adc   %C[lo], r1\n\t"
    "adc   %D[lo], %[z]\n\t"
    "mov   %[z], %D[lo]\n\t"  // hi += lo >> 16 (sign extended)
    "lsl   %[z]\n\t"
    "sbc   %[z], %[z]\n\t"
    "add   %A[hi], %C[lo]\n\t"
    "adc   %B[hi], %D[lo]\n\t"
    "adc   %C[hi], %[z]\n\t"
    "adc   %D[hi], %[z]\n\t"
    "lsl   %B[lo]\n\t"  // hi = hi * 4 + bits 15, 14 of lo
    "rol   %A[hi]\n\t"
    "rol   %B[hi]\n\t"
    "rol   %C[hi]\n\t"
    "rol   %D[hi]\n\t"
    "lsl   %B[lo]\n\t"
    "rol   %A[hi]\n\t"
    "rol   %B[hi]\n\t"
    "rol   %C[hi]\n\t"
    "rol   %D[hi]\n\t"
    "clr   __zero_reg__"
    : [hi] "=&r"(hi), [lo] "=&r"(lo), [z] "=&r"(z)
    : [a] "a"(a), [b] "a"(b));
  return hi;
#else
  return (int32_t)(((int64_t)a * b) >> 14);
#endif
}

static uint16_t recip(uint16_t x) {  // 1 / (1 + x), x <= 1 Q12, result Q14
  uint8_t i = x >> 6, f = x & 0x3F;
  uint16_t r = pgm_read_word(&RECIP_Q14[i]);
  if (f) r -= (uint16_t)((uint8_t)(r - pgm_read_word(&RECIP_Q14[i + 1])) * (uint16_t)f) >> 6;
  return r;
}

static __attribute__((noinline)) int32_t limit(int32_t v, int32_t m) {
  return v > m ? m : (v < -m ? -m : v);
}

// A push with about the ENERGY: one of 8 shapes, in a random direction.
static void pendKick() {
  Pendulum &pe = NEAR(Pendulum, pend);
  uint16_t r = rnd16();
  uint8_t j = r & 7;
  int32_t k = (pe.kick >> 6) * pgm_read_byte(&PUSH_SCALE[j]);
  if (r & 8) k = -k;
  pe.w[0] = k;
  pe.w[1] = (k >> 5) * (int8_t)pgm_read_byte(&PUSH_RATIO[j]);
  pe.energy = pe.base;
}

static void pendStart() {  // hanging straight down, then a push
  Pendulum &pe = NEAR(Pendulum, pend);
  pe.th[0] = pe.th[1] = 0;
  pe.pushed = false;
  pendKick();
  // the detectors start on the side each one moves to
  int32_t w1 = pe.w[0], w2 = pe.w[1];
  pe.sides = (w1 > 0 ? 1 | 8 : 0) | (w1 + mq(w2, pe.lam) > 0 ? 2 : 0) | (w2 > 0 ? 4 | 16 : 0);
}

// Angular accelerations of the equal-mass double pendulum (t = angles, w = speeds):
//   a1 = (-3 sin t1 - sin(t1 - 2 t2) - 2 sin d (lam w2^2 + w1^2 cos d)) / (2 (1 + sin^2 d))
//   a2 = sin d (2 w1^2 + 2 cos t1 + lam w2^2 cos d) / (lam (1 + sin^2 d)),   d = t1 - t2
// Angles 65536 = 1 turn, speeds, squares and accelerations Q16, sin/cos and the constants Q14.
static void pendAccel(const uint16_t *t, const int32_t *w, int32_t *al) {
  uint16_t a1 = t[0], a2 = t[1], d = a1 - a2;
  int16_t s1 = isin(a1), c1 = icos(a1), sd = isin(d), cd = icos(d), s12 = isin(d - a2);
  int16_t w1 = w[0] >> 8, w2 = w[1] >> 8;         // Q8
  int32_t w1s = (int32_t)w1 * w1;                 // w1^2
  int32_t lw2s = mq((int32_t)w2 * w2, pend.lam);  // lam w2^2
  int16_t inv = recip(((int32_t)sd * sd) >> 16);  // 1 / (1 + sin^2 d)
  al[0] = limit(mq((-3 * (int32_t)s1 - s12) * 4 - 2 * mq(lw2s + mq(w1s, cd), sd), inv) >> 1, AL_MAX);
  al[1] = limit(mq(mq(mq(w1s * 2 + (int32_t)c1 * 8 + mq(lw2s, cd), sd), inv), pend.ilam), AL_MAX);
}

static int32_t turnBy(int32_t w, int16_t f) {  // angle (2^21 = 1 turn) that speed w turns in a time
  return mq(w, f);                            // f = time * 2^21 / (2 pi) / 2^16 * 16384
}

// Schmitt trigger on the sign of v: true when v crossed to the other side of +-thr.
static __attribute__((noinline)) bool crossed(uint8_t bit, int32_t v, int16_t thr) {
  if (pend.sides & bit) {
    if (v >= -thr) return false;
    pend.sides &= ~bit;
  } else {
    if (v <= thr) return false;
    pend.sides |= bit;
  }
  return true;
}

// One pendulum step. Returns the events: bit 0..4 = OUT1..OUT5.
static __attribute__((noinline)) uint8_t pendulumStep() {
  Pendulum &pe = NEAR(Pendulum, pend);
  // One step of the classic Runge-Kutta method (4th order): cheaper methods damp one of the two
  // swing modes, and the pendulum would settle into a plain regular swing.
  uint16_t ang[2] = { (uint16_t)(pe.th[0] >> 5), (uint16_t)(pe.th[1] >> 5) };
  int32_t w[2] = { pe.w[0], pe.w[1] }, sw[2] = { 0, 0 }, sk[2] = { 0, 0 };
  for (uint8_t stage = 0;; stage++) {
    int32_t k[2];
    pendAccel(ang, w, k);
    bool edge = stage == 0 || stage == 3;  // weights 1, 2, 2, 1
    for (uint8_t i = 0; i < 2; i++) {
      sw[i] += edge ? w[i] : 2 * w[i];
      sk[i] += edge ? k[i] : 2 * k[i];
    }
    if (stage == 3) break;
    bool full = stage == 2;  // stages 2 and 3 at half the step, 4 at the full step
    for (uint8_t i = 0; i < 2; i++) {
      ang[i] = (pe.th[i] + turnBy(w[i], full ? pe.ht : pe.ht >> 1)) >> 5;
      w[i] = limit(pe.w[i] + mq(k[i], full ? pe.h : pe.h >> 1), W_MAX);
    }
  }
  for (uint8_t i = 0; i < 2; i++) {
    pe.th[i] += turnBy(mq(sw[i], SIXTH), pe.ht);
    pe.w[i] = limit(pe.w[i] + mq(mq(sk[i], SIXTH), pe.h), W_MAX);
  }
  uint16_t a1 = pe.th[0] >> 5, a2 = pe.th[1] >> 5;
  int16_t s1 = isin(a1), c1 = icos(a1), s2 = isin(a2), c2 = icos(a2), cd = icos(a1 - a2);
  int16_t w1 = pe.w[0] >> 6, w2 = pe.w[1] >> 6;  // Q10
  // energy, Q20 -> Q16: w1^2 + lam^2/2 w2^2 + lam w1 w2 cos d + 2 (1 - cos t1) + lam (1 - cos t2)
  int32_t e = ((int32_t)w1 * w1 + mq((int32_t)w2 * w2, pe.lam2) + mq(mq((int32_t)w1 * w2, cd), pe.lam) +
               (16384 - (int32_t)c1) * 128 + mq((16384 - (int32_t)c2) * 64, pe.lam)) >> 4;
  // The swing is held at pe.energy (this also removes the integration drift). FRICTION lowers
  // pe.energy; without friction it returns to ENERGY a few seconds after a push.
  int32_t t = pe.energy;
  if (pe.pushed) {  // the encoder pushed: hold the new energy
    pe.pushed = false;
    if (e > t) t = e;
  }
  if (pe.fric) {
    t -= mq(t, pe.fric) >> 7;
  } else {
    t += (pe.base - t) >> 8;
  }
  pe.energy = t;
  if (t < pe.base >> 4 || e < t >> 4) {  // died down, or stopped by the encoder: a new push
    pendKick();
  } else {
    int32_t err = t - e;  // relative error err / t, scaled with t into 8192 .. 16383
    if (err > t) err = t;
    if (err < -t) err = -t;
    while (t >= 16384) {
      t >>= 1;
      err >>= 1;
    }
    while (t < 8192) {
      t *= 2;
      err *= 2;
    }
    if (err > t >> 6 || err < -(t >> 6)) {  // more than 1.6 % off
      int16_t g = limit(err >> 3, HOLD_MAX);  // speed change, Q14
      pe.w[0] += mq(pe.w[0], g);
      pe.w[1] += mq(pe.w[1], g);
    }
  }
  uint8_t hits = 0;
  if (crossed(1, s1, SIDE_THRESHOLD)) {  // upper bob crosses the centre line
    hits |= 1 << 0;
    if (c1 < 0) hits |= 1 << 4;  // above the pivot: over the top
  }
  if (crossed(2, s1 + mq(s2, pe.lam), SIDE_THRESHOLD)) hits |= 1 << 1;  // lower bob
  if (crossed(4, s2, SIDE_THRESHOLD) && c2 < 0) hits |= 1 << 4;         // lower arm over the top
  if (crossed(8, pe.w[0], TURN_THRESHOLD)) hits |= 1 << 2;             // upper arm turns back
  if (crossed(16, pe.w[1], TURN_THRESHOLD)) hits |= 1 << 3;            // lower arm turns back
  return hits;
}

// ---------- ORBIT physics (interrupt context or inside ATOMIC_BLOCK) ----------
static uint16_t trueAnomaly(uint16_t m, uint8_t ecc) {  // direction from the well for time m
  if (!ecc) return m;
  bool back = m & 0x8000;  // second half of the round: mirrored
  if (back) m = -m;
  uint8_t i = m >> 11;
  uint16_t f = m & 2047;
  const uint16_t *row = KEPLER[ecc - 1];
  uint16_t t = pgm_read_word(&row[i]);
  if (f) t += ((uint32_t)(uint16_t)(pgm_read_word(&row[i + 1]) - t) * f) >> 11;
  return back ? -t : t;
}

static uint16_t orbitAngle(uint8_t i, uint16_t base) {  // screen direction of body i
  uint16_t m = ((uint32_t)orb.cnt[i] * orb.k[i]) >> 16;
  return base + ((uint16_t)orb.ori[i] << 12) + trueAnomaly(m, orb.ecc);
}

static uint16_t orbitBase() {
  return (orb.drift >> 16) + orbitTurn;
}

static void orbitStart() {  // each body at a random 1/16 of its round, orbits turned by 1/16 turns
  Orbit &ob = NEAR(Orbit, orb);
  ob.drift = 0;
  for (uint8_t i = 0; i < MAX_BODIES; i++) {
    ob.cnt[i] = ((uint32_t)ob.per[i] * (rnd16() & 15)) >> 4;
    ob.ori[i] = rnd16() >> 12;
    ob.phi[i] = orbitAngle(i, orbitTurn);
  }
}

// One orbit step. Returns the events: bit 0..3 = gates at 12, 3, 6, 9 o'clock, bit 4 = closest point.
static __attribute__((noinline)) uint8_t orbitStep() {
  Orbit &ob = NEAR(Orbit, orb);
  ob.drift += ob.driftStep;
  uint16_t base = orbitBase();
  uint8_t hits = 0;
  for (uint8_t i = 0; i < MAX_BODIES; i++) {  // hidden bodies move too: adding one keeps the pattern
    uint16_t c = ob.cnt[i] + ob.adv;
    bool closest = c >= ob.per[i];
    if (closest) c -= ob.per[i];
    ob.cnt[i] = c;
    uint16_t from = ob.phi[i];
    uint16_t phi = orbitAngle(i, base);
    ob.phi[i] = phi;
    if (i >= ob.bodies) continue;
    if (closest) hits |= 1 << 4;
    uint16_t moved = phi - from;
    if (moved >= 0x8000) continue;  // only forwards (the encoder turns without events)
    uint16_t toGate = 0x4000 - (from & 0x3FFF);
    uint8_t gate = (from >> 14) + 1;
    while (moved >= toGate) {
      hits |= 1 << (gate & 3);
      gate++;
      moved -= toGate;
      toGate = 0x4000;
    }
  }
  return hits;
}

// ---------- all modes (interrupt context or inside ATOMIC_BLOCK) ----------
static uint8_t physicsStep() {  // returns the events: bit 0..4 = OUT1..OUT5
  if (mode == M_PENDULUM) return pendulumStep();
  if (mode == M_ORBIT) return orbitStep();
  return pingStep();
}

static void serve(bool newPattern) {
  if (newPattern) serveSeed = rnd16();
  rng = serveSeed;  // the whole pattern only depends on this seed (and the encoder)
  if (mode == M_PENDULUM) {
    pendStart();
  } else if (mode == M_ORBIT) {
    orbitStart();
  } else {
    for (uint8_t i = 0; i < MAX_BALLS; i++) resetBall(i);
    cpuY = FX(20);
  }
}

// ---------- triggers (interrupt context) ----------
static void fire(uint8_t hits) {  // 10 ms trigger on each hit output, OUT6 = any hit
  if (!hits) return;
  hits |= 1 << 5;
  uint16_t end = TCNT1 + PULSE_TICKS;
  for (uint8_t i = 0; i < OUTPUT_COUNT; i++) {
    if (hits & (1 << i)) {
      hw.outputs[i].High();  // digitalWrite (interrupt-safe) on the output and its LED
      pulseEnd[i] = end;     // a hit while the output is high makes the pulse longer
    }
  }
  if (!pulseMask) {  // otherwise compare B already waits for an earlier end
    OCR1B = end;
    TIFR1 = _BV(OCF1B);
    TIMSK1 |= _BV(OCIE1B);
  }
  pulseMask |= hits;
}

ISR(TIMER1_COMPB_vect) {  // end of the 10 ms triggers
  for (;;) {
    uint16_t now = TCNT1, next = 0, nextLeft = 0xFFFF;
    for (uint8_t i = 0; i < OUTPUT_COUNT; i++) {
      uint8_t bit = 1 << i;
      if (!(pulseMask & bit)) continue;
      int16_t left = pulseEnd[i] - now;
      if (left <= 0) {
        hw.outputs[i].Low();
        pulseMask &= ~bit;
      } else if ((uint16_t)left < nextLeft) {
        nextLeft = left;
        next = pulseEnd[i];
      }
    }
    if (!pulseMask) {
      TIMSK1 &= ~_BV(OCIE1B);
      return;
    }
    OCR1B = next;
    if ((int16_t)(next - TCNT1) > 2) return;  // still ahead, else handle it right now
  }
}

// ---------- physics step timing (interrupt context or inside ATOMIC_BLOCK) ----------
static void scheduleStep(uint16_t from, uint32_t delay) {  // next compare A, long waits in parts
  uint16_t now = delay > 0x8000 ? 0x8000 : (uint16_t)delay;
  waitLeft = delay - now;
  OCR1A = from + now;
}

static uint32_t nextSpread() {  // clocked: the steps of one clock period, evenly spaced
  uint32_t d = stepQ;
  stepAcc += stepR;
  if (stepAcc >= spreadK) {
    stepAcc -= spreadK;
    d++;
  }
  return d;
}

ISR(TIMER1_COMPA_vect) {  // physics steps
  if (waitLeft) {
    scheduleStep(OCR1A, waitLeft);
    return;
  }
  uint8_t hits;
  if (clocked) {
    if (!stepsLeft) return;  // all steps of this clock done, wait for the next pulse
    if (--stepsLeft) scheduleStep(OCR1A, nextSpread());
    hits = physicsStep();
    if (quantize) {
      pendingHits |= hits;
      hits = 0;
    }
  } else {
    scheduleStep(OCR1A, FREE_STEP_TICKS);
    hits = physicsStep();
    if (tickCount == 0) {  // internal clock pulse
      hits |= pendingHits;
      pendingHits = 0;
    } else if (quantize) {
      pendingHits |= hits;
      hits = 0;
    }
    if (++tickCount >= stepsPerClock) tickCount = 0;
  }
  fire(hits);
}

static void clockPulse() {  // CLK rising edge
  uint32_t now = micros();
  uint32_t period = now - lastClockUs;
  if (period < CLOCK_MIN_US) return;
  lastClockUs = now;
  uint16_t t = TCNT1;
  uint8_t k = stepsPerClock;
  uint8_t hits = pendingHits;
  pendingHits = 0;
  uint32_t ticks;
  if (clocked) {
    ticks = (period * (F_CPU / 1000000UL)) >> 8;
    for (uint8_t n = 0; stepsLeft && n < MAX_CATCH_UP; n++) {  // the clock got faster
      stepsLeft--;
      hits |= physicsStep();
    }
  } else {
    clocked = true;
    ticks = (uint32_t)FREE_STEP_TICKS * k;  // first pulse: free running speed until the period is known
  }
  hits |= physicsStep();  // the first step of every clock period is exactly on the edge
  fire(hits);
  stepsLeft = k - 1;
  waitLeft = 0;
  if (stepsLeft) {
    spreadK = k;
    stepQ = ticks / k;
    stepR = ticks % k;
    uint16_t minStep = mode == M_PENDULUM ? PENDULUM_STEP_TICKS : MIN_STEP_TICKS;
    if (stepQ < minStep) {
      stepQ = minStep;
      stepR = 0;
    }
    stepAcc = 0;
    scheduleStep(t, nextSpread());
    TIFR1 = _BV(OCF1A);
  }
}

// RST input, long press or a new MODE: back to the start. newPattern = new random start.
static void restart(bool newPattern) {
  serve(newPattern);
  pendingHits = 0;
  if (clocked) {
    if (micros() - lastClockUs < RESET_WINDOW_US) {  // reset came just after the clock: start on that pulse
      fire(physicsStep());
      stepsLeft = stepsPerClock - 1;
    } else {
      stepsLeft = 0;  // start on the next clock pulse
    }
  } else {
    tickCount = 0;
    scheduleStep(TCNT1, FREE_STEP_TICKS);
    TIFR1 = _BV(OCF1A);
  }
}

// Called by libmodulove's ISR(PCINT0_vect) on every change of CLK (D13) or RST (D11).
static void onInputChange() {
  uint8_t pins = PINB;
  uint8_t changed = pins ^ inputPins;
  inputPins = pins;
  uint8_t clk = clkBit;
  if (changed & clk) digitalWrite(CLOCK_LED, (pins & clk) ? HIGH : LOW);
  uint8_t rose = changed & pins;
  if (rose & (clk ^ 0x28)) restart(false);  // RST is the other bit; before the clock, so a reset on a clock edge starts on it
  if (rose & clk) clockPulse();
}

static void startTimer() {  // inside ATOMIC_BLOCK
  TCCR1A = 0;
  TCCR1B = _BV(CS12);  // normal mode, F_CPU / 256
  waitLeft = 0;
  OCR1A = TCNT1 + FREE_STEP_TICKS;
  TIFR1 = _BV(OCF1A) | _BV(OCF1B);
  TIMSK1 = _BV(OCIE1A);
}

// ---------- settings ----------
static void applyPong(const uint8_t *p) {
  uint8_t gi = p[P_GRAVITY];
  int16_t g = pgm_read_byte(&GRAVITY_TABLE[gi]);
  int16_t launch = pgm_read_word(&LAUNCH_TABLE[gi]);
  uint16_t b256 = (50 + 5 * p[P_BOUNCE]) * 256 / 100;
  int16_t vxb = 32 * (p[P_SPEED] + 1);  // 100 % = 0.5 px per step = 64 px/s
  uint8_t n = p[P_BALLS] + 1;
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    gravity = g;
    launchSpeed = launch;
    restSpeed = 3 * g + 16;
    bounce256 = b256;
    vxBase = vxb;
    cpuSpeed = vxb >> 1;
    for (uint8_t i = 0; i < MAX_BALLS; i++) {  // keep each ball's direction
      int16_t s = ballSpeed(i);
      balls[i].vx = balls[i].vx < 0 ? -s : s;
    }
    while (ballCount < n) resetBall(ballCount++);
    ballCount = n;
  }
}

static void applyPendulum(const uint8_t *p) {
  Pendulum &pe = NEAR(Pendulum, pend);
  uint8_t a = p[P_ARM], e = p[P_ENERGY];
  uint8_t s = p[P_PSPEED] + 1;  // SPEED in 25 %: time step h = 0.025 s (natural time units)
  const int16_t *c = ARM_CONST[a];
  uint32_t base = ((uint32_t)pgm_read_word(&ENERGY_TABLE[e]) * pgm_read_byte(&ARM_ENERGY[a])) >> 3;  // Q16
  int32_t kick = ((uint32_t)pgm_read_word(&PUSH_TABLE[e]) * pgm_read_byte(&ARM_PUSH[a])) >> 6;      // Q16
  int16_t fric = ((uint32_t)pgm_read_word(&FRICTION_TABLE[p[P_FRICTION]]) * s) >> 2;                // x SPEED
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    pe.lam = pgm_read_word(&c[0]);
    pe.ilam = pgm_read_word(&c[1]);
    pe.lam2 = pgm_read_word(&c[2]);
    pe.h = 410 * s;    // h * 16384
    pe.ht = 2086 * s;  // h * 2^21 / (2 pi) / 2^16 * 16384
    pe.fric = fric;
    pe.base = base;
    pe.kick = kick;
  }
}

static void applyOrbit(const uint8_t *p, uint8_t k) {
  Orbit &ob = NEAR(Orbit, orb);
  const uint8_t *ratio = RATIO_TABLE[p[P_RATIO]];
  uint16_t p1 = pgm_read_byte(&ROUND_TABLE[p[P_ROUND]]) * k;  // steps per round of body 1
  uint16_t per[MAX_BODIES];
  uint32_t kk[MAX_BODIES];
  for (uint8_t i = 0; i < MAX_BODIES; i++) {
    per[i] = p1 * pgm_read_byte(&ratio[i]);
    kk[i] = 0xFFFFFFFFUL / per[i];
  }
  uint32_t ds = ((uint32_t)pgm_read_byte(&DRIFT_TABLE[p[P_DRIFT]]) << 24) / p1;
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    ob.adv = pgm_read_byte(&ratio[0]);
    ob.driftStep = ds;
    ob.bodies = p[P_BODIES] + 1;
    ob.ecc = p[P_SHAPE];
    uint16_t base = orbitBase();
    for (uint8_t i = 0; i < MAX_BODIES; i++) {  // keep each body's place in its round
      uint16_t m = ((uint32_t)ob.cnt[i] * ob.k[i]) >> 16;
      ob.cnt[i] = ((uint32_t)m * per[i]) >> 16;
      ob.per[i] = per[i];
      ob.k[i] = kk[i];
      ob.phi[i] = orbitAngle(i, base);  // a changed parameter fires no events
    }
  }
}

static void applySettings() {  // menu values -> physics
  const uint8_t *p = settings.p;
  uint8_t m = p[P_MODE];
  uint8_t k = pgm_read_byte(&STEPS_TABLE[p[P_STEPS]]);
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    mode = m;
    stepsPerClock = k;
    quantize = p[P_QUANT];
  }
  if (m == M_PENDULUM) {
    applyPendulum(p);
  } else if (m == M_ORBIT) {
    applyOrbit(p, k);
  } else {
    applyPong(p);
  }
}

static void loadSettings() {
  EEPROM.get(SETTINGS_ADDR, settings);
  // valid parameters: all of this layout, the first six of v2, none of anything else
  uint8_t valid = settings.magic == SETTINGS_MAGIC ? P_COUNT : settings.magic == SETTINGS_MAGIC_V2 ? V2_PARAMS : 0;
  settings.magic = SETTINGS_MAGIC;
  for (uint8_t i = 0; i < P_COUNT; i++) {
    if (i >= valid || settings.p[i] > pgm_read_byte(&PARAM_MAX[i])) settings.p[i] = pgm_read_byte(&PARAM_DEFAULT[i]);
  }
}

static void saveSettingsWhenDue() {
  // One EEPROM.put() a few seconds after the last change; on the LGT8F it stalls the chip
  // ~46 ms, so wait until no trigger is high (it would get 46 ms longer).
  if (saveDue && (uint16_t)((uint16_t)millis() - lastEditMs) >= SAVE_DELAY_MS && !pulseMask) {
    saveDue = false;
    EEPROM.put(SETTINGS_ADDR, settings);
  }
}

static void checkClockTimeout() {
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    if (clocked && (int32_t)(micros() - lastClockUs) > (int32_t)CLOCK_TIMEOUT_US) {
      clocked = false;  // back to free running
      stepsLeft = 0;
      tickCount = 0;
      pendingHits = 0;
      scheduleStep(TCNT1, FREE_STEP_TICKS);
      TIFR1 = _BV(OCF1A);
    }
  }
}

// ---------- encoder ----------
static int16_t turnAmount(EncoderButton &eb) {
  return (ms & MS_ENC) ? eb.increment() : -eb.increment();  // hw.eb counts the other way round than a normal encoder
}

static void showOverlay(uint8_t item) {
  overlayItem = item;
  overlayUntil = millis() + OVERLAY_MS;
  overlayOn = true;
}

// A 16-bit time difference only reads right within 32.8 s, so the overlay is switched off for
// good as soon as it has run out: otherwise it would come back by itself when millis() wraps.
static bool overlayVisible() {
  if (overlayOn && (int16_t)((uint16_t)millis() - overlayUntil) >= 0) overlayOn = false;
  return overlayOn;
}

static uint8_t nextParam(uint8_t item) {  // the next parameter of the running mode
  const uint8_t *menu = MENUS[mode];
  uint8_t i = 0;
  while (i < MENU_LEN && pgm_read_byte(&menu[i]) != item) i++;
  for (;;) {
    i = i + 1 >= MENU_LEN ? 0 : i + 1;
    uint8_t p = pgm_read_byte(&menu[i]);
    if (p == P_COUNT) {  // end of a shorter list
      i = MENU_LEN - 1;
      continue;
    }
    if (p == P_RATIO && !settings.p[P_BODIES]) continue;  // no ratio with one body
    return p;
  }
}

static void onTurn(EncoderButton &eb) {
  int16_t t = turnAmount(eb);
  if (mode == M_PENDULUM) {
    ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {  // push the upper arm, clockwise turn = clockwise push
      pend.w[0] = limit(pend.w[0] - t * PUSH_SPEED, W_MAX);
      pend.pushed = true;
    }
  } else if (mode == M_ORBIT) {
    uint16_t r = (uint16_t)t << 12;  // 1/16 turn per click
    ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
      orbitTurn += r;
      for (uint8_t i = 0; i < MAX_BODIES; i++) orb.phi[i] += r;  // turning fires no events
    }
  } else {
    int16_t y = playerY + 2 * t;
    playerY = constrain(y, PADDLE_MIN, PADDLE_MAX);
  }
}

static void onPressedTurn(EncoderButton &eb) {
  uint8_t item = menuItem;
  int16_t v = settings.p[item] + turnAmount(eb);
  int16_t vmax = pgm_read_byte(&PARAM_MAX[item]);
  v = constrain(v, 0, vmax);
  showOverlay(item);
  if (v == settings.p[item]) return;  // already at the end of the range
  settings.p[item] = v;
  if (item == P_MODE) {
    ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {  // the new mode starts from the current seed
      applySettings();
      restart(false);
    }
  } else {
    applySettings();
  }
  saveDue = true;
  lastEditMs = millis();
}

static void onClick(EncoderButton &) {
  if (overlayVisible() && overlayItem < P_COUNT) menuItem = nextParam(menuItem);
  showOverlay(menuItem);
}

static void onLongPress(EncoderButton &) {
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    restart(true);
  }
  showOverlay(OVERLAY_NEW);
}

// ---------- display ----------
static void paramText(uint8_t item, char *buf) {
  uint8_t v = settings.p[item];
  uint16_t n = v;
  char suffix = 0;
  switch (item) {
    case P_BOUNCE:
      n = 50 + 5 * v;
      suffix = '%';
      break;
    case P_BALLS:
    case P_BODIES:
      n = v + 1;
      break;
    case P_SPEED:
    case P_PSPEED:
      n = 25 * (v + 1);
      suffix = '%';
      break;
    case P_STEPS:
      n = pgm_read_byte(&STEPS_TABLE[v]);
      break;
    case P_QUANT:
      strcpy_P(buf, v ? PSTR("ON") : PSTR("OFF"));
      return;
    case P_MODE:
      strcpy_P(buf, (const char *)pgm_read_word(&MODE_NAMES[v]));
      return;
    case P_ARM:
      n = pgm_read_byte(&ARM_PERCENT[v]);
      suffix = '%';
      break;
    case P_RATIO:
      for (uint8_t i = 0; i <= settings.p[P_BODIES]; i++) {  // "2:3:4", as many as bodies
        if (i) *buf++ = ':';
        *buf++ = '0' + pgm_read_byte(&RATIO_TABLE[v][i]);
      }
      *buf = 0;
      return;
    case P_ROUND:
      utoa(pgm_read_byte(&ROUND_TABLE[v]), buf, 10);
      strcat_P(buf, PSTR(" CLK"));
      return;
  }
  utoa(n, buf, 10);
  if (suffix) {
    uint8_t len = strlen(buf);
    buf[len] = suffix;
    buf[len + 1] = 0;
  }
}

// Parameter popup: the name inverted on top, the value big below; one line for messages.
static void drawOverlay() {
  Adafruit_SSD1306 &d = hw.display;
  char value[10] = "";
  const char *name;
  if (overlayItem == OVERLAY_NEW) {
    name = (const char *)pgm_read_word(&NEW_NAMES[mode]);
  } else {
    name = (const char *)pgm_read_word(&PARAM_NAMES[overlayItem]);
    paramText(overlayItem, value);
  }
  uint8_t h = value[0] ? 46 : 18;
  d.fillRect(0, 0, SCREEN_WIDTH, h, BLACK);
  d.fillRect(0, 0, SCREEN_WIDTH, 18, WHITE);
  d.drawRect(0, 0, SCREEN_WIDTH, h, WHITE);
  d.setTextSize(2);
  d.setTextColor(BLACK);
  d.setCursor(64 - 6 * strlen_P(name), 2);
  d.print((const __FlashStringHelper *)name);
  uint8_t n = strlen(value);
  if (n) {
    uint8_t size = n <= 6 ? 3 : 2;
    d.setTextSize(size);
    d.setTextColor(WHITE);
    d.setCursor(64 - 3 * size * n, size == 3 ? 21 : 25);
    d.print(value);
  }
  d.setTextSize(1);
}

static void centreLine(uint8_t x, bool solid) {  // solid while a clock is followed
  Adafruit_SSD1306 &d = hw.display;
  if (solid) {
    d.drawFastVLine(x, 1, 62, WHITE);
  } else {
    for (uint8_t y = 3; y < 61; y += 4) d.drawFastVLine(x, y, 2, WHITE);
  }
}

static void drawCourt() {
  Ball b[MAX_BALLS];
  uint8_t n, cpuTop;
  bool sync;
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {  // copy of the latest physics state
    n = ballCount;
    for (uint8_t i = 0; i < n; i++) b[i] = balls[i];
    cpuTop = cpuY >> 8;
    sync = clocked;
  }
  Adafruit_SSD1306 &d = hw.display;
  d.drawRect(0, 0, SCREEN_WIDTH, SCREEN_HEIGHT, WHITE);
  centreLine(63, sync);
  d.drawFastVLine(CPU_X, cpuTop, PADDLE_HEIGHT, WHITE);
  d.drawFastVLine(PLAYER_X, playerY, PADDLE_HEIGHT, WHITE);
  for (uint8_t i = 0; i < n; i++) d.fillRect((b[i].x >> 8) + 64, b[i].y >> 8, 2, 2, WHITE);
}

static int8_t scaled(int16_t s, uint8_t len) {  // Q14 * length, rounded
  return ((int32_t)s * len + 8192) >> 14;
}

static void thickLine(int16_t x0, int16_t y0, int16_t x1, int16_t y1) {  // 3 px wide
  for (int8_t dx = -1; dx <= 1; dx++) {
    for (int8_t dy = -1; dy <= 1; dy++) hw.display.drawLine(x0 + dx, y0 + dy, x1 + dx, y1 + dy, WHITE);
  }
}

// Filled dot of radius 2, 3 or 4: the same pixels as Adafruit_GFX::fillCircle (one vertical span
// per column, centred), at a fraction of its code size. DOT_SPANS holds the half height of each
// column by its distance from the centre, radius 2 from index 0, 3 from 3, 4 from 7.
static const uint8_t DOT_SPANS[] PROGMEM = { 2, 2, 1, 3, 3, 2, 1, 4, 4, 3, 3, 1 };
static void fillDot(int16_t x, int16_t y, uint8_t r) {
  const uint8_t *h = DOT_SPANS + r * (r + 1) / 2 - 3;
  for (int8_t dx = -r; dx <= r; dx++) {
    uint8_t k = pgm_read_byte(&h[dx < 0 ? -dx : dx]);
    hw.display.drawFastVLine(x + dx, y - k, 2 * k + 1, WHITE);
  }
}

static void drawPendulum() {
  uint16_t a1, a2;
  int16_t lam;
  bool sync;
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    a1 = pend.th[0] >> 5;
    a2 = pend.th[1] >> 5;
    lam = pend.lam;
    sync = clocked;
  }
  Adafruit_SSD1306 &d = hw.display;
  centreLine(PIVOT_X, sync);
  uint8_t l1 = ((uint32_t)PEND_LENGTH * 16384 + 8192) / (16384 + lam), l2 = PEND_LENGTH - l1;
  int16_t x1 = PIVOT_X + scaled(isin(a1), l1), y1 = PIVOT_Y + scaled(icos(a1), l1);
  int16_t x2 = x1 + scaled(isin(a2), l2), y2 = y1 + scaled(icos(a2), l2);
  thickLine(PIVOT_X, PIVOT_Y, x1, y1);
  thickLine(x1, y1, x2, y2);
  fillDot(PIVOT_X, PIVOT_Y, 2);
  fillDot(x1, y1, 3);
  fillDot(x2, y2, 4);
}

// Screen point of an orbit: direction phi, true anomaly th, apoapsis at radius r.
static void orbitPoint(uint16_t phi, uint16_t th, uint8_t r, uint8_t ecc, int16_t &x, int16_t &y) {
  uint16_t e = ecc * ECC_STEP_Q14;
  // distance / apoapsis = (1 - e) / (1 + e cos th), drawn between ORBIT_R0 and r
  uint16_t rho = ((uint32_t)(16384 - e) << 8) / (uint16_t)(16384 + (((int32_t)e * icos(th)) >> 14));
  uint8_t dist = ORBIT_R0 + (((r - ORBIT_R0) * rho) >> 8);
  x = WELL_X + scaled(isin(phi), dist);
  y = WELL_Y - scaled(icos(phi), dist);
}

static void drawOrbit() {
  uint16_t phi[MAX_BODIES], ori[MAX_BODIES], base;
  uint8_t n, ecc;
  bool sync;
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    for (uint8_t i = 0; i < MAX_BODIES; i++) {
      phi[i] = orb.phi[i];
      ori[i] = (uint16_t)orb.ori[i] << 12;
    }
    base = orbitBase();
    n = orb.bodies;
    ecc = orb.ecc;
    sync = clocked;
  }
  Adafruit_SSD1306 &d = hw.display;
  // the gates: lines from the well to the marks at 12, 3, 6 and 9 o'clock (= OUT1-OUT4)
  centreLine(WELL_X, sync);
  if (sync) {
    d.drawFastHLine(WELL_X - 32, WELL_Y, 65, WHITE);
  } else {
    for (uint8_t x = WELL_X - 31; x < WELL_X + 31; x += 4) d.drawFastHLine(x, WELL_Y, 2, WHITE);
  }
  d.setTextColor(WHITE);
  for (uint8_t g = 0; g < 4; g++) {  // mark and output number of each gate
    const uint8_t *m = GATE_MARKS[g];
    d.fillRect(pgm_read_byte(&m[0]), pgm_read_byte(&m[1]), pgm_read_byte(&m[2]), pgm_read_byte(&m[3]), WHITE);
    d.setCursor(pgm_read_byte(&m[4]), pgm_read_byte(&m[5]));
    d.write('1' + g);
  }
  fillDot(WELL_X, WELL_Y, 4);
  int16_t x, y;
  for (uint8_t i = 0; i < n; i++) {
    uint8_t r = pgm_read_byte(&ORBIT_RADIUS[n - 1][i]);
    uint16_t o = base + ori[i];  // direction of the closest point
    for (uint8_t j = 0; j < 32; j++) {  // the orbit, dotted
      uint16_t th = (uint16_t)j << 11;
      orbitPoint(o + th, th, r, ecc, x, y);
      d.drawPixel(x, y, WHITE);
    }
    orbitPoint(phi[i], phi[i] - o, r, ecc, x, y);
    fillDot(x, y, 3);
  }
}

static void drawFrame() {
  Adafruit_SSD1306 &d = hw.display;
  d.clearDisplay();
  if (mode == M_PENDULUM) {
    drawPendulum();
  } else if (mode == M_ORBIT) {
    drawOrbit();
  } else {
    drawCourt();
  }
  if (overlayVisible()) drawOverlay();
  i2cGuardShow(d);  // never hangs on a stuck display bus
}

// The calls of EncoderButton's update() (EncoderLite.h): turn, press + turn, click, long press.
struct EbHandlers : EbNone {
  static void encoder(EncoderButton &eb) { onTurn(eb); }
  static void encoderPressed(EncoderButton &eb) { onPressedTurn(eb); }
  static void click(EncoderButton &eb) { onClick(eb); }
  static void longPress(EncoderButton &eb) { onLongPress(eb); }
};

void setup() {
  ms = moduleSetup(hw.display);  // setup screen with the button held at power-on; before the display is touched
  hw.config.RotatePanel = ms & MS_PANEL;  // libmodulove turns the display and swaps CLK/RST and the outputs
  i2cGuardBegin();  // before the first display call
  hw.Init();        // outputs, inputs, display (includes a 1 s pause)
  msFixLibOut4(hw, ms);

  loadSettings();
  uint16_t seed = chipRandomSeed();
  rng = seed ? seed : 1;
  applySettings();

  hw.eb.setDebounceInterval(5);
  hw.eb.setMultiClickInterval(70);
  hw.eb.setLongClickDuration(800);
  hw.eb.setRateLimit(10);

  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    serve(true);
    inputPins = PINB;
    hw.AttachClockHandler(onInputChange);  // libmodulove calls it for CLK and RST changes
    startTimer();
  }
}

void loop() {
  ebUpdate<EbHandlers>(hw.eb);
  checkClockTimeout();
  saveSettingsWhenDue();
  drawFrame();
}
