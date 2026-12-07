# Trigger Router (beta)

Distributes the hits arriving at `CLK` across the six outputs. Five modes decide where each hit
goes; `RST` restarts or steers the routing. It is a beta for testing. Every release builds it
too, for the [beta page](https://dl.modulove.io/arythmatik/beta/): flash it from there.

Trigger Router is by **Mathias (s0ca)**: [s0ca/A-RYTH-MATIK_CFW](https://github.com/s0ca/A-RYTH-MATIK_CFW)
(Trigger Router), with a user manual in English and French. This version adds what all
A-RYTH-MATIK firmware share:

- **LGT8F328P boards:** one `.hex` runs on the Arduino Nano and on LGT8F328P boards.
- **Module setup:** encoder direction and panel orientation come from the module setup (see
  [Settings](#settings)), the same for every firmware. It replaces the original global menu.
- **Display bus guard:** a display that drops out cannot freeze the module; the outputs keep
  running and the display comes back by itself.

> **Beta b1.** The start screen shows `TRIGGER ROUTER`, `beta b1` and the detected chip.

| Jack | Function |
|---|---|
| `CLK` | The hits to route. Each rising edge is one hit. |
| `RST` | Depends on the mode, see the table below. When `RST` and `CLK` arrive together, `RST` acts first. |
| `OUT 1` to `OUT 6` | The routed hits, with their LEDs. |

## Modes

| Mode | Routing | `RST` |
|---|---|---|
| **Groups** | Each output plays 0 to 16 hits in a row before the next output takes over; 0 skips the output. Default loop: `1, 1, 2, 3, 3, 3` (two hits on output 1, one on 2, three on 3). | Back to the first group. |
| **Steps** | A loop of 1 to 16 steps moves on one step per hit. Each step is `OUT 1` to `OUT 6` or `-` for a rest. Default: `1, 2, 3, 4, 5, 6`. | Back to step 1. |
| **Interval** | The time since the previous hit selects the output. Outputs 1 to 5 play gaps below 35, 70, 120, 200 and 350 ms; longer gaps play output 6. Each bound is set in 5 ms steps from 5 to 1000 ms and stays in order. | Forgets the previous hit. The first hit after `RST`, a mode change or 10 s of silence plays output 6. |
| **Switch** | Every hit goes to one output. Set how many outputs take turns (1 to 6) and which one plays now (**Route**). | Selects the next output. |
| **Random** | Each hit draws an output. Weights 0 to 16 per output: 0 leaves it out, higher plays it more often. **No repeat** (on by default) avoids the same output twice in a row. | Forgets the last output, so it may play next. |

The home screen shows the mode, **Last** (the output that played), **Next** (the output that
plays next) and, in Interval, **Gap** (the last measured gap in ms).

## First patch

Patch a drum pattern into `CLK` and three drum voices to outputs 1 to 3. In **Groups** the
default plays two hits on the first voice, one on the second and three on the third. Send a
trigger to `RST` at the start of each bar to restart the pattern. Turn to **Switch** to give
each bar to another voice.

## Pulses

A single hit gives a pulse of about 3 ms. Hits that follow closely on the same output shorten
it to about 0.25 ms, with 0.25 ms low in between; each output queues up to eight hits and drops
any beyond that. For full 3 ms pulses on one output, keep at least 3.25 ms between hits.

## Settings

- **Home:** turn to change the mode, click to open the mode's settings.
- **Settings:** turn to select a row, click to edit its value, click again when done. Hold the
  button about 0.6 s and release to go back home. Changes apply while hits keep routing.
- **Module setup:** hold the encoder button while switching the module on. The setup screen sets
  the encoder direction and the panel orientation (upside down: display turned, `CLK` and `RST`
  swapped, `OUT 1-3` swapped with `OUT 4-6`). It is saved for the whole module and shared by all
  A-RYTH-MATIK firmware.
- The mode settings last until power-off; the module starts in **Groups** with the defaults.

## License

Trigger Router is licensed under the MIT license, Copyright (c) 2026 s0ca: see [LICENSE](LICENSE),
the license of the original in [s0ca/A-RYTH-MATIK_CFW](https://github.com/s0ca/A-RYTH-MATIK_CFW).
The changes in this version are MIT licensed too, like the rest of this repository (LICENSE in the
repository root).
