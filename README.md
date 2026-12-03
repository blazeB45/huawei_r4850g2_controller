# Huawei R4850G2 CAN controller

A standalone controller for the Huawei R4850G2 48 V rectifier, built on an ESP32-C3 SuperMini and an MCP2515 CAN module. Rotate the encoder to set the output voltage and current limit; the supply follows over CAN. No PC needed.

For a version that also supports the Emerson R48-2000e, see the combined firmware repository.

## Features

- Set voltage and current limit with a rotary encoder
- Short click: switch between voltage and current editing
- Long press: save to ESP32 flash and, only if the PSU answers on CAN, to the PSU (offline values); the display shows `SAVED` or `NO PSU`
- Blinking `NC` when no CAN frame has been seen for 3 seconds
- Saved values load at boot (defaults on first boot: 56.8 V, 20 A)

## Hardware

- ESP32-C3 SuperMini
- MCP2515 CAN module, 8 MHz crystal
- 0.91" 128x32 SSD1306 OLED (I2C)
- Rotary encoder with push button

| Function | GPIO |
|---|---|
| MCP2515 SCK / MISO / MOSI / CS | 4 / 5 / 6 / 7 |
| OLED SDA / SCL | 8 / 9 |
| Encoder CLK / DT / SW | 2 / 3 / 0 |

The MCP2515 INT pin is not used.

## Build

Arduino IDE with the ESP32 board package, board `ESP32C3 Dev Module`. Libraries:

- `autowp/arduino-mcp2515`
- `U8g2`
- `Preferences` (included in the ESP32 core)

Open `huawei_r4850g2_controller/huawei_r4850g2_controller.ino` and upload.

## CAN protocol

125 kbit/s, 29-bit extended IDs. Values are 32-bit big-endian in bytes 4 to 7.

| Purpose | CAN ID | Data |
|---|---|---|
| Set value, PSU address 1 | `0x108180FE` | `01 CMD 00 00 V3 V2 V1 V0` |
| Set value, all PSUs | `0x108080FE` | same |
| Request data | `0x108040FE` | 8 zero bytes |
| PSU reply | `0x1081407F` | one signal per frame |

| CMD | Meaning | Raw value |
|---|---|---|
| `0x00` | Voltage, online (volatile) | volts x 1024 |
| `0x01` | Voltage, offline (stored in the PSU) | volts x 1024 |
| `0x03` | Current limit, online | amps x 20 |
| `0x04` | Current limit, offline | amps x 20 |

Online values are resent every second together with the data request. Offline values are written only on a long press. If the PSU does not react to address 1, try the broadcast ID `0x108080FE`.

## Notes

- Limits: 42 to 58.4 V in 0.1 V steps, 0.5 to 45 A in 0.5 A steps. 58.4 V is 3.65 V per cell on a 16S LiFePO4 pack. Adjust them at the top of the sketch for your battery.
- Serial output at 115200 prints received CAN frames occasionally, useful for debugging.

## Safety

This supply delivers real power at 48 V. Put an ideal diode or MOSFET on the PSU output so the PSU never sees the battery voltage, use a BMS, set voltage and current to the battery specification, and test on a resistive load first. At boot the controller sends the last saved voltage and current limit to the PSU.

## License

Choose a license (for example MIT) before publishing.
