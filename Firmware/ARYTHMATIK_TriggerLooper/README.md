# Trigger Looper (beta)

A six-track trigger looper: record hits live from the encoder or the `RST` input, or place them
step by step, with ratchets, live mutes and two patterns A/B with fills. It is a beta for
testing. Every release builds it too, for the [beta page](https://dl.modulove.io/arythmatik/beta/):
flash it from there.

Trigger Looper is by **Mathias (s0ca)**: [s0ca/A-RYTH-MATIK_CFW](https://github.com/s0ca/A-RYTH-MATIK_CFW)
(Trigger Looper v1.1.4), with a user manual in English and French. This version adds what all
A-RYTH-MATIK firmware share:

- **LGT8F328P boards:** one `.hex` runs on the Arduino Nano and on LGT8F328P boards.
- **Module setup:** the encoder direction and the panel orientation come from the module setup
  (see [Settings](#settings)), the same for every firmware.
- **Timing:** the internal clock and the ratchets run on hardware timer compares: every step and
  every ratchet hit at its exact time, and all six outputs switch at the same moment.

> **Beta b3.** The start screen shows `TRIGGER LOOPER`, `beta b3` and the detected chip for two
> seconds; the looper already runs behind it. New in b3: the track numbers use a small font, so
> they no longer touch in the grid, and a small `INT` label keeps the tempo apart from the step
> counter in the top line. New in b2 (from v1.1.4): the [RST mode](#rst-in-playback) (fill, reset
> or A/B switch), a selection bar in the menu, hints on the bottom line and step marks on the grid.

Patterns A and B have independent lengths of 1-32 steps. Both start with 16 steps, one bar in 4/4
at four steps per beat.

## First patch

| Jack | Connection |
|---|---|
| `OUT 1` to `OUT 6` | Trigger inputs of six voices, envelopes or other destinations. One output per track. |
| `CLK` | External clock in `EXT` mode. Each rising edge advances one step. |
| `RST` | 0-5 V triggers to record hits during a take, or during playback the action of the [RST mode](#rst-in-playback). |

1. Connect `OUT 1` to a kick's trigger input. At power-up the module waits for an external clock
   on pattern A.
2. To play without an external clock, hold the encoder, turn it one detent clockwise and release.
   Click **Source** to select `INT`, then choose **Back**. The internal tempo starts at 120 BPM.
3. Select track 1, click to arm it and wait for `REC`. Tap four hits, one per beat. The loop
   plays them back from the next step 1.

The menu also has **Tempo** (40 to 240 BPM), **RST** (see [RST in playback](#rst-in-playback)),
**Stop** and **Start**. A bar marks the selected menu row. Stop silences the outputs
and rewinds the playhead. Start plays step 1 at once in `INT`, or on the next `CLK` edge in `EXT`.
The clock LED follows the active source. In `INT`, `CLK` is ignored.

## Encoder controls

| Gesture on the main screen | Action |
|---|---|
| Turn | Select a track. A bar left of the track number marks it. |
| Click | Arm a one-loop take. |
| Hold about one second, release | Arm a continuous overdub. The same gesture during the overdub ends the take. |
| Hold at least two seconds during playback, release | Clear the selected track. |
| Hold and turn counterclockwise, release | Open `MUTE`. |
| Hold and turn clockwise, release | Open the menu. |

The bottom line shows the gestures that work at the moment: `<Mute`, `Hold+turn` and `Menu>` in
`PLAY`, and what a tap or a hold does while armed, recording or in `MUTE`. Short marks above and
below the grid show the current step.

If the encoder turns the wrong way, set its direction in the [module setup](#settings).

## Record and undo a take

- **One-loop take.** Click to show `ARM`. Click again and release before step 1 to disarm. At
  step 1, `REC` appears. Tap the encoder or send triggers to `RST`. Hits show as hollow cells and
  join the pattern at the end of the loop.
- **Continuous overdub.** Hold about one second and release to show `ARM+`. At step 1, `DUB`
  appears. Add hits over as many loops as you like; each new step plays the next time the
  playhead reaches it. Hold another second and release to finish and save. Playback goes on.
- **Undo an overdub.** In the menu, **Undo overdub** shows the pattern and track. It removes the
  steps added by the last overdub that changed the pattern, and keeps the original notes and any
  steps worked on afterwards. One take can be undone; the undo history clears at power-up.

A hit is quantized to the current or the next step, depending on which half of the clock interval
it falls in. After just one clock edge it goes to the current step. Several hits on one step give
one trigger. A trigger lasts about 10 ms: in `EXT`, allow at least 12 ms between clock edges.

## Place steps and ratchets

1. Select a track, open the menu and click **Edit track N**.
2. Turn to move the outline across the pattern. The screen shows steps 1-16 and 17-32 on two
   pages; it follows the cursor in the editor and the playhead during playback. Click to toggle
   the outlined step. A filled cell is active.
3. On a step, hold the encoder and turn to open its ratchet settings. Turn to choose **Hits**
   (1 to 16). Click for **Spread** (25, 50, 75 or 100 % of the step), click again for the
   **curve** (**Even** or **Accelerating**). One more click returns to the grid.
4. Hold about one second and release to leave and save. Editing works with the clock stopped or
   with nothing patched.

A shorter spread puts the hits closer together. With the accelerating curve the intervals get
shorter as the roll goes on; two hits have one interval, so both curves sound the same. In `EXT`,
ratchets use the last measured step length, and the first clock edge plays a single hit. An early
clock edge cuts a roll short. If the spread leaves less than 0.75 ms between the hits, fewer hits
play.

## Live performance

### Mutes

Hold the encoder and turn counterclockwise to open `MUTE`. Turn to select a track, click to mute
or unmute its output. An inverted track number marks a mute. Muting also cuts a ratchet in
progress; an unmuted track plays from its next active step. Hold about one second and release to
return to the grid. Mutes follow the outputs across A, B and fills, stay on after leaving the mute
screen and reset at power-up.

### A/B patterns and fills

- **Length.** In **Patterns A/B**, click **Length A** or **Length B** to set that pattern's
  length while playback goes on. Turn to choose 1-32 steps, click to save. The change takes
  effect when that pattern next reaches step 1. Shortening hides later steps; lengthening brings
  them back.
- **Switch.** In **Patterns A/B**, click **Play A** or **Play B**. The switch happens at the next
  step 1 of the whole loop, at once while stopped or before the first clock edge.
- **Variation.** Select **Copy A>B** or **Copy B>A**, hold about one second and release. The copy
  replaces the length, all six tracks and the ratchets of the other pattern.
- **Fill.** With **RST** set to **Fill**, a trigger on `RST` in `PLAY` queues a fill for the next step 1. With all six tracks
  selected, the other pattern plays for its full length, then the main pattern restarts at step 1.
  The display shows `FILL+` while queued and `FILL` while playing. A fill needs at least one note
  within the other pattern's length on a selected track. Triggers during the fill are ignored.
- **Fill tracks.** In **Patterns A/B > Fill tracks**, turn to a track and click to toggle it. An
  underline marks tracks that take notes and ratchets from the other pattern for one loop; the
  rest keep playing the main pattern. Hold and release to go back. Partial fills need A and B of
  equal length. All six selected give full fills with independent lengths, none turns fills off.
  The selection resets to all six at power-up.

During a take, `RST` records hits. Arming a take cancels a queued fill or pattern switch.

### RST in playback

In the menu, click **RST** to choose what a trigger on `RST` does in `PLAY`:

- **Fill** (the setting at power-up): queues a fill for the next step 1, see above.
- **Reset:** plays step 1 of the main pattern on the next clock step. In `EXT`, `RST` and `CLK`
  together play step 1 on that edge. Reset ends a running fill and cancels a queued fill or
  pattern switch. The display shows `RST+` until it takes effect.
- **A/B:** switches to the other pattern at the next step 1 of the whole loop. Several triggers
  before then queue one switch. While the step or ratchet editor is open, `RST` does not switch,
  so the edits stay on the selected pattern.

During `REC` or `DUB`, `RST` records hits in all three modes. A hit together with the clock edge
that starts an armed take lands on step 1. The RST mode is not saved: the module starts in **Fill**.

### A/B test patch

Clock `INT` at 120 BPM, **RST** on **Fill**, 16 steps for both patterns. `OUT 1` to a kick, `OUT 2` to a snare or clap,
`OUT 3` to a closed hi-hat, a manual trigger source to `RST`. Program A, copy A to B and edit B:

| Voice | Pattern A | Variation B |
|---|---|---|
| Kick | 1, 5, 9, 13 | Same steps |
| Snare | 5, 13 | Add 14 and 16 |
| Hi-hat | 3, 7, 11, 15 | Step 15 at **4 hits, 50 %, Accelerating** |

1. Back on A, send a trigger to `RST` around step 8. B plays for one loop from the next step 1,
   then A resumes.
2. On A, select **Play B** in the middle of a loop. B starts at step 1 and stays.
3. Open `MUTE` and mute the kick. Switch patterns or trigger a fill: the kick stays silent.

## Settings

- **Module setup:** hold the encoder button while switching the module on. The setup screen sets
  the encoder direction and the panel orientation (upside down: display turned, `CLK` and `RST`
  swapped, `OUT 1-3` swapped with `OUT 4-6`). It is saved for the whole module and shared by all
  A-RYTH-MATIK firmware.
- **Saving:** A and B are saved separately with their lengths, tracks and ratchets. Changing a
  length, finishing a take, leaving the editor, copying, clearing or undoing a take saves the
  pattern. At power-up the looper loads A and B, selects A and starts in `EXT`. If the power is
  cut during a save, the previous save is kept. Saves of Trigger Looper v1.1 (Nano) load as they
  are, saves of v1.0 are converted to 16 steps.
- **LGT8F328P boards:** their EEPROM is emulated in flash, and every save stops the chip for about
  46 ms. A save therefore waits for a quiet moment between two steps (no trigger playing, the next
  step at least 60 ms away), at most 2 s.
- **Clear one track:** select it on the main screen, hold the encoder at least two seconds, release.
- **Clear the active pattern:** in the menu, select **Clear A (2 s)** or **Clear B (2 s)**, hold at
  least two seconds and release. The cleared pattern is saved.

## License

Trigger Looper is licensed under the MIT license, Copyright (c) 2026 s0ca: see [LICENSE](LICENSE),
the license of the original in [s0ca/A-RYTH-MATIK_CFW](https://github.com/s0ca/A-RYTH-MATIK_CFW).
The changes in this version are MIT licensed too, like the rest of this repository (LICENSE in the
repository root).
