# RedDots

A cosmological trigger engine under a starfield: every clock is a moment in the life of a small
universe, and each of its four epochs has its own rules for the six outputs. Every output owns
two stars on the display, which burst when it fires.

![RedDots on the A-RYTH-MATIK display](img/RedDots_OLED.gif)

## What it does

- Two timing engines divide the clock: engine A steps every DA clocks and drives outs 1-3,
  engine B steps every DB clocks and drives outs 4-6. Clock 0, the first clock after a reset, is
  a step of both.
- The universe goes through four epochs, counted in clocks since the last reset. It stays in
  COSMIC DECAY until the next reset or BIG BANG:

| Epoch (header) | Clocks | Outs 1-3 with engine RAND, and outs 4-6 |
|---|---|---|
| ION COCOON | 0-149 | 35 % chance on each step of the output's engine |
| THE CLIFF | 150-189 | 80 % chance on every step of A or B |
| QUASI-PEAK | 190-449 | fixed: outs 1, 3, 5 on A steps and outs 2, 4, 6 on B steps, when the clock number is a multiple of 2 (outs 1, 2), 4 (outs 3, 4) or 6 (outs 5, 6) |
| CSM DECAY | 450 and on | 0.4 % chance on every clock |

- MU (mutation): on each step of an output's engine, the result above flips with MU % chance.
- Outs 1-3 with engine GRDS play the Mutable Instruments Grids drum map instead: bass drum, snare
  and hi-hat of one corner of the map, 32 steps, one step per A step. The epoch picks the
  corner (ION COCOON: syncopated, THE CLIFF: straight, QUASI-PEAK: afro / polymetric, CSM DECAY:
  sparse). Here MU is the density: a step plays when its weight is above 255 - MU x 2.55, so MU 0
  is silent and MU 100 plays every step that has a weight.
- Each output is a TRIG (15 ms trigger), a GATE (DA or DB x 45 ms; it stays high when it fires
  again before it ends) or a F-FLIP (toggles every time it fires).
- With no external clock it runs from its own clock: 30-600 BPM, 4 clocks per beat, 120 BPM
  after the first start.

The display is the starfield. The header shows the epoch (inverted for a second when a new one
begins) and, under it, the life line of the universe: solid up to the current clock, dotted
after it, with ticks where THE CLIFF and the QUASI-PEAK begin. When an output fires, its two
stars burst (a filled dot, then a ring that grows); while the output is high (GATE, F-FLIP) they
stay a circle. The other stars are points that twinkle now and then; in CSM DECAY the sky is
dark. The bar at the bottom shows the six outputs. A reset or a BIG BANG sends rings out from
the middle.

At power-up it shows "RedDots - beta b2" for 1.5 s. The clock and the outputs already run
during this screen; an encoder action ends it early (and does what it always does).

## Controls

On the starfield:

| Action | Function |
|---|---|
| Turn | tempo of the internal clock, 30-600 BPM (turn fast for steps of 2 and 5). With a clock patched in it shows the incoming tempo |
| Press + turn | MU, steps of 5 |
| Click | clock card: internal or external clock and its tempo, engine, clock number since the reset, MU, DA and DB |
| Double click | "BIG BANG?": click within 3 s to start the universe again (as RST: outputs low, the next clock is clock 0, new stars). Turning or waiting cancels it |
| Hold 0.75 s | settings menu (a bar along the bottom edge fills while you hold) |

In the settings menu (the starfield moves to the left, the list is on the right):

| Action | Function |
|---|---|
| Turn | move the highlight; while editing: change the value (turn fast for bigger steps on BPM, DA and DB) |
| Click | edit the highlighted item on / off. While editing the row is outlined, the value inverted, and a box shows the item with its value and a bar |
| Press + turn | coarse change of the highlighted item (also without editing): BPM by 10, DA / DB through 1, 2, 3, 4, 6, 8, 12, 16, 24, 32, MU by 25 |
| Hold 0.75 s | back to the starfield (also after 8 s without an encoder action) |

Menu items:

| Item | Range | First start | What it does |
|---|---|---|---|
| BPM | 30-600 | 120 | internal tempo, 4 clocks per beat (the row shows EXT while a clock is patched in) |
| DA | 1-32 | 4 | clocks per step of engine A (outs 1-3) |
| DB | 1-32 | 6 | clocks per step of engine B (outs 4-6) |
| MU | 0-100, steps of 5 | 30 | mutation; with GRDS also the density of outs 1-3 |
| O1-O6 | TRIG, GATE, FLIP | TRIG, TRIG, GATE, GATE, FLIP, FLIP | mode of each output. While an O row is highlighted, crosshairs mark that output's two stars |
| ENG | GRDS, RAND | GRDS | outs 1-3: Grids drum map or the epoch rules (any turn switches) |

A change of DA or DB keeps the engine's position: a step half-way through stays half-way. A new
output mode starts with the output low.

## Inputs and outputs

- **CLK:** one clock per rising edge. The clock card shows the incoming tempo with the clock
  counted as 16th notes. When no clock edge has come for 2 s, the internal clock takes over (a
  box with the tempo pops up when the clock source changes).
