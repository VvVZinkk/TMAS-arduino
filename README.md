# Wire overheating alert (Arduino Uno)

This device watches one electrical wire and warns people nearby when the wire gets **too hot** or carries **too much current**.

| State | When | Light | Sound |
|---|---|---|---|
| SAFE | Everything is below the limits | Green | None |
| WARNING | Wire at 45 °C, or current at 80 % of the limit | Yellow | One beep every 2 s |
| DANGER | Wire at 60 °C, or current at the limit | Red, blinking | Siren |
| FAULT | The heat sensor is missing, or the clamp circuit is wired wrongly | Yellow, blinking | Two short beeps every 5 s |

A reading must stay high for 3 seconds before the alarm starts, so a motor starting up does not trigger it.

![The four screens](docs/screens.png)

## Safety first

- **Never cut, strip or open a mains wire, and never connect mains power to the Arduino or breadboard.** Both sensors work from outside the insulation.
- The clamp must go around **one** wire (live *or* neutral). Around a whole cable it reads about zero. Use a ready-made AC line splitter, or ask a teacher or electrician to prepare the wire.
- Fit the 33 Ω resistor **before** clamping a live wire. An SCT-013-000 without it can produce a high voltage.
- This is a warning device for learning. It does not replace a circuit breaker or a smoke alarm.

## Parts

You already have: Arduino Uno, SCT-013-000, DS18B20, potentiometer, SSD1306 OLED (I2C), 3 LEDs, buzzer, 2 pushbuttons.

You also **need** these small parts:

| Part | Quantity | Why |
|---|---|---|
| 33 Ω resistor | 1 | Turns the clamp's current into a voltage |
| 10 kΩ resistor | 2 | Holds the clamp signal at 2.5 V, because the Uno cannot read negative voltage |
| 10 µF capacitor | 1 | Keeps that 2.5 V steady |
| 4.7 kΩ resistor | 1 | Needed by the DS18B20 data wire |
| 220 Ω resistor | 3 | Protects the LEDs (330 Ω is also fine) |
| Breadboard and jumper wires | 1 set | |
| 3.5 mm audio jack socket | 1 | Lets you plug in the clamp without cutting its cable |

Worth adding, most useful first:

1. **More DS18B20 sensors.** The code already supports up to 4 on the same pin, so you can watch several wires or plugs. It shows the hottest one. Choose the waterproof metal-tip type, which is easy to tape to a wire.
2. **An AC line splitter**, for clamping one wire without opening a cable.
3. **An ESP32 instead of the Uno**, only if you want phone alerts. It needs different wiring and code.

**Skip a mains voltage sensor (such as ZMPT101B).** It must be connected directly to mains, which is dangerous, and overheating comes from current, not from a change in voltage. The watts on the screen are an estimate that assumes 220 V.

## Wiring

![Everything assembled](docs/assembled.png)

The same connections as a simple diagram:

![Wiring](docs/wiring.png)

| Part | Uno pin |
|---|---|
| DS18B20 data | D2, plus 4.7 kΩ to 5V |
| TEST button | D3, other side to GND |
| MUTE button | D4, other side to GND |
| Green, yellow, red LED | D5, D6, D7, each through 220 Ω |
| Buzzer + | D8 |
| Clamp circuit | A0 |
| Knob, middle pin | A1 |
| OLED SDA, SCL | A4, A5 |

Tape the DS18B20 tightly against the **outside** of the insulation. Good places are near a plug or an extension-cord socket, where loose contacts get hot.

## Upload the code

1. In the Arduino IDE, open `wire_alert/wire_alert.ino`. Keep `alarm_logic.h` in the same folder.
2. In **Library Manager**, install **OneWire**, **DallasTemperature** and **U8g2**.
3. Choose **Arduino Uno** and your port, then press **Upload**.

If the screen stays blank but the lights work, check the SDA and SCL wires. Some 1.3 inch screens use an SH1106 chip: in the code, change `U8G2_SSD1306_128X64_NONAME_1_HW_I2C` to `U8G2_SH1106_128X64_NONAME_1_HW_I2C`.

## Use it

- **Knob:** sets the current limit, from 2 A to 16 A. Use the lowest rating printed on the wire, plug or extension cord.
- **TEST, short press:** all lights and the buzzer for 3 seconds.
- **TEST, hold 3 seconds:** demo mode on or off.
- **MUTE:** silences the buzzer for 2 minutes. The light stays on, and the sound returns early if things get worse.

## Show it safely in class

You don't need mains power for the presentation.

1. Hold TEST for 3 seconds. The screen shows DEMO, and the knob now pretends to be the clamp (0 to 20 A, with a 10 A limit).
2. Turn the knob up slowly. You get a warning at 8 A and danger at 10 A.
3. Turn it down, then dip a **waterproof** DS18B20 in warm water. You get a warning at 45 °C and danger at 60 °C. Water at 60 °C can burn skin.
4. Unplug the DS18B20 to show the FAULT state.

## Try it in Wokwi

1. Create a new Arduino Uno project on [wokwi.com](https://wokwi.com).
2. Copy `wire_alert.ino` into `sketch.ino`, copy `diagram.json` over the existing one, and add `alarm_logic.h` and `libraries.txt` as new files.
3. Press play. Click the DS18B20 to change its temperature.

Wokwi has no SCT-013, so a second knob replaces it. Leave that knob in the middle and use demo mode.

## Calibrate

Compare with a plug-in power meter, using something large such as a kettle. If the meter says 8.0 A and the screen says 7.6 A, set `CALIBRATION` to 8.0 / 7.6 = 1.05. This clamp is made for up to 100 A, so readings below about 1 A are rough.

## Graphs for your report

Open the Serial Monitor at 9600 baud. It prints one line per second: time, temperature, current, limit, state and mode. Paste it into a spreadsheet to make a graph.

## How it works

- Current heats a wire: heat = current² × resistance. Double the current makes four times the heat.
- A **loose plug** can get hot at a normal current, and an **overload** can be spotted before the wire is hot. That is why the project measures both.
- Ordinary PVC wire is usually rated for about 70 °C inside. The outside is cooler than the metal, so the alarm starts earlier, at 60 °C. Check the rating printed on your cable. You can change all limits at the top of `wire_alert.ino`.
- The decision rules are in `alarm_logic.h`, separate from the hardware code.

**Limits of the design:** it only feels heat where a sensor touches, and it cannot tell if the clamp has been unplugged or left open. In that case it reads 0 A.
