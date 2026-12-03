# Euclid beta

The beta of Euclid, the six-channel Euclidean rhythm generator and main firmware of the
A-RYTH-MATIK. It is for testing; the released Euclid is in
[ARYTHMATIK_Euclid](../ARYTHMATIK_Euclid). Every release builds it too, for the
[beta page](https://dl.modulove.io/arythmatik/beta/): flash it from there.

![Euclid on the A-RYTH-MATIK display](../ARYTHMATIK_Euclid/img/Euclid_OLED.gif)

> **Beta b3** - real Euclidean rhythms: the hits are spread over the channel's length. New in b3:
> the [module setup](#module-setup) (encoder direction and upside-down panel, shared by all
> firmwares) replaces the hidden settings screen of b2. See [Beta b3](#beta-b3),
> [Beta b2](#beta-b2) and [Beta b1](#beta-b1) for what changed compared with the release. The
> start screen shows `BETA b3`.

## What it does

- Six channels, each plays a Euclidean rhythm: a number of hits spread as evenly as possible
  over the channel's length (1-16 steps).
- Per channel: hits, offset, length, mute and probability.
- Runs from an external clock at CLK or from the internal clock (40-240 BPM, one step per 16th note).
- 20 presets and 20 memory slots.
- Random functions: re-roll all channels at once, or let the module do it every few bars (random advance).
- The steps are played directly from the clock interrupt, so every hit is an exact 10 ms trigger, even while the display redraws.

**The display:** six circles, one per channel (top row channels 1-3, bottom row 4-6). The dots
are the steps of the pattern, one per step of the length, evenly around the circle (step 1 at the
top, clockwise). Lines connect the hits (a single hit: a line from the centre), and the moving
dot is the current step (filled when it is a hit). A muted channel shows an `M`. The right edge
shows the selected top-menu item, the left edge the channel parameter you are editing.

## Controls

Turn faster for bigger steps. A long press means hold for about 0.4 s, then release. The
[module setup](#module-setup) opens with the button held while switching on.

### Top menu

Turn to step through the items (shown at the right edge):

| Item | Display | Click | Long press | Press + turn |
|---|---|---|---|---|
| Channel 1-6 | `1` ... `6` | edit this channel's parameters | mute / unmute the channel | change the channel's hits |
| Random advance | `RND` | re-rolls channel 1 only and unmutes it (rarely changes the pattern) | - | number of bars between re-rolls |
| Random | `X`, `RAND` | re-roll all channels (and unmute them) | - | clockwise: like a click; counter-clockwise: re-roll including random mutes |
| Save | `S`, `SAVE` | open / close the slot page | save (page open) | - |
| Load | `L`, `LOAD` | open / close the slot page | load (page open) | - |
| Preset | `P`, `PRST` | open / close the preset page | load the preset (page open) | - |
| Clock | `EXT` or `INT`, `*CLK` | open / close the tempo page | switch internal / external clock (page closed) | - |
| Reset | `R`, `RSET` | all channels start again from step 1 with the next clock | - | - |
| Mute | `M`, `MUTE` | mute all channels (shows `MUTE`), click again to unmute | - | mute (clockwise) or unmute (counter-clockwise) channels one by one |

Mute, press + turn: if this leaves every channel muted, all are unmuted again, and the other way round.

### Channel parameters

Click a channel to edit it. Each click moves to the next parameter, after `PROB` you are back in
the top menu. A long press goes one parameter back. Turn to change the value; press + turn jumps
to the same parameter of another channel.

| Parameter | Turn |
|---|---|
| `HITS` | number of hits, 0 up to the length |
| `OFFS` | offset: rotates the pattern by 0 to length - 1 steps |
| `LIMI` | length of the pattern, 1-16 steps: the hits are spread over it |
| `MUTE` | mute / unmute |
| `RSET` | puts this channel's playhead back to its first step |
| `RAND` | re-rolls hits and offset of this channel (and unmutes it) |
| `PROB` | probability 0-100 % that a hit plays (the display shows bars for all channels) |

- Hits and length stop at their ends; offset and probability wrap around (offset within the
  length, probability 100 goes to 0).
- The hits are spread as evenly as possible over the length (Bjorklund's algorithm, as described
  by Godfried Toussaint, "The Euclidean Algorithm Generates Traditional Musical Rhythms"):
  3 hits over 8 steps play `x..x..x.`, 5 over 12 `x..x.x..x.x.`, 4 over 9 `x.x.x.x..`.
  Offset rotates the pattern within the length; turning clockwise moves the hits clockwise.
- Making the length shorter than the number of hits lowers the hits to the length; the offset
  wraps into the new length.
- While you edit the length, channels with more than 6 hits show a line from the centre to
  step 1, where the pattern starts over.
- When you change hits, offset or length (also hits with press + turn in the top menu), the
  channel's circle shows the new value in a white box for about a second.
- Re-rolls: how likely hits or offset change is fixed per channel. Channels 1 and 2 rarely
  change, channels 3-6 more often. Random mutes never mute channel 1. Re-rolled hits never
  exceed the channel's length and the offset stays within it.

### Random advance

While the top menu sits on `RND`, all channels are re-rolled, including random mutes, every few
bars (1 bar = 16 steps). Press + turn sets the number of bars: 2, 4, 6, 8, 12 or 16, wrapping
around (4 after power-up). The bar at the left edge shows the progress. It stops as soon as you move to another
item.

### Pages (Save, Load, Preset, Clock)

- **Save / Load:** turn to choose slot 1-20, long press to save / load.
- **Preset:** turn to choose a preset, long press to load it. Loading a preset also sets its tempo.
  Presets: Techno, Funk, Swing, Samba, Waltz, BossaN, Bell, Gen, Gahu, Threes, Aksak, Rumba,
  Clave, Zarbi, Nawkht, FumeF, Djembe, Gahu44, Takita, ClkDiv.
- **Clock:** with the internal clock, turn to set the tempo (40-240 BPM). With an external clock
  the page shows the incoming tempo (the clock counted as 16th notes), or "Patch CLK or long
  press for INT CLK" before a clock has come in.

A click closes a page; it also closes by itself after 5 s without encoder activity.

### Module setup

Hold the encoder button while switching the module on: a setup screen opens before Euclid beta starts.

1. ENCODER: turn the knob clockwise. The screen finds out which encoder is fitted (encoders of
   different batches turn the other way round) and shows NORMAL or REVERSED. Click.
2. PANEL: turn to switch between NORMAL and UPSIDE DOWN. Upside down is for a module built for
   the turned panel: the display is turned, CLK and RST swap, and OUT1-3 swap with OUT4-6 (with
   their LEDs). Click.
3. SAVE: click to save and start Euclid beta. Switching off before that keeps the old setup.

The setup is one byte in the EEPROM (address 1000) that every firmware with the setup screen
reads, so the module keeps it when another firmware is flashed.

## Inputs and outputs

| Jack | Function |
|---|---|
| CLK | each rising edge plays the next step on all channels (ignored while the internal clock is on) |
| RST | rising edge: all channels start again, the next clock plays step 1 (a reset together with a clock plays step 1 right away) |
| OUT1-OUT6 | a 10 ms trigger on every hit of channel 1-6 |

The channel LEDs flash with the hits. The CLK LED flashes on every step (internal or external clock).

## Settings

Nothing is saved automatically: save to a slot when you like what you hear. The encoder direction
and the panel orientation are saved in the [module setup](#module-setup).

- A slot holds hits, offset, length, mute and probability of all six channels, plus the tempo
  and the clock source (internal / external).
- At power-up the module loads the slot you last saved to.
- On the first start, the 20 slots are filled with the 20 presets and slot 1 (Techno) is loaded.
  Other firmware stores its settings in the same memory, so after running another firmware Euclid
  usually starts fresh like this.
- The random advance setting is not saved.

## Beta b3

Changes compared with beta b2:

- **Shared module setup** instead of the hidden settings screen. The setup is the same for every
  firmware with the setup screen (it is the same EEPROM byte, address 1000, in the same format as
  b2 used), so the module keeps it when you flash another firmware. See
  [Module setup](#module-setup).
- The setup opens **only with the button held while switching on**, before the firmware starts.
  The 5 s hold while the module runs is gone, and so is the power-on hold that opened the screen
  3 s after power-on.
- The panel setting now **swaps the jacks too**: upside down turns the display by 180 degrees,
  swaps CLK with RST and OUT1-3 with OUT4-6 (with their LEDs). In b2 the display setting only
  turned the picture. If you saved `180°` in b2 on a module with a normal panel, it now shows as
  UPSIDE DOWN and swaps the jacks as well: open the module setup and set PANEL to NORMAL.
- The start screen shows `BETA b3`.

Slots and settings are compatible with b2, b1 and the release in both directions.

## Beta b2

Changes compared with beta b1:

- **Settings screen** for the encoder direction and the display rotation, saved in the module.
  Hold the button for 5 s, or hold it while powering on. (Replaced in b3 by the
  [module setup](#module-setup).)
- One file for every module: the encoder direction no longer needs the `reversed` file. That file
  still works; it only starts with the encoder reversed until you save the settings screen.
- A long press of 5 s or more now opens the settings screen. Shorter long presses work as before.
- The start screen shows `BETA b2`.

Slots and settings are compatible with b1 and the release in both directions.

## Beta b1

Changes compared with the release:

- **Real Euclidean rhythms.** The hits are spread over the channel's length (`LIMI`). The release
  always spread them over 16 steps and cut the pattern off at the length, so 3 hits over 8 steps
  played `x....x..` (2 hits) and 2 hits over 5 steps only 1 hit. At length 16 nothing changes:
  the same patterns as the release, and the same display.
- `OFFS` rotates within the length (0 to length - 1), `HITS` goes from 0 up to the length.
- `HITS` and `LIMI` stop at their ends instead of wrapping around (hits 16 to 0, length 16 to 1),
  so a fast turn can't jump from a full pattern to an empty one.
- The circles show one dot per step of the length, evenly around the circle.
- After a change of hits, offset or length the edited circle shows the new value for about a
  second. The controls are the same as in the release (turning faster still takes bigger steps).
- Re-rolls (`RAND`, `X`, random advance) keep hits and offset within each channel's length.
- Random advance: press + turn now cycles through 2, 4, 6, 8, 12 and 16 bars. In the release the
  position after 16 read a value from outside the table.
- Preset Aksak is now 4 hits over 9 steps, Toussaint's aksak rhythm (it was 9 hits over 8 steps).
- The start screen shows `BETA b1`.

**Settings are compatible both ways:** the beta uses the same memory layout as the release, you
can switch between them without losing your slots. Slots saved by the release can hold values
outside the new ranges (for example 9 hits at length 8); the beta lowers them when it loads the
slot (8 hits). A slot saved with the release sounds different in the beta if a channel's length
is below 16.

**Note for testers - Aksak in slot 11:** the slots keep what was saved in them. If your slots were
filled from the presets on the first start, slot 11 still holds the old Aksak (9 hits over 8 steps,
which the beta plays as all 8 steps). Load the preset Aksak from `P` to hear the new one, and save
it to slot 11 if you like.

## Flashing

The easiest way is the [A-RYTH-MATIK firmware uploader](https://dl.modulove.io/arythmatik/) in
Chrome. The same file runs on an Arduino Nano and on LGT8F328P Nano boards; on an LGT8F328P
board leave "Use new bootloader" unchecked. If the encoder turns the wrong way round or the module
is built for the turned panel, set it in the [module setup](#module-setup); you don't need the
`reversed` file any more.

Building it yourself (Arduino IDE or arduino-cli):

- Board "Arduino Nano"; for LGT8F328P boards choose the processor "ATmega328P (Old Bootloader)".
- Libraries: FastGPIO (Pololu), EncoderButton, Adafruit GFX Library, Adafruit SSD1306.
- Options: `ENCODER_REVERSED` (encoder reversed) and `ROTATE_PANEL` (upside-down panel) set the
  start values for a module without a saved setup; a saved module setup wins over both.
  `DISABLE_BOOT_LOGO` leaves out the start logo. Uncomment them at the top of the sketch or pass
  them as `-D` flags.
- The release builds pass `-DSSD1306_NO_SPLASH`: it leaves out the display library's own
  splash logo (about 1.5 KB). Without it, for example in a plain Arduino IDE build, the sketch
  leaves out the Euclid logo instead: you see the library's logo at power-up, then the version
  and the chip as usual.
- Builds for LGT8F328P boards must stay below 29,696 bytes, see
  [AUTOMATED_BUILD.md](../../AUTOMATED_BUILD.md). Both the release build and a plain Arduino IDE
  build stay below that, so the IDE build works on LGT8F328P boards too.

```
arduino-cli compile -b arduino:avr:nano --build-property "build.extra_flags=-DSSD1306_NO_SPLASH" --build-property upload.maximum_size=29696 ARYTHMATIK_Euclid-beta
```

## Credits

Modulove & friends, based on [HAGIWO](https://www.youtube.com/@HAGIWO)'s
[6CH Euclidean rhythm sequencer](https://note.com/solder_state/n/n433b32ea6dbc). Contributions by
Adam Wonak and Kassandra Karan, boot logo by bkrsmdesign. Thanks to
[Testbild-synth](https://github.com/Testbild-synth) and [mzuelch](https://github.com/mzuelch)
for their inspiration and earlier work (see the [main README](../../README.md)).
