# Zeitmaschine

A master clock with six outputs. Each output has its own rate and a mask of eight steps. This is
beta b1.

## What it does

- One clock: the internal tempo (20-300 BPM) or a clock at the CLK input. The beat is a quarter
  note. Every output runs at a multiple or a division of it.
- Six outputs, each with:
  - a rate: x8 x6 x4 x3 x2 x1 /2 /3 /4 /5 /6 /7 /8 /12 /16 /32 of the beat;
  - a mask of 8 steps. One cycle of the output is 8 steps of its rate. The output fires on the
    steps whose bit is on (all on at first start);
  - a gate length: a short trigger (about 10 ms) or 10, 25, 50, 75 or 90 % of a step;
  - a mode: CLK (the clock, default), RST (a pulse when the clock starts or is reset), RUN (high
    while the clock runs).
- Swing, for all outputs: 50-75 %. It delays every second step of the rates x2 and faster.
  Slower rates are not swung.
- Start and stop from the encoder, or from the RST input. When the clock starts, all outputs
  start on step 1 of beat 1.
- Source (CLK IN): AUTO follows the CLK input while pulses come and uses the internal tempo
  otherwise; INT ignores CLK; EXT follows CLK only (no clock, no beats). The input resolution
  (PPQN) is 1, 2, 4, 8 or 24 pulses per beat (4 at first start). The tempo of an external clock is
  measured and shown.
- When an external clock arrives (AUTO or EXT), the clock starts again on beat 1 with its first
  pulse.
- The outputs are made in interrupts, not in the main loop. A slow display never delays them.

The display:

- Top left: the tempo, large. With an external clock it is the measured tempo ("---" until two
  pulses have come).
- Top right: the run state (triangle and RUN, or square and STOP; the text is inverted while a
  reset waits for the next beat), the beat number, the source (A-INT or A-EXT in AUTO: what it
  follows now; EXT blinks when no clock comes), swing (SW), the input resolution (P) and the RST
  input mode (R:RST or R:RUN).
- Six lanes, one per output: its rate, the 8 steps, the gate length and a lamp. A filled step
  fires, a thin line is off. The small bar above a step is the step position (the step that
  played last). The lamp lights when the output fires. In a RST or RUN lane the rate is replaced
  by the mode, and the lamp shows the output.
- While you edit, the top shows the name and the value, large. A step mask shows its 8 steps.

At power-up it shows "Zeitmaschine - beta b1" for 1.5 s. The clock and the outputs already run
during this screen (the clock starts running at power-up). Turning or pressing the encoder ends
it early.

## Controls

| Action | Function |
|---|---|
| Turn | select an item (inverted or framed; the first detent only shows the selection). The order: tempo, swing, source, PPQN, RST mode, then rate, steps, gate and mode of OUT1 to OUT6 |
| Click | edit the selected item; click again = done |
| Turn while editing | change the value (tempo: turn fast for steps of 2 and 5). Source, PPQN and mode go round |
| Click while editing a step mask | turn moves the cursor over the 8 steps and OK, a click flips the step; a click on OK is done |
| Press + turn | coarse. Editing: tempo by 10, swing by 5, rates by octaves (x8 x4 x2 x1 /2 /4 /8 /16 /32), a step mask through presets (all, odd, even, first half, second half, every 4th, first only, 1-4-7, none). Not editing: jump to the next or previous block (global, OUT1 to OUT6) |
| Double click | reset: all outputs go back to step 1 on the next beat |
| Hold 1 s | start / stop. A box and a bar fill up while you hold; letting go early does nothing. Turning while you press cancels it |
| 8 s untouched | the selection goes away |

| Item | Range | First start | What it does |
|---|---|---|---|
| Tempo | 20-300 BPM | 120 | internal tempo |
| Swing | 50-75 % | 50 | delay of every second step (x2 and faster) |
| CLK IN | AUTO, INT, EXT | AUTO | clock source |
| PPQN | 1, 2, 4, 8, 24 | 4 | CLK pulses per beat |
| RST | RESET, RUN/STOP | RESET | what the RST input does |
| Rate | x8 .. /32 | OUT1-6: x1, x2, x4, /2, /4, /8 | step length of the output |
| Steps | 8 bits | all on | which steps fire |
| Gate | TRG, 10-90 % | TRG | gate length |
| Mode | CLK, RST, RUN | CLK | what the output does |

