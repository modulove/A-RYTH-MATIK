# A-RYTH-MATIK firmware

One folder per firmware, each an Arduino sketch with its own README (the full manual). Every
`.hex` runs on the Arduino Nano and on LGT8F328P boards.

Flash the released firmware with the [uploader](https://dl.modulove.io/arythmatik/), the betas
from the [beta page](https://dl.modulove.io/arythmatik/beta/). Both take the `.hex` files from the
latest [release](https://github.com/modulove/A-RYTH-MATIK/releases).

## Released

| Firmware | What it does |
|---|---|
| [Euclid](ARYTHMATIK_Euclid) | Six-channel Euclidean rhythm generator, the main firmware. |
| [Gate-seq](ARYTHMATIK_Gate-seq) | Six-channel, 16-step gate sequencer after HAGIWO's: steps by hand or built-in drum patterns. |
| [Stitch](ARYTHMATIK_Stitch) | Fast, text-only 6-track, 16-step trigger and gate sequencer. |
| [Buds](ARYTHMATIK_Buds) | Two clock processors: coin flip, toggle, swing, divider, bouncing ball. |
| [Ping](ARYTHMATIK_Ping) | Physics rhythms: ping-pong game, double pendulum, gravity well. |
| [Fungi](ARYTHMATIK_Fungi) | A Game of Life colony, one generation per clock; the outputs fire on what happens in it. |
| [Cat](ARYTHMATIK_Cat), [Kiss](ARYTHMATIK_Kiss), [Labor](ARYTHMATIK_Labor), [Walz](ARYTHMATIK_Walz) | Show pieces: an animation, one frame per clock, and the outputs follow it. |
| [DEBUG](ARYTHMATIK_DEBUG) | Hardware test: power, display, inputs, outputs and signal path, also reported over USB. |

## Betas

For testing: the beta page has them, and every release builds them.

| Firmware | What it does |
|---|---|
| [Euclid beta](ARYTHMATIK_Euclid-beta) | The next Euclid. |
| [Euclid XOX](ARYTHMATIK_Euclid-XOX) | Euclid with an XOX step editor, mutes and autosave, after Joaquín Contreras Soto's fork. |
| [BeatSeq](ARYTHMATIK_BeatSeq) | Drum sequencer: three voices with accents, 8 patterns, a chain. |
| [Cartograph](ARYTHMATIK_Cartograph) | The drum mode of Mutable Instruments Grids, a port of Émilie Gillet's pattern generator. |
| [Diptych](ARYTHMATIK_Diptych) | Two drum maps side by side, in the spirit of Grids. |
| [Zeitmaschine](ARYTHMATIK_Zeitmaschine) | Master clock: each output with its own rate and an 8-step mask. |
| [Quantum Sequencer](ARYTHMATIK_QuantumSequencer) | 32-step sequencer with tunnelling steps, mutating patterns and a clock that slows down. |
| [RedDots](ARYTHMATIK_RedDots) | Trigger engine under a starfield: four epochs, each with its own rules. |
| [Rendezvous](ARYTHMATIK_Rendezvous) | Relativistic dual clock: two twins, each with its own cycle and its own time. |
| [xRoads](ARYTHMATIK_xRoads) | Two events, and on every clock a roll of fate may swap them. |
| [aColony](ARYTHMATIK_aColony) | Game of Life sequencer, a port of Automata from OuroborosModules. |
| [Trigger Looper](ARYTHMATIK_TriggerLooper) | Six-track trigger looper: live takes, steps, ratchets, patterns A/B. By s0ca. |
| [Trigger Router](ARYTHMATIK_TriggerRouter) | Routes the hits at `CLK` to the six outputs in five modes. By s0ca. |
| [Collision](ARYTHMATIK_Collision) | Two rhythms in: where they meet and where they don't, each on its own outputs. By s0ca. |
| [Patch Responder](ARYTHMATIK_PatchResponder) | A four-step call and response with other modules. By s0ca. |
| [SNOW](ARYTHMATIK_Snow) | Just for fun: snow falls on the display, and the flakes play the six outputs. |
| [FIREWORK](ARYTHMATIK_Firework) | Just for fun: rockets burst on the display, and the show plays the six outputs. |

## Shared files

An Arduino sketch folder cannot use files from another folder, so each firmware carries its own
copy of these; the build checks that all copies are identical.

- `LGT8F_Compat.h`: one `.hex` for both boards, and the display bus guard.
- `ModuleSetup.h`: the module setup (hold the encoder button at power-on): encoder direction and
  panel orientation, saved once for all firmware.
- `EncoderLite.h`: a smaller encoder button handler.
- `OledRle.h`: compact animation frames; `frames.h` is generated from `frames_src.h` by
  [tools/oled_rle.py](tools/oled_rle.py).

## Build

Arduino IDE: board "Arduino Nano", processor "ATmega328P (Old Bootloader)", which also suits
LGT8F328P boards. With arduino-cli:

```
arduino-cli compile -b arduino:avr:nano:cpu=atmega328old   --build-property upload.maximum_size=29696   --build-property "build.extra_flags=-DSSD1306_NO_SPLASH" ARYTHMATIK_Euclid
```

A firmware must stay below 29,696 bytes to fit below the LGT8F328P bootloader. The libraries and
their versions are in [.github/actions/setup-arduino](../.github/actions/setup-arduino/action.yml).
