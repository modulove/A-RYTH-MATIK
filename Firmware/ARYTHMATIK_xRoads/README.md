# xRoads

Two events and a fate that may swap them: on every clock a roll of fate decides whether event 1
and event 2 trade places. FREE WILL sets the chance, CHOICES DEPTH shifts it.

![xRoads on the A-RYTH-MATIK display](img/xRoads_OLED.gif)

## What it does

- Two fixed 16-step gate patterns stand in for the two event inputs (the A-RYTH-MATIK has no CV
  inputs): pattern A = `1010101010101010`, pattern B = `1001001000100010` (step 0 first).
- Every clock pulse plays the next step of both patterns. A roll of fate decides whether the
  step is altered: then event 1 plays pattern B and event 2 plays pattern A, otherwise each
  plays its own pattern.
- The chance of an altered step is FREE WILL + CHOICES DEPTH / 4, limited to 0-100 %: FREE WILL
  50 % with CHOICES DEPTH 0 alters about every second step, FREE WILL 100 % every step, FREE
  WILL 0 % with CHOICES DEPTH -100 never. CHOICES DEPTH moves the chance by up to 25 % either
  way.
- Holding the button forces fate: every step is altered while the button stays down.
- The roll and the outputs happen right on the clock edge; the display shows the latest step
  (it skips steps when the clock is faster than the display).

The display:

- Top left the title, top right the two patterns as 16 columns (row A, row B); the column of
  the step that played is inverted. Below them "ALT" with the share of altered steps since RST
  (or since the statistics were cleared); "ALT" lights up inverted on an altered step. While a
  value is edited the line shows the chance of fate instead ("fate 62%").
- The circles E1 and E2 are the two events after fate (OUT1 and OUT2): a circle fills when its
  event fires and a ripple runs out from it. Between them an X when fate altered the step (it
  stays until the next step), two straight lines while an unaltered step is lit. The small dots
  under the circles are patterns A and B as they are (OUT3 and OUT4).
- At the bottom the two parameters FW (FREE WILL) and CD (CHOICES DEPTH) as bars with their
  values.

At power-up it shows "xRoads - beta b2" for 1.5 s. The clock, RST and the outputs already run
during this screen. Turning or pressing the encoder ends it early (and does what it always does).

## Controls

| Action | Function |
|---|---|
| Turn | select FW or CD (the selected one is inverted; the first detent only shows the selection) |
| Click | edit the selected parameter: a box with its name, value and a bar rises from the bottom edge; click again = done |
| Turn while editing | change the value by 1 (turn fast for steps of 2 and 5) |
| Press + turn | change the selected parameter to the next multiple of 10 (the box opens, also without editing) |
| Double click | clear the statistics ("STATS CLEARED"); a click within 3 s brings them back |
| Hold 0.75 s | force fate: every step is altered until the button is released ("FORCED"). While you hold, a box says "FORCE FATE" and a bar along the bottom edge fills up to it |
| 8 s untouched | the selection and the box go away |

| Parameter | Range | First start | What it does |
|---|---|---|---|
| FW (FREE WILL) | 0-100 % | 50 % | chance that a step is altered |
| CD (CHOICES DEPTH) | -100-+100 % | 0 % | adds a quarter of its value to the chance (-25 % to +25 %) |

## Inputs and outputs

- **CLK:** one step per rising edge. The CLK LED mirrors the CLK input.
- **RST:** step 0 at once (it plays as a clock does, with its own roll of fate) and the
  statistics start over. A clock edge up to 5 ms after the reset counts as the same step, so
  reset and clock together give step 0 and the next clock step 1.
- **Outputs:** 20 ms gates from the clock edge. A gate that fires again while it is still high
  stays high and ends 20 ms after the last step.

| Output | Fires when |
|---|---|
| OUT1 | event 1 after fate: pattern A, or pattern B on an altered step |
| OUT2 | event 2 after fate: pattern B, or pattern A on an altered step |
| OUT3 | pattern A (before fate) |
| OUT4 | pattern B (before fate) |
| OUT5 | every clock |
| OUT6 | fate altered the step |

The channel LEDs follow the outputs.

## Settings

FW and CD are saved 3 s after the last change (as soon as no gate is high, at the latest 2 s
later) and come back at power-up. The statistics and the step are not saved.

## Telemetry

