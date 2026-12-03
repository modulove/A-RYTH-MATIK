# aColony

A Game of Life trigger sequencer: a board of cells evolves by birth and survival rules, one
generation per clock, and the outputs fire when cells you marked for them come alive. A port of
the VCV Rack module Automata from OuroborosModules by Chronos "phantombeta" Ouroboros.

![aColony on the A-RYTH-MATIK display](img/aColony_OLED.gif)

## What it does

- A board of 32 x 20 cells, as in the original. It wraps around at all edges. Every clock pulse
  is one step: one generation of the board.
- The rule says when a cell is born and when it survives: with B3/S23 (Conway's Game of Life, the
  default) a dead cell with 3 live neighbours is born and a live cell with 2 or 3 survives. The
  original's ten presets are in the menu (Life, 34 Life, HighLife, Seeds, Replicator, Diamoeba,
  2x2, Day&Night, Morley, Anneal); the B/S editor sets any rule.
- The seed is the board the sequence starts from. RST goes back to it. With a sequence LENGTH
  of 1-64 the board goes back to the seed after that many steps (end of cycle, EOC), so the
  pattern repeats every LENGTH steps; with LENGTH OFF it runs on freely.
- Each output has its own layer of marked cells (a cell can be marked for several outputs). An
  output fires on a step when one of its marked cells is born in that generation (NEW) or is
  alive in it (LIVE).
- RANDOM fills a new seed at random (each cell alive with the chance DENSITY) and the board
  starts from it. UNDO brings the seed before back (UNDO again: the newer one). KEEP makes the
  board as it is the seed.
- At the first start: the original's seed (an R-pentomino), LENGTH 16, and marked cells for
  OUT1-OUT5 that play these patterns over the 16 steps (OUT6 = EOC on step 16):

  ```
  OUT1  x...x...x...x.x.     OUT4  xxx....x.x.x.x..
  OUT2  ....x..x....x...     OUT5  .......x.......x
  OUT3  ......x...x...x.
  ```
- With no external clock it runs from its own clock: 30-600 BPM, 4 steps per beat, 120 BPM after
  the first start.

The display shows the board on the left (3 pixels per cell) and a column on the right: the rule
(B3/S23), step and LENGTH (or the generation count while LENGTH is OFF), the clock (EXT, or the
tempo with a beat dot), DENSITY, and one box per output that lights when the output fires (E =
OUT6 in EOC mode). A bar under the board shows the position in the loop. Dead marked cells are
dots; the marked cells of an output that fires light up; at the end of cycle a ripple runs over
the board.

The outputs of each step are computed ahead of time, so the triggers come right on the clock
edge. The display shows the generation that is playing; when the clock is fast it shows fewer
frames, and above about 40 steps per second it waits until the clock is slower (the outputs keep
running).

At power-up it shows "aColony - beta b2" for 1.5 s. The clock and the outputs already run;
turning or pressing the encoder ends the screen early (and does what it always does).

## Controls

Board view:

| Action | Function |
|---|---|
| Turn | LENGTH: OFF, 1-64 (a box with a bar; turn fast for bigger steps) |
| Press + turn | DENSITY 0-100 % (for RANDOM) |
| Click | edit view |
| Double click | RANDOM: new random seed, the board starts from it |
| Triple click | RESET: back to the seed |
| Hold 0.6 s | menu |

Edit view (the cells of one layer are squares, the live cells dots; the cursor blinks):

| Action | Function |
|---|---|
| Turn | cursor left / right (wraps around; turn fast for bigger steps) |
| Press + turn | cursor up / down |
| Click | set or clear the cell in this layer: a seed cell, or a marker of the output |
| Double click | next layer: SEED, OUT1 ... OUT6 |
| Triple click | clear the whole layer (asks first: click = yes, turn = no) |
| Hold 0.6 s | back to the board view |

The column shows the layer, the output's count mode and output mode, and the cursor position.
Editing the seed doesn't change the running board: the new seed plays after the next RST or end
of cycle. A cleared seed can be brought back with UNDO.

Menu: turn = select; click = change the value (turn; click again when done) or run the action;
press + turn = change the selected value right away; hold or double click = back to the board.

| Item | Values | First start | What it does |
|---|---|---|---|
| RULE | the ten presets, custom | Life | rule presets of the original (custom = set with B/S EDIT) |
| B/S EDIT | | B3/S23 | rule editor: the birth (B0-B8) and survival (S0-S8) bits as boxes; turn = select, click = set/clear, hold or double click = back |
| LENGTH | OFF, 1-64 | 16 | steps until the board goes back to the seed |
| DENSITY | 0-100 % | 25 % | chance of a live cell for RANDOM |
| RANDOM | | | new random seed, the board starts from it |
| RESET | | | back to the seed (as RST) |
| KEEP | | | the board as it is becomes the seed |
| UNDO | | | the seed before the last RANDOM, KEEP or clear (again = the newer one) |
| OUT1-OUT6 | NEW / LIVE with TRIG / GATE / FLIP; OUT6 also EOC | NEW TRIG, OUT6 EOC | count mode and output mode, see below |
| ON RST | SEED / RANDOM | SEED | RST (and RESET) starts from the seed or from a random board (the seed stays) |
| ON EOC | SEED / RANDOM | SEED | the end of cycle goes back to the seed or to a random board |
| TEMPO | 30-600 BPM | 120 | internal clock, 4 steps per beat |
| CLK DIV | /1, /2, /4, /8 | /1 | external clock edges per step |
| TEST | | | output test: the outputs light one after the other; turn = choose one, click = back |
| EXIT | | | back to the board |

