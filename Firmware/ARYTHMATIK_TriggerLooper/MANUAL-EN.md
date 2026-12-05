# Trigger Looper User Manual

[Manuel français](MANUEL-FR.md) · [Project README](README.md)

Trigger Looper turns the A‑RYTH‑MATIK into a **six-track trigger looper**. Patterns A and B have independent lengths of 1–32 steps. Both default to 16 steps, one bar in 4/4 at four steps per beat.

## First patch

| Jack | Connection |
|---|---|
| `OUT 1` through `OUT 6` | Trigger inputs on six voices, envelopes, or other destinations. One output per track. |
| `CLK` | External clock in `EXT` mode. Each rising edge advances one step. |
| `RST` | 0–5 V triggers to record hits during a take or request a fill during playback. |

1. Connect `OUT 1` to a kick voice's trigger input. At power-up the module waits for an external clock on pattern A.
2. To play without an external clock, hold the encoder, turn it one detent clockwise, and release. Click **Source** to select `INT`, then choose **Back**. The internal tempo starts at 120 BPM.
3. Select track 1, click to arm it, and wait for `REC`. Tap four hits, one per beat. The loop plays them back starting at the next step 1.

The menu also has **Tempo** (40 to 240 BPM), **Stop**, and **Start**. Stop silences the outputs and rewinds the playhead. Start plays step 1 immediately in `INT` or on the next `CLK` edge in `EXT`. The clock LED follows the active source. In `INT`, signals on `CLK` are ignored.

## Encoder controls

| Gesture from the main screen | Action |
|---|---|
| Turn | Select a track. The `>` arrow marks your selection. |
| Short click | Arm a one-loop take. |
| Hold for about one second, then release | Arm a continuous overdub. Use the same gesture during the overdub to end the take. |
| Hold for at least two seconds during playback, then release | Clear the selected track. |
| Hold and turn counterclockwise, then release | Open `MUTE`. |
| Hold and turn clockwise, then release | Open the hidden menu. |

If the encoder turns the wrong way, hold it and turn one detent counterclockwise to reach the hidden menu. Click **Encoder Normal** or **Encoder Reverse** to toggle the direction. The change takes effect immediately and is saved to EEPROM across power cycles.

## Record and undo a take

- **One-loop take.** Click to show `ARM`. Click again and release before step 1 to disarm. At step 1, `REC` appears. Tap the encoder or send triggers to `RST`. Hits appear as hollow cells and join the pattern at the end of the loop.
- **Continuous overdub.** Hold for about one second and release to show `ARM+`. At step 1, `DUB` appears. Add hits for as many loops as you like. Each new step plays the next time the playhead reaches it. Hold for another second and release to finish and save. Playback continues from the same position.
- **Undo an overdub.** In the menu, **Undo overdub** shows the affected pattern and track. It removes the steps added by the last overdub that changed the pattern. It preserves the original notes and any steps you worked on afterward. One take can be undone. The undo history clears at power-up.

The looper quantizes a hit to the current or next step according to which half of the clock interval it falls in. After just one clock edge, it uses the current step. Multiple hits on the same step activate the same cell. A standard output trigger lasts about 10 ms. In `EXT`, allow at least 12 ms between clock edges so the outputs have time to go low.

## Place steps and ratchets

1. Select a track, open the hidden menu, and click **Edit track N**.
2. Turn to move the outline across the pattern. The screen shows steps 1–16 and 17–32 on separate pages. It follows the cursor in the editor and the playhead during playback. Click to toggle the outlined step. A filled cell is active.
3. On a step, hold the encoder and turn to open its ratchet settings. Turn to choose **Hits** (1 to 16). Click to move to **Spread** (25, 50, 75, or 100% of the step), then to the **curve** (**Even** or **Accelerating**). Click again to return to the grid.
4. Hold for about one second and release to exit and save. You can edit with the clock stopped or with nothing patched to `CLK` or `RST`.

A shorter spread puts the hits closer together. With the accelerating curve, the intervals get shorter as the roll progresses. Two hits have only one interval, so both curves sound the same. In `EXT`, ratchets use the last measured step duration. The first clock edge plays a single hit. An early clock edge cuts the current roll short. If the spread does not allow at least 0.75 ms between all hits, the looper plays fewer of them.

## Live performance

### Direct mutes

