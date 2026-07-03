# Setup — Toolchain (ESP-IDF + esp-matter)

One-time installation of the build infrastructure. After this you can build, flash, and monitor
the firmware — see [QUICKSTART.md](QUICKSTART.md).

> Verified on **Linux** (Ubuntu 24.04 base / Linux Mint 22.x). macOS works with the same steps;
> on Windows use WSL2 (esp-matter's host build is native on Linux). The commands below are for a
> Debian/Ubuntu-based distro.

---

## Why ESP-IDF and not PlatformIO / Arduino?

Matter **over Thread** requires the self-configured Matter/OpenThread stacks
(connectedhomeip + pigweed), which are built **only** through ESP-IDF's `idf.py`. The Matter
library bundled with Arduino-ESP32 is **precompiled Wi-Fi-only**, so it cannot produce a
Matter-over-Thread device. Your editor (VS Code, Cursor, …) is just an editor + terminal here;
the build always runs via `idf.py`.

The single switch between Wi-Fi- and Thread-based Matter is the file
[`sdkconfig.defaults.esp32c6`](../sdkconfig.defaults.esp32c6) (three OpenThread options). The
application code itself is transport-agnostic.

---

## 0. Prerequisites at a glance

| Component | Verified version | Notes |
|---|---|---|
| Host | Linux (Ubuntu 24.04 base) | macOS / WSL2 also fine |
| **ESP-IDF** | **v5.4.1** | must match the esp-matter version — see §2 |
| esp-matter | `main` (2026-07) | moving target; API names can change |
| RISC-V toolchain | `esp-14.2.0` (GCC 14.2) | installed by `idf.py install` |
| Python | 3.12 (IDF venv) | provided by ESP-IDF |
| Target chip | `esp32c6` | |

> **Disk/time:** the esp-matter checkout pulls connectedhomeip and is several GB; the first
> firmware build compiles the whole Matter SDK and takes **5–15 min** (incremental builds are
> seconds).

---

## 1. System dependencies

```bash
# ESP-IDF base dependencies
sudo apt-get install -y git wget flex bison gperf python3 python3-pip python3-venv \
  cmake ninja-build ccache libffi-dev libssl-dev dfu-util libusb-1.0-0

# additionally for the connectedhomeip / host-tool build
sudo apt-get install -y libgirepository1.0-dev libglib2.0-dev libdbus-1-dev \
  pkg-config libtool-bin g++-multilib
```

**USB serial access** (otherwise `Permission denied: /dev/ttyACM0` when flashing). Add your user
to the `dialout` group and then **log out and back in**:

```bash
sudo usermod -aG dialout $USER
```

---

## 2. ESP-IDF (version MUST match esp-matter)

Version coupling is critical: esp-matter pins a specific ESP-IDF version. A mismatched IDF
version is the **most common** cause of build failures inside connectedhomeip. The verified,
working version here is **v5.4.1**.

```bash
mkdir -p ~/esp && cd ~/esp
git clone -b v5.4.1 --recursive https://github.com/espressif/esp-idf.git
cd esp-idf
./install.sh esp32c6
```

---

## 3. esp-matter SDK + toolchain

```bash
cd ~/esp
git clone --depth 1 https://github.com/espressif/esp-matter.git
cd esp-matter
git submodule update --init --depth 1
cd connectedhomeip/connectedhomeip
./scripts/checkout_submodules.py --platform esp32 --shallow
cd ../..

. ~/esp/esp-idf/export.sh          # activate IDF first (in bash — see §5)
./install.sh --no-host-tool        # see the note below
```

> ### Why `--no-host-tool`
> `install.sh` without flags also builds the host tools (`chip-tool`, `chip-cert`). That step
> fails with:
> ```
> ninja: error: '.../third_party/perfetto/repo/sdk/perfetto.cc' … missing and no known rule to make it
> ```
> because `checkout_submodules.py --platform esp32 --shallow` only fetches the submodules needed
> for the **firmware** build — `perfetto` is a host-tool-only dependency and stays empty.
> **You do not need the host tools**: Home Assistant performs the commissioning, not `chip-tool`.
> `--no-host-tool` skips exactly the part that requires `perfetto`.
>
> If you *do* want `chip-tool` later, fetch the missing submodule and re-run:
> ```bash
> cd ~/esp/esp-matter/connectedhomeip/connectedhomeip
> git submodule update --init --depth 1 third_party/perfetto/repo
> cd ~/esp/esp-matter && ./install.sh
> ```
> The `pw: command not found` / `pop_var_context` warnings during `install.sh` are cosmetic
> (pigweed bootstrap in bash) and do not affect the firmware build.

---

## 4. Activate the environment (per shell)

Both scripts must be sourced in every new terminal that runs `idf.py`:

```bash
. ~/esp/esp-idf/export.sh          # sets IDF_PATH + toolchain
. ~/esp/esp-matter/export.sh       # sets ESP_MATTER_PATH
```

> Without `ESP_MATTER_PATH`, CMake aborts immediately with *"Please set ESP_MATTER_PATH…"*
> (see [`../CMakeLists.txt`](../CMakeLists.txt)).

Convenient alias (once, in `~/.bashrc`):

```bash
echo "alias get_matter='. ~/esp/esp-idf/export.sh && . ~/esp/esp-matter/export.sh'" >> ~/.bashrc
source ~/.bashrc
# from now on, in any new terminal:  get_matter
```

---

## 5. ⚠️ Shell gotcha: fish vs bash

If your login shell is **fish** (or zsh/…), sourcing `export.sh` (Bash syntax) fails with syntax
errors. The entire workflow — the `export.sh` scripts and the `~/.bashrc` alias — is
**bash-based**.

**Recommended:** start each ESP-IDF session by typing `bash`, then run the commands verbatim.
Alternatively use the shipped fish variants (`. …/export.fish`), but staying in bash avoids the
same friction at every later step.

The VS Code tasks in [`../.vscode/tasks.json`](../.vscode/tasks.json) already force a bash shell
and source both `export.sh` scripts, so building from the editor sidesteps this entirely.

---

## 6. Sanity check

```bash
idf.py --version          # -> ESP-IDF v5.4.1
echo $ESP_MATTER_PATH     # -> /home/<user>/esp/esp-matter
```

If both print sensible values, continue with [QUICKSTART.md](QUICKSTART.md).

---

## 7. Power-saving variant (optional, informational)

This firmware builds a mains-powered **Full Thread Device** (`CONFIG_OPENTHREAD_FTD=y`), whose
radio stays on (~74 mA) — the µA sleep modes do **not** apply. For a battery-powered derivative
you would switch to a **Sleepy End Device (MTD/SED)** and enable light-sleep in
`sdkconfig.defaults.esp32c6`. Not pursued here (see [HARDWARE.md](HARDWARE.md) §7.2).

---

## 8. Troubleshooting (setup)

| Symptom | Cause / fix |
|---|---|
| `. export.sh` syntax errors | Login shell is fish → type `bash` first, or use `export.fish` (§5) |
| `perfetto … missing` during `install.sh` | host tools → `./install.sh --no-host-tool` (§3) |
| `CMake … Please set ESP_MATTER_PATH` | forgot to source esp-matter → `. ~/esp/esp-matter/export.sh` |
| Build errors inside connectedhomeip | wrong ESP-IDF version → use exactly v5.4.1 (§2) |
| `Permission denied /dev/ttyACM0` | user not in `dialout`, or you didn't log out/in (§1) |
| pigweed bootstrap aborts | reinstall the §1 dependencies; ensure enough RAM/disk |

---

## References
- esp-matter: <https://github.com/espressif/esp-matter>
- esp-matter "Developing" (ESP32-C6, Thread): <https://docs.espressif.com/projects/esp-matter/en/latest/esp32c6/developing.html>
- ESP-IDF Get Started (Linux/macOS): <https://docs.espressif.com/projects/esp-idf/en/stable/esp32c6/get-started/linux-macos-setup.html>
- connectedhomeip (Matter SDK): <https://github.com/project-chip/connectedhomeip>
