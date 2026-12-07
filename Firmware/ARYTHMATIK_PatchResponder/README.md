# Patch Responder (beta)

A pulse on `CLK` starts a four-step phrase. Each step sends a trigger to another module and waits
for that module's answer on `RST`, for example the end-of-cycle (`EOC`) pulse of an envelope,
before it goes on. The fourth answer fires the end-of-phrase output. It is a beta for testing.
Every release builds it too, for the [beta page](https://dl.modulove.io/arythmatik/beta/): flash
it from there.

Patch Responder is by **Mathias (s0ca)**: [s0ca/A-RYTH-MATIK_CFW](https://github.com/s0ca/A-RYTH-MATIK_CFW)
(Patch Responder V1), with a user manual in English and French. This version adds what all
A-RYTH-MATIK firmware share:

- **LGT8F328P boards:** one `.hex` runs on the Arduino Nano and on LGT8F328P boards.
- **Module setup:** the panel orientation comes from the module setup (see [Settings](#settings)),
  the same for every firmware.
- **Display bus guard:** a display that drops out cannot freeze the module; the outputs keep
  running and the display comes back by itself.

> **Beta b1.** The start screen shows `PATCH RESPONDER`, `beta b1` and the detected chip.

| Jack | Function |
|---|---|
| `CLK` | Starts a phrase. Clock edges are ignored while a phrase runs or a fault is shown. |
| `RST` | The other module's answer, such as the `EOC` pulse of an AD envelope or a burst. |
| `OUT 1` | A trigger at every step. |
| `OUT 2` to `OUT 5` | Mark the start of steps 1 to 4, together with `OUT 1`. |
| `OUT 6` | A trigger when the fourth answer arrives. |

Triggers are about 5 ms long. During a phrase the display shows the step in large type above four
markers: a thick outline marks the current step, filled markers show the answers received.

## First patch

1. Connect `OUT 1` to an AD envelope's trigger input and its `EOC` output to `RST`. Send an
   oscillator through a VCA controlled by the envelope.
2. Send one pulse to `CLK`. You hear four hits; the LEDs of outputs 2 to 5 light in turn, and the
   output 6 LED lights on the last answer. Change the envelope's decay to hear the spacing change.
3. Unplug the answer cable and start another phrase. After 2 s the display shows `NO RETURN` and
   output 6 stays low. Plug the cable back in, press the encoder, then send a pulse to `CLK` to
   start again at step 1.

## Answers and faults

- After an answer, `RST` is ignored for 10 ms, and the next step waits until `RST` is low again.
  The same 10 ms apply after the fourth answer before `CLK` can start a new phrase. A late double
  pulse that arrives after the next trigger can count as that step's answer.
- **NO RETURN:** no answer within 2 s. Press the encoder to rearm.
- **RST HIGH:** `RST` stayed high for 2 s at the start of a phrase or after an answer. Press the
  encoder; while `RST` is still high the display shows `Waiting for RST low`. The next `CLK` pulse
  starts at step 1.

## Settings

- **Module setup:** hold the encoder button while switching the module on. The setup screen sets
  the encoder direction and the panel orientation (upside down: display turned, `CLK` and `RST`
  swapped, `OUT 1-3` swapped with `OUT 4-6`). It is saved for the whole module and shared by all
  A-RYTH-MATIK firmware. Patch Responder uses the encoder button only.
- Patch Responder keeps no other settings.

## License

Patch Responder is licensed under the MIT license, Copyright (c) 2026 s0ca: see [LICENSE](LICENSE),
the license of the original in [s0ca/A-RYTH-MATIK_CFW](https://github.com/s0ca/A-RYTH-MATIK_CFW).
The changes in this version are MIT licensed too, like the rest of this repository (LICENSE in the
repository root).
