# BeatSeq

BeatSeq is a drum sequencer with accents for the A-RYTH-MATIK: three voices (bass drum, snare,
hi-hat) with 16 steps each, 8 patterns and a chain to play them one after another. Every step is
off, a hit or an accent. An accented step fires the voice and its accent output together.

"BeatSeq" is a working name. This is beta b1.

## What it does

- **3 voices x 16 steps.** Each step of each voice is off, hit or accent.
- **8 patterns.** Each pattern has its own length, 1-16 steps.
- **Pattern switch at the end of the pattern.** If you pick another pattern while playing, the
  playing pattern finishes first. The header shows both ("P2>3": playing 2, 3 is next).
- **Chain.** A list of up to 16 pattern numbers, played one after another, on or off. An empty
  slot ends the list. While the chain is on, the display follows the playing pattern.
- **Clock.** One step per CLK pulse, or the internal clock (30-300 BPM, 4 steps per beat). AUTO
  switches by itself: a clock edge within the last 2 s means external clock, else internal.
- **Swing.** Every 2nd step is delayed, 50% (off) to 75%. It works with the internal clock and
  with an external one (the module measures the clock period and delays the step with a timer).
- **RST.** Back to step 1 and to the start of the chain.
- **Saving.** Patterns, lengths, chain and settings are saved in the EEPROM 3 s after the last edit.
- **First start.** Six example patterns and a chain (1, 1, 1, 5):

| Pattern | Example | Steps |
|---|---|---|
| 1 | basic 4/4 | 16 |
| 2 | breakbeat | 16 |
| 3 | half-time | 16 |
| 4 | four on the floor | 16 |
| 5 | fill | 16 |
| 6 | tresillo | 8 |
| 7, 8 | empty | 16 |

At power-up it shows "BeatSeq - beta b1" for 1.5 s. The clock, RST and the outputs already run
during this screen. Turning or pressing the encoder ends it early.

### The display

- Top line: the pattern ("P3"), the chain position when the chain is on ("C2/4"), the length
  ("L16") and the tempo in BPM (EXT with an external clock, STOP when the internal clock is off).
- The grid: three rows (BD, SD, HH), 16 steps each. A **dot** is an empty step, a **small square**
  is a hit, a **tall block** is an accent. Steps past the length of the pattern are drawn as
  outlines (they do not play).
- The **playing step** has a bar under the grid. Small ticks mark every 4th step (the beats).
- The **cursor** inverts its cell, and its row label is inverted too.
- Bottom line: what the cursor is on ("SD 5 accent"), or a short message ("saved").

## Controls

Edit view:

| Action | Function |
|---|---|
| Turn | move the cursor along the 16 steps of the row |
| Click | step: off, hit, accent, off. Quick double click = two cycles |
| Press + turn | next / previous voice row. One more row down opens the menu |
| Hold 0.7 s | menu |

Menu:

| Action | Function |
|---|---|
| Turn | move the highlight |
| Click | value items: edit (turn = change, click = done); actions: do it |
| Press + turn | change the highlighted value at once (a value box shows for a moment) |
| Hold 0.7 s | back (from the editor, a value box or a question: back to the list) |
| 10 s untouched | back to the edit view |

| Item | Values | What it does |
|---|---|---|
| Pattern | 1-8 | the pattern to show, edit and play next (switches at the end of the playing pattern). With the chain on it shows "chain" and the chain decides |
| Length | 1-16 | length of this pattern |
| Chain | off, on | play the chain. On with an empty chain plays the selected pattern. It starts at the end of the playing pattern |
| Edit chain | | opens the chain editor |
| Tempo | 30-300 BPM | internal clock, 4 steps per beat (16th notes) |
| Clock | AUTO, INT, EXT | AUTO: external clock when there is one, else internal. INT: CLK is ignored. EXT: only CLK plays steps |
| Swing | 50-75% | delay of every 2nd step. 50% = straight |
| Run | on, off | internal clock on / off (not saved, it is on at power-up). Switching on starts at step 1. An external clock plays either way |
| Copy to | cancel, 1-8 | copies this pattern (steps and length) to another one. Turn to the number, click. "cancel" does nothing |
| Clear | no, pattern, reset all | empties this pattern (the length stays), or "reset all" puts everything back to the first-start state, with the example patterns |
| Save now | | saves at once |
| Exit | | back to the edit view |

