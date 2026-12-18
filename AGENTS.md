# espos-atoms3r-fridge-control

ESP-IDF 6 firmware for an **M5Stack AtomS3R** (ESP32-S3-PICO-1-N8R8, 8 MB
flash, 8 MB octal PSRAM, 128×128 display, one button) that controls a boat
fridge with a **Secop BD compressor** (electronic unit 101N0340). It reads
DS18B20 sensors, blocks the compressor through relay K1 in the
thermostat loop, switches the evaporator fan through relay K2, sounds a
piezo and reports everything to Signal K.

Built on **espOS** (`espos/` submodule, pinned to a release tag): WiFi,
provisioning portal, config store and web UI, Signal K discovery, token,
stream, mDNS, health watchdog, logs, core dump and signed OTA are espOS.
This repo is the controller on top.

## Layout

| Path | What |
|---|---|
| `components/fridge_logic` | The controller and the alarms. Pure C, no ESP-IDF: host-tested in `test/host` |
| `components/atoms3r_hal` | Pins (`board.h`, Kconfig), GC9107/ST7735S panel over raw esp_lcd IO, LP5562 backlight, relays, button, piezo |
| `main/` | `app_main.c` (start order), `sensors.c` (1-Wire task), `control.c` (control task, Signal K), `ui.c` (LVGL, button, tunes), `app_state.c` (what the tasks hand each other) |
| `main/api.c` | `GET /api/v1/app/status`, read-only, for the Hardware tab |
| `main/config/` | Settings namespaces `fridge`, `sound` and `bench`, shown in espOS's web UI |
| `ui/`, `ui-dist/` | espOS's web UI plus the Hardware tab (Preact, Vite); `npm run build` writes the gzipped `ui-dist/`, which is committed and built into the app image |
| `test/host` | Host tests of `fridge_logic`; `scripts/host-test.sh` runs them |

## Invariants

1. **K1 released is the safe state.** K1's NC contact sits in the C–T loop:
   coil off leaves the compressor to the mechanical thermostat. The relays
   are switched off first thing in `app_main`, and every path that does not
   know better releases K1. Never wire or code K1 into the compressor supply.
2. **K1 only after a valid box value.** No value, a stale value (older than
   `fridge.stale_s`) or one outside −10…50 °C means stage "thermostat".
3. **Minimum run, minimum pause and maximum block hold in every stage.**
   They live in `fridge_logic`, nowhere else. Change them there, with a host
   test.
4. **Sensors by ROM id, never by bus order.** The fallback to the only
   sensor on the bus applies only when no id is configured.
5. **LVGL only on the UI task.** No other task calls `lv_*`; it reads
   `app_status_t` instead. No lock exists, so a second caller is a bug.
6. **Signal K callbacks copy and return.** Config change callbacks run on
   the writer's task: they set a flag, the owning task reloads.

## Board facts that bite

* The display changed from **GC9107** to **ST7735S** on 2026-05-14. Pick it
  with `CONFIG_FRIDGE_PANEL_*` (menuconfig, or `sdkconfig.local`). M5GFX tells
  them apart by reading an ID over three-wire SPI; esp_lcd has no MISO here,
  so it is a build choice.
* The backlight is the **W channel of an LP5562** on the internal I2C (SDA
  G45, SCL G0, address 0x30), not a GPIO. Without it the panel stays dark.
* The Port ABC Base pins (`CONFIG_FRIDGE_PIN_K1/K2/ONEWIRE/PIEZO`): the
  relay unit switches on G38 at port A, G7 at port B and G5 at port C
  (measured on an AtomS3R, 2026-12-16). The 1-Wire bus is on G39, the second
  wire of port A; the buzzer is on G8, the second wire
  of port B. Port C stays free (G5, G6; both can read analog). Check
  a pin on the unit (bench test, relay click, meter) before wiring anything
  to the compressor.
* The `bench` settings switch the relays and play a tune by hand. They turn
  themselves off after `bench.minutes` and at every restart; keep it that
  way, a forgotten switch must never leave the compressor blocked. The bench
  bypasses the run and pause timers on purpose: energised K1 only blocks,
  and `bench.minutes` (at most 30) stays below the 60 min block limit. When
  the test ends the controller starts afresh, as at power-on (K1 released),
  and switches left true by a failed clear are ignored until they read false.
