# Smart Brew Controller

A pressure and flow profiling controller for espresso machines that have a **vibratory pump**,
a **switched AC pump feed**, their own logic board, and a low-voltage **momentary brew button**.
Only the **Gemilai 3007L** has been tested. Other machines have not been tested and require
verifying before building that they have a vibratory pump, a switched AC pump feed (see
[`docs/Hardware.md`](docs/Hardware.md#62-pump-power-and-zero-cross-robotdyn-dimmer)), and a
low-voltage momentary brew button read by the machine's control board. **Not supported:**
rotary-pump machines, and mechanical-lever machines (such as E61 lever machines like the Lelit
Mara) that do not use a low-voltage momentary brew button.

It replaces nothing. The machine keeps its boiler control, 3-way solenoid, safety cut-outs and
autofill logic (note that because pump power passes through the controller's TRIAC, controller
power loss or a fault stops the pump — including pump-driven boiler autofill; see below). The
controller adds a TRIAC stage in the pump feed, a pressure transducer on the brew line and an
isolated relay across the brew button. That lets it press the button, then run the pump along a
multi-phase pressure or flow profile and stop the shot on weight from a Bluetooth scale.

https://github.com/user-attachments/assets/4e537619-b1ec-492a-8c5e-48a55caaf92f

<sub>**A real shot, start to finish** (51 s). Pre-infusion at 3 bar, extraction at
9 bar, then the Bluetooth scale stops the shot at the 36 g target. Cyan is the measured pressure,
purple the weight in the cup, the dashed yellow line the flow the scale measures.</sub>

> **⚠ Mains voltage.** This project switches the pump's 110/230 V AC supply and is wired into a
> machine that holds a pressurised boiler. Wrong wiring can cause electric shock, fire, or a
> scalding release of hot water or steam. Because pump power runs through the controller's TRIAC,
> if the controller is unpowered or holds the gate off after a fault, the pump will not run —
> including boiler autofill on machines that use the pump for autofill. Only build it if you are
> competent to work on mains equipment, keep the machine unplugged while you work on it, and read
> [`docs/Hardware.md`](docs/Hardware.md) first. Modifying your machine will probably void its
> warranty. The project is provided as is, without warranty (see [`LICENSE`](LICENSE)), and you
> use it at your own risk.

## Background

<img src="docs/images/machine-outlook.jpg" alt="The Gemilai 3007L with the controller fitted: two 3D-printed boxes on the side of the machine hold the electronics" width="300" align="right">

My first espresso machine was a Gemilai 3007L. I soon found that it had no over-pressure valve
(OPV), so I fitted an aftermarket one. At the same time I wired the pump through a simple dimmer,
which let me set the brew pressure by hand. That worked well, but it meant turning a knob during
every shot.

I also realised that if a Bluetooth scale could stop the shot at the right weight, I would not
have to watch the machine while it brewed. The machine has a single boiler, so it cannot steam
while it brews, but I could get the milk ready in the meantime.

I had built several ESP32 projects before, so I started this one with a simple goal: replace the
manual dimmer with an ESP32 and let it press the brew button too. The ESP32 also has Bluetooth, so
it can read the scale. Put together, the controller can run the pump at a different pressure in
each stage of the shot and stop it on weight.

Some commercial machines already do all of this, and they inspired the modification. While working
on it, I realised that other DIYers and coffee lovers could use the same thing on their own
machines. So the project is open: build your own, adapt it to your machine, and if you can, help
make it better (see [Contributing](#contributing)).

<br clear="right">

---

## What it does

- **Profiles.** Multi-phase pressure, flow, power and pause phases, with shaped ramps and exit
  triggers on time, pressure, flow and weight. A visual editor is in the dashboard. Profiles can
  be imported from and exported to common JSON profile formats.
- **Closed-loop control at 100 Hz.** PID with feed-forward from a pump model, derivative on
  measurement and anti-windup during pre-infusion.
- **Weight-based stop.** Predictive cutoff from the cup's flow rate, with a drip lag the
  controller learns from each shot. The yield recorded is the weight that actually ended up in the
  cup.
- **Self-calibrating flow model.** The pump flow estimate is calibrated against the scale over the
  steady part of each shot ([`docs/PumpFlow.md`](docs/PumpFlow.md)).
- **Safety.** Pre-brew hardware check and verified tare; over-pressure, sensor-fault, lost
  zero-cross and maximum-time cut-offs; the power stage is disarmed during firmware updates.
- **Clients.** A web dashboard served by the controller (also installable as a PWA), an Android
  app for the Amazon Echo Show 5, and Waveshare touch displays (3.5", 2.0" landscape, and 1.46"
  round). All of them show live shot state and control brewing; the web dashboard, Android app, and
  3.5" display also show live pressure, flow, and weight curves. The last 15 shots, with their
  curves, are kept in a brew ledger on the controller.
- **Brew journal sync.** Link the controller to a
  [Coffee Brew Logger](https://coffeebrew.smartlife3d.com) account and every finished shot is
  uploaded on its own, with its pressure, flow and weight curve. Shots wait on the controller
  through Wi-Fi or server outages and are sent when the link is back
  ([screenshots](#coffee-brew-logger-sync)).
- **Works without a client.** Profiles, interlocks and the weight stop all run on the controller,
  so a display or phone that disconnects mid-shot changes nothing.

## Screenshots

### Web dashboard

![The web dashboard after a Gentle Lever test shot: live pressure over the profile's target curve, estimated pump flow and timer](docs/images/dashboard-shot-graph.jpg)
<sub>**Shot graph.** Measured pressure (solid cyan) over the profile's target (dashed), with the
estimated pump flow in amber. This Gentle Lever test ran on a blind basket: with no water flowing
through it, the pressure holds instead of following the decline.</sub>

| | |
|---|---|
| ![Brew screen with the Classic 9-Bar profile loaded: target curve, phase cards, weight, Start Brew and Grouphead Flush](docs/images/dashboard-brew-screen.jpg) | ![Brew ledger listing recent shots with their curve, yield, peak pressure and time](docs/images/dashboard-brew-history.jpg) |
| **Brew screen.** The selected profile's target curve and phases, the scale's weight and flow, and one-tap Start Brew and Grouphead Flush. | **Brew ledger.** The last 15 shots, each with its pressure curve, yield, peak pressure and shot time. |
| ![Controller settings, Hardware tab: discovered and paired Bluetooth scale, weight and connection status](docs/images/dashboard-scale-pairing.jpg) | ![Grouphead flush in progress: countdown, pressure and flow, Stop Flush button](docs/images/dashboard-grouphead-flush.jpg) |
| **Scale pairing.** Scan for Bluetooth scales, pair one, tare it and see its connection state. | **Grouphead flush.** A timed rinse of the group, with live pressure and flow and a stop button. |

### Coffee Brew Logger sync

New in 1.7.0. Pair the controller with your
[Coffee Brew Logger](https://coffeebrew.smartlife3d.com) journal once, and each shot you pull
shows up there within about a minute of it ending. There is nothing to export or type in.

![A shot in Coffee Brew Logger synced from the controller: dose, yield, time, bean, grinder and brewer, with the shot's pressure curve over the profile target and a 9.7 bar peak](docs/images/sync-brew-logger-sync-history.png)
<sub>**A synced shot in the journal.** The controller sends the yield, shot time, profile and its
target yield, peak pressure and the full pressure, target, flow and weight curve. The journal
takes the bean from the device's brew defaults, and the grinder, brewer, dose, grind and
temperature from the recipe it keeps for that profile.</sub>

| | |
|---|---|
| ![Controller settings, Tools tab: Coffee Brew Logger section showing Linked, an empty upload queue, the last sync time, Resync shots and Unlink](docs/images/sync-controller-sync-setup.png) | ![Coffee Brew Logger, Connected devices: a linked SmartBrew device with its brew defaults, plus Show pairing code and Enter code from device to add another](docs/images/sync-brew-logger-sync-setup.png) |
| **On the controller** (Settings → Tools → Coffee Brew Logger). Link status, upload queue, last sync, **Resync shots** and **Unlink**. | **In the journal** (Connected devices). Pair with a code shown on either side, then pick the bean (and batch) that synced shots use. |

- **Pairing works from either side.** The controller shows a code to enter in the journal, or
  the journal shows one to type on the controller. Approve the link in the journal.
- **Each profile becomes a recipe.** The first shot with a profile creates a recipe of the same
  name in the journal, with the profile's target as its yield. Add the grinder, brewer, dose,
  grind and temperature to that recipe once: the shots already waiting for those details are
  completed (and their dose taken from stock), and every later shot with the profile uses them.
  Renaming the profile or changing its target on the controller updates the recipe; nothing
  else in it is overwritten.
- **Only new shots are sent.** Shots already on the controller when you pair stay local.
  **Resync shots** queues the shots recorded since pairing again, and the journal skips any it
  already holds.
- **It runs in the background.** Shots wait in an outbox of up to 100 on the controller that
  survives a reboot, and failed uploads are retried with backoff. Sync pauses while a shot is
  brewing or a firmware update is running. Simulated shots are never sent.
- All traffic uses certificate-verified TLS to a fixed host. The device token stays on the
  controller.

### Dedicated displays

| | |
|---|---|
| ![Waveshare ESP32-S3 3.5 inch touch display in a 3D-printed stand, showing a live shot](docs/images/display-waveshare-3.5.jpg) | ![Amazon Echo Show 5 running the Android app, showing the brew screen](docs/images/display-echo-show-5.jpg) |
| **Waveshare ESP32-S3-Touch-LCD-3.5B** in a 3D-printed stand, mid-shot ([`display-waveshare-3.5/`](display-waveshare-3.5/README.md)). | **Amazon Echo Show 5** running the Android app on LineageOS ([`android-app/`](android-app/README.md)). |

## Hardware at a glance

<img src="docs/images/diy-circuit-board.jpg" alt="The prototype controller: an ESP32-S3 on perfboard in the top box, the RobotDyn dimmer and a 5 V supply in the bottom box" width="360" align="right">

The prototype on the Gemilai 3007L. The top box holds the ESP32-S3 on perfboard, with plug-in
connectors for the sensor and control wiring. The bottom box
holds the RobotDyn AC dimmer and a 5 V mains power supply. The cases are in
[`3D print/`](3D%20print/).

<br clear="right">

| Part | Supported |
|---|---|
| Controller | ESP32-S3-WROOM-1 N8R8 (8 MB flash, 8 MB PSRAM), e.g. ESP32-S3-DevKitC-1 |
| Power stage | RobotDyn AC dimmer module (zero-cross output + TRIAC gate) |
| Pressure | 0.5–4.5 V transducer (1.2 or 1.6 MPa) through a 10 k/20 k divider, ADS1115 or the internal ADC |
| Brew button | TLP222A / AQY212EH PhotoMOS relay (or PC817) across the machine's button |
| Pumps | Vibratory pumps only: Ulka EX5/EP5, Ulka EX4/EP4, Olab Silent Green, or custom parameters (rotary pumps unsupported) |
| Scales (BLE) | Bookoo Themis, Timemore Black Mirror, Acaia Lunar/Pearl/Pyxis, Felicita, Decent, Cocinare, and the companion ESP32-C3 scale in this repo |
| Displays | Web browser / PWA, Android (Echo Show 5), Waveshare ESP32-S3-Touch-LCD-3.5B, 2.0 (landscape), and 1.46 (round) |

Parts list, wiring, GPIO map and first power-up checks: [`docs/Hardware.md`](docs/Hardware.md).

## Roadmap

- **A compact circuit board.** The prototype lives in two boxes on the outside of the machine. A
  dedicated board that combines the controller, the power stage and the power supply, and is small
  enough to fit inside the machine, is being designed. The compact PCB hardware design is
  **proprietary / all rights reserved**: its design files are not included in this repository, no
  license to the PCB design is granted here, and buying a physical board (if offered) grants use of
  that board only. All software and firmware in this repository remain open source
  (`GPL-3.0-or-later`).

## Quick start

You need [PlatformIO](https://platformio.org/) (CLI or the VS Code extension).

```bash
git clone https://github.com/smartlife3d/smartbrew-espresso.git
cd smartbrew-espresso
```

**macOS / Linux:**

```bash
./flash.sh          # build the controller firmware and flash it over USB (asks for the port)
./monitor.sh        # serial console at 115200 baud - type `help`
```

**Windows (PlatformIO CLI or VS Code):** `./flash.sh` and `./monitor.sh` require bash on
macOS/Linux; on Windows run PlatformIO directly:

```powershell
pio run -t upload              # add --upload-port COMx if needed
pio device monitor             # 115200 baud (add -p COMx if needed)
```

**DevKitC-1 USB ports:** Most ESP32-S3-DevKitC-1 boards have two USB-C ports (`USB` and `UART`).
The firmware uses native `USB` (USB CDC, `ARDUINO_USB_CDC_ON_BOOT=1`) as the primary console and
mirrors `UART0` at 115200 baud, so either port works for flashing and monitoring. Native `USB`
briefly disconnects on every reset (`./monitor.sh` reconnects automatically; on Windows or with
`pio device monitor`, the `UART` port avoids reset disconnects).

1. **First boot.** With no Wi-Fi stored, the controller opens a hotspot named `SmartBrew-XXXX`.
   Join it from a phone; the setup page opens by itself (or go to `http://192.168.4.1/wifi`).
   Enter your 2.4 GHz network.
2. **Open the dashboard** at `http://smartbrew.local`, or at the IP address the console prints.
3. **Bench test before wiring into the machine.** Complete Stages 1–4 of
   [`docs/Testing.md`](docs/Testing.md) on the bare controller board (no mains connected) before
   installing the controller in your espresso machine.
4. **Before the first shot**, set the pump model, sensor range, mains frequency and ADC source in
   Settings → Hardware, and verify the hardware checks in [`docs/Hardware.md`](docs/Hardware.md)
   and [`docs/Testing.md`](docs/Testing.md).

> A normal firmware flash keeps the brew ledger, the profiles and the settings. `pio run -t uploadfs`
> and a full chip erase do not. See [`docs/Operation.md`](docs/Operation.md) before using them.

Building the display, the companion scale, the simulator and the Android app, plus OTA updates,
console commands, logs and troubleshooting, are all in [`docs/Operation.md`](docs/Operation.md).

## Documentation

| Document | Read it to… |
|---|---|
| [`docs/Hardware.md`](docs/Hardware.md) | choose parts, wire and solder the controller, and power it up safely |
| [`docs/Operation.md`](docs/Operation.md) | build and flash every program, set up Wi-Fi, update over the air, use the console, read the logs |
| [`docs/Dashboard.md`](docs/Dashboard.md) | use the web dashboard, the Android app and the Waveshare display |
| [`docs/Profiles.md`](docs/Profiles.md) | write, import and export brew profiles; the profile JSON format |
| [`docs/Testing.md`](docs/Testing.md) | run the automated tests and verify a build on the bench, stage by stage |
| [`docs/Architecture.md`](docs/Architecture.md) | understand how the firmware works: tasks, state machine, power stage, control loop, safety |
| [`docs/PumpFlow.md`](docs/PumpFlow.md) | understand the flow model, cup flow, weight cutoff and self-calibration |
| [`docs/API.md`](docs/API.md) | integrate with the controller: REST, WebSocket telemetry frame, commands, config keys |

Sub-projects have their own READMEs:
[`display-waveshare-3.5/`](display-waveshare-3.5/README.md),
[`display-waveshare-2.0/`](display-waveshare-2.0/README.md),
[`display-waveshare-1.46/`](display-waveshare-1.46/README.md),
[`companion-c3-scale/`](companion-c3-scale/README.md),
[`simulator-esp32s3/`](simulator-esp32s3/README.md),
[`android-app/`](android-app/README.md),
[`3D print/`](3D%20print/README.md).

## Repository layout

```
include/                 shared headers: pins, config, profiles, pump model, telemetry frame
src/                     controller firmware
  brew_controller.*      brew state machine, interlocks, pre-brew gate, telemetry
  hal/                   power stage (zero-cross, TRIAC), pressure sensor, button relay
  control/               PID, profile engine, shot ledger, flow and weight rules
  scale/                 BLE scale manager and drivers
  network/               Wi-Fi, web server and API, UART bridge, OTA, Coffee Brew Logger sync
data/index.html          web dashboard (compiled into the firmware at build time)
display-waveshare-3.5/   Waveshare 3.5" touch display firmware (LVGL)
display-waveshare-2.0/   Waveshare 2.0" landscape touch display firmware (LVGL)
display-waveshare-1.46/  Waveshare 1.46" round touch display firmware (LVGL, simplified UI)
companion-c3-scale/      ESP32-C3 + HX711 Bluetooth scale
simulator-esp32s3/       hardware-in-the-loop simulator and host regression tests
android-app/             Android companion app (wraps the web dashboard)
3D print/                3D-printed DIY-build enclosure and display stand files (.3mf, CC BY-SA 4.0)
tools/                   serial monitor, web asset generator, flash and telemetry tools
docs/                    documentation (see above)
LICENSES/                full texts of third-party licenses
```

## Contributing

Contributions are welcome. [`CONTRIBUTING.md`](CONTRIBUTING.md) covers building, testing, and the
rules that keep the controller and its clients compatible. Report anything that could make the
hardware unsafe privately, as described in [`SECURITY.md`](SECURITY.md).

## License

This repository uses different licenses for software, documentation/3D-printable models, and
third-party components:

| Scope / paths | License | License text / details |
|---|---|---|
| **Software, firmware, tools & scripts** (`src/`, `include/`, `data/`, `display-waveshare-*/`, `companion-c3-scale/`, `simulator-esp32s3/`, `android-app/`, `tools/`, `*.sh`, and CAD generator scripts under `*/hardware/{mount,enclosure}/*.py`) | **GPL-3.0-or-later** (GNU General Public License v3.0 or later) | [`LICENSE`](LICENSE) |
| **Documentation** (`docs/`, root documentation such as `README.md`, `CONTRIBUTING.md`, `SECURITY.md`, `THIRD_PARTY.md`, `TRADEMARKS.md`, and sub-project `README.md` files) | **CC BY-SA 4.0** (Creative Commons Attribution-ShareAlike 4.0 International) | [`docs/LICENSE`](docs/LICENSE) |
| **3D-printable enclosures & mounts** (`3D print/` — DIY perfboard/DevKit build enclosures only, not the compact custom PCB — and printable mount/enclosure models and renders under `display-waveshare-*/hardware/mount/output/` and `companion-c3-scale/hardware/enclosure/output/`) | **CC BY-SA 4.0** (Creative Commons Attribution-ShareAlike 4.0 International) | [`3D print/LICENSE`](3D%20print/LICENSE) |
| **Compact PCB hardware design** *(not in this repository)* | **Proprietary / All rights reserved** (no license grant) | Design files are not in this repository; buying a physical board grants use of that board only. |
| **Third-party components** (vendored libraries, fonts, build-time dependencies) | Each component's own license | [`THIRD_PARTY.md`](THIRD_PARTY.md), component folders, and [`LICENSES/`](LICENSES/) |
| **SmartBrew & SmartLife3D names and logos** | Reserved trademarks (no grant under copyright licenses) | [`TRADEMARKS.md`](TRADEMARKS.md) |

- **Software license version:** project-authored software and firmware are licensed under
  **GPL-3.0-or-later**; the root [`LICENSE`](LICENSE) file contains the verbatim GNU GPLv3 text.
- **Compact PCB:** the compact PCB hardware design files are proprietary and are **not** stored in
  this repository. Nothing in this repository grants any license to the PCB design; purchasing a
  physical board grants use of that physical board only.
- **No trademark grant:** the open-source licenses above grant copyright and related rights only;
  **SmartBrew** and **SmartLife3D** names and logos are reserved. See
  [`TRADEMARKS.md`](TRADEMARKS.md).
- **Third-party components** keep their own licenses. They are listed in
  [`THIRD_PARTY.md`](THIRD_PARTY.md). License texts not shipped inside a vendored component's own
  folder, along with shared third-party texts (`Apache-2.0`, `LGPL-2.1`, `LGPL-3.0`, `OFL-1.1`),
  are in [`LICENSES/`](LICENSES/); build-time dependencies downloaded by PlatformIO and Gradle also
  include their own per-project `LICENSE`/notice files in their packages.

### Trademarks

**SmartBrew** and **SmartLife3D** names and logos are reserved; see [`TRADEMARKS.md`](TRADEMARKS.md)
for permitted truthful attribution/compatibility references and rules prohibiting use of the
reserved marks as branding for third-party forks, hardware, or commercial kits.

Other product and company names in this repository (scale, pump, display, board and
espresso-machine brands) are trademarks of their respective owners. They are used only to state
compatibility. This project is independent and is not affiliated with, endorsed by or sponsored by
any of them.
