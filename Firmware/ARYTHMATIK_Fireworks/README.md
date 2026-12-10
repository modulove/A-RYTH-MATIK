# Fireworks (beta)

Rockets rise and burst on the display, and the show plays the six outputs: a rocket going up, the
bursts in the left, middle and right of the sky, and the crackle. Bigger bursts give longer gates,
and a finale on `RST` or from the menu fires a barrage. It is a beta for testing: flash
it from the [beta page](https://dl.modulove.io/arythmatik/beta/) once it is listed there, or build
it from this folder (see [Build](../README.md#build)). One `.hex` runs on the Arduino Nano and on
LGT8F328P boards.

> **Beta b1.** The start screen shows `FIREWORKS` and `beta b1`.

## Outputs

| Output | Fires when |
|---|---|
| OUT 1 | a rocket goes up: high while it rises, about 1.2 to 1.6 s |
| OUT 2-4 | a shell bursts in the left, middle or right third of the sky |
| OUT 5 | a crackle spark pops (5 ms) |
| OUT 6 | any shell bursts |

The burst gates follow the size of the burst: small 20 ms, medium 50 ms, large 100 ms (at the
default `Gate`). An output that is still high does not fire again, and after a gate it stays low
for at least the `Gap`.

## Shells

- **peony:** a ball of sparks.
- **ring:** a clean circle.
- **willow:** slow sparks with long trails that hang and droop.
- **crackle:** sparks that pop as they burn out, each pop on OUT 5.

## Controls

| Action | Effect |
|---|---|
| Turn | the rate: the top row shows `RATE`, its value and ten boxes for a moment |
| Click | open the menu |

In the menu: turn to choose an item, click to edit it, turn to change it, click when done.
`Back` or holding the button closes the menu; it also closes by itself after 10 s. The settings
are saved when the menu closes and come back at power-up.

## Menu

| Item | Values | Default | What it does |
|---|---|---|---|
| Rate | 1 .. 10 | 4 | how often rockets go up: from one every 4 s or so to more than three a second |
| Shells | mixed, peony, ring, willow, crackle | mixed | the kind of shell; mixed picks one for every rocket |
| Size | small, mixed, large | mixed | the size of the bursts |
| Gate | 1 .. 8 | 4 | scales the burst gates; shows the shortest and longest in ms |
| Gap | 2, 5, 10, 20, 50, 100 ms | 5 ms | shortest time an output stays low between two gates |
| Clock | free, launch, step, quant | free | what `CLK` does, see below |
| Step size | 1 .. 32 | 3 | in step mode: how far each clock moves the show, in steps of 20 ms |
| Reset | clear, replay, finale | clear | what `RST` does, see below |
| Finale! | | | click: the finale starts now and the menu closes |
| Info | | | frame rate and free memory |
| Back | | | close the menu |

## Clock and reset

`CLK` modes:

- **free:** the show runs at its own pace; `CLK` only blinks the clock LED.
- **launch:** rockets only go up on a clock. Each clock sends one up with a chance set by `Rate`
  (rate 10: every clock). Up to six rockets fly at once.
- **step:** the show only moves on a clock. Each clock moves it on by `Step size` x 20 ms, so the
  tempo sets how fast it runs.
- **quant:** the show runs at its own pace, but the gates wait for the next clock. Several events
  on one output between two clocks give one gate, as long as the biggest burst's.

`RST` modes:

- **clear:** the sky empties at once.
- **replay:** the same show starts again. With the same settings the rockets go up the same way
  again; in step mode, the same clocks give the same gates.
- **finale:** seven medium and large shells in quick succession, a short pause, then one large
  peony. After that the show goes on as before.

## Module setup

Hold the button at power-on for the module setup shared by all firmware: encoder direction and
panel orientation (upside down swaps `CLK` and `RST` and the outputs).

## Credits

The display driver (`PageOled`) is Trigger Looper's by Mathias (s0ca)
([s0ca/A-RYTH-MATIK_CFW](https://github.com/s0ca/A-RYTH-MATIK_CFW), MIT license), changed to draw
straight into the display's pages and to run the display bus faster.

## License

MIT, like the rest of this repository ([LICENSE](../../LICENSE)). `PageOled.h` and `PageOled.cpp`
carry their own MIT header.
