# STITCH RC2 — Stitch with CLK/RST as outputs

A fork of [STITCH](../ARYTHMATIK_Stitch) for the Modulove A-RYTH-MATIK that can act as a **master clock**: the CLK and RST jacks switch between inputs and outputs. It also adds a 7th track, new minimal pattern banks, reworked fills, a kick build-up and a new compact UI.

> Status: compiles without errors and runs on the author's A-RYTH-MATIK (first bench test, 16 December 2026). Keep the official firmware at hand to go back.

## Clock modes (secret menu `CLK`, serial `K0..K3`)

| Mode | Clock | CLK jack | RST jack |
| --- | --- | --- | --- |
| **SL** slave (default) | external | clock input | reset / action input (`IN:` R/F/G/M) |
| **MA** master | internal | clock out, PPQ pulses per quarter | reset out: at start and every RB bars |
| **OC** clock only | internal | clock out | second clock out |
| **M7** master + track 7 | internal | clock out | track CH7 as a gate (long/short) |

- `PPQ` 1/2/4/8/16/24 (default 4), `PW` pulse width 1–10 ms (default 5), `RB` reset every 1–32 bars (MA), `G7L`/`G7S` track-7 gate lengths 10–500 ms.
- With the internal clock the transport is started and stopped with **RUN** and is always stopped at power-up. In MA, RUN first sends a reset pulse and starts the clock when the pulse ends (this also follows the bootloader blinks on D13 at power-up with a clean reset).
- After flashing, both jacks start as inputs (SL). The pin-change interrupt is masked for any jack used as an output.
- Settings are written to EEPROM only while the transport is stopped (an EEPROM write stalls the LGT8F328P for ~46 ms).
- Do not patch another module's output into a jack that is currently an output. The idle status line shows the direction: `C:I R:I EXT` or `C:O R:O STOP/RUN`.

## Sequencer

- 7 tracks with fixed roles in every bank: CH1 kick, CH2 snare, CH3 hat, CH4 alt kick (never on CH1 steps), CH5 alt snare, CH6 alt hat, CH7 long snare/accents (out on RST in M7).
- 9 styles: TC, DB, HS, HF, TN, HC, MN, TK (8 minimal presets each) and GN (generative).
- AUTO: `REP` 4/8/16/32/ET reloads the preset, `SW` 2/4/8/16/ET switches to a *different* preset. A new STYLE is queued to the end of the REP cycle (shown with a dot); with REP:ET it starts at the next bar.
- `GEN` follows the active style. `MUT` never changes CH1 and keeps the existing snare hits.
- Fills: `F-EV` 0 (off)/1/2/4/8/16, played in the last bar of each window, randomly short (steps 13–16) or long (9–16), independent of REP; the exact pattern returns afterwards.
- `BLD` 2/4/8/16 bars: kick in 8ths for half the bars, then 16ths, CH4 muted.
- Output modes (secret menu `OUT`): TRG (10 ms), GAT, FF.

## UI

- Rows 1–7: tracks CH1–CH7; the play position is highlighted on the CH1 row.
- Row 8: main menu, two items per page in a compact font: `MODE A/M` `STYLE` · `BPM` `RUN ON/OFF` · `REP` `SW` · `GATE7 L/S` `F-EV` · `GEN` `MUT` · `BLD` `RESET`. Multi-choice items: click, rotate, click to confirm.
- While playing, row 8 shows a progress bar (to the next preset switch, the end of REP or the next fill); turning the encoder shows the menu again until the `TMO` timeout.
- Secret menu (hold 3 s at power-up or 5 s while running): CLK, PPQ, PW, RB, G7L, G7S, OUT, IN, OLED, ENC, RIN, TMO, SAVE (hold), FACT (hold). Click = next item, rotate = change value.
- LED4/LED5 (D0/D1) follow OUT4/OUT5 once the 8-second serial window after power-up has passed without data; the CLK LED (D4) follows the clock.

## Serial (115200 baud, first 8 s after power-up)

Same protocol as STITCH, with `K0..3` (SL, MA, OC, M7) and `S0..8` (TC, DB, HS, HF, TN, HC, MN, TK, GN). `P=`/`P?` cover CH1–CH6.

## Building

```
arduino-cli core install arduino:avr@1.8.8
arduino-cli lib install U8g2@2.36.19 Encoder@1.4.4 Bounce2@2.71 EncoderButton@1.0.7
arduino-cli compile --fqbn arduino:avr:nano:cpu=atmega328old \
  --build-property upload.maximum_size=29696 \
  --build-property 'compiler.c.extra_flags=-mcall-prologues -mrelax' \
  --build-property 'compiler.cpp.extra_flags=-mcall-prologues -mrelax' \
  --build-property 'compiler.c.elf.extra_flags=-Wl,--relax' \
  ARYTHMATIK_Stitch_RC2
```

With these flags: 29,192 bytes flash (LGT8F328P limit 29,696), 1,230 bytes RAM. A standard IDE build is 29,684 bytes, only 12 bytes under the limit.

## Differences from STITCH

| | STITCH | STITCH RC2 |
| --- | --- | --- |
| CLK / RST | inputs | inputs or outputs (SL, MA, OC, M7) |
| Clock out | – | PPQ, PW, reset every RB bars, RUN |
| Tracks | 6 | 7 |
| Styles | 5 | 9, minimal presets, uniform channel roles |
| Fills | FILL Y/N, tied to REP | F-EV 0–16, short/long, independent of REP |
| Build-up | – | BLD |
| Main menu | scrolling | 6 pages of 2 items, progress bar |
| Secret menu | 7 items | 14 items |
| LED4/LED5 | unused | used after the serial window |
| EEPROM writes | any time | only while stopped |

Known: in SL mode a deferred save can still happen while an external clock is running. `IN:F` only fills with the GN style (as in STITCH).

Fork by MuchoMojo, based on STITCH from the [A-RYTH-MATIK](https://github.com/modulove/A-RYTH-MATIK) firmware collection.
