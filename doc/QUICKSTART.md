# Quickstart — build, flash, test, debug

How to work with the project day to day. Assumes the toolchain is installed and the environment
is active — if not, do [SETUP.md](SETUP.md) first, then in every new terminal:

```bash
get_matter            # = source both export.sh (bash!); see SETUP.md §4–5
cd ~/code/M5Stack-NanoC6-matter
```

> **Shell reminder:** if your login shell is fish/zsh, type `bash` before `get_matter`.

---

## 1. Configuration at a glance

The build is driven by three committed files (everything else is generated):

| File | Role |
|---|---|
| [`sdkconfig.defaults`](../sdkconfig.defaults) | base config: 4 MB flash, BLE for commissioning, CHIP-shell off, **cluster trim** (keeps the image small), `MAX_DYNAMIC_ENDPOINT_COUNT=7`, and the **factory-attestation providers** (§3) |
| [`sdkconfig.defaults.esp32c6`](../sdkconfig.defaults.esp32c6) | the **Matter-over-Thread switch**: `OPENTHREAD_ENABLED=y`, `ENABLE_WIFI_STATION=n`, `OPENTHREAD_FTD=y` |
| [`partitions.csv`](../partitions.csv) | 4 MB layout: `nvs` (fabrics/keys), `ota_0`/`ota_1` (1920 KB app slots), `fctry` @ `0x3E0000` (factory NVS) |

`idf.py set-target esp32c6` reads `sdkconfig.defaults` **and** `sdkconfig.defaults.esp32c6` and
produces the effective `sdkconfig` (generated, git-ignored).

**Endpoint count gotcha:** each app endpoint needs `CONFIG_ESP_MATTER_MAX_DYNAMIC_ENDPOINT_COUNT`
≥ number of app endpoints (currently `7`, for 6 endpoints + root). If you add endpoints and hit a
reboot loop `Dynamic endpoint count cannot be greater than…`, raise it, then **delete
`sdkconfig` and `reconfigure`** so the new default takes effect.

---

## 2. Build

```bash
idf.py set-target esp32c6      # first time (or after changing sdkconfig.defaults*)
idf.py build
```

The **first** build compiles the whole Matter/connectedhomeip SDK (~1700 ninja targets) and takes
**5–15 min**; incremental builds are seconds. Expected finish:

```
nanoc6_matter_switch.bin binary size 0x1a5e00 bytes.
Smallest app partition is 0x1e0000 bytes. 0x3a200 bytes (12%) free.
Project build complete.
```

If the image ever overflows the 0x1E0000 app partition, keep `CONFIG_ENABLE_CHIP_SHELL=n` and set
more `CONFIG_SUPPORT_*_CLUSTER=n`. **Flash — not RAM — is the binding constraint** (see
[HARDWARE.md](HARDWARE.md) §7).

---

## 3. Pairing credentials (important)

**Where they live:** the app binary is **device-neutral**. All commissioning identity —
DAC, PAI, CD, VID/PID, **discriminator, passcode/verifier** — lives in the separate **`fctry`
NVS partition** (`0x3E0000`) and is read at runtime by the factory providers. The committed
`sdkconfig.defaults` enables `FACTORY_PARTITION_DAC_PROVIDER`, so **a fresh clone needs a `fctry`
image** or the device has no valid credentials.

You have two options:

### Option A — proper per-device credentials (recommended)
Generate a `fctry` with `esp-matter-mfg-tool` (test-signed, VID `0xFFF2` / PID `0x8001`):

```bash
CHIP=~/esp/esp-matter/connectedhomeip/connectedhomeip
esp-matter-mfg-tool -v 0xFFF2 -p 0x8001 \
  --vendor-name "DIY" --product-name "NanoC6 Switch" \
  --pai -c $CHIP/credentials/test/attestation/Chip-Test-PAI-FFF2-8001-Cert.pem \
         -k $CHIP/credentials/test/attestation/Chip-Test-PAI-FFF2-8001-Key.pem \
  -cd $CHIP/credentials/test/certification-declaration/Chip-Test-CD-FFF2-8001.der \
  --no-secure-cert-bin --target esp32c6 -n 1
```

- **Omit `--passcode`/`--discriminator` → random, unique codes** (recommended). The tool prints
  your codes and writes `<UUID>-onb_codes.csv` + `<UUID>-qrcode.png`.
- Full explanation (why FFF2-8001, why DAC-in-NVS, the two certification variants, Test Net DCL):
  **[FACTORY_ATTESTATION.md](FACTORY_ATTESTATION.md)**.

### Option B — quick test with built-in test credentials
For a fast bring-up without generating a `fctry`, switch to the compiled test DAC by editing
`sdkconfig.defaults`: replace the `FACTORY_*` block with `CONFIG_EXAMPLE_DAC_PROVIDER=y` +
`CONFIG_ENABLE_TEST_SETUP_PARAMS=y`, then `idf.py set-target esp32c6 && idf.py build`. Uses the
well-known Matter test code **`20202021` / discriminator `3840`** (identical on every device — one
device per network). Either way, Home Assistant's matter.js server needs **Test Net DCL** enabled
to accept test certificates (see [HOME_ASSISTANT.md](HOME_ASSISTANT.md)).

---

## 4. Flash

