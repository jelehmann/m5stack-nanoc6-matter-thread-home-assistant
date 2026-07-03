# Home Assistant — commissioning & usage

Everything about getting the NanoC6 into Home Assistant (HA) and what it looks like once there.
Build/flash first via [QUICKSTART.md](QUICKSTART.md); credential background in
[FACTORY_ATTESTATION.md](FACTORY_ATTESTATION.md).

---

## 1. Prerequisites

- **Thread Border Router (TBR) — mandatory.** Matter-over-Thread cannot join without one. Options:
  - HA **Connect ZBT-1** (formerly SkyConnect) + the *OpenThread Border Router* add-on, or
  - Apple TV 4K / HomePod mini, or Google Nest Hub (2nd gen).
- HA integrations **Matter** and **Thread** active (the Matter Server add-on on HA OS, or a
  container).
- For test-signed firmware: **"Test Net DCL" (`--enable-test-net-dcl`)** enabled in the Matter
  Server (see §5).

---

## 2. What the device exposes (6 endpoints → 6 entities)

One Matter node, six Home Assistant entities:

| EP | Matter device type | HA entity | Hardware |
|---|---|---|---|
| **1** | On/Off Plug-in Unit (0x010A) | `switch` | relay on Grove-G1 (GPIO1) |
| **2** | Extended Color Light (0x010D) | `light` (color + brightness) | WS2812 RGB (GPIO20, power via GPIO19) |
| **3** | Generic Switch (0x000F) | `event` | boot button (GPIO9): InitialPress / ShortRelease / LongPress |
| **4** | Temperature Sensor (0x0302) | `sensor` (°C) | internal die sensor — ⚠️ **currently "unavailable"**, see §6 |
| **5** | On/Off Plug-in Unit (0x010A) | `switch` | relay on Grove-G2 (GPIO2) |
| **6** | On/Off Light (0x0100) | `light` | blue on-board LED (GPIO7), independent entity |

Notes:
- The **button (EP3)** is an *event* entity — it does not locally toggle anything; use HA
  automations to react to its events. A **long press ≥ 5 s** triggers a **factory reset**.
- The **blue LED (EP6)** is its own light entity, decoupled from the relays.
- Renaming the device/entities in HA is fine; it does not affect the firmware.

### 2.1 Extra auto-created config/diagnostic entities

Besides the six primary entities, Home Assistant creates a number of extra **config/diagnostic**
entities. These are **not added by our firmware** — they are standard Matter cluster attributes
that HA surfaces automatically, one per endpoint that carries the cluster. This is expected, not
a bug. The count and naming line up exactly with the endpoints (HA suffixes duplicates by
endpoint number, e.g. `_2`, `_5`, `_6`):

| Entities | Matter source | On which endpoints |
|---|---|---|
| `button.*_identify` ×6 | **Identify** cluster (0x0003) — mandatory on every endpoint | EP1–EP6 (→ 6 buttons) |
| `select.*_power_on_behavior` ×4 | **OnOff** attribute `StartUpOnOff` | EP1, EP2, EP5, EP6 (the OnOff endpoints — note `_3`/`_4` are absent) |
| `number.*_on_level` | **LevelControl** attribute `OnLevel` | EP2 only (the dimmable light) |
| `number.*_power_on_level` | **LevelControl** attribute `StartUpCurrentLevel` | EP2 only |
| `sensor.*_current_position` | **Switch** attribute `CurrentPosition` | EP3 (Generic Switch) |

Each entity targets a real attribute of a specific endpoint, so they are not strictly redundant —
but for everyday use they are noise.

**Just disable the ones you don't want** (Settings → the entity → disable). Disabling is the
intended, fully safe way to hide them: it has **no effect** on the device or the working entities,
and the disabled state is not a problem. Removing them firmware-side is largely not possible
(Identify is mandatory per endpoint) and not worth the risk for the optional attributes, so
HA-side disabling is the recommended approach.

---

## 3. Commissioning (step by step)

1. HA → **Settings → Devices & Services → Add device → Matter**.
2. Enter the **manual pairing code** (11 digits) or scan the **QR code**. For per-device
   credentials (Option A) these are in the mfg-tool `<UUID>-onb_codes.csv` / `-qrcode.png`; for
   the built-in test credentials they are the well-known `20202021` / discriminator `3840`.
3. HA connects (over BLE or on-network — see §4), performs attestation, hands over the **Thread
   credentials**, and the device joins the border router's Thread network.
4. The six entities appear. Success in the device monitor:
   ```
   chip[ZCL]: OpCreds: AttestationRequest successful.
   chip[FS]: GeneralCommissioning: Received CommissioningComplete
   chip[SVR]: Commissioning completed successfully
   nanoc6_matter_switch: Commissioning complete
   ```

---

## 4. Transport nuance: BLE vs Thread (the key gotcha)

A **fresh** Matter-over-Thread device is not yet on the Thread network, so it advertises **only
over BLE**. But some Matter Server setups (e.g. the matter.js add-on) run with **BLE disabled**
and commission `network_only` — then a fresh device is not discovered:

```
BLE is disabled  →  No commissionable device was discovered
```

Three ways to get past this:

