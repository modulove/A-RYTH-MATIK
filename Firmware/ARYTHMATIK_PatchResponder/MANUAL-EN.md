# Patch Responder — V1 Manual

[Manuel français](MANUEL-FR.md) · [Overview](README.md)

A rising edge on `CLK` starts a four-step phrase. Each step triggers an external module and waits for a rising edge on `RST` before advancing. The fourth return triggers the end-of-phrase output.

| Jack | Function |
|---|---|
| `CLK` | Starts a phrase. Clock edges are ignored while the phrase is active or a fault is present. |
| `RST` | Receives the external module’s return, such as the end-of-cycle (`EOC`) pulse of an AD envelope or a burst. |
| `OUT 1` | Sends a trigger at every step. |
| `OUT 2` to `OUT 5` | Mark the start of steps 1 to 4, respectively, alongside `OUT 1`. |
| `OUT 6` | Triggers when the fourth return is accepted. |

Triggers are about 5 ms long. During playback, the OLED shows the current step in large type above four markers. A thick outline marks the current step, and filled markers show accepted returns. Press the encoder to clear a fault.

## First patch

1. Connect `OUT 1` to an AD envelope’s trigger input and its `EOC` output to `RST`. Send an oscillator through a VCA controlled by the envelope.
2. Send one pulse to `CLK`. Listen for four hits and check that the LEDs for outputs 2 through 5 light in order. The output 6 LED lights on the last return. Adjust the envelope decay to hear the spacing change.
3. Unplug the return cable and start another phrase. After 2 s, the display reads `NO RETURN` and output 6 stays low. Reconnect the return, press the encoder, then send another pulse to `CLK` to start at step 1.
4. Replace the EOC with a test source and send two return edges 5 ms apart. Check that the pair advances the phrase by one step.

After an accepted return, the firmware ignores edges on `RST` for 10 ms and waits for `RST` to go low before triggering the next step. The same guard interval applies after the fourth return, before `CLK` can start another phrase. A duplicate that arrives after the next trigger can count as that step’s return.

If `RST` is already high at the start, the first trigger waits for it to go low. If it stays high for 2 s at the start or after an accepted return, the display reads `RST HIGH`. Press the encoder when prompted by `Press to rearm`. If the input is still high, the display reads `Waiting for RST low` until it goes low. The next `CLK` edge starts at step 1.

## Build and upload

In the Arduino IDE, open `ARYTHMATIK_PatchResponder.ino` and select **Arduino Nano** and **ATmega328P**. Install **Adafruit SSD1306** with its dependencies and select the module’s port. If the Nano uses the older bootloader, choose **ATmega328P (Old Bootloader)**.

~~~sh
arduino-cli compile --fqbn arduino:avr:nano:cpu=atmega328 ARYTHMATIK_PatchResponder
arduino-cli upload --fqbn arduino:avr:nano:cpu=atmega328 --port NANO_PORT ARYTHMATIK_PatchResponder
~~~

For the old bootloader, replace `atmega328` with `atmega328old` in both commands.
