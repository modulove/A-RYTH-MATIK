# Diptych

_Diptych was called DualGrids in beta b1._

Two drum maps side by side, in the spirit of Mutable Instruments Grids: each half of the display
is a map of drum patterns, a cursor on it picks the pattern, and each map plays bass drum, snare
and hi-hat on three outputs. The two grids can share the clock or run as two independent sides.

![Diptych on the A-RYTH-MATIK display](img/Diptych_OLED.gif)

## What it does

- Two grids: G1 on the left half of the display plays OUT1-3, G2 on the right half OUT4-6.
- Each map has 16 x 8 cells. The four corners hold 32-step EDM patterns: top left House, top
  right Techno, bottom left D&B / Breaks, bottom right Trap / Half-time. Every other cell blends
  the four by its distance to the corners (bilinear): the closer a corner, the more of its
  pattern you hear. A corner cell plays its corner's pattern unchanged.
- FILL (per grid, 0-7) sets how much of the blend a hit needs. A voice hits on a step when the
  corners that have it there carry at least (8 - FILL) / 8 of the cell's weight: FILL 0 plays
  only what all corners around the cell agree on, FILL 7 a hit from any corner with an eighth of
  the weight. The first start uses FILL 4.
- Probability (per grid and voice, 0-7): a hit the map decided plays with a chance of n / 8;
  7 = always (first start), 0 = never.
- Each grid has its own clock divider (/1-/8). Both grids run 16 or 32 steps.
- Clock: **linked** (both grids from CLK, RST resets or does one of the other RST functions) or
  **dual** (G1 from CLK, G2 from RST, two independent sides). The first start uses linked: it
  works with a single clock cable and is how the concept version worked.
- Moving a cursor changes the pattern from the next step on, without a restart.

### The display

- Both maps as dots. The active grid (the one the encoder moves) has a filled cursor, the other
  one a hollow cursor. With the cursor anchor on, both cursors are dotted.
- The line between the maps is solid with the linked clock and dashed with the dual clock.
- Above the maps, next to that line, each grid has a clock lamp: a short line while its clock
  input gets a clock (an edge within the last 2 s), a small block for a moment on every edge.
- While a cursor moves, a pattern strip of its cell shows for 1.5 s across the screen (at the
  bottom, or at the top when the cursor is in the lower half): BD, SD and HH for every step; a
  thin mark = probability below 7, no mark = probability 0. The line under it marks the step
  that played last.

At power-up it shows "Diptych - beta b3" (1.5 s). The clock, RST and the outputs already run
during this screen. Turning or pressing the encoder ends it early (and does what it always does).

## Controls

On the maps:

| Action | Function |
|---|---|
| Turn | active cursor down (right) / up (left); turn fast for 2 or 4 cells per detent |
| Press + turn | active cursor right / left |
| Click | the other grid becomes active (its cursor pings) |
| Double click | cursor anchor on / off: both cursors move together and wrap around at the edges, so their offset stays ("ANCHOR ON / OFF") |
| Triple click | probability box |
| Hold 0.75 s | menu. After 0.3 s a box shows what press + turn does, the gestures and a bar that fills up to the menu |

In the menu and in the probability box:

| Action | Function |
|---|---|
| Turn | move the highlight |
| Click | edit the highlighted value: a value box with a bar opens; turn = change, press + turn = jump to the lowest / highest value, click = done |
| Press + turn | change the highlighted value at once (in the menu the value box shows for a moment) |
| Hold 0.75 s | back (from the probability box opened from the menu: back to the menu). After 0.3 s a box shows what press + turn does and a bar that fills up to "back" |
| 10 s untouched | back to the maps |

The top line of the menu always says what turning and clicking do on the highlighted item. The
probability box shows the highlighted value framed, or filled while it is edited (its title then
reads e.g. "G2 SD 5/8").

Menu items:

