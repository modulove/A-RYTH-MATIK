# Labor (Nude Blacksmith)

A light-hearted show piece: two blacksmiths hammer away on the display, one animation frame per
clock, and four of the outputs play their hammer blows.

![Labor on the A-RYTH-MATIK display](img/Labor_OLED.gif)

## What it does

- A 12-frame animation, "Nude Blacksmith - Hammering Sequence". The right smith runs 3 frames
  ahead of the left one.
- Every clock pulse advances one frame and sets the six outputs for that frame. The output
  pattern is fixed (see the table below); there is nothing to program.
- With no external clock it runs from its own clock: 30-600 BPM, 4 frames per beat, 225 BPM
  (15 frames per second) after the first start.
- Four looks: classic, mirror (right smith flipped), night (inverted display) and night mirror.

At power-up it shows the Modulove logo, the title and "Happy Labourday - Patch: Omri Cohen"
(about 6 s). The clock and the outputs already run during these screens.

## Controls

| Action | Function |
|---|---|
| Turn (or press + turn) | no external clock: tempo 30-600 BPM (turn fast for steps of 5); with an external clock: clock divider /1, /2, /4, /8 |
| Click | info box for 1.5 s: clock source, tempo or incoming BPM, divider, look, and what turning does |
| Hold 0.7 s | next look: classic, mirror, night, night mirror |

The info box also pops up when a clock is patched in or goes away.

## Inputs and outputs

- **CLK:** one frame per rising edge (or per 2, 4 or 8 edges with the divider). The info box
  shows the incoming tempo with the clock counted as 16th notes. When no clock edge has come for
  2 s, the internal clock takes over.
- **RST:** jumps to frame 0 and sets the frame-0 outputs at once; the internal clock restarts
  too. A clock edge up to 5 ms after the reset counts as the same downbeat, so reset and clock
  together give frame 0 and the next clock frame 1.
- **Outputs:** gates, one frame long. Frame numbers are the left smith's frames 0-11:

| Output | High on frame | What happens |
|---|---|---|
| OUT1 | 1 | left smith hammers |
| OUT5 | 2 | left smith hammers |
| OUT4 | 10 | right smith hammers (its frame 1) |
| OUT2 | 11 | right smith hammers (its frame 2) |
| OUT3 | 0 and 6 | |
| OUT6 | all other frames (the inverse of OUT3) | |

The channel LEDs follow the outputs. The CLK LED mirrors the CLK input; with the internal clock
it lights on every beat (frames 0, 4 and 8).

## Settings

Tempo, divider and look are saved 3 s after the last change and come back at power-up.

### Module setup

Hold the encoder button while switching the module on: a setup screen opens before Labor starts.

1. ENCODER: turn the knob clockwise. The screen finds out which encoder is fitted (encoders of
   different batches turn the other way round) and shows NORMAL or REVERSED. Click.
2. PANEL: turn to switch between NORMAL and UPSIDE DOWN. Upside down is for a module built for
   the turned panel: the display is turned, CLK and RST swap, and OUT1-3 swap with OUT4-6 (with
   their LEDs). Click.
3. SAVE: click to save and start Labor. Switching off before that keeps the old setup.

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
  `DISABLE_BOOT_LOGO` skips the logo, the text screens stay. Uncomment them at the top of the sketch or
  pass them as `-D` flags.
- The release builds pass `-DSSD1306_NO_SPLASH`: it leaves out the display library's unused
  splash logo (about 1.2 KB). Without it (for example in the Arduino IDE) the build still works,
  it is just bigger.
- Builds for LGT8F328P boards must stay below 29,696 bytes, see
  [AUTOMATED_BUILD.md](../../AUTOMATED_BUILD.md).

```
arduino-cli compile -b arduino:avr:nano --build-property "build.extra_flags=-DSSD1306_NO_SPLASH" --build-property upload.maximum_size=29696 ARYTHMATIK_Labor
```

## Credits

Modulove, made for Labour Day; the boot screen credits the patch to Omri Cohen. Uses
[libModulove](https://github.com/awonak/libModulove) by Adam Wonak.