In the edit view and the menu, 20 s without input go back to the board view.

## Inputs and outputs

- **CLK:** one step per rising edge (or per 2, 4 or 8 edges with CLK DIV). When no clock edge
  has come for 2 s, the internal clock takes over.
- **RST:** back to the seed (or a random board with ON RST = RANDOM); GATE and FLIP outputs go
  low, the internal clock restarts. A clock edge up to 5 ms after the reset counts as the same
  downbeat, so reset and clock together give the seed and the next clock the first generation.
- **Outputs:**

| Output | |
|---|---|
| OUT1-OUT5 | the marked cells of trigger set 1-5 |
| OUT6 | the marked cells of trigger set 6, or EOC (first start): a trigger on the step that reaches LENGTH |

Count mode: **NEW** = an output fires when one of its marked cells is born in the step's
generation, **LIVE** = when one of them is alive. Output mode: **TRIG** = a 10 ms trigger,
**GATE** = high for the whole step, **FLIP** = changes between high and low (flip-flop). On the
step that reaches LENGTH the outputs fire for that generation, then the board is the seed again
(the seed itself fires nothing). A trigger that fires again while it is still high stays high.
The channel LEDs follow the outputs. The CLK LED mirrors the CLK input; with the internal clock it
lights on every beat (every 4 steps).

Changed from the original: 6 outputs instead of 8 trigger sets and EOC; the original's
"percentage" output (a voltage from the share of live marked cells) needs an analog output, so
GATE and FLIP (from Modulove's Fungimata) are there instead.

## Settings

The settings, the seed and the markers are saved 3 s after the last change (as soon as no trigger
is high, at the latest 2 s later) and come back at power-up. RANDOM, KEEP, UNDO and clearing a
layer are saved right away. The running board itself is not saved: after power-up it starts from
the seed.

Edited cells wait in a list of 8 until they are saved; a 9th edit saves the list first. On
LGT8F328P boards every save pauses the whole module for about 46 ms (the LGT8F's EEPROM is in
flash), so while you mark many cells there is such a pause every 8 cells. On an Arduino Nano
nothing pauses (the display stands still for a moment after RANDOM, KEEP or a clear while the
seed is written).

## Module setup

Hold the encoder button while switching the module on: a setup screen opens before aColony starts.

1. ENCODER: turn the knob clockwise. The screen finds out which encoder is fitted (encoders of
   different batches turn the other way round) and shows NORMAL or REVERSED. Click.
2. PANEL: turn to switch between NORMAL and UPSIDE DOWN. Upside down is for a module built for
   the turned panel: the display is turned, CLK and RST swap, and OUT1-3 swap with OUT4-6 (with
   their LEDs). Click.
3. SAVE: click to save and start aColony. Switching off before that keeps the old setup.

The setup is one byte in the EEPROM (address 1000) that every firmware with the setup screen
reads, so the module keeps it when another firmware is flashed.

## Beta

This is beta b2 for testers. Beta b2 has the module setup (above) instead of the ENC DIR menu
item: set the encoder direction there once. A direction saved by beta b1 is ignored. To try in
particular: clocks from slow to very fast with the
display in each view, RST together with the clock, editing the seed and the markers on an
LGT8F328P board (the pauses mentioned above), and whether the controls feel right.

## Flashing

The easiest way is the [A-RYTH-MATIK firmware uploader](https://dl.modulove.io/arythmatik/) in
Chrome. The same file runs on an Arduino Nano and on LGT8F328P Nano boards; on an LGT8F328P
board leave "Use new bootloader" unchecked. Each release also has a `reversed` file for modules
whose encoder turns the wrong way round (or use the module setup).

Building it yourself (Arduino IDE or arduino-cli):

- Board "Arduino Nano"; for LGT8F328P boards choose the processor "ATmega328P (Old Bootloader)".
- libModulove is a git submodule in `src/libmodulove`: clone the repository with
  `git clone --recursive` (or run `git submodule update --init`).
- Libraries: FastGPIO (Pololu), EncoderButton, Adafruit GFX Library, Adafruit SSD1306.
- Options: `ENCODER_REVERSED` and `ROTATE_PANEL` set the start values of the module setup until a
  setup is saved. Uncomment them at the top of the sketch or pass them as `-D` flags.
- The release builds pass `-DSSD1306_NO_SPLASH`: it leaves out the display library's unused
  splash logo (about 1.5 KB). Without it (for example in the Arduino IDE) the build still fits
  an Arduino Nano, but it is too big for LGT8F328P boards.
- Builds for LGT8F328P boards must stay below 29,696 bytes, see
  [AUTOMATED_BUILD.md](../../AUTOMATED_BUILD.md).

```
arduino-cli compile -b arduino:avr:nano --build-property "build.extra_flags=-DSSD1306_NO_SPLASH" --build-property upload.maximum_size=29696 ARYTHMATIK_aColony
```

## License

This folder is licensed under the GNU General Public License v3.0 or later (see
[LICENSE](LICENSE)), because it is a port of GPL-3.0-or-later code: Automata from
OuroborosModules, Copyright (C) 2024-2025 Chronos "phantombeta" Ouroboros. The rest of this
repository is MIT licensed. The panel artwork of the original is not used; the display is drawn
from simple shapes.

## Credits

Automata: [OuroborosModules](https://github.com/Doom2fan/OuroborosModules) for VCV Rack by Chronos
"phantombeta" Ouroboros. A-RYTH-MATIK port by Modulove; control ideas from Modulove's earlier
Fungimata. Uses [libModulove](https://github.com/awonak/libModulove) by Adam Wonak.
