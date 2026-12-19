# rf-warden wiring (ESP32-S3-DevKitC-1 N16R8)

Numbers are GPIO numbers and match `controller/main/board.h`. All grounds joined. Logic is 3.3 V.

## Read before powering up
- **Antennas.** LoRa sending is off (`LORA_TX_ENABLED 0`). Turn it on only with an antenna on the Core1262.
- **RP-SMA is not SMA.** The pigtails you bought are RP-SMA. An ordinary SMA antenna (such as one from the CC1101 kits) will not connect properly to them. Use RP-SMA antennas on those pigtails.
- **CC1101 band.** Each module's RF parts are tuned for one band, whatever the listing says. Use a 433 MHz-matched module in the 433 slot and an 868/915 MHz one in the 915 slot. 3.3 V only.
- **Backlight.** Check the display board has a transistor on its LED pin before wiring it to GPIO14. If unsure, wire LED to 3V3 for now (the screen-off timer then does nothing).

## Display, touch and microSD (shared bus)

| Module pin | S3 GPIO |
|---|---|
| Display VCC / GND | 3V3 (or 5V if the board has its own regulator) / GND |
| Display CS | 10 |
| Display RESET | RST pin of the DevKit |
| Display DC (RS) | 9 |
| Display SDI (MOSI) | 11 |
| Display SCK | 12 |
| Display LED | 14 (see above) |
| Display SDO (MISO) | **not connected** |
| Touch T_CLK | 12 |
| Touch T_CS | 8 |
| Touch T_DIN | 11 |
| Touch T_DO | 13 |
| Touch T_IRQ | 18 |
| SD CS | 17 |
| SD SCK / MOSI / MISO | 12 / 11 / 13 |

SD card must be FAT32. SD modules with a regulator and level shifter usually need 5 V on VCC, and some never release MISO. If touch reads nonsense only with the SD module attached, that is the likely cause.

## Radios (second bus)

| Signal | CC1101 433 | CC1101 915 | Core1262-HF |
|---|---|---|---|
| VCC | 3V3 | 3V3 | 3V3 |
| SCK / CLK | 4 | 4 | 4 |
| MOSI (SI) | 5 | 5 | 5 |
| MISO (SO) | 6 | 6 | 6 |
| CS (CSN) | 7 | 16 | 2 |
| GDO0 | 15 | 1 | |
| GDO2 | n/c | n/c | |
| RESET | | | 42 |
| BUSY | | | 41 |
| DIO1 | | | 40 |
| RXEN | | | 39 |
| TXEN | | | 43 |
| DIO2 | | | not connected |

With one CC1101, wire it to the slot that matches its band. The other shows as missing.

**Antenna switch.** Sources disagree on the Core1262's RXEN/TXEN levels. The code follows a working RadioLib example (sending: RXEN low, TXEN high). Waveshare's text says the reverse. If LoRa range is very poor, set `LORA_RXEN_ON_TX` to 1 and compare.

## Wi-Fi sensor (XIAO ESP32-C6)

| XIAO | S3 GPIO |
|---|---|
| D5 (GPIO23, TX) | 47 |
| D4 (GPIO22, RX) | 21 |
| GND | GND |

Power each board from its own USB cable while testing.

## Not wired yet
- GPIO48 (SDA) and GPIO38 (SCL) are reserved for the DS3231, fuel gauge and PCF8574. GPIO38 also drives the on-board RGB LED on v1.1 boards, so move SCL if the LED causes trouble.
- Buzzer, status LED and recessed reset button go on the PCF8574. Until then, holding **BOOT** for 10 s (while running) starts the factory reset.
