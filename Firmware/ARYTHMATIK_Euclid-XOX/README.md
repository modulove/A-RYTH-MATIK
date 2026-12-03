# Euclid XOX (beta)

Euclid with a step editor: every channel can play its Euclidean rhythm or a pattern you draw step
by step, XOX style. It is a beta for testing. Every release builds it too, for the
[beta page](https://dl.modulove.io/arythmatik/beta/): flash it from there.

Euclid XOX is based on **EUCLID + XOX** by Joaquín Contreras Soto, a community fork of this
firmware ([jkocontreras/A-RYTH-MATIK](https://github.com/jkocontreras/A-RYTH-MATIK), branch
`eucli-xox`, MIT licence). The XOX editor, the mute mode, the autosave, the compact slots, the
mute stickers, the BPM column and the ring numbers all come from that fork. This version puts them on the
current [Euclid beta](../ARYTHMATIK_Euclid-beta) engine (b3): real Euclidean rhythms over the
channel's length, the small clock interrupt that plays every hit on time, the shared module setup
and support for LGT8F328P boards.

> **Beta b1.** The start screen shows `EUCLID XOX` and `beta b1`.

## What it does

Everything [Euclid beta](../ARYTHMATIK_Euclid-beta) does: six channels with hits, offset, length
(1-16 steps) and probability, internal or external clock, 20 presets, 20 slots, random functions.
On top of that:

- **XOX step editor** per channel: switch single steps on and off. The editor starts from the
  Euclidean pattern that was playing.
- **Mute mode:** pick channels one by one and mute or unmute them.
- **Autosave:** the working state is saved by itself 10 s after the last change and comes back at
  power-up, drawn patterns included. Slots keep the drawn patterns too.
- **Display:** drawn channels are marked, muted channels show a sticker, the tempo shows at the
  left edge, and while you edit the length every circle shows its number of steps.

## Controls

The controls are the same as in [Euclid beta](../ARYTHMATIK_Euclid-beta#controls), with these
changes.

### Channel parameters

Click a channel to edit it. Each click moves to the next parameter:
`HITS`, `OFFS`, `LIMI`, `RSET`, `RAND`, `PROB`, then the **XOX editor**. A long press goes one
parameter back; in the XOX editor it goes straight back to the top menu. `MUTE` is no longer in
this list: mute a channel with a long press on it in the top menu, or use the mute mode.

### XOX editor

The editor fills the screen: one cell per step of the channel's length, 8 per row, filled = hit.
The small square is the step that is playing, the bar below a cell is the cursor.

| Action | Effect |
|---|---|
| Turn | move the cursor |
| Click | step on / off |
| Long press | back to the top menu |
| Press + turn | edit another channel |

- The title shows the channel and `EUCLID` until the first change, then `XOX`.
- The cells show the steps as they play, offset included. `OFFS` still rotates a drawn pattern.
- `LIMI` on a drawn channel plays its first steps; steps beyond the length are kept and come back
  when the length grows again.
- Changing `HITS` (also with press + turn in the top menu), or a re-roll that changes the hits,
  turns the channel back into a Euclidean rhythm with as many hits as the drawn pattern had.
- A drawn channel shows a small x at the top left of its circle.

### Mute

| Where | Action | Effect |
|---|---|---|
| Channel 1-6 (top menu) | long press | mute / unmute the channel |
| `M` | click | mute mode: turn to choose a channel, click to mute / unmute it, long press to leave |
| `M` | long press | mute all (shows `MUTE`), a click or long press unmutes all |

Muting all keeps each channel's own mute: after unmuting all, channels you had muted stay muted.
A muted channel shows a white sticker with an `M`; in mute mode the cursor is an outlined sticker
or a ring around the sticker.

Press + turn on `M` (mute channels one by one in Euclid) is gone; the mute mode replaces it.

### Display

- **Left edge:** while a channel is selected in the top menu, the tempo: the internal tempo, or
  the measured external clock (`---` when no clock comes in).
- **Length:** while you edit `LIMI`, every circle shows only its dots and its number of steps.
- **Hits:** more than 9 hits show as a number in the circle (for drawn patterns too).

## Settings

- **Autosave:** 10 s after the last change the working state is saved: hits, offset, length,
  probability, drawn patterns, mutes, tempo and clock source of all channels. At power-up it comes
  back as it was. On LGT8F328P boards, where a save stops the chip for a few hundredths of a
  second, the save waits for a gap between two steps.
- **Slots:** save and load work as in Euclid. A slot holds the full working state, drawn patterns
  included.
- **First start:** if Euclid (release or beta) ran before, its 20 slots are converted, mutes,
  tempo and clock source included, and the last used slot is loaded. Otherwise the 20 slots get
  the 20 presets. Euclid XOX uses its own slot format, so after flashing Euclid again its slots
  start fresh with the presets.
- The encoder direction and the panel orientation are in the
  [module setup](../ARYTHMATIK_Euclid-beta#module-setup), shared by all firmwares.

## Not included from the fork

- The fork's JARA digits (the author's own typeface) are not included: the circles use the
  standard font. It would also not fit the flash of LGT8F328P boards.
- The fork's start-up logo is replaced by a text screen, for the same reason.
