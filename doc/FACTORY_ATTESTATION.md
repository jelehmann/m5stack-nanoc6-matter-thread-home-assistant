# Factory attestation for the NanoC6 (esp-matter-mfg-tool)

This is the deep-dive behind the pairing credentials. It replaces the compiled **test/example
attestation** (`CONFIG_EXAMPLE_DAC_PROVIDER`) with a proper, **per-device** factory partition
holding DAC/PAI/CD, a unique setup code, and a consistent VID/PID. That removes the
"`Commissioning failed … after AttestationRequest`" abort (the example provider does not present
a chain Home Assistant can verify).

For the practical build/flash flow see [QUICKSTART.md](QUICKSTART.md); for pairing see
[HOME_ASSISTANT.md](HOME_ASSISTANT.md). This document explains **why** the config looks the way
it does.

> **Verified 2026-07-02** on real hardware: firmware built, flashed, boots without panic, then
> advertises `vendorID=65522 productID=32769` (0xFFF2 / 0x8001) with DAC/PAI/CD/verifier from the
> `fctry` NVS.

---

## Test certificates ≠ certified

- **Variant A — test-signed (realistic for DIY, used here).** Signed with the connectedhomeip
  **test PAA/PAI**. Result: a clean, per-device factory partition with a **valid, verifiable**
  chain DAC → PAI → test-PAA plus a matching CD. Home Assistant's matter.js server accepts this
  **only if "Test Net DCL" (`--enable-test-net-dcl`) is enabled** there — otherwise it is hard-
  rejected (`Device uses a test/development certificate`). Fixes the example-provider problems
  and gives each board its own codes.
- **Variant B — fully certified.** Requires your **own CSA-assigned Vendor ID** and your **real
  PAA/PAI + CD**. Home Assistant then accepts it **without** the test flag. Requires CSA
  membership. Same steps, just different certs/keys + VID/PID.

## VID/PID must match an existing CD

The connectedhomeip test credentials contain **no** ready-made CD for `FFF1-8000` (only
`FFF2-8001`, `FFF2-8002`, `FFF3-*`). Without a CD the device cannot build an AttestationResponse.
This project therefore uses **VID `0xFFF2` / PID `0x8001`** (a ready test CD + clean PAI exist).
Producing your own CD for FFF1-8000 would require `chip-cert`.

## DAC in NVS, not in esp_secure_cert

`CONFIG_SEC_CERT_DAC_PROVIDER` does **not build** against the `esp_secure_cert_mgr` 2.9.2 pulled
here — connectedhomeip's `ESP32SecureCertDACProvider.cpp` calls the removed APIs
`esp_secure_cert_get_priv_key()` / `esp_secure_cert_free_priv_key()` (compile error
`not declared in this scope`). Hence **`FACTORY_PARTITION_DAC_PROVIDER`** (DAC lives in the
`fctry` NVS), which uses `ESP32FactoryDataProvider` and builds cleanly. The `esp_secure_cert`
partition stays unused in this variant.

---

## 0. Matches `partitions.csv`

| Partition | Type | Offset | Size | Role (this variant) |
|---|---|---|---|---|
| `fctry` | nvs | **0x3E0000** | 0x6000 (24 KB) | `chip-factory` NVS: **DAC, DAC key, PAI, CD, VID/PID, discriminator, verifier, instance info** |
| `esp_secure_cert` | 0x3F | 0xD000 | 0x2000 | unused (only with `--dac-in-secure-cert` + `SEC_CERT_DAC_PROVIDER`) |

To flash, you only need the `fctry` offset `0x3E0000`.

---

## 1. Install the tool

```bash
python3 -m pip install esp-matter-mfg-tool
esp-matter-mfg-tool -h        # authoritative argument list
```

> `chip-cert` is **not needed** for this variant — `esp-matter-mfg-tool` generates the DAC via
> Python crypto. (Only needed if you had to generate your own CD.)

---

## 2. Generate the factory partition (VID 0xFFF2 / PID 0x8001, DAC in NVS)

```bash
CHIP=~/esp/esp-matter/connectedhomeip/connectedhomeip
AT=$CHIP/credentials/test/attestation
CD=$CHIP/credentials/test/certification-declaration

esp-matter-mfg-tool \
  -v 0xFFF2 -p 0x8001 \
  --vendor-name "DIY" --product-name "NanoC6 Switch" \
  --pai \
  -c  $AT/Chip-Test-PAI-FFF2-8001-Cert.pem \
  -k  $AT/Chip-Test-PAI-FFF2-8001-Key.pem \
  -cd $CD/Chip-Test-CD-FFF2-8001.der \
  --no-secure-cert-bin \
  --passcode 20202021 --discriminator 3840 \
  --target esp32c6 -n 1
```

- `--pai` — the supplied cert/key is a **PAI**; the tool generates the DAC beneath it. For
  Variant B with your own **PAA**, use `--paa` + your files instead.
- `--no-secure-cert-bin` — no esp_secure_cert binary; the **DAC lands in the `fctry` NVS**.
- `--passcode`/`--discriminator` — **omit for random** (recommended when producing several
  boards). Set here to the standard test values so the manual code stays `3497-011-2332`.
- `-n 1` — number of devices (`-n N` creates N unique data sets).

Output (path is printed):