- **RST:** back to clock 0 (ION COCOON, Grids step 0), all outputs low (F-FLIPs too). The next
  clock edge is clock 0, the downbeat. With the internal clock the reset plays clock 0 at once
  and the internal clock restarts; a clock edge up to 5 ms after such a reset is that same
  clock 0. When a clock edge came up to 5 ms before the reset, the reset plays clock 0 at once
  instead of that clock. So reset and clock together always give clock 0, and the next clock is
  clock 1.
- **Outputs:** they switch right on the clock edge.

| Output | Engine | Rules |
|---|---|---|
| OUT1 | A | GRDS: bass drum, RAND: epoch rules |
| OUT2 | A | GRDS: snare, RAND: epoch rules |
| OUT3 | A | GRDS: hi-hat, RAND: epoch rules |
| OUT4 | B | epoch rules |
| OUT5 | B | epoch rules |
| OUT6 | B | epoch rules |

The channel LEDs follow the outputs. The CLK LED mirrors the CLK input; with the internal clock
it lights on every beat (every 4 clocks from clock 0).

## Settings

Tempo, DA, DB, MU, the six output modes and the engine are saved 3 s after the last change (as
soon as no trigger or gate is high, at the latest 2 s later) and come back at power-up. The
epoch and the stars are not saved: the universe starts at clock 0 after power-up.

### Module setup

Hold the encoder button while switching the module on: a setup screen opens before RedDots starts.

1. ENCODER: turn the knob clockwise. The screen finds out which encoder is fitted (encoders of
   different batches turn the other way round) and shows NORMAL or REVERSED. Click.
2. PANEL: turn to switch between NORMAL and UPSIDE DOWN. Upside down is for a module built for
   the turned panel: the display is turned, CLK and RST swap, and OUT1-3 swap with OUT4-6 (with
   their LEDs). Click.
3. SAVE: click to save and start RedDots. Switching off before that keeps the old setup.

The setup is one byte in the EEPROM (address 1000) that every firmware with the setup screen
reads, so the module keeps it when another firmware is flashed.

## Beta

Beta b2: module setup: hold the button while switching on; the reversed file is no longer needed.
The menu item RT is gone (the module setup turns the panel for every firmware); the settings
saved by b1 are kept, only a saved RT is ignored.

Beta b1: the concept firmware brought to the standard of the released A-RYTH-MATIK
firmware, with its epochs, rules, display and settings kept. What is different:

- The outputs switch in the clock interrupt and triggers and gates are ended by a timer (before:
  the main loop did both, so a display update could delay a step and stretch a trigger).
- Integer clock dividers instead of float accumulators. Same steps, except that the float sums
  made the first step after a reset one clock late for DA or DB = 12, 19, 23, 27, 28 and 31.
  The chances are 8-bit: 35.2 %, 80.1 % and 0.39 % (before 35 %, 80 % and 0.4 %).
- Clock 0 after a reset is a step of both engines and plays Grids step 0 (before: the first step
  came on the DA-th / DB-th clock and Grids started at step 1). Otherwise everything runs the
  same, one clock later.
- Internal clock, reset window and BIG BANG are new.
- The UI: tempo and MU on the starfield, the scrolling menu with one row per output (before: CH
  and MODE rows), coarse changes with press + turn, value boxes, crosshairs, the clock card and
  the animations are new. The encoder turns the same way as in the other A-RYTH-MATIK firmware.
- F-FLIP outputs now light their stars only while high (before they stayed lit once they had
  fired), and triggers are always visible (before a 15 ms trigger was mostly too short to be
  drawn). Stars that don't fire are points now (before only visible when they twinkled).
- MU starts at 30 (before 0, which left outs 1-3 silent with the default engine GRDS).
- An upside-down panel turns outputs and CLK / RST as well as the display (before only the
  display, the rest after a restart).
- Settings are saved 3 s after the last change (before when leaving the menu); older saved
  settings are not read.
- One file for Nano and LGT8F328P boards and the display bus guard of the other firmware; much
  less memory in use (no star table, texts in flash).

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
  start values for a module without a saved setup; uncomment them at the top of the sketch or
  pass them as `-D` flags. A saved module setup wins over both.
- The release builds pass `-DSSD1306_NO_SPLASH`: it leaves out the display library's unused
  splash logo (about 1.2 KB). Without it (for example in the Arduino IDE) the build still works,
  it is just bigger.
- Builds for LGT8F328P boards must stay below 29,696 bytes, see
  [AUTOMATED_BUILD.md](../../AUTOMATED_BUILD.md).

```
arduino-cli compile -b arduino:avr:nano --build-property "build.extra_flags=-DSSD1306_NO_SPLASH" --build-property upload.maximum_size=29696 ARYTHMATIK_RedDots
```

## Credits

Modulove. The drum map patterns are from Mutable Instruments Grids
([pichenettes/eurorack](https://github.com/pichenettes/eurorack), grids/resources.cc, GPLv3,
(c) Emilie Gillet). Uses [libModulove](https://github.com/awonak/libModulove) by Adam Wonak.

## License

This firmware folder is licensed under the GNU General Public License v3.0 (or later), see
[LICENSE](LICENSE), because it contains the drum map data of Mutable Instruments Grids, which is
GPL-3.0 (Copyright 2011-2012 Émilie Gillet, from `grids/resources.cc` of
[pichenettes/eurorack](https://github.com/pichenettes/eurorack)). The rest of this repository
stays under the MIT license (LICENSE in the repository root). The complete source of this
firmware is in this folder.
