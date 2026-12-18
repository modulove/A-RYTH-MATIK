# STITCH RC2 — Stitch with CLK/RST as outputs

A fork of [STITCH](../ARYTHMATIK_Stitch) for the Modulove A-RYTH-MATIK that can act as a **master clock**: the CLK and RST jacks switch between inputs and outputs. It also adds a 7th track, **user pattern banks edited in a web editor**, per-track lengths (polyrhythms), GEN/MUT that learn from your patterns, reworked fills, a kick build-up and a new compact UI.

> Status: the user-bank firmware (`STITCH-USR3`, 18 December 2026) compiles but has not been bench-tested yet. The earlier RC2 ran on the author's A-RYTH-MATIK (16 December 2026). Keep the official firmware at hand to go back.

## Pattern editor (web)

**https://muchomojo.github.io/A-RYTH-MATIK-master-clock/** — open it in Chrome or Edge on a computer.

- Edit the 4 user banks (8 patterns each): 7 tracks × 16 steps and the length of every track.
- Listen in the browser with built-in drum sounds (BPM, RB, mute per track, three A/B switches, one per drum, like A-180 switches), or play the pattern on the module.
- GEN and MUT with the same rules as the firmware, undo, examples from the old styles, save/open files.
- Connect over USB (Web Serial): the page restarts the module and talks to it in the 8-second serial window.
- **Update firmware**: installs the latest Stitch firmware over the same cable (Nano old or new bootloader, LGT8F328P); the user banks are kept.
- Works without a module too (editing, listening, files). Add `?demo` to the address to simulate a module.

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

## Patching idea: A/B groups and a switch module

STITCH RC2 is designed to be played by hand together with a passive switch module, for example the **Doepfer A-182-2** (four switches, each with two inputs and one output).

```
OUT1 Kick A  ──┐                          OUT4 Kick B  ──┐
               ├─ switch 1 ─► kick drum                  │
OUT4 Kick B  ──┘                                         │
OUT2 Snare A ──┐                                         │
               ├─ switch 2 ─► snare drum                 │
OUT5 Snare B ──┘                                         │
OUT3 Hat A   ──┐
               ├─ switch 3 ─► hi-hat
OUT6 Hat B   ──┘
CH7 long hi-hat (RST jack in M7) ─► open hi-hat     (switch 4: free, e.g. CH7 on/off)
```

- Every pattern holds two versions of the groove: **group A** (CH1 kick, CH2 snare, CH3 hat) and **group B** (CH4 kick, CH5 snare, CH6 hat). They are not layered: each switch sends either A or B to the drum.
- The three switches are independent, so one pattern gives 8 combinations (kick A/B × snare A/B × hat A/B). Flip them live to change the rhythm by hand without touching the module.
- Write group B as a real alternative: a busier or broken kick, ghost snares, a different hat figure. B tracks can also have their own lengths, so flipping a switch can bring in a polyrhythm.
- The module treats both groups alike: fills add the same notes to both snares and both hats, BLD builds up both kicks, GEN and MUT never change the kicks and only add snare hits.
- In the web editor the three **Kick / Snare / Hi-hat A·B** buttons do the same as the switches when listening in the browser.

## Sequencer

- 7 tracks in two groups. **Group A**: CH1 kick, CH2 snare, CH3 hat. **Group B**: CH4 kick, CH5 snare, CH6 hat, an alternative pattern for the same three drums, picked outside the module with a switch per drum (CH1 or CH4, CH2 or CH5, CH3 or CH6, e.g. Doepfer A-180), so the groups can be mixed. CH7: long (open) hi-hat (out on RST in M7). The two groups are independent: any step can be set in both.
- 5 styles: **U1–U4**, user banks of 8 patterns each stored in EEPROM and written with the web editor, and **GE** (generative). On the first start the user banks are filled with a basic pattern (takes 1–2 s once); a factory reset does not erase them.
- **Track lengths** 1–16 steps per track and per pattern (polyrhythms). The bar for fills, REP, SW, BLD and the progress bar stays 16 steps. All tracks restart together at a reset and every **RB** bars (secret menu; RB:1 = every bar, use RB:4 or more to hear the polyrhythm move).
- AUTO: `REP` 4/8/16/32/ET reloads the preset, `SW` 2/4/8/16/ET switches to a *different* preset. A new STYLE is queued to the end of the REP cycle (shown with a dot); with REP:ET it starts at the next bar.
- `GEN` on a user bank starts from one of its patterns, then every step of the snares, hats and CH7 follows how often it is used in the bank's 8 patterns: a step used in all of them always stays, a step used in none is never added. The kicks (CH1, CH4) stay as in the pattern.
- `MUT` on a user bank makes 1–2 changes per track on "uncertain" steps (used by some patterns of the bank, not all), moving them toward the bank. The kicks never change; the snares (CH2, CH5) only gain hits.
- With GE: group B is generated as a variation of group A; MUT keeps the kicks and only adds snare hits. GE sets all tracks to 16 steps.
- Fills add the same notes to both snares (CH2, CH5) and both hats (CH3, CH6), so they sound whichever group is selected.
- Fills: `F-EV` 0 (off)/1/2/4/8/16, played in the last bar of each window, randomly short (steps 13–16) or long (9–16), independent of REP; the exact pattern returns afterwards.
- `BLD` 2/4/8 bars: kick in 8ths for half the bars, then 16ths, on both kicks (CH1, CH4).
- Output modes (secret menu `OUT`): TRG (10 ms), GAT, FF.

