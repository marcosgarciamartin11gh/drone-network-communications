# Drone network communications — UC3M final-year project

Final-year project (BSc in Telecommunications Technologies Engineering, Universidad Carlos III de Madrid) on the communications of the multi-drone network at UC3M's MASI lab.

*Versión en español: [README.es.md](README.es.md)*

## Scope

The project has three blocks:

1. **Wi-Fi mesh simulation:** model and simulate the drones' 802.11s Wi-Fi mesh (2.4 GHz) in ns-3 (C++).
2. **4G/5G gateway:** a ground control station that connects the mesh to external networks over 4G/5G.
3. **LoRa backup link:** LoRa (EU868, 868 MHz) as a parallel or backup network to the Wi-Fi mesh, carrying low-rate MAVLink traffic (telemetry, commands, waypoints). It runs as LoRa point-to-point or mesh, **not** LoRaWAN.

## Current status

- Block 3 hardware: four Heltec WiFi LoRa 32 V3 boards (ESP32-S3 + SX1262).
- `firmware/validacion_v3`: node validation firmware, ported from LilyGO's EU868 test, with CRC enabled and RSSI/SNR logging.
- All four nodes (N1–N4) passed the first validation phase. Next step: link tests between nodes.

## Repository structure

```
firmware/   PlatformIO projects
  validacion_v3/   validation firmware for the Heltec WiFi LoRa 32 V3
tools/      Python scripts: serial reading, logging, MAVLink bridge
analysis/   processing and plots
data/       raw measurements (CSV), never edited by hand
docs/       notes, hardware details, decision log
```

## Radio constraints (EU868)

Enforced in the firmware with `static_assert` and duty-cycle control:

- Sub-band 868.0–868.6 MHz, centre frequency 868.1 MHz, 125 kHz bandwidth.
- 13 dBm conducted power.
- Minimum interval between transmissions = 120 × time on air (≈ 0.83 % duty cycle).

## Build

Requires [PlatformIO](https://platformio.org/). Library versions are pinned in `platformio.ini` for reproducible builds.

```
cd firmware/validacion_v3
pio run                 # build
pio run -t upload       # flash the board
pio device monitor      # serial monitor at 115200 baud
```

## License and third-party code

This repository does not have its own license yet. Code derived from LilyGO keeps its MIT license: see `firmware/validacion_v3/NOTICE.md`.

## Author

Marcos García Martín — [LinkedIn](https://www.linkedin.com/in/marcos-garcia-martin-telecom)
