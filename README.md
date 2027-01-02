# espos-atoms3r-fridge-control

Firmware for an M5Stack AtomS3R that runs a boat fridge with a Secop BD
compressor (BD35F, BD50F with an electronic unit such as 101N0340). It holds
the box at a setpoint you choose, shows the box temperature on the AtomS3R's
display, beeps on alarms and reports to Signal K. The fridge's own mechanical
thermostat stays in the circuit as the fallback: if the controller loses its
sensor, restarts or dies, the thermostat takes over.

Status: **v0.1, bench only.** It builds and its control logic is tested on
the host. It has not run on a fridge yet.

Built on [espOS](https://github.com/signalk-espOS/espOS): WiFi setup portal,
settings in a web UI, Signal K discovery and access request, signed
over-the-air updates.

## How it controls

Relay K1 sits with its normally closed contact in series with the thermostat
between the C and T terminals of the compressor's electronic unit.

* K1 released (coil off): the loop is closed, the thermostat decides. This is
  the state at power-on and whenever the controller has no valid box value.
* K1 energised: the loop is open, the compressor stops.

So the controller can stop the compressor but never start one the
thermostat holds off. Set the thermostat colder than the setpoint (about
8–10 °C box temperature on its own) so the controller has room to work.

The controller is a two-point regulator on the box air sensor: cooling is
allowed from setpoint + 1 K and blocked again at setpoint − 1 K. In every
state K1 keeps a minimum run (3 min) and a minimum pause (5 min), and a block
longer than 60 min is lifted whatever the controller wants.

Optional forced rest (`rest_after_s`, off with 0, the default): after the
compressor was allowed that long while the controller wanted cooling, K1
blocks it for `rest_s` (default 15 min, never longer than the maximum block).
The display then shows "resting" instead of "blocked", and the reason says
"forced rest". A due rest starts only once the box is 2 K below the
too-warm temperature (`warm_temp`); it ends early, after the minimum pause,
when the box rises above `warm_temp` or its sensor fails. Every block, a rest
cut short included, restarts the count, and so does a restart of the device. The rest is no break for the long-run
warning: `longRun` keeps counting through it and only a normal stop at the
setpoint clears it.

Relay K2 switches the evaporator fan (`fan_mode`, time x = `fan_time_s`):

| Mode | Fan runs |
|---|---|
| `auto` | while the compressor runs |
| `start` | for x from each compressor start |
| `delay` | from x after a start until the stop |
| `afterrun` | while the compressor runs and x after the stop |
| `afteronly` | only for x after each stop |
| `evap` | while the evaporator outlet is `fan_evap_delta` colder than the box (off 1 K below) |
| `on`, `off` | always, never |

The device does not measure the compressor current: in the local stage it
counts K1 released as running. When the thermostat controls, it cannot tell,
and every compressor mode follows the `evap` rule instead.

## Hardware

| Part | Notes |
|---|---|
| M5Stack AtomS3R | Display GC9107 (units before 2026-05-14) or ST7735S, chosen at build time |
| Atomic Port ABC Base | Grove ports for the relays and the sensor bus |
| 2 × M5 Mini 3A Relay Unit | K1 compressor block, K2 evaporator fan |
| 1–3 × DS18B20 | Box air (control sensor), evaporator inlet and outlet (optional) |
| 4.7 kΩ resistor | 1-Wire pull-up from data to 3V3 |
| Active piezo buzzer (or a passive piezo, Kconfig) | Alarms: short beeps, told apart by count |

Default pins (Kconfig): K1 on port A (GPIO 38), K2 on port B (GPIO 7),
1-Wire on the second wire of port A (GPIO 39), buzzer on the second wire
of port B (GPIO 8). Port C is free.

For wiring checks, the **Bench test** settings switch K1 and K2 by hand and
play a tune. The switches turn themselves off after a few minutes and at
every restart.

The **Hardware** tab of the web UI shows every reading once a second: the
three temperatures with their sensor ids, every DS18B20 on the bus, both
relays, the controller's stage and reason, the alarms and the free RAM.
Its K1 and K2 buttons show each relay's state and switch it through the
bench test, so the same safeguards apply. The data comes from
`GET /api/v1/app/status`.

## Settings

In the device's web UI, namespace **Fridge**:

* Control: setpoint, hysteresis, minimum run and pause, maximum block, fan
  mode, fan time and the evaporator difference of the `evap` mode.
* Sensors: ROM ids of the box and evaporator sensors (the log lists every
  sensor found at start), and how old a value may get.
* Alarms: too warm (default above 16 °C for 30 min), too cold (below 6 °C for
  10 min), long run (3 h), sensor missing (1 min).

Namespace **Sound** holds the alarm tunes in RTTTL. The button under the
display silences the current alarms; a new one sounds again.

## Signal K

Temperatures in kelvin.

| Path | Value |
|---|---|
| `environment.inside.refrigerator.air.temperature` | box air |
| `electrical.refrigerator.evaporator.inlet.temperature` | evaporator at the injection point |
| `electrical.refrigerator.evaporator.outlet.temperature` | evaporator end |
| `electrical.refrigerator.control.stage` | `local` (controller) or `thermostat` |
| `electrical.refrigerator.control.reason` | why, in words |
| `electrical.refrigerator.control.compressorAllowed` | K1 released |
| `electrical.refrigerator.control.demand` | the controller wants cooling |
| `electrical.refrigerator.control.fan` | K2 on |
| `electrical.refrigerator.control.setpoint` | setpoint in use |
| `notifications.refrigerator.{tooWarm,tooCold,longRun,sensorFault}` | alarms |

## Build

ESP-IDF v6.1.1 on Linux or WSL2. See `AGENTS.md`, "Build".

```bash
git submodule update --init --recursive
. ~/esp/esp-idf-v6.1.1/export.sh
scripts/build.sh -B build build
scripts/host-test.sh
```

The web UI (espOS's pages plus the Hardware tab) is built into `ui-dist/`,
which is committed, so a firmware build needs no Node. After a change in
`ui/`: `cd ui && npm ci && npm run build` (Node 22.18 or later).

## Licence

Apache-2.0. The display init sequences come from
[M5GFX](https://github.com/m5stack/M5GFX) (MIT).
