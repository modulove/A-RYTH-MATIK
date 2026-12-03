# Quantum Sequencer

A 6-channel, 32-step sequencer with physics-flavored chaos on top of a stable clock-divider layer:
steps can tunnel backward, patterns mutate on reset, and a reset can load "temporal mass" that
slows the clock down and lets it speed up again.

![QuantumSequencer on the A-RYTH-MATIK display](img/QuantumSequencer_OLED.gif)

## What it does

- Six channels with a 32-step pattern each (steps 0-31). Every clock pulse moves one step and
  plays it on all six outputs.
- Each channel is **LOCK** or **FREE**. LOCK channels follow a step counter that always moves one
  step forward, and their patterns never mutate: use them as the clock anchor (dividers). FREE
  channels follow a second step counter with the full quantum behaviour:
  - **Quantum Tunneling** (0-100 %): the chance per step to jump 1-3 steps back instead of one
    step forward.
  - **Mutation** (0-100 %): on a reset in COLLAPSE mode, every step of every FREE channel flips
    (on to off, off to on) with this chance.
- **Time Dilation** (reset in DILATE mode): the clock is divided by 8 for the next step, then by
  7, 6, ... down to 1 (8 steps over 36 clock pulses), then it runs normally again. It slows all
  channels.
- Output mode per channel: **TRIG** (a 20 ms trigger on every active step), **GATE** (high for
  the whole step; active steps in a row give one long gate) or **FLIP** (a flip-flop that toggles
  on every active step).
- Presets per channel: **/2 /4 /8 /16 /32** (every 2nd ... 32nd step, starting on step 0),
  **E3/8** (Euclidean: 3 hits spread over 8 steps, `x.x..x..`, four times), **RAND** (each step
  on with 50 % chance) and **-** (keeps the pattern as it is). A preset is loaded into the channel
  as soon as it is selected.

Default patch (first start):

| Channel | Preset | Lock | Mode | |
|---|---|---|---|---|
| CH1 | /4 | LOCK | TRIG | kick on quarters |
| CH2 | /2 | LOCK | TRIG | hat on 8ths |
| CH3 | /16 | LOCK | TRIG | bar pulse / chord change |
| CH4 | RAND | FREE | GATE | |
| CH5 | RAND | FREE | FLIP | |
| CH6 | RAND | FREE | FLIP | |

Tunnel 15 %, Mutate 20 %, RST mode COLLAPSE.

At power-up it shows "Quantum Sequencer - beta b2" for 1.5 s. The clock and the outputs already
run during this screen; an encoder action ends it early.

## Display

- **Performance view:** the header `T:` (tunneling %), `M:` (mutation %) and `S:` (the step of the
  FREE channels). Below it a sine wave that moves faster with more tunneling, gets noisier with more
  mutation and is stretched while temporal mass is loaded. At the bottom the six patterns, one row
  per channel (CH1 at the top); a dot at the right edge marks the LOCK channels, and a frame in
  each row marks the step that channel plays (LOCK channels the LOCK step, FREE channels the FREE
  step). The quantum events show up as they happen:
  - a tunneling jump: `TUNNEL -2` (the jump), an arrow above the grid from the old step back to the
    new one, and the wave glitches (0.3 s);
  - a collapse: `COLLAPSE`, the FREE rows flash and the wave goes flat and grows back (0.4 s);
  - while temporal mass is loaded: `DILATE /7` (the clock divider right now).
- **Menu:** seven pages of three parameters each, the page as a header bar with seven dots for the
  pages: `GLOBAL` (Tunnel, Mutate, RST) and `CH 1` ... `CH 6` (Mode, Lock, Preset). The highlighted
  row is inverted and glides to the next row; a new page slides in from the side. The line below
  the rows says what turning and clicking do. At the bottom: on the GLOBAL page the wave (it shows
  what Tunnel and Mutate do), on a channel page that channel's pattern as bars with the step it
  plays.
- **Edit box** (opens from its row): the page and the parameter, the value large between two
  arrows, and a bar below it: filled to the value for Tunnel and Mutate, one segment per choice
  (the current one filled) for the others.
- **Message box** (1.3 s) after a double click, an undo or a preset edit, with what holding does
  next (for example `COLLAPSE - hold: undo`).

## Controls

One model everywhere: turn moves or changes what is highlighted, click opens and closes the edit
box, press + turn is the bigger step, double click and hold are quick actions.

| Action | Performance view | Menu | Edit box |
|---|---|---|---|
| Turn | opens the menu | moves the highlight through all 21 parameters (on to the next page after the third row) | changes the value: Tunnel / Mutate 5 % per detent, 10 or 15 % when turned fast; the others the next / previous choice |
| Press + turn | opens the menu | previous / next page (same row) | Tunnel / Mutate in 25 % steps |
| Click | opens the menu | opens the edit box | done, back to the menu |
| Double click | the RST action now: COLLAPSE or DILATE, as set by RST | same | same |
| Hold 0.8 s | undo the last change of the patterns by hand; hold again = redo | same | same |
| No action for 5 s | | back to the performance view | ends the edit, back to the performance view |

Holding the button for 0.3 s without turning shows a box with what press + turn, hold and double
click do right now, and a bar that fills until the hold acts.

