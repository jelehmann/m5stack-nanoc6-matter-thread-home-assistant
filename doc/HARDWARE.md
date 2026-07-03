# Hardware — M5Stack NanoC6 (ESP32-C6)

Everything this firmware relies on about the board: specifications, the GPIO map,
a verified schematic analysis, and the SoC constraints that shaped the design.

> **Board:** M5Stack NanoC6 · **SoC:** ESP32-C6FH4 (RISC-V single-core, 4 MB in-package
> flash) · USB-C (native USB-Serial-JTAG).
> **Primary sources:** [M5Stack NanoC6 docs](https://docs.m5stack.com/en/core/M5NanoC6) ·
> [NanoC6 schematic v0.0.1 (M5Stack)](https://docs.m5stack.com/en/core/M5NanoC6) ·
> [ESP32-C6 datasheet (Espressif)](https://www.espressif.com/sites/default/files/documentation/esp32-c6_datasheet_en.pdf).

---

## 1. Board specifications

| Item | Value |
|---|---|
| SoC | ESP32-C6FH4, RISC-V single-core @ up to 160 MHz, USB CDC |
| Flash | 4 MB (in-package, `FH4`) |
| Wi-Fi | 2.4 GHz Wi-Fi 6 (802.11ax), backward compatible b/g/n |
| Thread | Thread 1.3 (802.15.4) |
| Zigbee | Zigbee 3.0 (802.15.4) |
| Matter | Supported |
| RGB LED | 1× WS2812 (addressable) |
| IR | IR transmitter LED, range ~6.3 m @ 0°, ~0.8 m @ 45°, ~0.3 m @ 90° |
| Grove port | HY2.0-4P, 5 V @ 600 mA max (depends on USB supply) |
| USB | USB-C, device role, native USB-Serial-JTAG |
| Operating temperature | **0 – 40 °C (board spec)** — see §7.7 |

**Deep-sleep / ULP standby figures** (from the M5Stack spec, not used by this firmware
because it runs as a Full Thread Device, see §7.2): deep-sleep ~125 µA (USB), ULP ~252 µA (USB);
operating current in Wi-Fi mode ~106 mA.

### Download mode
Hold the **GPIO9 button while plugging in USB-C** to force ROM download mode. Normal
flashing over USB-Serial-JTAG does not require this (esptool triggers the reset itself).

### Grove HY2.0-4P connector pinout
| Wire | Signal |
|---|---|
| Black | GND |
| Red | 5 V (fused VBUS) |
| Yellow | G2 = GPIO2 |
| White | G1 = GPIO1 |

---

## 2. GPIO map (as used by this firmware)

| SoC pin | GPIO | Net | Schematic target | Firmware use |
|---|---|---|---|---|
| 7 | **GPIO1** | `GPIO1` | J1.IO1 (Grove) | **EP1** relay G1 (output, active-high) |
| 8 | **GPIO2** | `GPIO2` | J1.IO2 (Grove) | **EP5** relay G2 (output, active-high) |
| 9 | **GPIO3** | `GPIO3` | IR1 → R1 → GND | IR transmitter (**unused**, see §6) |
| 13 | **GPIO7** | `GPIO7` | LED1 → R9 → GND | **EP6** blue LED (output, active-high) |
| 14 | GPIO8 | `GPIO8` | R5 (10 kΩ) → 3V3 | strapping pin, not broken out |
| 15 | **GPIO9** | `GPIO9` | S1 → GND, R2 (10 kΩ) → 3V3 | **EP3** button (input, active-low) + boot |
| 16 | GPIO12 | `USB_D_N` | USB1 D− | USB-Serial-JTAG (`/dev/ttyACM0`) |
| 17 | GPIO13 | `USB_D_P` | USB1 D+ | USB-Serial-JTAG (`/dev/ttyACM0`) |
| 21 | GPIO16 | `UTX` | JP2 (U0TXD) | UART0 TX on test jumper |
| 22 | GPIO17 | `URX` | JP3 (U0RXD) | UART0 RX on test jumper |
| 24 | **GPIO19** | `RGBPWR` | U6.EN (load switch) | **EP2** WS2812 power-enable (active-high) |
| 25 | **GPIO20** | `RGB` | U2.DI (WS2812) | **EP2** WS2812 data line |

Free / interesting pins not used by the firmware: **GPIO3** (IR), **UART0** (GPIO16/17 via
JP2/JP3). GPIO0/GPIO1 are the 32 kHz crystal pins on the SoC — no 32 kHz crystal is fitted,
so GPIO1 is free (used here for relay G1).

---

## 3. Schematic analysis (verified against the firmware)

The board schematic splits into six blocks:

| Block | Parts | Function |
|---|---|---|
| **SoC** | U1 ESP32-C6FH4, X1 40 MHz, ANT1 + matching | Compute, RF front-end, clock |
| **Type-C** | USB1, R3/R4 (5.1 kΩ CC), D2–D5 (ESD), F1 (PPTC) | USB-C device port + power input |
| **LDO 3.3 V** | U3 BL8075CB5TR33, C6–C19 | 5 V → 3.3 V system rail |
| **RGB LED** | U6 AW35122 (load switch), U2 WS2812, C5 | switchable RGB LED |
| **Grove** | J1 HY-2.0, D4/D5/D6 (ESD) | external 4-pin I/O port |
| **Button / IR & LED** | S1, R2, D1 · IR1/R1 · LED1/R9 | button, IR emitter, status LED |

### 3.1 Blue LED — LED1 (firmware EP6, GPIO7)
Chain: `GPIO7 → LED1 (anode→cathode) → R9 (22 Ω) → GND`. **Active-high.** At 3.3 V with a
blue Vf ≈ 2.8 V the current is `(3.3 − 2.8) / 22 Ω ≈ 23 mA` — within the C6's per-pin drive
(abs. max 40 mA), no transistor needed. On-board and visible → ideal instant end-to-end test
of the EP6 entity. The firmware raises the pad drive to `GPIO_DRIVE_CAP_3` (~40 mA) for full
brightness.

### 3.2 IR emitter — IR1 (GPIO3, unused)
Chain: `GPIO3 → IR1 → R1 (22 Ω) → GND`, active-high, same pattern as the LED. Could drive an
IR carrier (38 kHz via RMT) to make the NanoC6 a Matter-controllable IR bridge. **Not
implemented** — see §6 and the shelved feature note in the README.

### 3.3 WS2812 RGB — U2 + load switch U6 (firmware EP2, GPIO19/20)
Supply: `VDD_3V3 → U6 (AW35122) → rail "F3V3" → WS2812.VDD`, buffered by C5 (10 µF).
**U6.EN is driven by GPIO19** (`RGBPWR`). Data: `GPIO20 → WS2812.DI`. `DO` is unconnected →
exactly one pixel.

- **GPIO19 is a real power gate**, not just an enable: LOW disconnects the WS2812 entirely
  (zero LED standby). The firmware sets GPIO19 HIGH in `gpio_init()`.
- **Order matters:** GPIO19 HIGH *before* `led_driver_init()` on GPIO20, otherwise the first
  data frame reaches an unpowered LED. Implemented exactly that way.
- The `led_driver` (WS2812 backend over RMT) converts HSV → RGB. **Note:** HomeAssistant sets
  colors via the **XY** color space (`MoveToColor`), not hue/saturation — the firmware handles
  `CurrentX`/`CurrentY` and re-applies the active color after each brightness change (the
  driver would otherwise recompute from stale HS state and jump to red on dimming).

### 3.4 Grove port — J1 (firmware EP1/EP5, GPIO1/GPIO2)
HY-2.0 pinout: `Pin1 IO1 = GPIO1` · `Pin2 IO2 = GPIO2` · `Pin3 +5V (fused)` · `Pin4 GND`.
IO1/IO2 go **directly** to the SoC, protected by 3.3 V ESD diodes; the 5 V line by a 5 V ESD
diode.

> ⚠️ **Two electrical constraints for wiring relays:**
> 1. **IO1/IO2 are 3.3 V logic and NOT 5 V tolerant.** Drive the relay/MOSFET module input
>    with 3.3 V; never feed 5 V back onto IO1/IO2 (the ESD diode would clamp and draw current).
> 2. **Grove "+5V" is USB VBUS behind the 1 A PPTC fuse F1**, shared with the board's 3.3 V
>    LDO. Usable Grove current depends on the USB supply and this 1 A limit (spec: 5 V @ 600 mA).
>    Never power a relay coil directly from a GPIO — always through the module electronics fed
>    from Grove 5V/GND.
>
> **Recommendation:** use opto-isolated relay modules whose input switches reliably at 3.3 V.

### 3.5 Button — S1 (firmware EP3, GPIO9)
Chain: `GPIO9 ← S1 → GND`, with an external 10 kΩ pull-up to 3.3 V (R2) and ESD diode D1.
**Active-low** (pressed = LOW). The firmware also enables the internal pull-up. **GPIO9 is the
C6 strapping/boot pin** (LOW at reset = ROM download), hence its double role as the boot button;
during runtime it is a normal input, and a long press (≥ 5 s) triggers `esp_matter::factory_reset()`.

### 3.6 Power & USB
- **USB-C:** CC1/CC2 each 5.1 kΩ to GND → device (UFP) role. Native USB on GPIO12/GPIO13 →
  USB-Serial-JTAG. **Reset re-enumerates the USB CDC** — see [QUICKSTART.md](QUICKSTART.md)
  serial gotchas.
- **Input protection:** F1 (6 V/1 A PPTC) in the VBUS line; the fused VBUS feeds both the LDO
  and the Grove 5V pin.
- **LDO U3 (BL8075):** 5 V → 3.3 V (`VDD_3V3`), always on.
- **Two rails:** `VDD_3V3` (main) and `F3V3` (WS2812 only, via the GPIO19 gate).

### 3.7 RF / clock
- **Antenna:** 2.4 GHz chip antenna with Pi matching; covers Wi-Fi 6, BLE and 802.15.4
  (Thread/Zigbee) on one radio.
- **Clock:** X1 40 MHz main crystal. No 32 kHz crystal fitted → internal RC for RTC; GPIO0/1 free.

---

## 4. Strapping & boot pins (ESP32-C6)

| GPIO | Strapping? | Consequence for the board |
|---|---|---|
| GPIO8 | yes | R5 pull-up holds HIGH (boot mode). Not broken out → do not touch. |
| **GPIO9** | yes | Boot button. LOW at reset = download mode. Fine as a runtime input. |
| GPIO15 | yes | (not used here) |

The firmware outputs **GPIO1, GPIO2, GPIO7** are **not** strapping pins → safe as boot-time
outputs. WS2812 pins GPIO19/20 are likewise unproblematic.

---

## 5. Firmware ↔ schematic cross-check

| Firmware assumption | Schematic evidence | Status |
|---|---|---|
| Relay G1 = GPIO1, active-high | GPIO1 → J1.IO1, direct to SoC | ✅ |
| Relay G2 = GPIO2, active-high | GPIO2 → J1.IO2, direct to SoC | ✅ |
| Blue LED = GPIO7, active-high | GPIO7 → LED1(anode) → 22 Ω → GND | ✅ |
| Button = GPIO9, active-low + pull-up | S1 → GND, R2 10 kΩ → 3V3 | ✅ |
| WS2812 data = GPIO20 | GPIO20 → U2.DI | ✅ |
| WS2812 power-enable = GPIO19, high = on | GPIO19 → U6.EN (load switch) | ✅ (+ power gate) |
| USB-JTAG port = `ttyACM0` | GPIO12/13 = D−/D+, CC 5.1 kΩ (device) | ✅ |

The only extra wiring instruction beyond the firmware is the **relay connection** — 3.3 V logic
on IO1/IO2, load powered from the fused 5 V Grove line, opto-isolated module. Invert
`set_relay1`/`set_relay2`/`set_blue_led` in `../main/app_main.cpp` for active-low modules.

---

## 6. Ideas with the existing hardware (no rework)
- **GPIO3 / IR1** → Matter IR bridge (RMT carrier); send IR codes from an On/Off state. Shelved
  as a future feature — Matter has no IR device type today, so it cannot plug into Home
  Assistant's infrared platform over Matter.
- **UART0 (GPIO16/17, JP2/JP3)** → a real serial console (e.g. OpenThread CLI) if USB-Serial-JTAG
  is ever blocked.
- **RGB as status indicator** (already usable as EP2): map colors to operating states.

---

## 7. SoC characteristics, limits & the design consequences

Evaluated for this project: a mains-powered Matter-over-Thread multi-endpoint device acting as a
Thread router (FTD).

### 7.1 ESP32-C6FH4 key figures
| Area | Value | Meaning for this project |
|---|---|---|
| CPU (HP) | RISC-V 1-core, up to 160 MHz | ample for a Matter switch |
| RAM | 512 KB HP-SRAM, 320 KB ROM | **no bottleneck** — endpoints cost RAM, plenty available |
| Flash | **4 MB in-package** | **the binding constraint** (currently ~12 % free, OTA dual-slot) |
| Radio | Wi-Fi 6, BLE 5.3, **802.15.4 (Thread 1.3/Zigbee 3.0)** — 1 antenna | Thread + BLE commissioning on one radio |
| Crypto | AES/ECC/SHA/HMAC HW, OTP, Secure Boot, Flash-Enc | basis for Matter attestation |
| Sensor | 12-bit SAR-ADC, **internal temperature sensor** −40…125 °C | EP4 uses the temp sensor |

### 7.2 Power — why FTD, no sleep
The device is a **Full Thread Device (router, `CONFIG_OPENTHREAD_FTD=y`)**, so the radio runs
continuously (≈ 74 mA RX). The µA sleep modes are therefore **not usable by design** — they
would only apply to a *Sleepy End Device (MTD/SED)* for battery use. For the mains/relay context
FTD is correct. (Note for a future battery variant: MTD/SED + light-sleep.)

### 7.3 802.15.4 link budget — Thread range
TX power −15…+20 dBm; RX sensitivity −104 dBm @ 1 % PER → **link budget ≈ 124 dB**. In practice,
early commissioning drop-outs at **RSSI ≈ −90 dBm** were only ~14 dB above the sensitivity floor →
marginal with fading/NoAck. **Keep the device reasonably close to the border router** and the
OpenThread TX power high (mains-powered → the higher TX current is irrelevant).

### 7.4 Electrical limits
- **Abs. max on IO pins: −0.3 … +3.6 V** → confirms Grove IOs are **not 5 V tolerant**.
- **Drive strength (`PAD_DRIVER=3`):** source ~40 mA, sink ~28 mA. Internal pull-ups/downs: 45 kΩ.

### 7.5 Temperature sensor — measures the die, not the room
Range −40…125 °C, configurable offset. It is a **die sensor** — SoC self-heating puts the raw
value **above** ambient (idle: die ≈ 31–36 °C). The firmware subtracts a configurable offset
(`NANO_C6_TEMP_OFFSET_C`, default 8.0 °C) and logs `die=… → reported=…`. **Calibrate against a
reference.** The `(-10, 80)` measurement range is already the ±1 °C sweet spot; narrower ranges
are *less* accurate, so it is not narrowed.

> ⚠️ **Currently not usable in Home Assistant (esp-matter bug):** EP4 is correctly modelled and
> the driver reads valid values, but the nullable `MeasuredValue` does not propagate to Home
> Assistant's (new, codegen-free) data-model provider → HA shows "unavailable". Root cause and
> the deliberate "leave as-is" decision: see [HOME_ASSISTANT.md](HOME_ASSISTANT.md).

### 7.6 GPIO / pin headroom
Really free: only **GPIO0** (unfitted 32 kHz pin). **GPIO7 (blue LED) is a JTAG pin (MTDO)** —
fine in normal (USB-JTAG) operation, but pin-JTAG debugging would collide with the LED.
**Pin headroom is nearly exhausted** — the six endpoints use up the practically available pins.

### 7.7 Operating temperature — the board is the limit, not the silicon
SoC operating range is −40…+105 °C, but the **M5Stack board is specified for 0…40 °C**. So the
enclosure/peripherals, not the silicon, bound the deployment temperature — relevant if relays sit
in a warm junction box.

### 7.8 Summary of the key takeaways
1. **Flash (4 MB) is the only real constraint**, not RAM — measure feature growth against it.
2. **FTD is correct** for mains operation; sleep modes are dead here (battery/SED only).
3. **GPIO7 (LED) is a JTAG pin** — fine normally, possible debug conflict.
4. **Pin headroom nearly exhausted** (practically only GPIO0 free).
5. **3.6 V pin abs-max** → Grove IO not 5 V tolerant → opto-isolated relays.
6. **Temp sensor measures the die** → offset (implemented), range `(-10,80)` = ±1 °C optimum.
7. **Link budget ~124 dB**, but −90 dBm in practice is marginal → keep close to the border router.
8. **Deployment temperature bounded by the board (0–40 °C)**, not the SoC.
