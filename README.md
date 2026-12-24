# Deskpet

A small 3D-printed desk pet with cat ears, an animated OLED face and a lot of feelings. It asks for pets, purrs when it gets them, sulks when it is ignored and gets properly angry if you poke it when it did not ask.

![The finished Deskpet in white and black, front and back](docs/images/deskpet.jpg)

## What it does

| You do this | It does this |
| --- | --- |
| Touch it when it asks for pets | Overjoyed: hearts, hops and purring |
| Ignore it | Asks more desperately each round, until it breaks down crying |
| Keep petting it while it cries | Slowly calms down as the heart on screen fills up |
| Touch it when it did not ask | Surprised three times, then angrier with every poke, until it spins with rage |
| Leave it alone when it is angry | Cools down one step at a time |
| Shake it | Counts as an uninvited poke |
| Pick it up and tilt it | The face leans along, then it gets uneasy and annoyed |
| Rock it gently | Counts as petting |

## Components

### Electronics

| Component | Qty | What it is for |
| --- | --- | --- |
| ESP32 development board (classic ESP32) | 1 | Runs everything |
| SH1106 OLED display, 128 x 64, I2C | 1 | The face |
| MAX98357A I2S amplifier module | 1 | Drives the speaker |
| Small speaker, 4 to 8 ohm | 1 | Chirps, purrs and growls |
| MPU6500 accelerometer and gyro module | 1 | Senses shaking, tilting and rocking |
| Small DC vibration motor | 1 | Buzzes when it is angry |
| NPN transistor or logic-level MOSFET | 1 | Switches the motor |
| 1k resistor | 1 | Between GPIO 32 and the transistor |
| Diode | 1 | Across the motor, to protect the transistor |
| Conductive touch pad (the copper heart on top) | 1 | Where you pet it |
| Hook-up wire | - | Connections |
| USB cable to suit your board | 1 | Power and programming |

The MPU6500 is optional. If the sketch does not find it at start-up, the pet runs without the motion features.

### 3D-printed parts

| Part | Qty |
| --- | --- |
| Body, with feet, screen window and speaker grille | 1 |
| Top cover | 1 |
| Ears | 2 |

## Wiring

| From | To ESP32 |
| --- | --- |
| OLED SDA | GPIO 21 |
| OLED SCL | GPIO 22 |
| MPU6500 SDA | GPIO 21 (shared with the OLED) |
| MPU6500 SCL | GPIO 22 (shared with the OLED) |
| MPU6500 AD0 | GND (sets address `0x68`) |
| MAX98357A BCLK | GPIO 26 |
| MAX98357A LRC | GPIO 25 |
| MAX98357A DIN | GPIO 27 |
| Touch pad | GPIO 13 |
| Motor transistor base or gate | GPIO 32, through the 1k resistor |

Power the MPU6500 from 3V3. Check the voltage markings on your OLED, amplifier and motor before connecting them. All grounds must be joined together.

**Never connect the motor straight to a GPIO pin.** Drive it through the transistor, with the diode across the motor and its striped end on the motor's positive side.

## Printing

[`hardware/deskpet.gcode.3mf`](hardware/deskpet.gcode.3mf) has all the parts on one plate, already sliced.

![The print plate, with the body, top cover and two ears](docs/images/print-plate.png)

| Setting | Value |
| --- | --- |
| Printer | Bambu Lab A1, 0.4 mm nozzle |
| Material | PLA, about 32 g |
| Layer height | 0.2 mm |
| Infill | 15% grid |
| Supports | Tree (auto) |
| Bed | Textured PEI plate |
| Estimated time | About 1 h 20 min |

This file is sliced for the A1 only. It contains no editable 3D model, so do not send it to a different printer.

## Uploading the firmware

1. Install the [Arduino IDE](https://www.arduino.cc/en/software).
2. In Boards Manager, install **esp32 by Espressif Systems**, version 3.x. Version 2.x will not work.
3. In Library Manager, install **Adafruit GFX Library** and **Adafruit SH110X**, with their dependencies.
4. Open [`firmware/Deskpet/Deskpet.ino`](firmware/Deskpet/Deskpet.ino).
5. Select your ESP32 board and port, then click Upload.
6. Keep the pet still and upright while it starts. It learns its resting position then.

## Testing and tuning

Open the Serial Monitor at **115200 baud**, set the line ending to **Newline**, and type a command:

| Command | What it does |
| --- | --- |
| `help` | Lists all commands |
| `dbg` | Reports on every connected part |
| `test-screen` | Draws test patterns |
| `test-sound` | Plays a chirp |
| `test-motor` | Runs the motor at three strengths |
| `test-gyro` | Checks the motion sensor |
| `test-touch` | Watches the touch pad and suggests a threshold |
| `value` | Shows live gyro, motor and touch readings |
| `set-touch N` | Changes the touch threshold until the next restart |
| `cal-gyro` | Learns the resting position again |

If touch does not respond properly, run `test-touch`, try the suggested number with `set-touch`, then save it as `touchThreshold` in the sketch.

Volume, patience, how often it asks for pets and other settings are under **KNOBS TO PLAY WITH** near the top of the sketch.

## Files

```
firmware/Deskpet/Deskpet.ino    Arduino sketch
hardware/deskpet.gcode.3mf      Sliced print file for the Bambu Lab A1
docs/images/                    Pictures used in this README
```