| Page | Row 1 | Row 2 | Row 3 |
|---|---|---|---|
| GLOBAL | Tunnel: 0-100 % | Mutate: 0-100 % | RST: COLLAPSE / DILATE |
| CH 1 ... CH 6 | Mode: TRIG / GATE / FLIP | Lock: LOCK / FREE | Preset: -, /2, /4, /8, /16, /32, E3/8, RAND |

- Undo covers a COLLAPSE by double click and the presets loaded in one edit of a Preset (all of
  them as one step). It restores the six patterns; the step position stays. RST pulses at the
  jack can't be undone.
- Turning through the presets loads each one on the way; RAND makes a new random pattern every
  time it is passed. Turn on to "-" to keep a pattern you like.
- RST and Lock toggle with every detent, Mode and Preset wrap around.
- Changing a channel's mode sets its output low; the next step plays the new mode.
- A single click acts 0.25 s after the release (the module waits that long for a second click).

## Inputs and outputs

- **CLK:** one step per rising edge (while temporal mass is loaded: one step per 8, 7, ... 1
  edges). There is no internal clock: without a clock nothing moves.
- **RST:**
  - COLLAPSE: both step counters go to step 0, the FREE channels mutate and step 0 plays at once.
    A clock edge up to 5 ms after the reset counts as the same step, so reset and clock together
    give step 0 and the next clock step 1.
  - DILATE: loads the temporal mass (the clock is divided by 8, 7, ... 1, see above); the step
    position doesn't change. A reset during a dilation starts it again from 8.
- **Outputs:** OUT1-OUT6 play CH1-CH6 in their mode (TRIG / GATE / FLIP). The channel LEDs follow
  the outputs; the CLK LED mirrors the CLK input.

At power-up both step counters stand on step 0 without playing it, so the first clock plays
step 1; patch a reset (COLLAPSE) to start the patterns on step 0. A COLLAPSE reset that comes
within a few milliseconds of the previous one resets without mutating.

## Settings

Tunnel, Mutate, RST mode and the mode, lock and preset of every channel are saved 3 s after the
last change (an undo or redo counts as a change), together with the six patterns as they are at
that moment, and come back at power-up. Mutations by RST or double click alone don't trigger a
save. At the first start (or after another firmware) the default patch is loaded, with new random
patterns for the RAND channels.

### Module setup

Hold the encoder button while switching the module on: a setup screen opens before Quantum
Sequencer starts.

1. ENCODER: turn the knob clockwise. The screen finds out which encoder is fitted (encoders of
   different batches turn the other way round) and shows NORMAL or REVERSED. Click.
2. PANEL: turn to switch between NORMAL and UPSIDE DOWN. Upside down is for a module built for
   the turned panel: the display is turned, CLK and RST swap, and OUT1-3 swap with OUT4-6 (with
   their LEDs). Click.
3. SAVE: click to save and start Quantum Sequencer. Switching off before that keeps the old setup.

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
  start values for a module without a saved setup; uncomment them at the top of the sketch or
  pass them as `-D` flags. A saved module setup wins over both.
- The release builds pass `-DSSD1306_NO_SPLASH`: it leaves out the display library's unused
  splash logo (about 1.2 KB). Without it (for example in the Arduino IDE) the build still works,
  it is just bigger.
- Builds for LGT8F328P boards must stay below 29,696 bytes, see
  [AUTOMATED_BUILD.md](../../AUTOMATED_BUILD.md).

```
arduino-cli compile -b arduino:avr:nano --build-property "build.extra_flags=-DSSD1306_NO_SPLASH" --build-property upload.maximum_size=29696 ARYTHMATIK_QuantumSequencer
```

## Beta

Beta b2: module setup: hold the button while switching on; the reversed file is no longer needed.

Beta b1: the concept firmware brought to the standard of the released A-RYTH-MATIK
firmware, with its musical behaviour, parameters and performance view kept. What is different:

- The outputs switch in the clock and reset interrupts and the 20 ms triggers are ended by a
  timer, so display updates and the menu never delay steps or stretch triggers.
- Reset and clock together give step 0 (the 5 ms window above).
- The menu: the 21 parameters on seven pages instead of one list with a parameter number, the
  edit box, the hold hint, double click for the RST action, hold for undo / redo, 5 s back to the
  performance view (the concept: 3 s). Click still opens and closes the editing of a parameter,
  turning still moves through the parameters or changes the value.
- The performance view marks the step of every channel (the concept: one playhead over the top
  three rows for LOCK, one over the bottom three for FREE) and shows tunneling, collapse and
  dilation as they happen.
- Settings and patterns are saved (new).
- Patterns are stored as bits, texts in flash and the wave is drawn without floating point: much
  less memory in use.
- One file for Nano and LGT8F328P boards, the display bus guard of the other firmware, builds for
  the reversed encoder and the upside-down panel. The encoder turns the same way as in the other
  A-RYTH-MATIK firmware.

Feedback is welcome, especially on the timing at fast clocks and with frequent resets, on
DILATE, on the menu (is anything hard to find or too slow?) and on whether the settings come back
as expected after power-up.

## Credits

Modulove. Uses [libModulove](https://github.com/awonak/libModulove) by Adam Wonak.
