# Snowfall (beta)

Snow falls on the display, and the flakes play the six outputs: where a flake leaves the screen,
and when a new one comes into view. Wind and gusts blow the snow around, and bigger flakes give
longer gates. It is a beta for testing: flash it from the
[beta page](https://dl.modulove.io/arythmatik/beta/) once it is listed there, or build it from this
folder (see [Build](../README.md#build)). One `.hex` runs on the Arduino Nano and on LGT8F328P
boards.

> **Beta b1.** The start screen shows `SNOWFALL` and `beta b1`.

## Outputs

| Output | Fires when |
|---|---|
| OUT 1-3 | a flake reaches the ground in the left, middle or right third |
| OUT 4 | a flake leaves at the left edge |
| OUT 5 | a flake leaves at the right edge |
| OUT 6 | a new flake comes into view |

The gate length follows the flake: a dot 10 ms, a small flake 25 ms, a plus 50 ms, a star 100 ms
(at the default `Gate`). Big flakes fall faster than small ones. An output that is still high does
not fire again, and after a gate it stays low for at least the `Gap`.

The wind moves the snow and so the outputs: blowing to the right, more flakes leave at the right
edge (OUT 5) and fewer reach the ground; new snow then also blows in over the left edge. With no
wind and no gusts, almost everything lands on OUT 1-3.

## Controls

| Action | Effect |
|---|---|
| Turn | the wind: the top row shows `WIND`, its value and a bar for a moment |
| Click | open the menu |

In the menu: turn to choose an item, click to edit it, turn to change it, click when done.
`Back` or holding the button closes the menu; it also closes by itself after 10 s. The settings
are saved when the menu closes and come back at power-up.

## Menu

| Item | Values | Default | What it does |
|---|---|---|---|
| Wind | -16 .. 16 | 0 | steady wind; positive blows to the right |
| Gusts | off, 1 .. 8 | 3 | how far gusts push the wind away from the set wind, every few seconds |
| Flakes | 4 .. 96 | 40 | how many flakes are in the air |
| Size | fine, small, mixed, large, huge | mixed | the mix of flake sizes, from mostly dots to many stars |
| Gate | 1 .. 8 | 4 | scales all gate lengths; shows the shortest and longest in ms |
| Gap | 2, 5, 10, 20, 50, 100 ms | 5 ms | shortest time an output stays low between two gates |
| Clock | free, step, quant | free | what `CLK` does, see below |
| Step size | 1 .. 32 | 8 | in step mode: how far each clock moves the snow, in steps of 10 ms |
| Reset | clear, replay | clear | what `RST` does, see below |
| Info | | | frame rate and free memory |
| Back | | | close the menu |

## Clock and reset

`CLK` modes:

- **free:** the snow falls at its own pace; `CLK` only blinks the clock LED.
- **step:** the snow only moves on a clock. Each clock moves it on by `Step size` x 10 ms, so the
  tempo sets how fast it falls.
- **quant:** the snow falls at its own pace, but the gates wait for the next clock. Several events
  on one output between two clocks give one gate, as long as the biggest flake's.

`RST` modes:

- **clear:** the screen empties, and new snow falls in from the top.
- **replay:** the same snowfall starts again from a full screen. With the same settings the flakes
  fall the same way again; in step mode, the same clocks give the same gates.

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