## Inputs and outputs

- **CLK:** one clock pulse per rising edge. The beat is made from PPQN pulses. Between two pulses
  the ticks (1/96 beat) follow the speed of the last interval, so fast rates stay even. A pulse
  that comes early makes up for the ticks that are still missing.
- **RST, mode RESET:** a rising edge sets everything back to step 1 on the next beat. The next
  beat is the next beat of the module's own count (it counts from the start or the last
  reset). Send RST a little before the clock edge it belongs to. While the clock is stopped RST
  does nothing.
- **RST, mode RUN/STOP:** the input follows the clock: a rising edge starts it, a falling edge
  stops it. It does nothing until an edge comes, so the encoder still works.
- **Outputs OUT1-OUT6:** each one as set above. A gate that is as long as the step is
  shortened by one tick, so there is always a gap before the next step.
- **LEDs:** each LED follows its output. The CLK LED flashes on every beat while the clock runs.
- The mode RST pulses when the clock starts (also at power-up), when a clock arrives and on every
  reset. It is a trigger of about 10 ms.

Timing: the ticks are 1/96 of a beat. A trigger lasts a whole number of ticks, so at slow
tempos it is longer (for example 31 ms at 20 BPM), at 120 BPM about 10 ms. Swing moves a step
by whole ticks, so at fast rates it moves in coarse steps (x8: 12 ticks per step).

## Settings

All items and the settings of all outputs are saved 3 s after the last change (not on every
turn). The run state is not saved: the clock runs after power-up.

On the LGT8F328P a save freezes the whole chip for about 46 ms. While the clock runs, the save
waits for a moment when no output is high (2 s at most). With the internal clock all outputs then
shift together once by up to 46 ms. With an external clock some ticks can be lost, so the
outputs can end up a little off the beat until the next reset. Stop the clock before you change
settings if that matters. On an Arduino Nano the save does not stop the clock.

The settings are in EEPROM below address 1000 (the module setup lives at 1000).

## Module setup

Hold the encoder button while you switch the module on. A setup screen asks for the encoder
direction and the panel orientation (upside-down panel: display turned, CLK and RST swapped,
OUT1-3 swapped with OUT4-6). It is saved for the whole module and used by all firmware. See
`ModuleSetup.h`.

## Flashing

The easiest way is the [A-RYTH-MATIK firmware uploader](https://dl.modulove.io/arythmatik/) in
Chrome. The same file runs on an Arduino Nano and on LGT8F328P Nano boards; on an LGT8F328P
board leave "Use new bootloader" unchecked. Each release also has a `reversed` file for modules
whose encoder turns the wrong way round (the module setup does the same without it).

Building it yourself (Arduino IDE or arduino-cli):

- Board "Arduino Nano"; for LGT8F328P boards choose the processor "ATmega328P (Old Bootloader)".
- libModulove is a git submodule in `src/libmodulove`: clone the repository with
  `git clone --recursive` (or run `git submodule update --init`).
- Libraries: EncoderButton, Adafruit GFX Library, Adafruit SSD1306 (and what they need).
- Options: `ENCODER_REVERSED` (start value for the encoder direction), `ROTATE_PANEL` (start
  value for the panel). Uncomment them at the top of the sketch or pass them as `-D` flags.
- The release builds pass `-DSSD1306_NO_SPLASH`. Builds for LGT8F328P boards must stay below
  29,696 bytes, see [AUTOMATED_BUILD.md](../../AUTOMATED_BUILD.md).

```
arduino-cli compile -b arduino:avr:nano --build-property "build.extra_flags=-DSSD1306_NO_SPLASH" --build-property upload.maximum_size=29696 ARYTHMATIK_Zeitmaschine
```

## Credits

Modulove. Inspired by the Count module of
[SignalFunctionSet](https://library.vcvrack.com/SignalFunctionSet/Count) for VCV Rack. No code
from it. Uses [libModulove](https://github.com/awonak/libModulove) by Adam Wonak.