## UI

- Rows 1–7: tracks CH1–CH7; steps past a track's length are blank; the play position of CH1 is highlighted.
- Click on a step: on/off. **Long press (1 s, release before 5 s) on a step: that step becomes the last one of its track**; a long press on the last step gives the track 16 steps again. In MANUAL the lengths are saved with the pattern.
- Row 8: main menu, two items per page in a compact font: `MODE A/M` `STYLE` · `BPM` `RUN ON/OFF` · `REP` `SW` · `GATE7 L/S` `F-EV` · `GEN` `MUT` · `BLD` `RESET`. Multi-choice items: click, rotate, click to confirm.
- While playing, row 8 shows a progress bar (to the next preset switch, the end of REP or the next fill); turning the encoder shows the menu again until the `TMO` timeout.
- Secret menu (hold 3 s at power-up or 5 s while running): CLK, PPQ, PW, RB, G7L, G7S, OUT, IN, OLED, ENC, RIN, TMO, SAVE (hold), FACT (hold). Click = next item, rotate = change value.
- LED4/LED5 (D0/D1) follow OUT4/OUT5 once the 8-second serial window after power-up has passed without data; the CLK LED (D4) follows the clock.

## Serial (115200 baud, first 8 s after power-up)

Same protocol as STITCH, with `K0..3` (SL, MA, OC, M7) and `S0..4` (U1–U4, GE), plus:

| Command | Answer / effect |
| --- | --- |
| `V?` | `V=STITCH-USR3` (firmware version, used by the editor) |
| `P?` | `P=h1,h2,h3,h4,h5,h6,h7,LLLLLLL` current pattern CH1–CH7 + lengths |
| `P=h1,...,h6[,h7[,LLLLLLL]]` | set the current pattern (CH7 and lengths optional) |
| `Ybp?` | `Ybp=h1,...,h7,LLLLLLL` user pattern p (0–7) of bank b (0–3) |
| `Ybp=h1,...,h7,LLLLLLL` | write a user pattern (`OK`, `ERR`, or `STOP FIRST` while playing) |

`h` = 4 hex digits per track, bit 15 = step 1. `L` = one hex digit per track (CH1 first) = length − 1.

EEPROM: 40 init tag, 41–44 lengths of the current pattern, 48–623 user patterns (18 bytes each: 7 words + 4 bytes of lengths), 624–999 free.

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

With these flags: 28,974 bytes flash (LGT8F328P limit 29,696, 722 free), 1,225 bytes RAM. The preset tables moved from flash to EEPROM, which made room for the new features. Prefer this build (or the web updater) over a standard IDE build.

## Differences from STITCH

| | STITCH | STITCH RC2 |
| --- | --- | --- |
| CLK / RST | inputs | inputs or outputs (SL, MA, OC, M7) |
| Clock out | – | PPQ, PW, reset every RB bars, RUN |
| Tracks | 6 | 7 |
| Styles | 5 | 4 user banks (web editor) + GE, uniform channel roles |
| Track length | 16 | 1–16 per track (polyrhythms) |
| Fills | FILL Y/N, tied to REP | F-EV 0–16, short/long, independent of REP |
| Build-up | – | BLD |
| Main menu | scrolling | 6 pages of 2 items, progress bar |
| Secret menu | 7 items | 14 items |
| LED4/LED5 | unused | used after the serial window |
| EEPROM writes | any time | only while stopped |

Known: in SL mode a deferred save can still happen while an external clock is running. `IN:F` only fills with the GE style (as in STITCH).

Fork by MuchoMojo, based on STITCH from the [A-RYTH-MATIK](https://github.com/modulove/A-RYTH-MATIK) firmware collection.