```
out/fff2_8001/<UUID>/
├─ <UUID>-partition.bin     # -> fctry @ 0x3E0000   (contains DAC/key/PAI/CD/…)
├─ <UUID>-onb_codes.csv     # QR + manual code  (e.g. 3497-011-2332)
└─ <UUID>-qrcode.png
```

Quick check that DAC **and** CD are in the NVS image:

```bash
strings out/fff2_8001/<UUID>/<UUID>-partition.bin \
  | grep -E "dac-cert|dac-key|pai-cert|cert-dclrn|verifier|vendor-id|product-id"
```

> `out/` contains **per-device DAC private keys** → it is git-ignored, never commit it.

---

## 3. Firmware config (already committed)

These values are set in [`../sdkconfig.defaults`](../sdkconfig.defaults) — a fresh clone already
builds with the factory providers:

```ini
# Master switch for the ESP32 factory providers (prerequisite for the FACTORY_* options)
CONFIG_ENABLE_ESP32_FACTORY_DATA_PROVIDER=y
CONFIG_ENABLE_ESP32_DEVICE_INSTANCE_INFO_PROVIDER=y
# Providers: everything from the fctry NVS
CONFIG_FACTORY_PARTITION_DAC_PROVIDER=y
CONFIG_FACTORY_COMMISSIONABLE_DATA_PROVIDER=y
CONFIG_FACTORY_DEVICE_INSTANCE_INFO_PROVIDER=y
# Test setup params off, factory NVS label = our partition
CONFIG_ENABLE_TEST_SETUP_PARAMS=n
CONFIG_CHIP_FACTORY_NAMESPACE_PARTITION_LABEL="fctry"
# VID/PID matching the generated chain (Chip-Test PAI/CD FFF2-8001)
CONFIG_DEVICE_VENDOR_ID=0xFFF2
CONFIG_DEVICE_PRODUCT_ID=0x8001
```

Verify the EXAMPLE providers are off after `set-target`:

```bash
idf.py set-target esp32c6
grep -E "FACTORY_PARTITION_DAC_PROVIDER=|FACTORY_COMMISSIONABLE_DATA_PROVIDER=|FACTORY_DEVICE_INSTANCE_INFO_PROVIDER=|EXAMPLE_DAC_PROVIDER|EXAMPLE_DEVICE_INSTANCE_INFO_PROVIDER" sdkconfig
# expected: the three FACTORY_*=y, both EXAMPLE_* "is not set"
idf.py build
```

> If `FACTORY_DEVICE_INSTANCE_INFO_PROVIDER` does not take effect, it depends on **both**
> `ENABLE_ESP32_DEVICE_INSTANCE_INFO_PROVIDER` and `ENABLE_ESP32_FACTORY_DATA_PROVIDER` being `y`
> (both are in the config above).

---

## 4. Flash (app + fctry partition)

```bash
PORT=/dev/ttyACM0
FCTRY=out/fff2_8001/<UUID>/<UUID>-partition.bin

idf.py -p $PORT erase-flash                 # wipe the old state (removes any old fabric)
idf.py -p $PORT flash                        # bootloader + partition table + app
python -m esptool --chip esp32c6 -p $PORT -b 460800 \
  --before default_reset --after hard_reset \
  write_flash 0x3e0000 "$FCTRY"              # only the fctry NVS
```

> Order matters: `erase-flash` **first**. And do not leave an `idf.py monitor` open — a stuck
> monitor blocks the port (`Serial … could not open`); free it with `fuser -k /dev/ttyACM0`.

Verification (boot log):

```
chip[DIS]: Advertise commission parameter vendorID=65522 productID=32769 discriminator=3840/15 cm=1
```

`65522/32769` = `0xFFF2/0x8001` → factory data active.

---

## 5. Troubleshooting

| Symptom | Cause / fix |
|---|---|
| `esp_secure_cert_get_priv_key … not declared` at build | `SEC_CERT_DAC_PROVIDER` incompatible with `esp_secure_cert_mgr` 2.9.2 → use `FACTORY_PARTITION_DAC_PROVIDER` (DAC in NVS) |
| no `cert-dclrn` in the NVS | forgot `-cd`, or VID/PID without a ready test CD (→ use `FFF2-8001`) |
| provider stays `EXAMPLE_*` after `set-target` | `ENABLE_ESP32_FACTORY_DATA_PROVIDER` / `ENABLE_ESP32_DEVICE_INSTANCE_INFO_PROVIDER` not `y` |
| flash `rc=2` / `could not open port` | stuck `idf.py monitor` → `fuser -k /dev/ttyACM0`, then flash again |
| still test codes / VID 0xFFF1 in the log | app not rebuilt with the factory providers, or `fctry` not flashed at 0x3E0000 |
| HA: `Device uses a test/development certificate … rejected by policy` | matter.js server with production policy → enable **"Test Net DCL" / `--enable-test-net-dcl`** and restart; otherwise only Variant B (CSA VID) |

---

## References
- esp-matter-mfg-tool: <https://github.com/espressif/esp-matter-tools/tree/main/mfg_tool>
- esp-matter "Factory / Manufacturing": <https://docs.espressif.com/projects/esp-matter/en/latest/esp32/factory.html>
- CSA (Vendor ID for Variant B): <https://csa-iot.org/>
