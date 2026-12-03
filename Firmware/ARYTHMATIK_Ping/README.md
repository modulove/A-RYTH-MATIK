# Ping

_Ping was called Pong up to v1.1.0._

A physics rhythm generator with three modes: the playable ping-pong game, a double pendulum and
bodies orbiting a gravity well. Every physics event fires a trigger.

![Ping on the A-RYTH-MATIK display](img/Ping_OLED.gif)

## What it does

Choose the mode with the parameter MODE. Ping starts as the game.

**PONG** (the game)

- 1-3 balls fly through the court; ball 2 is 1.5 times and ball 3 0.75 times as fast as ball 1.
  You play the right paddle with the encoder, the computer plays the left one.
- Gravity bends the flight paths into arcs. Bounce sets how much height a ball keeps when it hits
  the top or bottom wall; below 100 % the balls die down and are launched again when they come to
  rest.
- Nobody scores: a ball that gets past a paddle bounces off the wall behind it (which is a
  trigger too) and flies back.
- For the classic game set GRAVITY 0, BOUNCE 100 %, BALLS 1, SPEED 100 %.

**PENDULUM**

- A double pendulum: an arm hangs from the pivot in the middle of the screen, a second arm hangs
  from its end. It starts with a push.
- At low ENERGY it swings regularly; the two arms move in two rhythms that drift against each
  other. From ENERGY 7 up it gets chaotic and the arms swing over the top.
- Turning the encoder pushes the upper arm. Without friction the swing goes back to the set
  ENERGY within a few seconds; with friction it dies down and gets a new push.
- The vertical line through the pivot is the centre line.

**ORBIT**

- 1-3 bodies circle a gravity well. Like planets they are fast close to the well and slow far
  out, so with long ellipses (SHAPE) the rhythm swings.
- Each round takes a set number of clock pulses (ROUND), and the bodies' rounds have a set
  ratio (RATIO), so the pattern repeats in time with the clock.
- Four gates, marked 1-4 at 12, 3, 6 and 9 o'clock, are the lines from the well to the marks.
- Turning the encoder turns all orbits, 1/16 turn per click: this moves the rhythm against the
  clock.

Each event fires a 10 ms trigger on its own output, and OUT6 fires on every event.

## Controls

| Action | Function |
|---|---|
| Turn | PONG: move your paddle (right side). PENDULUM: push the upper arm (turn clockwise = push clockwise). ORBIT: turn the orbits. |
| Click | show the selected parameter for 3 s; click again while it is shown for the next one |
| Press + turn | change the selected parameter |
| Long press (0.8 s) | new start with a new random pattern (shows NEW SERVE, NEW SWING or NEW ORBITS) |

The parameter is shown with its name on a white bar and its value in big letters. MODE is the
first parameter; each mode shows only its own parameters.

Parameters:

| Parameter | Mode | Range | First start | What it does |
|---|---|---|---|---|
| MODE | all | PONG, PENDULUM, ORBIT | PONG | which physics runs |
| GRAVITY | PONG | 0-9 | 3 | 0 = straight lines (the classic game), higher = stronger arcs |
| BOUNCE | PONG | 50-100 % in 5 % steps | 90 % | height a ball keeps per top or bottom hit |
| BALLS | PONG | 1-3 | 2 | number of balls |
| SPEED | PONG | 25-300 % in 25 % steps | 100 % | horizontal ball speed |
| ENERGY | PENDULUM | 0-9 | 7 | how hard it swings: up to 6 regular, 7-9 chaotic with swings over the top |
| LOWER ARM | PENDULUM | 50, 67, 80, 100, 125, 150, 200 % | 100 % | length of the lower arm compared to the upper one |
| FRICTION | PENDULUM | 0-9 | 0 | 0 = swings at ENERGY forever, higher = the swing dies down faster, then gets a new push |
| SPEED | PENDULUM | 25-300 % in 25 % steps | 100 % | how fast the pendulum moves |
| SHAPE | ORBIT | 0-9 | 4 | 0 = circles (even rhythm), higher = longer ellipses (more swing) |
| BODIES | ORBIT | 1-3 | 2 | number of bodies |
| RATIO | ORBIT | 1:2:4, 1:2:3, 2:3:4, 3:4:6, 1:3:5, 2:3:5, 3:4:5, 3:5:8 | 2:3:4 | round times of body 1, 2 and 3 (shows as many numbers as there are bodies; not shown with 1 body) |
| ROUND | ORBIT | 1, 2, 3, 4, 6, 8, 12, 16, 24, 32 CLK | 4 CLK | clock pulses for one round of body 1 |
| DRIFT | ORBIT | 0-9 | 0 | 0 = the pattern repeats exactly, higher = the orbits slowly turn and the pattern keeps changing |
| STEPS/CLK | all | 1, 2, 3, 4, 6, 8, 12, 16, 24, 32, 48, 64, 96 | 16 | physics steps per clock pulse |
| QUANTIZE | all | OFF / ON | OFF | ON: events wait for the next clock pulse |

