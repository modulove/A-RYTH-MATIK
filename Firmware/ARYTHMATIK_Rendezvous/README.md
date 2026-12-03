# Rendezvous

_Rendezvous was called Twin Paradox in beta b1._

A relativistic dual clock: two twins share one master beat, but each completes its cycle in its
own number of beats. Now and then the traveler travels and its time runs differently, now and
then the twins swap identities, and every so often they meet.

![Rendezvous on the A-RYTH-MATIK display](img/Rendezvous_OLED.gif)

## What it does

- The reference twin completes its cycle in DurRef beats, the traveler in DurTrav beats. A twin
  fires a trigger on the first beat of its cycle. When both cycles start on the same beat the
  twins MEET: every LCM(DurRef, DurTrav) beats as long as nothing changes (every 20 beats for 4
  and 5).
- On every beat two rolls: with the chance TravP the traveler travels, it takes a new cycle
  length of 2-8 beats (never the one it has); with the chance SwapP the twins swap identities,
  the other twin travels from then on.
- The position in each cycle is the beat number since RST counted in the twin's cycle length,
  so a new length counts from the next beat on. Twin 1 starts as the reference twin, twin 2 as
  the traveler.
- The beats come from the CLK input or from the internal clock (40-240 BPM), see Src below.
- The rolls and the outputs happen right on the beat (the clock edge or the internal clock);
  the display shows the latest beat (it skips beats when the clock is faster than the display).

The display:

- Top: the title, the beat number since RST, the clock that drives the beats (INT or EXT; EXT
  inverted and blinking when Src is EXT and no clock comes) and a dot that lights on every beat.
- The twins 1 and 2: their cycles as rows of segments (one per beat, the beat that played
  filled) and the cycle length on the right. The triangle marks the traveler; when the twins
  swap it slides to the other row.
- The events: "meet in" counts the beats to the next meeting (1 = the next beat, as long as
  nothing travels or swaps). MEET, TRAV and SWAP light up inverted on the beat they happen, stay
  framed a little longer and go out (MEET with the length of the common cycle, e.g. "/20").
- At the bottom the six parameters. While an external clock drives the beats the BPM field shows
  the incoming tempo ("EXT 128").

At power-up it shows "RENDEZVOUS - beta b2" for 1.5 s. The clock, RST and the outputs already
run during this screen. Turning or pressing the encoder ends it early (and does what it always
does).

## Controls

| Action | Function |
|---|---|
| Turn | select a parameter (inverted; the first detent only shows the selection) |
| Click | edit the selected parameter: a box with its name, a hint, the value and a bar rises from the bottom edge; click again = done |
| Turn while editing | change the value (BPM, TravP and SwapP: turn fast for steps of 2 and 5); Src goes round |
| Press + turn | big steps (the box opens, also without editing): BPM and the chances to the next multiple of 10, DurRef and DurTrav through 1, 2, 3, 4, 6, 8, 12, 16 |
| Double click | twins home ("TWINS HOME"): the next beat is beat 0 again with both twins starting (MEET), no swap and the traveler back at DurTrav. The beat stays on the clock |
| Hold 0.75 s | next chaos level for TravP / SwapP: 0/0, 25/10, 50/25, 75/50 % (the levels of the MOD1 version). A click within 3 s brings the old values back. While you hold, a box shows the level that comes and a bar along the bottom edge fills up to it |
| 8 s untouched | the selection and the box go away |

The chaos level that a hold sets is the next one above the level at or below the current TravP
(from 13 % the first hold gives 25/10).

| Parameter | Range | First start | What it does |
|---|---|---|---|
| BPM | 40-240 | 120 | tempo of the internal clock, beats per minute |
| Src | AUTO, INT, EXT | AUTO | AUTO: the CLK input while a clock comes (a rising edge within the last 2 s), the internal clock otherwise; INT: internal clock only, CLK is ignored; EXT: CLK only, no beats without a clock. A change restarts the internal clock |
| DurRef | 1-16 beats | 4 | cycle of the reference twin |
| DurTrav | 1-16 beats | 5 | cycle of the traveler; a change takes effect at once (also after a travel) |
| TravP | 0-100 % | 13 % | chance per beat that the traveler travels |
| SwapP | 0-100 % | 6 % | chance per beat that the twins swap identities |