For the web dashboard of the concept version, build with `TELEMETRY` (uncomment it at the top of
the sketch or pass `-DTELEMETRY`). The module then sends its state over USB serial at 115200
baud ("STATE" every 100 ms, "EV clock" / "EV alter" per step the main loop sees) and takes
`HELLO?`, `PING`, `START`, `STOP`, `SET fw <0-255>` and `SET dep <-128-127>`, the protocol of the
concept version (fw and dep in its raw ranges). The serial port uses D0/D1, the pins of LED4 and
LED5: in a `TELEMETRY` build these two LEDs stay off. The release files are built without it.

## Beta

Beta b2: module setup: hold the button while switching on; the reversed file is no longer needed.

Beta b1: the concept firmware brought to the timing and robustness of the released
firmware. Differences from the concept version:

- The roll and the outputs happen in the clock interrupt and Timer2 ends the gates (before: the
  main loop polled the clock and ended the gates, so display updates could delay and stretch
  them). Each output has its own 20 ms (before all went low together 20 ms after the last clock).
- RST plays step 0 at once, with the 5 ms window for a clock edge right after it (before: RST
  only went back to step 0, the next clock played it).
- FW and CD are in percent with steps of 1 (before 0-255 and -128-127 in steps of 1, 3 or 6, and
  the chance could not reach 100 %). The chance works out the same: FW + CD / 4.
- New: the pattern columns, the share of altered steps, the ripple, the value box, hold = force
  fate (from the MOD1 version of Fate), double click = clear the statistics, saved settings.
- Turning selects and a click edits (before: turn = change, click = the other parameter).
- The encoder turns the way the other A-RYTH-MATIK firmware do (before the other way round).
- Telemetry only in a `TELEMETRY` build (before always on, with LED4/LED5 flickering).

### Module setup

Hold the encoder button while switching the module on: a setup screen opens before xRoads starts.

1. ENCODER: turn the knob clockwise. The screen finds out which encoder is fitted (encoders of
   different batches turn the other way round) and shows NORMAL or REVERSED. Click.
2. PANEL: turn to switch between NORMAL and UPSIDE DOWN. Upside down is for a module built for
   the turned panel: the display is turned, CLK and RST swap, and OUT1-3 swap with OUT4-6 (with
   their LEDs). Click.
3. SAVE: click to save and start xRoads. Switching off before that keeps the old setup.

The setup is one byte in the EEPROM (address 1000) that every firmware with the setup screen
reads, so the module keeps it when another firmware is flashed.

## Flashing

The easiest way is the [A-RYTH-MATIK firmware uploader](https://dl.modulove.io/arythmatik/) in
Chrome. It finds the board (Arduino Nano or LGT8F328P) by itself, and the same file runs on both.
The encoder direction and an upside-down panel are set in the module setup; the `reversed` file
of each release is only the start value for a module without a saved setup.

Building it yourself (Arduino IDE or arduino-cli):

- Board "Arduino Nano"; for LGT8F328P boards choose the processor "ATmega328P (Old Bootloader)".
- libModulove is a git submodule in `src/libmodulove`: clone the repository with
  `git clone --recursive` (or run `git submodule update --init`).
- Libraries: FastGPIO (Pololu), EncoderButton, Adafruit GFX Library, Adafruit SSD1306.
- Options: `ENCODER_REVERSED` (encoder reversed) and `ROTATE_PANEL` (upside-down panel) set the
  start values for a module without a saved setup; a saved module setup wins over both.
  `TELEMETRY` (see above) is a third option. Uncomment them at the top of the sketch or pass
  them as `-D` flags.
- The release builds pass `-DSSD1306_NO_SPLASH`: it leaves out the display library's unused
  splash logo (about 1.2 KB). Without it (for example in the Arduino IDE) the build still works,
  it is just bigger.
- Builds for LGT8F328P boards must stay below 29,696 bytes, see
  [AUTOMATED_BUILD.md](../../AUTOMATED_BUILD.md).

```
arduino-cli compile -b arduino:avr:nano --build-property "build.extra_flags=-DSSD1306_NO_SPLASH" --build-property upload.maximum_size=29696 ARYTHMATIK_xRoads
```

## Credits

Modulove. Inspired by the Fate module of Geodesics for VCV Rack. Uses
[libModulove](https://github.com/awonak/libModulove) by Adam Wonak.