* The 1-Wire bus needs an external 4.7 kΩ pull-up to 3V3; the internal
  pull-up is on but too weak for long cables.
* `espos_start_opts_t.board` is `"M5Stack AtomS3R"` and the CMake project
  name is `fridge_control`. Never change either: OTA and the registry match
  on them.

## Build

ESP-IDF v6.1.1 in WSL2 (Ubuntu), the version in `.idf-version`. Always build
through the wrapper, never bare `idf.py build`:

```bash
. ~/esp/esp-idf-v6.1.1/export.sh
git submodule update --init --recursive
scripts/build.sh -B build build
scripts/host-test.sh
```

ESP-IDF refuses a project path that contains spaces, and building on `/mnt/c`
is slow: mirror a Windows checkout into WSL with `rsync -a --delete`
(excluding `build*/`, `managed_components/`, `sdkconfig*`,
`dependencies.lock`, `*.pem`) and build there.

**Windows checkouts:** espOS has no `.gitattributes`, so with
`core.autocrlf=true` its shell scripts arrive with CRLF and fail in WSL.
Set `git -C espos config core.autocrlf false` and check the submodule out
again.

Flash from Windows with esptool, always with `@flash_args` (it also resets
`otadata`):

```powershell
cd \\wsl$\Ubuntu\home\thomas\dev\espos-atoms3r-fridge-control\build
py -m esptool --chip esp32s3 -p COMx -b 460800 --before default-reset --after hard-reset write-flash "@flash_args"
```

Zero warnings is the gate; CI fails on compiler, linker and CMake warnings,
and the host tests build with `-Werror`. sdkconfig: espOS's defaults first,
this repo's `sdkconfig.defaults` holds only what differs, a git-ignored
`sdkconfig.local` takes bench overrides. Defaults reach a fresh `sdkconfig`
only, so delete it after changing any of them.

Verify on the device: `curl http://<device>/api/v1/logs?limit=200`,
`/api/v1/system/info`, `/api/v1/sk/status`.

## Test servers

Test against the local Signal K test server first. The owner's boat server
is the only other one, and **every contact with it needs the owner's
approval first**: connecting, sending a request, and above all any PUT or
delta that changes state there. Never flash or switch a relay on board
without the owner's go-ahead. Never sign in on the owner's behalf.

## Never commit

WiFi SSIDs or passwords, server IPs or hostnames, API keys, tokens, `*.pem`,
sensor ROM ids from the boat, or any other boat configuration: not in
source, `sdkconfig.defaults` or Kconfig defaults. Site config lives in NVS.

## Licensing

Apache-2.0. Every file carries the two SPDX lines. The panel init lists come
from M5GFX (MIT) and say so. Runtime and bundled dependencies stay
permissive.

## Commits and pull requests

* Conventional Commits, `<type>(<scope>): <subject>`, imperative, lower case,
  no trailing period, subject at most 50 characters. PR titles become the
  release notes.
* Types: `feat`, `fix`, `perf`, `refactor`, `revert`, `docs`, `test`, `build`,
  `ci`, `chore`. Scopes: `hal`, `display`, `control`, `alarms`, `sensors`,
  `ui`, `ci`, `deps`.
* Commits end with `Co-Authored-By: Claude …`, PR descriptions with
  "🤖 Generated with Claude Code".
* Every change goes through a pull request from its own branch; nothing is
  pushed to `main` directly. One logical change per PR. Squash-merge every
  PR with the PR title as the subject:
  `gh pr merge N --squash --subject "<PR title> (#N)" --match-head-commit <sha>`.
* CodeRabbit reviews each PR (`.coderabbit.yaml`, profile "assertive"). Check
  every comment against the code: fix what holds, answer what does not with
  the reason. A reply on a review thread ends with
  `_🤖 Addressed by [Claude Code](https://claude.com/claude-code)_`; resolve
  the thread after answering. If no review starts, comment
  `@coderabbitai review`.
* No version bumps in feature or fix PRs; release-please owns `version.txt`.
  Its release PR gets no checks (opened with the workflow token): close and
  reopen it once by hand.
* Never commit, push or merge unless the owner asks.

## Comments and docs

Comments say why, not what. No development narrative in comments or docs;
that is git history. Docs follow espOS's style: lead with what the reader does
or gets, short sentences, a number or file name rather than an adjective.
Write **Signal K** with a space and **espOS** with a small e.
