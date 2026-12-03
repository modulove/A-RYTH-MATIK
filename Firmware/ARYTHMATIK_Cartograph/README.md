# Cartograph

Cartograph brings the drum mode of Mutable Instruments Grids to the A-RYTH-MATIK: a map of drum patterns, X and Y
pick a spot on it, and the module plays bass drum, snare and hi-hat with their accents. A port of
Émilie Gillet's original pattern generator (same drum map data, same pattern logic).

![Cartograph on the A-RYTH-MATIK display](img/Cartograph_OLED.gif)

## What it does

- The map holds 25 drum patterns (5 x 5 nodes) of 32 steps, each with a level 0-255 per step for
  BD, SD and HH. X and Y (0-255) choose a spot; its pattern is mixed from the four nodes around
  it (as in Grids).
- **FILL** (one per part, 0-255) sets the level a step needs to play: more fill, more hits.
- **CHAOS** (0-255) adds a random amount (up to CHAOS / 4) to the levels of each part, drawn anew
  on every step 1, so each bar of the pattern can come out a little denser.
- A hit with a level above 192 is accented: its accent output fires together with it.
- 32 steps make one bar: 8 steps per beat (32nd notes). At 4 ppqn every second step plays (16th
  notes), as in Grids.
- **Swing** (menu): as in Grids, CHAOS then sets the swing amount instead of the randomness. Swing
  works with the internal clock only: steps 1-2 of each 4 get longer, steps 3-4 shorter, up to
  66 : 34.
- Changes of X, Y, fills and chaos count from the next step on.

### The display

- Left: the map. The 25 nodes are dots; the four nodes the pattern is mixed from are squares,
  bigger the more they count. The X/Y cursor has dotted guide lines. When a part fires, a ripple
  spreads from the cursor (BD solid, SD dotted, HH fine dots); an accent spreads faster and
  wider, as a double ring.
- Right: the clock (INT or EXT and the tempo; with an external clock its measured tempo) and the
  step that played (1-32), three FILL bars with a lamp that flashes when the part fires (bigger
  for an accent), and the CHAOS bar (grainy; solid and labelled SW with swing on).