| Item | Values | What it does |
|---|---|---|
| Clock | linked, dual | where the grids get their clock (see Inputs and outputs) |
| G1 div | /1-/8 | G1 clock divider |
| G1 fill | 0-7 | G1 FILL |
| G2 div | /1-/8 | G2 clock divider |
| G2 fill | 0-7 | G2 FILL |
| Length | 16, 32 | steps of both grids |
| RST | reset, clk-G2, rnd-G1, rnd-G2, rnd-12 | what the RST input does with the linked clock (with the dual clock it reads "G2 clk" and can't be changed) |
| Out | trig, gate, flip | output mode (see below); a change sets all outputs low |
| Anchor | off, on | cursor anchor (as the double click) |
| Probability | | opens the probability box (as the triple click) |
| Reset steps | | both grids back to step 1: click, then click again to confirm ("STEPS RESET"); turning cancels |

Choices go round when turned; numbers stop at their ends. The encoder direction and an
upside-down panel are not menu items: they are set in the module setup (below).

## Inputs and outputs

| | Linked clock | Dual clock |
|---|---|---|
| CLK | clock of both grids (G2: not in RST mode clk-G2) | clock of G1 |
| RST | menu item RST: reset, clk-G2 (clock of G2), rnd-G1, rnd-G2, rnd-12 | clock of G2 |
| Reset | RST in mode reset, or menu Reset steps | menu Reset steps |
| OUT1, OUT2, OUT3 | G1 BD, SD, HH | G1 BD, SD, HH |
| OUT4, OUT5, OUT6 | G2 BD, SD, HH | G2 BD, SD, HH |

- **Clock inputs:** one step per rising edge, through each grid's divider. A divided grid plays
  on the first edge after a reset, then on every 2nd to 8th edge. With the dual clock the two
  sides are independent: each has its own edges, divider, steps, clock period and trigger ends,
  so they run at any tempo without delaying each other. Edges on both inputs at the same moment
  switch the outputs of both grids together.
- **RST with the linked clock:**
  - **reset:** both grids back to step 1; the next clock plays step 1. A reset up to 5 ms after
    a clock edge (and less than half a clock period after it) counts for that edge: both grids
    play step 1 at once and the next clock plays step 2. So reset and clock patched together
    start on step 1, whichever edge comes first. (The triggers that edge already sent stay; in
    flip mode its toggles are taken back.)
  - **clk-G2:** RST is G2's clock, G1 runs from CLK.
  - **rnd-G1, rnd-G2, rnd-12:** each rising edge moves the cursor of G1, G2 or both to a random
    cell; the next clock plays it. G2 keeps running from CLK.

Output modes (menu item Out):

- **trig:** 10 ms triggers. A hit while the trigger is still high keeps it high for another
  10 ms.
- **gate:** gates of 80 % (BD), 50 % (SD) and 30 % (HH) of the clock period of the input that
  clocks the grid (smoothed over the last edges), 5 % longer on odd-numbered steps (1, 3, 5, ...)
  and 5 % shorter on the others, 3-800 ms. Before a clock has been measured, the period counts as
  100 ms.
- **flip:** every hit toggles its output (high until the next hit).

All outputs of a clock edge switch together, right on the edge; the display and the menu don't
delay them. The channel LEDs follow the outputs. The CLK LED mirrors the CLK input.

## Settings

Clock mode, cursors, cursor anchor, probabilities and all menu items are saved 3 s after the
last change (as soon as no trigger or gate is high, at the latest 2 s later) and come back at
power-up. Cursor moves from RST (rnd modes) are saved with the next change. The step position is
not saved.

### Module setup

Hold the encoder button while switching the module on: a setup screen opens before Diptych starts.

1. ENCODER: turn the knob clockwise. The screen finds out which encoder is fitted (encoders of
   different batches turn the other way round) and shows NORMAL or REVERSED. Click.
2. PANEL: turn to switch between NORMAL and UPSIDE DOWN. Upside down is for a module built for
   the turned panel: the display is turned, CLK and RST swap, and OUT1-3 swap with OUT4-6 (with
   their LEDs). Click.
3. SAVE: click to save and start Diptych. Switching off before that keeps the old setup.

The setup is one byte in the EEPROM (address 1000) that every firmware with the setup screen
reads, so the module keeps it when another firmware is flashed.

## Beta

Beta b3: the dual clock runs G1 from CLK and G2 from RST, so each grid follows the jack
above its outputs, as with the RST mode clk-G2 (before: G1 from RST, G2 from CLK).

Beta b2: module setup: hold the button while switching on; the reversed file is no longer needed.
The menu items OLED and Encoder are gone (the module setup does both for every firmware); the
settings saved by b1 are kept, only their old OLED and Encoder values are ignored.

Beta b1: the concept firmware brought to the timing and robustness of the released
firmware. Differences from the concept version:

- Triggers and gates start in the clock interrupt and are ended by a timer (before: ended by the
  main loop, so display updates could make them longer). Triggers are 10 ms (before 2 ms plus the
  loop's delay).
- New: the dual clock, the clock lamps, the pattern strip, the value boxes, the hold box, the
  menu items Clock, Anchor, Probability and Reset steps (Reset steps asks first). In the menu and
  the probability box, turning now moves the highlight and a click edits (before: click = next
  item, turn = change).
- With RST in a rnd mode, G2 keeps running from CLK (before it stopped).
- A divided grid plays on the first clock after a reset (before on the 2nd-8th).
- The 5 ms window for a reset just after the clock is new.
- In clk-G2 mode, G2's gates follow the RST period (before the CLK period).
- An upside-down panel also swaps the outputs (before only the display and CLK/RST, until a restart).
- The encoder turns the way the other A-RYTH-MATIK firmware do (before the other way round).
- The cursor of the inactive grid is hollow (before it looked filled).
- New settings format: settings saved by the concept version are not taken over.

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
arduino-cli compile -b arduino:avr:nano --build-property "build.extra_flags=-DSSD1306_NO_SPLASH" --build-property upload.maximum_size=29696 ARYTHMATIK_Diptych
```

## Credits

Modulove; the maps follow the idea of Mutable Instruments Grids. Uses
[libModulove](https://github.com/awonak/libModulove) by Adam Wonak.