Example for ORBIT: RATIO 2:3:4 with ROUND 4 CLK: body 1 goes round in 4 clock pulses, body 2 in
6, body 3 in 8; with DRIFT 0 the whole pattern repeats every 24 clock pulses. In ORBIT, STEPS/CLK
only sets how finely the swing is timed; use 8 or more.

Without an external clock, QUANTIZE and ROUND use an internal clock that ticks every STEPS/CLK
physics steps (at 16 that is 8 ticks per second).

## Inputs and outputs

- **CLK:** while a clock pulse has come within the last 2 s, the physics follows the clock: each
  pulse runs STEPS/CLK physics steps, the first one exactly on the edge, the others spread evenly
  over the measured clock period. Without a clock it runs 128 steps per second. The centre line
  (PONG, PENDULUM) and the gate lines (ORBIT) are solid while a clock is followed and dashed when
  running free. Pulses less than 1 ms apart are ignored. The physics runs at most 1000 steps
  per second (PENDULUM: 500, its steps take longer); with a faster clock and a high STEPS/CLK it
  runs fewer steps per pulse but still starts on every pulse.
- **RST:** restarts the current mode from the same start, so you get the same pattern again as
  long as the settings stay the same and you use the encoder the same way (paddle, pushes; in
  ORBIT the turn you set is kept). With a clock, it starts again on the next clock pulse (or right
  away on the pulse that came up to 5 ms before the reset).
- **Outputs** (10 ms triggers; a new event while a trigger is still high makes it longer):

| Output | PONG: a ball hits | PENDULUM | ORBIT: a body |
|---|---|---|---|
| OUT1 | the left wall (behind the computer's paddle) | the upper bob crosses the centre line | passes gate 1 (12 o'clock) |
| OUT2 | the right wall (behind your paddle) | the lower bob crosses the centre line | passes gate 2 (3 o'clock) |
| OUT3 | the top or bottom wall | the upper arm turns back | passes gate 3 (6 o'clock) |
| OUT4 | the computer's paddle | the lower arm turns back | passes gate 4 (9 o'clock) |
| OUT5 | your paddle | an arm swings over the top | passes closest to the well |
| OUT6 | anything (any of the above) | anything | anything |

The channel LEDs follow the outputs; the CLK LED mirrors the CLK input.

## Settings

The parameters are saved 3 s after the last change (as soon as no trigger is high) and come back
at power-up. Settings saved by earlier versions (GRAVITY to QUANTIZE) are kept; the new
parameters start at their first-start values, and MODE starts at PONG.

### Module setup

Hold the encoder button while switching the module on: a setup screen opens before Ping starts.

1. ENCODER: turn the knob clockwise. The screen finds out which encoder is fitted (encoders of
   different batches turn the other way round) and shows NORMAL or REVERSED. Click.
2. PANEL: turn to switch between NORMAL and UPSIDE DOWN. Upside down is for a module built for
   the turned panel: the display is turned, CLK and RST swap, and OUT1-3 swap with OUT4-6 (with
   their LEDs). Click.
3. SAVE: click to save and start Ping. Switching off before that keeps the old setup.

The setup is one byte in the EEPROM (address 1000) that every firmware with the setup screen
reads, so the module keeps it when another firmware is flashed.

## Flashing

The easiest way is the [A-RYTH-MATIK firmware uploader](https://dl.modulove.io/arythmatik/) in
Chrome. The same file runs on an Arduino Nano and on LGT8F328P Nano boards; on an LGT8F328P
board leave "Use new bootloader" unchecked. Each release also has a `reversed` file for modules
whose encoder turns the wrong way round (or use the module setup).

Building it yourself (Arduino IDE or arduino-cli):

- Board "Arduino Nano"; for LGT8F328P boards choose the processor "ATmega328P (Old Bootloader)".
- libModulove is a git submodule in `src/libmodulove`: clone the repository with
  `git clone --recursive` (or run `git submodule update --init`).
- Libraries: EncoderButton, Adafruit GFX Library, Adafruit SSD1306.
- Options: `ENCODER_REVERSED` and `ROTATE_PANEL` set the start values of the module setup until a
  setup is saved (pass them as `-D` flags or add a `#define` at the top of the sketch). The module
  setup also gives Ping the upside-down panel.
- The release builds pass `-DSSD1306_NO_SPLASH`: it leaves out the display library's unused
  splash logo (about 1.5 KB). Without it (for example in the Arduino IDE) the build still fits
  an Arduino Nano, but it is too big for LGT8F328P boards.
- Builds for LGT8F328P boards must stay below 29,696 bytes, see
  [AUTOMATED_BUILD.md](../../AUTOMATED_BUILD.md).

```
arduino-cli compile -b arduino:avr:nano --build-property "build.extra_flags=-DSSD1306_NO_SPLASH" --build-property upload.maximum_size=29696 ARYTHMATIK_Ping
```

## Credits

Modulove, based on [Arduino_Pong_Game](https://github.com/shveytank/Arduino_Pong_Game) by
shveytank. Uses [libModulove](https://github.com/awonak/libModulove) by Adam Wonak.