Plug in USB-C, find the port, flash:

```bash
ls /dev/ttyACM* /dev/ttyUSB*                 # NanoC6 enumerates as USB-CDC (usually ttyACM0)

idf.py -p /dev/ttyACM0 erase-flash           # 1st time: wipe old NVS/fabric (prevents pairing blocks)
idf.py -p /dev/ttyACM0 flash                 # bootloader + partition table + app

# then the factory partition (Option A):
FCTRY=out/fff2_8001/<UUID>/<UUID>-partition.bin
python -m esptool --chip esp32c6 -p /dev/ttyACM0 -b 460800 \
  --before default_reset --after hard_reset write_flash 0x3e0000 "$FCTRY"
```

**App-only re-flash keeps the pairing** (NVS/`fctry` untouched) — use it after code changes on an
already-commissioned device:

```bash
idf.py -p /dev/ttyACM0 app-flash             # only the app partition
```

> ⚠️ **`erase-flash` also deletes the Thread network data**, which can bring back the BLE-only
> commissioning blocker (see [HOME_ASSISTANT.md](HOME_ASSISTANT.md)). Only erase when you really
> need a clean slate; otherwise prefer `app-flash` or a plain reset.

---

## 5. Run & monitor

```bash
idf.py -p /dev/ttyACM0 monitor               # leave with Ctrl+]
```

Expected boot lines (TAG `nanoc6_matter_switch`), and the **onboarding codes** printed by the
Matter stack higher up in the log:

```
I nanoc6_matter_switch: Endpoints -> plug=1 light=2 switch=3 temp=4 plug2=5 led=6
I nanoc6_matter_switch: NanoC6 Matter-over-Thread multi-endpoint up. ...
chip[DIS]: Advertise commission parameter vendorID=65522 productID=32769 discriminator=3840/15 cm=1
```

- **Manual pairing code** (11 digits) and a **QR URL**
  `https://project-chip.github.io/connectedhomeip/qrcode.html?data=…` appear in the log (or in
  the mfg-tool `onb_codes.csv` for Option A).
- Commission into Home Assistant: see **[HOME_ASSISTANT.md](HOME_ASSISTANT.md)**.

---

## 6. Test (functional verification on hardware)

There are (deliberately) no unit tests — "test" means verifying the real firmware on the device.

| Test | How | Expected |
|---|---|---|
| Build limits | read build log | binary < 0x1E0000, "X% free" > 0 |
| Thread active | `set-target` log / `menuconfig` | `openthread` + `ieee802154` present, Wi-Fi station = n |
| Boot | `idf.py monitor` | `Endpoints -> plug=1 light=2 …` + onboarding codes, no reboot loop |
| Blue LED (EP6) | toggle the `light` in HA | GPIO7 LED follows; log `Blue LED -> ON/OFF` |
| Relays (EP1/EP5) | toggle the `switch`es in HA | log `Relay G1/G2 -> ON/OFF` |
| RGB (EP2) | set color + brightness in HA | WS2812 shows the color, dimming keeps the hue |
| Button (EP3) | press the boot button | `event` entity fires in HA (InitialPress/ShortRelease/LongPress) |
| Factory reset | hold the button ≥ 5 s | log `Very long press -> factory reset`, device de-commissioned |
| Thread join | after commissioning | log `Thread connectivity changed`, `IPv6 address assigned` |
| Temperature | `idf.py monitor` | log `Temp: die=… -> reported=… (offset 8.0)` every 30 s (HA shows "unavailable" — known esp-matter bug) |

---

## 7. Debug & serial gotchas

The NanoC6 uses the **internal USB-Serial-JTAG** on `/dev/ttyACM0`. Two recurring traps:

- **Reset re-enumerates the USB CDC** → `/dev/ttyACM0` disappears for ~1 s, so a plain
  `timeout N cat /dev/ttyACM0` misses the boot. Use a reopen loop instead:
  ```bash
  for i in $(seq 8); do stty -F /dev/ttyACM0 115200 raw -echo; timeout 3 cat /dev/ttyACM0 >> boot.log; done
  ```
- **A stuck `idf.py monitor` holds the port** → the next flash fails with `rc=2` /
  `could not open port`. Free it first:
  ```bash
  fuser -k /dev/ttyACM0
  ```
  (`timeout` only kills the `idf.py` wrapper, not the child monitor process.)

**Reset without erasing** (refreshes the BLE/commissioning window, **keeps** Thread network data):

```bash
python -m esptool --chip esp32c6 -p /dev/ttyACM0 --before default_reset --after hard_reset flash_id
```

**Reading the die temperature** (since EP4 is "unavailable" in HA): it is logged every 30 s — grep
the monitor output for `Temp: die=`.

**Baud rate is irrelevant** on USB-CDC; a quiet port is not a crash (a commissioned/waiting device
is silent in "slow advertise").

---

## 8. Factory reset

- **Button:** hold the boot button (GPIO9) for **≥ 5 s** → `esp_matter::factory_reset()`.
- **Full wipe:** `idf.py -p /dev/ttyACM0 erase-flash`, then re-flash app + `fctry`.

Use a factory reset if the device holds an old/foreign fabric and refuses to advertise
(`Fabric already commissioned. Disabling BLE advertisement`).
