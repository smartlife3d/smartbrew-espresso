# SmartBrew Client Display (Waveshare 2.0" Landscape ESP32-S3-Touch-LCD-2)

> Part of the Smart Brew Controller - see the [main README](../README.md). Building and flashing all programs: [`docs/Operation.md`](../docs/Operation.md). Telemetry frame it decodes: [`docs/API.md`](../docs/API.md).

A standalone minimalist landscape client display firmware (and matching 3D-printed Lelit Elizabeth front-edge mount) for the **Waveshare ESP32-S3-Touch-LCD-2** (SKU: `29667`). It uses the same network stack, binary telemetry protocol, and tap-to-brew / wheel-picker workflow as the [1.46" round display](../display-waveshare-1.46/README.md), tailored for the **320 × 240 landscape** IPS touchscreen.

---

## Hardware Specifications (verified from official Waveshare schematic)

- **Microcontroller**: ESP32-S3R8 (Dual-core Xtensa LX7 @ 240 MHz, 16 MB QIO Flash, 8 MB Octal PSRAM)
- **Display**: 2.0-inch IPS LCD (**ST7789T3**, 4-wire SPI on `SPI2_HOST` @ 40 MHz, `240 × 320` native → **`320 × 240` landscape**)
  - `MOSI = GPIO 38`, `CLK = GPIO 39`, `CS = GPIO 45`, `DC = GPIO 42`, `RST = NC` (RC + SWRESET)
- **Backlight**: `GPIO 1` (active HIGH PWM via NPN `T1`, 20 kHz, 10-bit, default 80%)
- **Touch**: Capacitive Touch (**CST816D** over I²C at `0x15`, `SDA = GPIO 48`, `SCL = GPIO 47`, `INT = GPIO 46`)
- **Audio**: No onboard speaker/DAC or buzzer on SKU `29667`.
- **Orientation**: Defaults to **Landscape, USB-C on LEFT** (`DISPLAY_ROTATE_180 = 0` in [`include/pin_config.h`](include/pin_config.h)), flippable live to **USB-C on RIGHT** under **Menu → System → Rotation** (persisted in NVS).
- **mDNS Hostname**: `smartbrew-display-20.local`

---

## Landscape UI (320 × 240, No Swipes)

Every screen fills a `308 × 222` rounded card below a full-width top-edge progress bar (`320 × 6`) and translucent connection pill (controller portafilter icon, scale dot + `SCALE`, optional `SIM` badge).

### Main Brew Screen
- **Idle (emerald)**: Active profile name, large `START` label, target/last-shot weight, and `HOLD FOR MENU` cue.
  - **Quick 1-tap** (`< 300 ms`) starts brewing immediately.
  - **Hold 0.65 s** (silent first `300 ms`, white top-bar sweep `300 → 650 ms`) opens the **Menu**. Releasing between `300–650 ms` cancels silently.
- **Brewing (crimson)**: Profile name, elapsed time, pressure (`bar`), and hero `weight / target`. **Single-tap** anywhere to **STOP** immediately.

### Menu (Borderless Spinning Wheel Picker)
Bright-white `montserrat_30` center selection flanked by dimmed `montserrat_16` neighbors, with anti-jitter tap/step/spin handling:
1. **Profile** — Infinite wheel picker; tap center or **SELECT** to switch profile and return to Main.
2. **Flush** — Dedicated screen with 1-tap **START FLUSH** (`5.0 s`); turns full crimson countdown for 1-tap stop.
3. **Tare** — Live scale weight readout + large 1-tap **TARE SCALE** button.
4. **System** — 5-item infinite wheel with live detail text and dynamic action pill:
   - **Find Controller** — Opens full-screen teal controller picker (`RESCAN` / `BACK`).
   - **Wi-Fi Setup** — Combined screen with SSID status, 1-tap **Wi-Fi Setup Portal** (`SmartBrew-Display-XXXX`), and two-tap **Reset Wi-Fi**.
   - **Brightness** — Cycles `40% / 60% / 80% / 100%`.
   - **Rotation** — Flips live between **USB Left** and **USB Right** (saved in NVS).
   - **Simulation** — Toggles dry-run simulation mode (`ON / OFF`).

---

## Screen Saver

After **10 minutes without touch**, the display shows a drifting espresso cup bounded inside `320 × 240`. Any touch returns to the previous screen intact. Stays off while the controller is busy (`STARTING`, `BREWING`, `FLUSHING`, `STOPPING`).

---

## Building and Flashing

### Build Only
```bash
pio run -d display-waveshare-2.0
```

### Flash to Waveshare 2.0" Board
```bash
chmod +x display-waveshare-2.0/flash.sh
./display-waveshare-2.0/flash.sh            # Interactive port menu
./display-waveshare-2.0/flash.sh --list     # List detected serial devices
./display-waveshare-2.0/flash.sh --build-only
```

---

## 3D-Printed Lelit Elizabeth Landscape Mount

See [`hardware/mount/README.md`](hardware/mount/README.md) for the support-free 3-part mount (`slim_front_pod.stl`, `rear_retainer_cover.stl`, `2× lelit_edge_hook.stl`) sized to the official `58.8 × 37.1 mm` board, `12.8 mm` 90° USB-C adapter (hidden on the left side), and `2.2 × 7.8 mm` Lelit front edge.