Chain editor (menu, Edit chain): 16 slots in two rows. The slot with the cursor is framed, the
slot that plays is inverted, slots after the end of the chain are small.

| Action | Function |
|---|---|
| Turn | move the cursor |
| Click | pattern number of the slot: - (end), 1, 2 ... 8, then - again |
| Press + turn | the same, forward or back |
| Hold 0.7 s | back to the menu |

The chain ends at the first empty slot ("-"). The slots behind it are kept but do not play.

## Inputs and outputs

| | |
|---|---|
| CLK | clock: one step per pulse. No clock edge for 2 s: the internal clock takes over from the current step (AUTO) |
| RST | back to step 1 and to the start of the chain |
| OUT1 | BD |
| OUT2 | SD |
| OUT3 | HH |
| OUT4 | BD accent |
| OUT5 | SD accent |
| OUT6 | HH accent |

- **Accents:** the A-RYTH-MATIK has gate outputs only, so there is no velocity. An accented step
  fires its voice output and its accent output at the same time. An accent output never fires
  alone.
- **CLK:** a pulse is a step. With a 16th note clock the sequencer plays 16th notes, a pattern
  of 16 steps is one bar of 4/4.
- **RST:** with an external clock the next clock plays step 1. A reset up to 5 ms after a clock
  edge (and less than half a clock period after it) counts for that edge: step 1 plays at once and
  the next clock plays step 2. So reset and clock patched together start on step 1, whichever
  edge comes first. With the internal clock, step 1 plays at once and the clock period starts
  over.
- **Outputs:** triggers of 10 ms, but at most half the time between two steps, so a voice that
  plays on consecutive steps still gets two triggers. A hit while the trigger is still high keeps
  it high for its full length again.

All outputs of a step switch together, right on the clock edge: the step is played in the clock
interrupt (or in the internal clock's timer interrupt). The display and the menu don't delay
them. The channel LEDs follow the outputs (each stays on at least 25 ms, so short triggers are
visible). The CLK LED mirrors the CLK input; with the internal clock it lights on every beat.

Swing with an external clock plays every 2nd step a little after its clock edge, up to half a
step at 75%. The module needs one clock period to measure first, so the very first step after the
clock starts is not swung.

## Settings

Patterns, pattern lengths, the chain, chain on/off, tempo, Clock, Swing and the selected pattern
are saved 3 s after the last edit and come back at power-up (130 bytes from EEPROM address 0;
address 1000 belongs to the module setup). "Save now" saves at once. The step position and Run
are not saved.

On an LGT8F328P an EEPROM write stops the chip for about 46 ms (a write can take about twice that
if it crosses a flash page). So there the save waits until no output is high and, with an
external clock, until the next clock edge is at least 55 ms away. With a clock faster than that
it waits until the clock stops, or until you use "Save now". With the internal clock the save
delays the clock once by those 46 ms or so, which you may hear as one late step. On an Arduino
Nano (ATmega328P) there is no pause.

### Module setup

Hold the encoder button while switching the module on. A setup screen opens before the firmware
starts: encoder direction (turn the knob clockwise and it finds out which encoder is fitted) and
panel orientation (normal or upside down: display turned by 180 degrees, CLK and RST swapped,
OUT1-3 swapped with OUT4-6). The setup is saved in the EEPROM (address 1000) and is used by every
A-RYTH-MATIK firmware. See ModuleSetup.h.

## Beta

This is beta b1. Left out for now: velocity (the module has gate outputs only), gate mode and
other trigger lengths, a live pattern select without the menu, tap tempo, and a song position
that survives a power cycle.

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
  setup is saved.
- The release builds pass `-DSSD1306_NO_SPLASH`: it leaves out the display library's unused
  splash logo (about 1.2 KB).
- Builds for LGT8F328P boards must stay below 29,696 bytes, see
  [AUTOMATED_BUILD.md](../../AUTOMATED_BUILD.md).

```
arduino-cli compile -b arduino:avr:nano --build-property "build.extra_flags=-DSSD1306_NO_SPLASH" --build-property upload.maximum_size=29696 ARYTHMATIK_BeatSeq
```

## Credits

Inspired by the Beat module of
[SignalFunctionSet](https://library.vcvrack.com/SignalFunctionSet/Beat) for VCV Rack: a drum
sequencer with patterns and accents per step. BeatSeq uses no code from it. Written for the
A-RYTH-MATIK by Modulove. Uses [libModulove](https://github.com/awonak/libModulove) by Adam
Wonak.
