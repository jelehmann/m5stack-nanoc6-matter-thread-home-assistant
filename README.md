# M5Stack NanoC6 — Matter over Thread for Home Assistant

### Switch relays (M5Stack 2-RELAY), RGB, LED, button & temperature — no cloud, no hub

Firmware that turns an **M5Stack NanoC6 (ESP32-C6, 4 MB flash)** into a **Matter-over-Thread**
device and exposes it in **Home Assistant** as **six entities** from a single Matter node.

> **The only open-source firmware that switches real low-voltage loads from Home Assistant over
> Matter using the [M5Stack 2-RELAY](https://docs.m5stack.com/en/unit/2-Relay) unit on the
> NanoC6.** No cloud, no vendor hub, no Zigbee bridge — native **Matter over Thread**. Already
> own an **M5Stack NanoC6 (ESP32-C6)** and want **relays, an RGB light, a button, and a
> temperature reading in Home Assistant**? Flash this firmware and commission it over Thread.

Built with **ESP-IDF + esp-matter** (not PlatformIO/Arduino) and modelled on
`esp-matter/examples/light`. Verified end-to-end on real hardware and commissioned into Home
Assistant.

**Keywords:** M5Stack NanoC6 · ESP32-C6 · Matter · Thread · Home Assistant · matter-over-thread ·
M5Stack 2-RELAY · relay control · WS2812 RGB · smart home · home automation.

---

## What you get

One Matter node → six Home Assistant entities:

| EP | Matter device type | HA entity | Hardware |
|---|---|---|---|
| 1 | On/Off Plug-in Unit (0x010A) | `switch` | relay on Grove-G1 (GPIO1) |
| 2 | Extended Color Light (0x010D) | `light` (color + brightness) | WS2812 RGB (GPIO20, power GPIO19) |
| 3 | Generic Switch (0x000F) | `event` | boot button (GPIO9); long press ≥ 5 s = factory reset |
| 4 | Temperature Sensor (0x0302) | `sensor` (°C) | internal die sensor — ⚠️ see [Status](#status--known-limitations) |
| 5 | On/Off Plug-in Unit (0x010A) | `switch` | relay on Grove-G2 (GPIO2) |
| 6 | On/Off Light (0x0100) | `light` | blue on-board LED (GPIO7) |

---

## The hardware — M5Stack NanoC6

A tiny ESP32-C6 dev board with an addressable WS2812 RGB LED, a blue status LED, a boot button,
an IR transmitter, a Grove HY2.0 port (2 GPIO), and USB-C (native USB-Serial-JTAG). The C6's
802.15.4 radio does **Thread** (and BLE for commissioning) on the same antenna as Wi-Fi 6.

Key point: **flash (4 MB) is the binding constraint**, not RAM; the six endpoints leave the
image ~12 % free and use up most of the practically available GPIOs. Full pinout, schematic
analysis, and SoC limits: **[doc/HARDWARE.md](doc/HARDWARE.md)**.

---

## Prerequisites

**Hardware**
- M5Stack NanoC6 (ESP32-C6FH4, 4 MB flash)
- A **Thread Border Router** (mandatory) — e.g. HA Connect ZBT-1 + OpenThread Border Router
  add-on, Apple TV/HomePod, or Google Nest Hub
- Home Assistant with the **Matter** and **Thread** integrations

**Build host**
- ESP-IDF **v5.4.1** + esp-matter (`main`), toolchain for `esp32c6`
- Linux (Ubuntu 24.04 base verified); macOS or WSL2 also work

> **Why not PlatformIO/Arduino?** The Arduino-ESP32 Matter library is precompiled **Wi-Fi-only**.
> Matter *over Thread* needs the self-configured connectedhomeip + OpenThread stacks, built only
> via `idf.py`. The single Wi-Fi↔Thread switch is one file:
> [`sdkconfig.defaults.esp32c6`](sdkconfig.defaults.esp32c6).

---

## Getting started

1. **Install the toolchain** → **[doc/SETUP.md](doc/SETUP.md)** (ESP-IDF v5.4.1, esp-matter,
   the `--no-host-tool` and fish/bash gotchas).
2. **Build, flash, generate pairing credentials, test, debug** → **[doc/QUICKSTART.md](doc/QUICKSTART.md)**.
3. **Commission into Home Assistant** → **[doc/HOME_ASSISTANT.md](doc/HOME_ASSISTANT.md)**.

Once the environment is active (`get_matter`), the short version is:

```bash
idf.py set-target esp32c6
idf.py build
idf.py -p /dev/ttyACM0 erase-flash
idf.py -p /dev/ttyACM0 flash monitor
```

…plus a `fctry` factory partition for valid pairing credentials — see
[doc/QUICKSTART.md §3](doc/QUICKSTART.md) and [doc/FACTORY_ATTESTATION.md](doc/FACTORY_ATTESTATION.md).

---

## Documentation

| Doc | Contents |
|---|---|
| [doc/SETUP.md](doc/SETUP.md) | One-time toolchain install (ESP-IDF + esp-matter) and its pitfalls |
| [doc/QUICKSTART.md](doc/QUICKSTART.md) | Config, pairing credentials, build / flash / test / debug with examples |
| [doc/HARDWARE.md](doc/HARDWARE.md) | NanoC6 specs, GPIO map, schematic analysis, SoC limits |
| [doc/HOME_ASSISTANT.md](doc/HOME_ASSISTANT.md) | Commissioning, entity mapping, BLE-vs-Thread, troubleshooting |
| [doc/FACTORY_ATTESTATION.md](doc/FACTORY_ATTESTATION.md) | Per-device DAC/attestation with `esp-matter-mfg-tool` (deep dive) |

---

## Project structure

```
M5Stack-NanoC6-matter/
├─ CMakeLists.txt              # top-level (from esp-matter/examples/light)
├─ partitions.csv             # 4 MB layout (nvs / ota_0 / ota_1 / fctry)
├─ sdkconfig.defaults         # base config + factory-attestation providers
├─ sdkconfig.defaults.esp32c6 # the Matter-over-Thread switch (OpenThread on, Wi-Fi off)
├─ main/
│  ├─ CMakeLists.txt
│  └─ app_main.cpp            # 6 endpoints + drivers (relays, RGB, LED, button, temp)
├─ README.md
└─ doc/                       # SETUP · QUICKSTART · HARDWARE · HOME_ASSISTANT · FACTORY_ATTESTATION
```

Generated / not committed (see `.gitignore`): `build/`, `sdkconfig`, `managed_components/`,
and `out/` (the mfg-tool output — **contains per-device DAC private keys, never commit it**).

---

## Status & known limitations

- ✅ **Working:** all six entities except the temperature value; commissioned and persisted in
  Home Assistant over Thread.
- ⚠️ **Temperature (EP4) shows "unavailable"** — an esp-matter provider-sync bug (the nullable
  `MeasuredValue` doesn't propagate to HA's data-model provider). Endpoint is correct and the
  value is logged on serial; left as-is on purpose. Details:
  [doc/HOME_ASSISTANT.md §6](doc/HOME_ASSISTANT.md).
- 💤 **IR transmitter (GPIO3) unused** — a Matter IR bridge is shelved because Matter has no IR
  device type, so it cannot plug into Home Assistant's infrared platform over Matter.

---

## Certification note

This firmware uses **test credentials** (test Vendor ID `0xFFF2` / PID `0x8001`, signed with the
connectedhomeip test PAA/PAI). It is **not a certified Matter product** — Home Assistant must run
with **"Test Net DCL" (`--enable-test-net-dcl`)** to accept it. Full certification (acceptance
without the test flag) requires a **CSA-assigned Vendor ID** and your own PAA/PAI/CD. Do not reuse
another vendor's real VID. See [doc/FACTORY_ATTESTATION.md](doc/FACTORY_ATTESTATION.md).

---

## Verified versions

| Component | Version |
|---|---|
| Host | Linux (Ubuntu 24.04 base) |
| ESP-IDF | v5.4.1 |
| esp-matter | `main` (2026-07) |
| RISC-V toolchain | `esp-14.2.0` (GCC 14.2) |
| Target | `esp32c6`, 4 MB flash |

> esp-matter `main` is a moving target; API names can change. For reproducibility, pin a tagged
> esp-matter release and its matching ESP-IDF version.

---

## License

Released under the [MIT License](LICENSE). It builds on Espressif's esp-matter and
connectedhomeip, which are licensed under Apache-2.0.

---

## Acknowledgements

Modelled on Espressif's [esp-matter](https://github.com/espressif/esp-matter) examples
(`light`, `generic_switch`, `sensors`). Built on
[connectedhomeip](https://github.com/project-chip/connectedhomeip) (the Matter SDK).