## Inputs and outputs

- **CLK:** one beat per rising edge (with Src AUTO or EXT). The value box of BPM says "ext clock
  on" while it drives the beats.
- **RST:** beat 0 at once (both twins start: MEET; the rolls of that beat as usual) and the
  internal clock starts over. A clock edge up to 5 ms after the reset counts as the same beat,
  so reset and clock together give beat 0 and the next clock beat 1. RST does not change who
  travels or the traveler's cycle (the double click does).
- **Outputs:** 15 ms triggers on the beat. A trigger that fires again while it is still high
  stays high and ends 15 ms after the last beat.

| Output | Fires when |
|---|---|
| OUT1 | twin 1 starts its cycle |
| OUT2 | twin 2 starts its cycle |
| OUT3 | MEET: both start on this beat |
| OUT4 | SYNC: every beat |
| OUT5 | TRAVEL: the traveler took a new cycle length on this beat |
| OUT6 | SWAP: the twins swapped identities on this beat |

The channel LEDs follow the outputs. The CLK LED mirrors the CLK input while it drives the beats;
with the internal clock it flashes on every beat.

## Settings

BPM, Src, DurRef, DurTrav, TravP and SwapP are saved 3 s after the last change (as soon as no
trigger is high, at the latest 2 s later) and come back at power-up. The beat number, who
travels and a traveled cycle length are not saved.

## Telemetry

For the web dashboard of the concept version, build with `TELEMETRY` (uncomment it at the top of
the sketch or pass `-DTELEMETRY`). The module then sends its state over USB serial at 115200
baud ("STATE" every 100 ms, "EV beat" / "EV meet" / "EV travel" / "EV swap" per beat the main
loop sees) and takes `HELLO?`, `PING`, `START`, `STOP`, `SET bpm`, `SET dr`, `SET dt`,
`SET tp <0-255>`, `SET sp <0-255>` and `SET cs AUTO|INT|EXT`, the protocol of the concept version
(tp and sp in its raw range 0-255). The serial port uses D0/D1, the pins of LED4 and LED5: in a
`TELEMETRY` build these two LEDs stay off. The release files are built without it.

## Beta

Beta b2: module setup: hold the button while switching on; the reversed file is no longer needed.

Beta b1: the concept firmware brought to the timing and robustness of the released
firmware. Differences from the concept version:

- The internal clock is Timer1 (before: millis() in the main loop, so every display update
  could delay a beat). External beats are played in the clock interrupt (before: when the main
  loop got round to them). Timer2 ends the 15 ms triggers, each output on its own (before: the
  main loop ended all of them together).
- RST plays beat 0 at once, with the 5 ms window for a clock edge right after it (before: RST
  set the beat number to 0, the next clock played beat 0).
- TravP and SwapP are in percent with steps of 1 (before 0-255 in steps of 8, about 3 %; 100 %
  could not be reached). BPM changes by 1 (before by 2).
- New: the cycle segments, the traveler mark, the event badges, the value box, double click =
  twins home, hold = chaos levels with undo, saved settings, the CLK LED on internal beats.
- Turning selects and a click edits (before: turn = change, click = next parameter).
- The encoder turns the way the other A-RYTH-MATIK firmware do (before the other way round).
- Telemetry only in a `TELEMETRY` build (before always on, with LED4/LED5 flickering).

### Module setup

Hold the encoder button while switching the module on: a setup screen opens before Rendezvous starts.

1. ENCODER: turn the knob clockwise. The screen finds out which encoder is fitted (encoders of
   different batches turn the other way round) and shows NORMAL or REVERSED. Click.
2. PANEL: turn to switch between NORMAL and UPSIDE DOWN. Upside down is for a module built for
   the turned panel: the display is turned, CLK and RST swap, and OUT1-3 swap with OUT4-6 (with
   their LEDs). Click.
3. SAVE: click to save and start Rendezvous. Switching off before that keeps the old setup.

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
arduino-cli compile -b arduino:avr:nano --build-property "build.extra_flags=-DSSD1306_NO_SPLASH" --build-property upload.maximum_size=29696 ARYTHMATIK_Rendezvous
```

## Credits

Modulove. Inspired by the Twin Paradox module of Geodesics for VCV Rack. Uses
[libModulove](https://github.com/awonak/libModulove) by Adam Wonak.
