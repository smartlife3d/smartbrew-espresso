# 3D-Printed Enclosures and Display Stand

This folder holds the 3D-printed prototype enclosure and display stand models shown in the
[main README](../README.md). These enclosures are for the **DIY build only** — the ESP32-S3 on
perfboard / DevKitC-1 in the top box and the RobotDyn dimmer + 5 V supply in the bottom box.
They are **not** enclosures for the compact custom PCB: that board and any enclosure for it are
separate, proprietary, and not in this repository. The models in this folder are open
(CC BY-SA 4.0, see License below).

> **⚠ Mains safety caution.** 3D-printed parts are **not** certified mains electrical enclosures
> (they are not UL/IEC flame-rated or IP-rated mains protection). Mount the power enclosure away
> from the boiler and group head, keep mains and low-voltage wiring physically separated, and use
> insulated crimp terminals, heat-shrink, strain relief, and an optional (recommended) inline fuse
> as described in [`docs/Hardware.md`](../docs/Hardware.md).

## Files in this folder

| File | Description |
|---|---|
| `MCU case.3mf` | Enclosure body for the ESP32-S3 controller perfboard (top box on the prototype) |
| `MCU cover.3mf` | Cover/lid for `MCU case.3mf` |
| `Power Case.3mf` | Enclosure body for the RobotDyn AC dimmer module and 5 V power supply (bottom box on the prototype) |
| `Power Cover.3mf` | Cover/lid for `Power Case.3mf` |
| `3.5 inch display.3mf` | Stand/housing for the Waveshare 3.5" touch display |

Other printable mounts and enclosures live inside their respective sub-projects:

- Waveshare 2.0" landscape display mount: [`display-waveshare-2.0/hardware/mount/`](../display-waveshare-2.0/hardware/mount/README.md)
- Waveshare 3.5" display mount: [`display-waveshare-3.5/hardware/mount/`](../display-waveshare-3.5/hardware/mount/README.md)
- Waveshare 1.46" round display mount: [`display-waveshare-1.46/hardware/mount/`](../display-waveshare-1.46/hardware/mount/README.md)
- Companion BLE scale enclosure: [`companion-c3-scale/hardware/enclosure/`](../companion-c3-scale/hardware/enclosure/README.md)

## Material guidance (general guidance only)

These notes are general material guidance rather than a qualified thermal or electrical
specification. Espresso machine panels and areas near the boiler and group head get warm during
operation, and standard PLA can soften and warp. Consider a higher-temperature filament such as
**PETG**, **ABS**, or **ASA** (or a flame-retardant grade where available for the power enclosure),
mount both boxes on an exterior surface away from direct boiler heat, and verify fit and
clearances after printing.

## License

The 3D-printable enclosure and stand files in this directory — as well as the printable mount and
enclosure models and renders in `display-waveshare-*/hardware/mount/output/` and
`companion-c3-scale/hardware/enclosure/output/` — are licensed under the **Creative Commons
Attribution-ShareAlike 4.0 International License (CC BY-SA 4.0)**. See [`LICENSE`](LICENSE) for the
full text. The Python CAD generator scripts alongside those sub-project models are licensed under
**GPL-3.0-or-later** ([`../LICENSE`](../LICENSE)).
