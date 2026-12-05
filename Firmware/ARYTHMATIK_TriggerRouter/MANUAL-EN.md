# Trigger Router · User manual

[Français](MANUEL-FR.md)

Trigger Router distributes incoming hits across the six A‑RYTH‑MATIK outputs. Patch your trigger sequence into `CLK` and the outputs into voices, envelopes, or other trigger inputs. Each rising `CLK` edge is processed as one hit.

| Mode | Routing | Rising edge on `RST` |
|---|---|---|
| **Groups** | Each output plays 0–16 consecutive hits before passing to the next output. Zero skips the output. The default loop plays `1, 1, 2, 3, 3, 3`. | Return to the first enabled group. |
| **Steps** | A loop of 1–16 destinations advances one step per hit. Choose `OUT 1–6` or `-` for a rest. The default loop plays `1, 2, 3, 4, 5, 6`. | Return to step 1. |
| **Interval** | The time since the previous hit selects the output. The default upper bounds for outputs 1–5 are 35, 70, 120, 200, and 350 ms, respectively. A gap at or above 350 ms plays output 6. The thresholds are adjustable in 5 ms increments from 5 to 1000 ms and stay in ascending order. | Forget the previous hit. The first hit after a reset, mode change, or 10 s of silence plays output 6. |
| **Switch** | All hits go to the selected output. Set the number of outputs (1–6) and use **Route** to select a starting output. | Select the next output, wrapping to the first. |
| **Random** | Draw an output on each hit. Set each weight from 0 to 16. Zero disables the output, and a higher weight makes it more likely. All six weights start at 1. **No repeat** is enabled by default and prevents consecutive hits on the same output when two or more outputs are enabled. | Forget the last output and make it eligible for the next draw. |

When `RST` and `CLK` are detected together, `RST` takes effect before the hit.

With two enabled outputs and **No repeat** on, **Random** alternates between them after the first draw. Turn **No repeat** off to let the weights alone govern how often each voice plays.

- **Home** · Turn the encoder to change modes and click to open the settings for the current mode. **Last** shows the last destination, **Next** the upcoming destination, and **Gap** the last measured interval.
- **Settings** · Turn to select a row. Click to edit its value and click again to finish. Hold and release to go back home. Changes take effect while playing. Changing a group restarts playback at the first enabled group.
- **Global menu** · From Home, hold the encoder for about 0.6 s and release. Click **Encoder: Normal** or **Encoder: Reverse** to change direction. Hold and release again to return Home. Trigger routing continues while the menu is open.
- Settings, including encoder direction, last for the current session. At power-up the module restores the defaults and starts in **Groups** mode.

## First patch

Patch a drum pattern into `CLK` and connect three percussion voices to outputs 1–3. In **Groups**, the default pattern plays two hits on the first voice, one on the second, and three on the third. Send a trigger to `RST` at the start of each bar to restart the pattern. Switch to **Switch** to give each bar to a different voice.

## Installation

1. Download the Arduino ZIP from the [GitHub release](https://github.com/s0ca/A-RYTH-MATIK_CFW/releases/tag/trigger-router-v0.1.2) and extract it.
2. Disconnect Eurorack power before plugging the Nano into USB.
3. In the Arduino IDE, install **Adafruit GFX Library** and Paul Stoffregen’s **Encoder** through Library Manager. Accept the dependencies for Adafruit GFX.
4. Open [ARYTHMATIK_TriggerRouter.ino](ARYTHMATIK_TriggerRouter.ino) from the full sketch folder. Select **Arduino Nano**, the USB port, and either **ATmega328P** or **ATmega328P (Old Bootloader)** to match your board, then upload.

The **Trigger-Router-Nano.hex** release asset works with either bootloader. Set your flashing tool to match the board’s bootloader.

## Pulses

An isolated hit produces a pulse of about 3 ms. Closely spaced hits on the same output can shorten pulses to about 250 µs, with about 250 µs low between them. A hit arriving during this low interval is queued. Each output can hold up to eight queued hits. When the queue fills, an additional hit on that output is dropped.

The minimum pulse width depends on the receiving module. For full 3 ms pulses on the same output, allow at least 3.25 ms between rising edges plus a margin.

In **Interval** routes a gap exactly on a threshold to the next output. **Gap** displays the measurement in whole milliseconds.