1. **Already on Thread → reset, don't erase (what worked here).** An un-commissioned esp-matter
   device that still holds valid Thread network data in NVS **re-joins automatically on boot**
   (`device type ROUTER`, `StateChanged [… PanId NetName ExtPanId]`) and advertises via
   **SRP/mDNS `_matterc._udp` over Thread**. HA then finds it **on-network** and skips BLE
   entirely:
   ```
   Controller~missioner  Skipping NetworkCommissioning steps because the device is already on IP network (udp)
   ```
   So before a HA attempt, **only reset the device, never `erase-flash`** — a plain esptool reset
   (`--after hard_reset`, no erase) refreshes the commissioning window and **keeps** the Thread
   data. `erase-flash` wipes it and brings the BLE blocker back.
2. **BLE first-pairing via the HA Companion app** (uses your phone's Bluetooth), or enable a
   Bluetooth adapter on the HA server.
3. **Pre-join Thread via the OpenThread CLI** (`dataset set active <hex>` → `ifconfig up` →
   `thread start`), then commission `network_only` from the web UI.

If the device holds an **old/foreign fabric** and won't advertise
(`Fabric already commissioned. Disabling BLE advertisement`), **factory reset** it (button ≥ 5 s,
or `erase-flash` + re-flash app/`fctry`).

---

## 5. Test attestation: "Test Net DCL"

The test-signed firmware presents a **valid** chain (DAC → PAI → test-PAA + CD), but the matter.js
Matter Server rejects test/development certificates by production policy — there is **no "allow"
click**. Enable **"Test Net DCL" (`--enable-test-net-dcl`)** in the add-on/server and restart it.
HA then logs *"device presented a valid test attestation"* and commissioning completes.

The only way to avoid the flag entirely is **Variant B** (your own CSA-assigned Vendor ID + real
PAA/PAI/CD) — see [FACTORY_ATTESTATION.md](FACTORY_ATTESTATION.md).

---

## 6. Known issue: temperature sensor (EP4) shows "unavailable"

The Temperature Sensor endpoint is **correctly modelled** (device type 0x0302 + TemperatureMeasurement
0x0402), and the firmware reads valid values (logged every 30 s as `Temp: die=… -> reported=…`).
But in HA it stays **"unavailable"**.

**Root cause (an esp-matter bug, not the app code):** two independent operations are involved.
Reading the sensor is a plain hardware call and always works — that's why the value is on the
serial console. Publishing it over Matter means writing `MeasuredValue` into the attribute store
HA reads. In this esp-matter version the **write path** (`attribute::update`/`set_val`) lands in
esp-matter's `attribute_val`, but the **read path** that serves HA (the new codegen-free
data-model provider) reads a **separate store** that is not synced for this attribute → HA reads
`null` → "unavailable". Min/Max (set once at `create()`) *do* arrive; the runtime-updated
MeasuredValue does not, and `esp_matter::start()` additionally nulls it. The proper CHIP accessor
API (`Attributes::MeasuredValue::Set`) does not exist in this codegen-free build.

**Contrast:** the relays/lights work because their direction is HA → device (a command sets the
attribute through the normal interaction-model path). The sensor is device → HA and needs the
broken publish path.

**Decision — left as-is on purpose.** The endpoint stays correctly modelled (visible as
"unavailable"); the six core entities all work. Not fixed because: (a) temperature is
incidental, (b) an esp-matter update — the likely real fix — risks the working build, and
(c) removing EP4 would renumber EP5/EP6 → 4/5 and force a HA re-interview of the switches.
The value will appear without code changes once esp-matter fixes the provider sync.

Refs: [esp-matter#947](https://github.com/espressif/esp-matter/issues/947),
[esp-zigbee-sdk#515](https://github.com/espressif/esp-zigbee-sdk/issues/515).

---

## 7. After a firmware update

An **app-only re-flash keeps the pairing** (NVS/`fctry` untouched). If a firmware update adds or
changes endpoints, HA does not always pick them up automatically — **reload** the Matter
integration or the device in HA. No re-commissioning is needed; the pairing survives.

---

## 8. Troubleshooting (HA-specific)

| Symptom | Cause / fix |
|---|---|
| Device never appears in HA | Thread Border Router active? Matter + Thread integrations present? `erase-flash` done before the 1st commissioning? |
| Aborts right after `AttestationRequest` (`Device uses a test/development certificate`) | enable **"Test Net DCL" / `--enable-test-net-dcl`** and restart the Matter Server (§5) |
| HA keeps asking for the setup code | same as above — commissioning aborts at attestation |
| `No commissionable device was discovered` | Matter Server has BLE off (`network_only`). Make the device **on-network** (already on Thread → **reset, don't erase**), or use the Companion app / OT-CLI pre-join (§4) |
| Won't advertise; `Fabric already commissioned. Disabling BLE advertisement` | old/foreign fabric → **factory reset** (button ≥ 5 s, or `erase-flash` + re-flash app/`fctry`) |
| Commissioning drops out sporadically, many `NoAck` | Thread signal too weak (RSSI ≪ −85 dBm) → move the device closer to the border router |
| New endpoints/entities don't show after an update | reload the Matter integration / device in HA (§7) |
| Temperature sensor "unavailable" / `MeasuredValue null` | known esp-matter provider-sync bug — not app-fixable, left as-is (§6) |
| RGB stays white / jumps to red when dimming | fixed in firmware (XY color handling + re-apply after brightness); rebuild & flash if you see this on old firmware |

---

## References
- HA Matter integration: <https://www.home-assistant.io/integrations/matter/>
- HA Thread / Border Router: <https://www.home-assistant.io/integrations/thread/>