Hold the encoder and turn counterclockwise to open `MUTE`. Turn to select a track and click to mute or unmute its output. An inverted track number indicates a mute. Muting also cuts off a ratchet in progress. An unmuted track plays from its next active step.

Hold for about one second and release to return to the main grid. Mutes follow the outputs across A, B, and fills. They stay active after you leave the mute screen and reset at power-up.

### A/B patterns and fills

- **Set the length.** In **Patterns A/B**, click **Length A** or **Length B** to choose which pattern to edit while playback continues. Turn to choose 1–32 steps, then click to save. The change takes effect the next time that pattern reaches step 1. Shortening a pattern hides later steps. Extending it restores them.
- **Switch patterns.** In **Patterns A/B**, click **Play A** or **Play B**. The switch happens at the next step 1 of the entire loop. It takes effect immediately while stopped or before the first clock edge.
- **Create a variation.** Select **Copy A>B** or **Copy B>A**, hold for about one second, and release. Copying replaces the length, all six tracks, and the ratchets in the destination pattern.
- **Play a fill.** In `PLAY`, a trigger on `RST` queues a fill for the next step 1. With all six tracks selected, the alternate pattern plays for its full length. The main pattern then restarts at step 1. The display shows `FILL+` while queued and `FILL` during playback. A fill needs at least one note within the alternate pattern's length on a selected track. Triggers received during the fill are ignored until the main pattern returns.
- **Fill selected tracks.** In **Patterns A/B → Fill tracks**, turn to select a track and click to toggle it. An underline marks tracks that borrow notes and ratchets from the alternate pattern for one loop. The other tracks keep playing the main pattern. Hold the encoder and release to go back. Partial fills require A and B to have equal lengths. Select all six for full fills with independent lengths, or deselect all six to turn fills off. Selection resets to all six at power-up. A fill already playing keeps its selection until the loop ends.

During a take, `RST` records hits. Arming a take cancels any queued fill or pattern switch.

### A/B test patch

Set the clock to `INT` at 120 BPM and use 16 steps for both patterns. Patch `OUT 1` to a kick, `OUT 2` to a snare or clap, `OUT 3` to a closed hi-hat, and a manual trigger source to `RST`. Program A, copy A to B, and edit B as shown.

| Voice | Pattern A | Variation B |
|---|---|---|
| Kick | 1, 5, 9, 13 | Same steps |
| Snare | 5, 13 | Add 14 and 16 |
| Hi-hat | 3, 7, 11, 15 | Step 15 at **4 hits, 50%, Accelerating** |

1. Return to A. Send a trigger to `RST` around step 8. B plays for one loop from the next step 1, then A resumes.
2. While on A, select **Play B** partway through a loop. B starts at step 1 and stays active. The roll repeats every bar.
3. Open `MUTE` and mute the kick. Switch patterns or trigger a fill. The kick stays silent until you unmute it.
4. Return to A and add a kick on step 3 in B only. Select tracks 2 and 3 in **Fill tracks**, then trigger a fill. The snare and hi-hat play their variations while the kick stays on A, with no hit on step 3.

## Save and clear patterns

A and B save separately to EEPROM with their lengths, tracks, and ratchets. Changing the length, finishing a take, leaving the editor, copying, clearing, or undoing a take saves the affected pattern. At power-up, the looper loads A and B, selects A, and starts in `EXT`. Earlier saves are imported at 16 steps into their original patterns. Saves from single-pattern versions are loaded into A. If power is cut during a write, the module can recover the previous save.

- **Clear one track.** Select it on the main screen, hold the encoder for at least two seconds, then release.
- **Clear the active pattern.** In the menu, select **Clear A (2 s)** or **Clear B (2 s)**. Hold for at least two seconds and release. The cleared pattern is saved automatically.

## Install the firmware

Disconnect Eurorack power before connecting the Nano over USB. Open [ARYTHMATIK_TriggerLooper.ino](ARYTHMATIK_TriggerLooper.ino) in the Arduino IDE and install **Adafruit GFX Library** and **Encoder** (Paul Stoffregen). Select **Arduino Nano**, choose **ATmega328P** or **ATmega328P (Old Bootloader)** to match the board, then upload. The LGT8F328P variant is pending validation. [Modulove flashing guide](https://dl.modulove.de/module/arythmatik/)

To compile with Arduino CLI, run this from the repository root.

```sh
arduino-cli compile --fqbn arduino:avr:nano:cpu=atmega328 ARYTHMATIK_TriggerLooper
```
