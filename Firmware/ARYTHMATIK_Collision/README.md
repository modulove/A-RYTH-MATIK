# Collision (beta)

Turns two clocks or trigger patterns into rhythmic events. Patch one source into `CLK` and the
other into `RST`, the second rhythm input here. When a hit on one input meets a hit on the other
within the window, that is a meeting; any other hit is isolated. Each kind of event has its own
output. It is a beta for testing. Every release builds it too, for the
[beta page](https://dl.modulove.io/arythmatik/beta/): flash it from there.

Collision is by **Mathias (s0ca)**: [s0ca/A-RYTH-MATIK_CFW](https://github.com/s0ca/A-RYTH-MATIK_CFW)
(Collision V1), with a user manual in English and French. This version adds what all
A-RYTH-MATIK firmware share:

- **LGT8F328P boards:** one `.hex` runs on the Arduino Nano and on LGT8F328P boards.
- **Module setup:** encoder direction and panel orientation come from the module setup (see
  [Settings](#settings)), the same for every firmware.
- **Display bus guard:** a display that drops out cannot freeze the module; the outputs keep
  running and the display comes back by itself.

> **Beta b1.** The start screen shows `COLLISION`, `beta b1` and the detected chip. The display
> labels are in English (`WINDOW`, `QUEUE MAX`).

| Output | Fires when | Suggested voice |
|---|---|---|
| `OUT 1` meeting | Two hits meet within the window | Short cymbal |
| `OUT 2` CLK alone | An isolated hit on `CLK` | Kick |
| `OUT 3` RST alone | An isolated hit on `RST` | Rimshot |
| `OUT 4` CLK first | A meeting where `CLK` arrived first | High tom, panned left |
| `OUT 5` RST first | A meeting where `RST` arrived first | Low tom, panned right |
| `OUT 6` event | One trigger per meeting or isolated hit | Closed hi-hat |

## First patch

1. Patch two independent clocks into `CLK` and `RST`, for example 120 BPM and 121 BPM at one
   trigger per quarter note. Start them together.
2. Leave the window at 20 ms and patch the six outputs as in the table.
3. As the two clocks drift together, kick and rimshot give way to the cymbal; the toms tell which
   clock is ahead. At these tempos the two realign about once a minute.

## Timing

- The first hit opens the window. A hit on the other input joins it up to and including the end
  of the window; with several candidates the oldest one is taken, and each hit is used once.
- Outputs fire at the end of the window. With 20 ms, `CLK` at 0 ms and `RST` at 7 ms fire
  `OUT 1`, `OUT 4` and `OUT 6` at 20 ms. Two hits at the same instant fire `OUT 1` and `OUT 6` only.
- A trigger is 2 ms high, then at least 1 ms low. A second event due on the same output less than
  3 ms later is skipped and counted in the diagnostics; the other outputs are not affected.
- A window keeps the length it had when it opened, even while you turn the encoder.

## Display and diagnostics

The home screen shows the window in ms and six tiles that light up when their outputs fire. The
badge top right shows `LIVE`, `OVF` after an overflow and `WAIT` while it recovers. Press the
encoder for the diagnostics, press again to go back:

- **OVF:** overflows. When too many hits arrive at once, pending events are cleared, triggers
  already high finish, and the badge shows `WAIT` until both inputs have been silent for one full
  window.
- **6 SKIP** and **1-5 SKIP:** skipped triggers on `OUT 6` and on `OUT 1` to `OUT 5`.
- **QUEUE MAX:** the most of the 32 capture slots used since power-on.

## Settings

- **Window:** turn the encoder: 2 to 50 ms in 1 ms steps. It starts at 20 ms at power-on.
- **Module setup:** hold the encoder button while switching the module on. The setup screen sets
  the encoder direction and the panel orientation (upside down: display turned, `CLK` and `RST`
  swapped, `OUT 1-3` swapped with `OUT 4-6`). It is saved for the whole module and shared by all
  A-RYTH-MATIK firmware.
- The inputs already work while the start screen shows (about 1.4 s).

## Host test

`tests/timing.cpp` checks the matching rules, the queues, window changes and counter wrap-around
on a computer (not on the module):

```sh
c++ -std=c++11 -Wall -Wextra -Werror tests/timing.cpp -o collision-timing && ./collision-timing
```

## License

Collision is licensed under the MIT license, Copyright (c) 2026 s0ca: see [LICENSE](LICENSE), the
license of the original in [s0ca/A-RYTH-MATIK_CFW](https://github.com/s0ca/A-RYTH-MATIK_CFW). The
changes in this version are MIT licensed too, like the rest of this repository (LICENSE in the
repository root).
