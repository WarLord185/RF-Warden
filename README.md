## RF-Warden

A low-cost, portable, passive wireless threat detector for Wi-Fi (2.4 and 5 GHz) and sub-1 GHz (433 MHz and 902 to 928 MHz), built on ESP32.

> **Status: design phase.** This is a final-year Computer Engineering project at the University of Trinidad and Tobago. The features below are planned unless marked as working.

## Working now

Early bench prototype on an ESP32-C6 (2.4 GHz only):

- Lists nearby networks on an ST7735S display, with touch-button navigation
- Logs frames from a selected access point to microSD for Wireshark (lab use only)

## Planned features

- Rogue and evil-twin access point detection
- Deauthentication flood detection
- Sub-GHz interference and fixed-code remote detection
- Cross-band alert correlation
- Touch display and self-hosted HTTPS dashboard with role-based, two-factor login
- Encrypted LoRa alerts to a base station
- English and Spanish, light and dark themes, Basic and Advanced views

## Architecture

```
ESP32-C5 (Wi-Fi 2.4/5 GHz) --UART--+
CC1101 (433 MHz) -----------SPI----+--> ESP32-S3 --> Display and buzzer
CC1101 (902-928 MHz) -------SPI----+               --> HTTPS dashboard
                                                   --> microSD logs
                                                   --> LoRa base station
```

## Hardware

| Part | Role |
|---|---|
| ESP32-S3-DevKitC-1U-N16R8 | Controller |
| Seeed XIAO ESP32-C5 | Wi-Fi sensor |
| 2 x CC1101 | Sub-GHz receivers |
| Core1262-HF (SX1262) | LoRa alerts |
| 2.8" ILI9341 with XPT2046 | Touch display |
| DS3231, microSD, 18650 cell | Clock, storage, power |

Firmware targets ESP-IDF 5.5 or later.

## Roadmap

- [ ] Phase 1: planning and design
- [ ] Phase 2: build, test and evaluate

## Responsible use

The sensing radios only receive. The project includes no jamming, deauthentication or replay functions, and the deployed firmware is designed not to decode message content or store raw client identifiers. Test only with equipment you own or have written permission to test, and follow your local laws.

## License

To be confirmed. All rights reserved until a license file is added.

## Author

Shastri Baboolal