- Bottom: the pattern as it plays now (with the current X/Y, fills and this bar's chaos), one row
  each for BD, SD and HH: a line = hit, a block = accented hit. At 4 ppqn only the 16 steps that
  play are shown. The inverted column is the step that played last, the dots below mark the
  beats.
- The focused parameter is shown inverted (the map: a solid frame instead of a dotted one).

At power-up it shows "Cartograph - beta b2" and the credit to Mutable Instruments Grids by Émilie
Gillet (1.5 s). The clock, RST and the outputs already run during this screen. Turning or
pressing the encoder ends it early (and does what it always does).

## Controls

| Action | Function |
|---|---|
| Turn | change the focused parameter: X (map focused), BD / SD / HH FILL or CHAOS. Turn fast for steps of 2, 4 or 8 |
| Press + turn | map focused: Y; a FILL focused: all three fills together; CHAOS focused: tempo of the internal clock |
| Click | next parameter: X/Y, BD FILL, SD FILL, HH FILL, CHAOS (the value box shows it for a moment) |
| Double click | back to step 1 (as RST). Within 5 s after dice or Init: undo instead |
| Triple click | dice: X and Y jump to a random spot ("dice - 2x: undo") |
| Hold 0.7 s | menu. After 0.3 s a box shows what press + turn does, the clicks and a bar that fills up to the menu |

While a value changes, a value box with the number and a bar shows next to the map.

In the menu:

| Action | Function |
|---|---|
| Turn | move the highlight |
| Click | value items: edit (a value box opens; turn = change, click = done); actions: do it |
| Press + turn | change the highlighted value at once (the value box shows for a moment) |
| Hold 0.7 s | back (from a value box or the Init question: back to the list) |
| 10 s untouched | back to the performance view |

| Item | Values | What it does |
|---|---|---|
| Tempo | 30-300 BPM | internal clock (8 steps per beat) |
| Clock in | 4, 8, 24 ppqn | resolution of the CLK input (and of the internal clock); a change starts the pattern from step 1, as in Grids |
| Swing | off, on | Grids' swing (see above) |
| Trigger | 1, 5, 10, 20 ms, gate | output length; gate = Grids' gate mode: high until the clock's falling edge |
| Reset step | | back to step 1 |
| Save now | | saves at once |
| Init all | | all settings back to the first-start values (the module setup stays): asks first (turn to "yes", click); a double click within 5 s undoes it |
| Exit | | back to the performance view |

## Inputs and outputs

| | |
|---|---|
| CLK | clock: 4 ppqn (first start), 8 or 24 ppqn (menu Clock in). No clock edge for 2 s: the internal clock takes over from the current step |
| RST | back to step 1 |
| OUT1 | BD |
| OUT2 | SD |
| OUT3 | HH |
| OUT4 | BD accent |
| OUT5 | SD accent |
| OUT6 | HH accent |

- **CLK:** at 4 ppqn a pulse is a 16th note and plays every second of the 32 steps; at 8 ppqn a
  pulse is a step; at 24 ppqn every third pulse is a step. The display shows the incoming tempo
  in BPM for the chosen resolution.
- **RST:** with an external clock the next clock plays step 1 (as in Grids). A reset up to 5 ms
  after a clock edge (and less than half a clock period after it) counts for that edge: step 1
  plays at once and the next clock plays the step after it. So reset and clock patched together
  start on step 1, whichever edge comes first. With the internal clock, step 1 plays at once and
  the clock period starts over.
- **Outputs:** triggers of 1, 5, 10 (first start) or 20 ms, but at most half the time between two
  steps, so a part that plays on consecutive steps still gets two triggers. A hit while the
  trigger is still high keeps it high for its full length again. In gate mode each output is high
  from the clock edge to the clock's falling edge (internal clock: half a pulse).
- An accent output fires together with its part's trigger when that hit is accented.

All outputs of a step switch together, right on the clock edge: the step is computed in the clock
interrupt, the outputs follow about 50 us after the edge. The display and the menu don't delay
them. The channel LEDs follow the outputs (each one stays on at least 25 ms, so short triggers
are visible). The CLK LED mirrors the CLK input; with the internal clock it lights on every beat.

## Settings

X, Y, fills, chaos and all menu items are saved 3 s after the last change and come back at
power-up. The encoder direction and the panel orientation are not here: they are in the module
setup (below). On an LGT8F328P an EEPROM write stops the chip for about 46 ms, so there the save waits
until no output is high and, with an external clock, until the next clock edge is at least 55 ms
away (with a clock faster than that, e.g. 24 ppqn, it waits until the clock stops). With the
internal clock that save delays the clock once by those 46 ms. "Save now" saves at once. The step
position is not saved.

## Module setup

Hold the encoder button while switching the module on: a setup screen opens before Cartograph starts.

1. ENCODER: turn the knob clockwise. The screen finds out which encoder is fitted (encoders of
   different batches turn the other way round) and shows NORMAL or REVERSED. Click.
2. PANEL: turn to switch between NORMAL and UPSIDE DOWN. Upside down is for a module built for
   the turned panel: the display is turned, CLK and RST swap, and OUT1-3 swap with OUT4-6 (with
   their LEDs). Click.
3. SAVE: click to save and start Cartograph. Switching off before that keeps the old setup.

The setup is one byte in the EEPROM (address 1000) that every firmware with the setup screen
reads, so the module keeps it when another firmware is flashed.

## Beta

This is beta b2, a new firmware (there was no concept version). Beta b2 has the module setup
(see above) instead of the Encoder menu item: set the encoder direction there once. A direction
saved by beta b1 is ignored. Where it differs from Grids:

- Only the drum mode (no Euclidean mode), no MIDI, no tap tempo. X, Y, fills and chaos come from
  the encoder (Grids has knobs and CV inputs).
- OUT4-6 are always the accents (Grids' "clock output" option, with accent / clock / bar
  outputs, is not there).
- The external clock is detected (Grids: tempo knob fully left); internal tempo 30-300 BPM (Grids:
  40-239 BPM from the knob).
- Triggers are 10 ms at first start (Grids: 1 ms, available as "1 ms"), at most half a step, and
  there are 5 and 20 ms.
- RST with the internal clock plays step 1 at once and the next pulse step 2 (Grids plays step 1
  at the reset and again on the next pulse). The 5 ms window for a reset just after the clock is
  new.
- The internal clock is exact (Grids: 8 kHz phase steps, 0.2 % fast); with swing each pulse
  differs from Grids by less than 0.3 ms.
- Six LEDs follow the six outputs (Grids: three LEDs for BD, SD, HH).
- Clock resolution, swing and gate mode are menu items (Grids: knob gestures while holding the
  button).

## License

This firmware folder is licensed under the GNU General Public License v3.0 (or later), see
[LICENSE](LICENSE), because it contains code and data of Mutable Instruments Grids, which is
GPL-3.0: the drum map and the pattern generator in [GridsPattern.h](GridsPattern.h) (Copyright
2011-2012 Émilie Gillet, ported from the `grids/` folder of
[pichenettes/eurorack](https://github.com/pichenettes/eurorack), commit `f4cfa76`). The rest of
this repository stays under the MIT license (LICENSE in the repository root). The complete
source of this firmware is in this folder.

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
  splash logo (about 1.2 KB). This firmware needs it: without it the build (about 30.8 KB) is
  too big for the Nano and for LGT8F328P boards.
- Builds for LGT8F328P boards must stay below 29,696 bytes, see
  [AUTOMATED_BUILD.md](../../AUTOMATED_BUILD.md).

```
arduino-cli compile -b arduino:avr:nano --build-property "build.extra_flags=-DSSD1306_NO_SPLASH" --build-property upload.maximum_size=29696 ARYTHMATIK_Cartograph
```

## Credits

Based on [Mutable Instruments Grids](https://github.com/pichenettes/eurorack/tree/master/grids)
by Émilie Gillet (GPL-3.0): the drum map data and the pattern generator. Port for the A-RYTH-MATIK
by Modulove. Uses [libModulove](https://github.com/awonak/libModulove) by Adam Wonak.
