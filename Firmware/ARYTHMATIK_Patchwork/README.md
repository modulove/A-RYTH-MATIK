# Patchwork (beta)

A 6-channel trigger / gate sequencer with four ways to play: a step sequencer with 8 pages,
Euclidean rhythms, random triggers and a clock divider. It is a beta for testing. Every release
builds it too, for the [beta page](https://dl.modulove.io/arythmatik/beta/).

Patchwork is a port of [dots](https://github.com/johannesstrueber/dots) by **Johannes Strüber**
to the A-RYTH-MATIK. This version adds what all A-RYTH-MATIK firmware share:

- **LGT8F328P boards:** one `.hex` runs on the Arduino Nano and on LGT8F328P boards.
- **Module setup:** encoder direction and panel orientation come from the module setup (see
  [Settings](#settings)), the same for every firmware.
- **Display bus guard:** a display that drops out cannot freeze the module; the outputs keep
  running and the display comes back by itself.

> **Beta b1.** The start screen shows the dots of the original, `PATCHWORK`, `beta b1` and the
> detected chip.

## What it does

The main menu has six entries:

1. **STEP SEQ**: 8 pages of 16 steps x 6 channels. LEN pages, from page OFF + 1 on, play in a
   loop.
2. **EUCLIDEAN SEQ**: one Euclidean rhythm per channel (steps, hits, rotation, mute).
3. **RANDOM TRIGGER**: every channel fires with its own chance, 0-100 %.
4. **CLOCK DIVIDER**: /1 to /16 per channel.
5. **CONFIG**: clock source, internal tempo, TRIG / GATE, page at power-up, save.
6. **INSTRUCTIONS**: a short help screen.

Only the four mode pages (1-4) play. The page on the display is the one that plays; on the main
menu, CONFIG and INSTRUCTIONS the outputs are silent and the position stays where it is. All mode
pages share one position, so a page continues where the last one stopped.

The clock is external (CLK in) or internal (10-200 BPM, one step per 16th note), chosen in
CONFIG.

At power-up it shows the start screen for 1.5 s: the dots of the original splash appear one
after another, with "by J.Strüber", "beta b1", "PATCHWORK" and the detected chip. With BOOT = START the channel
LEDs light along with the dots. The page chosen with BOOT already plays during this screen; an
encoder action ends it early (and does what it always does).

## Controls

On every page:

| Action | Function |
|---|---|
| Turn | move the highlight (inverted). Clockwise = next |
| Click | on an option (PLAY, RST, MUTE, ALL ...): the next option. On a number: edit it |
| Turn while editing | change the number. The menu bar turns into an edit box: name, a bar of the range, the value big |
| Click while editing | done (also after 10 s without an encoder action) |
| Hold 0.7 s and release | back to the main menu |

The numbers that are edited this way: PAGE, LEN, OFF, L, S, H, R, CH, BPM and the channel values
(chance, division). BPM edits the internal tempo, 10-200; turn fast for steps of 2 and 5.

Main menu: turn to choose, click to open. Coming back, the page you left is highlighted. The
header shows the clock: INT and the internal tempo, or EXT and the incoming tempo ("--" without
a clock).

The menu bar of the mode pages always has BPM (the internal tempo with CLK = INT, the incoming
tempo with CLK = EXT), the RESET option (see [RST](#inputs-and-outputs)) and BACK (main menu).
PLAY / PAUSE stops and starts the page (outputs low, RST ignored while paused).

### STEP SEQ

The grid shows the page that plays: 16 steps across, OUT1-OUT6 from top to bottom. A step that
plays is a filled bead. The mark under the grid is the step playing, the ticks are every 4 steps.

| Item | Function |
|---|---|
| grid cell | turn moves cell by cell, row after row; press + turn = one row up / down (same step); click = step on / off |
| PAGE `p/8P` | page 1-8: jumps there at once; it plays from there and is the page you see and edit |
| LEN | pages in the loop, 1-8 |
| OFF | the loop starts at page OFF + 1, 0-7 (LEN + OFF is at most 8: changing one can lower the other) |
| PLAY / PAUSE, BPM, RESET, BACK | as above. RESET: RST, NONE, S_RDM, S_BCK, B_RDM, P_RDM |

At the end of each 16-step page the next page follows; after page OFF + LEN it is page OFF + 1
again. A page below the loop (after a PAGE jump) moves up one page per pass until it is inside.

### EUCLIDEAN SEQ

Left the six tracks: a circle that fills while the track fires (a muted track has no circle), a
ring around the selected track and the one under the cursor. Right the selected track as a
polygon, its current step marked; a filled dot = a hit.

| Item | Function |
|---|---|
| track 1-6 | click = select it (the cursor goes on to L) |
| L | cycle length 4-16: every L steps all tracks start again. Tracks longer than L are shortened |
| S | steps of the track, 1-L |
| H | hits, 0-S. They are spread as in the original: 4 hits on 16 steps play steps 4, 8, 12, 16 |
| R | rotation, 0 to S - 1: with R = 1 step 1 plays what step 2 played |
| MUTE / LIVE | the selected track |
| BPM, RESET, BACK | as above. RESET: RST, NONE, S_RDM, S_BCK |

This page has no PAUSE: opening it starts playing.

### RANDOM TRIGGER

The height of a circle is its channel's chance; the circle fills when the channel fires. The
channel under the cursor has an outline.

| Item | Function |
|---|---|
| channel | click = edit its chance, 0-100 % in steps of 10 |
| `nS` | the position (with SEQ: whose turn it is) |
| CH | channels used, 1-6 (the others stay silent) |
| ALL / SEQ | ALL: on every clock every channel fires with its chance. SEQ: one channel per clock in turn (1, 2 ... CH), with its chance; a mark under it |
| PLAY / PAUSE, BPM, RESET, BACK | as above. RESET: RST, NONE, S_RDM, S_BCK |

### CLOCK DIVIDER

Each circle shows its channel's division and fills when the channel fires; a ring marks the one
under the cursor. Each channel counts its own clocks, so /3 is every 3rd clock, always.

| Item | Function |
|---|---|
| channel | click = edit its division, /1 to /16 |
| `nCH`, `nS` | the channel under the cursor, the clock count (1-64) |
| PLAY / PAUSE, BPM, RESET, BACK | as above. RESET: RST, NONE |

### CONFIG

| Item | Function |
|---|---|
| CLK | INT (internal clock) or EXT (CLK in) |
| BPM | internal tempo 10-200 (click = edit). With EXT the row shows the incoming tempo |
| OUT | TRIG or GATE |
| BOOT | the page at power-up: START (main menu), SEQ, EUC, RND, DIV |
| SAVE | OK = everything saved, `...` = it is saved in less than 3 s. Click = save now |
| BACK | main menu |

## Inputs and outputs

- **CLK:** with CLK = EXT one step per rising edge. The CLK LED mirrors the CLK input. The
  incoming tempo is shown with the clock counted as 16th notes; "--" when no edge came for 2 s.
- **Internal clock** (CLK = INT): one step per 16th note at 10-200 BPM; CLK in is ignored. The
  CLK LED lights on every 4th step while a mode page plays.
- **RST:** what the page's RESET option says:

| Option | What RST does |
|---|---|
| RST | back to the start (STEP SEQ: step 1 of page OFF + 1; CLOCK DIVIDER: all channels). The next clock plays step 1, so reset and clock together give step 1 and the next clock step 2. With the internal clock RST plays step 1 at once and the internal clock starts over from there |
| NONE | nothing |
| S_RDM | the next clock plays a random step (STEP SEQ 1-16, EUCLIDEAN 1-L, RANDOM a random position) |
| S_BCK | one step back: the next clock plays the same step again |
| B_RDM | STEP SEQ: the next clock plays step 1, 5, 9 or 13, at random |
| P_RDM | STEP SEQ: the next clock plays step 1 of a random page of the loop |

  The RESET option is one setting for all pages. A page that doesn't offer it (B_RDM, P_RDM
  outside STEP SEQ, everything but RST / NONE on CLOCK DIVIDER) sets it to RST when it is
  opened. On the main menu, CONFIG and INSTRUCTIONS only RST acts; while paused RST is ignored.
- **Outputs:** TRIG = a 10 ms trigger on the clock edge. GATE = high for the whole step; steps
  that follow each other make one long gate. The channel LEDs follow the outputs. Changing the
  page, PAUSE and switching TRIG / GATE set all outputs low.

## Settings

Everything is saved 3 s after the last change and comes back at power-up: the steps of all 8
pages, LEN, OFF, the RESET option, CLK, BPM, OUT, BOOT, the RANDOM channels, mode and chances,
the Euclidean tracks (L, S, H, R, mute) and the divisions. Not saved: PAGE and PLAY / PAUSE; at
power-up STEP SEQ starts at page OFF + 1 and every page plays.

First start:

| Setting | Value |
|---|---|
| CLK, BPM, OUT, BOOT, RESET | INT, 80, TRIG, START, RST |
| STEP SEQ | all steps off, LEN 1, OFF 0 |
| EUCLIDEAN | L 16; steps / hits 16/4, 16/3, 12/5, 8/3, 16/7, 16/2; R 0; all LIVE |
| RANDOM | CH 6, ALL, 50 % on every channel |
| CLOCK DIVIDER | /1, /2, /4, /3, /6, /8 |

Module setup: hold the encoder button while switching the module on. The setup screen sets the
encoder direction and the panel orientation (upside down: display turned, `CLK` and `RST`
swapped, `OUT 1-3` swapped with `OUT 4-6`). It is saved for the whole module and shared by all
A-RYTH-MATIK firmware.

## Changes from the original

- The outputs switch in the interrupt of the clock edge (or of the internal clock); Timer2 ends
  the triggers. Display updates do not delay or stretch them.
- Settings are saved in one block 3 s after a change (CONFIG > SAVE still saves at once).
- Numbers are edited by turning (they were clicked up one by one), BPM is on every mode page,
  press + turn moves through the grid by rows, hold + release goes back to the main menu.

Please report anything that plays differently from what this page says.

## Credits and licence

Original firmware and hardware: **Johannes Strüber**, [dots](https://github.com/johannesstrueber/dots).
dots builds on HAGIWO's step sequencer. The original is licensed
[CC BY-NC-SA 4.0](https://creativecommons.org/licenses/by-nc-sa/4.0/); the licence of this port
is being clarified with the author.

Uses [libModulove](https://github.com/awonak/libModulove) by Adam Wonak.
