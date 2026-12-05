# Collision · User Manual

[Français](MANUEL-FR.md)

Collision turns two clocks or trigger patterns into rhythmic events. Patch one source into `CLK` and the other into `RST`. Each rising edge counts as a hit. In Collision, `RST` is the second rhythm input.

## First patch

1. Patch two independent clocks, **120 BPM into `CLK`** and **121 BPM into `RST`**, at one trigger per quarter note. Start them together.
2. Leave the meeting window at **20 ms**.
3. Patch all six outputs to trigger inputs, using the table as a starting point.

| Output | Fires when | Suggested voice |
|---|---|---|
| 1 · Meeting | Two hits meet within the window | Short cymbal |
| 2 · CLK alone | An isolated hit on `CLK` | Kick |
| 3 · RST alone | An isolated hit on `RST` | Rimshot |
| 4 · CLK first | A meeting where `CLK` arrives first | High tom panned left |
| 5 · RST first | A meeting where `RST` arrives first | Low tom panned right |
| 6 · Event | One trigger per meeting or isolated hit | Closed hi-hat |

As the two clocks draw closer, the kick and rimshot give way to the cymbal. The toms let you hear which clock pulls ahead. At these tempos, the two pulse trains realign roughly once a minute.

## Encoder and display

- **Turn** to set the window from **2 to 50 ms** in **1 ms** steps. It returns to **20 ms** at power-up. An open window keeps the setting in effect when its first edge arrived.
- **Press** to open diagnostics. Press again to return home. The six tiles on the home screen briefly invert when their outputs fire.
- The `s0ca` splash screen stays up for about **1.4 seconds** at power-up. The inputs are active during this screen.

## Output timing

The first edge opens the window. An edge from the other input can join it up to and including the end of the window. If several edges are eligible, Collision chooses the oldest. Each edge is used once.

Outputs fire at the end of the window. With **20 ms** set, a `CLK` edge at 0 ms followed by `RST` at 7 ms fires **1, 4 and 6 at 20 ms**. Two edges with the same timestamp fire **1 and 6** only.

## Diagnostics

- **6 SKIP** and **1-5 SKIP** count skipped pulses. Each jack goes high for **2 ms**, then stays low for at least **1 ms**. If two events are due less than **3 ms** apart on the same jack, the second pulse is skipped. Other jacks operate independently.
- **OVF** counts overflows. Collision clears pending events, lets pulses already in progress finish and shows **WAIT**. Processing resumes on the first edge after a full window with no hits on either input. Each new edge during the wait restarts the silence interval.
- **FILE MAX** shows peak use of the **32-slot** capture queue since power-up.

## Installation

1. Disconnect Eurorack power before connecting the Nano over USB.
2. In the Arduino IDE, install **Adafruit GFX Library** with its dependencies and **Encoder** by Paul Stoffregen.
3. Open [ARYTHMATIK_Collision.ino](ARYTHMATIK_Collision.ino) from the complete sketch folder. Select **Arduino Nano**, the USB port, and either **ATmega328P** or **ATmega328P (Old Bootloader)** for your board, then upload.

For command-line builds and logic analyzer tests, see the [technical README](README.md).
