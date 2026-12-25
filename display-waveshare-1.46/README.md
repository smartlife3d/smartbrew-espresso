# SmartBrew Client Display (Waveshare 1.46" Round ESP32-S3-Touch-LCD-1.46)

> Part of the Smart Brew Controller - see the [main README](../README.md). Building and flashing all programs: [`docs/Operation.md`](../docs/Operation.md). Telemetry frame it decodes: [`docs/API.md`](../docs/API.md).

A standalone, minimalist round-screen client display firmware for the **Waveshare ESP32-S3-Touch-LCD-1.46** (SKU: `29565`). It connects to the SmartBrew Espresso Profile Controller over Wi-Fi via WebSocket and HTTP REST, using the exact same network stack and binary telemetry protocol as the [3.5" display](../display-waveshare-3.5/README.md), but pared down for the compact 1.46" circular screen: profile selection, a large Start/Stop button, hero live weight, and only the most useful shot metrics.

---

## Hardware Specifications

- **Microcontroller**: ESP32-S3R8 (Dual-core Xtensa LX7 @ 240 MHz, 16 MB QIO Flash, 8 MB Octal PSRAM)
- **Display**: 1.46-inch round IPS LCD panel (**SPD2010** controller, Hardware QSPI, **412 × 412** native)
- **Touch**: Capacitive Touch (SPD2010 over I2C at `0x53`, interrupt on `GPIO 4`)
- **I/O Expander**: TCA9554 (I2C at `0x20`)
  - `P0` (`EXIO_PIN1`): Touch Reset
  - `P1` (`EXIO_PIN2`): LCD Reset
- **Backlight**: `GPIO 5` (PWM 20 kHz, 10-bit resolution, default 80%)
- **Speaker**: Onboard **PCM5101A** I²S DAC (`BCLK=48`, `LRC=38`, `DOUT=47`, 44.1 kHz 16-bit stereo Philips I²S, no MCLK)
- **Power Latch / Button**: `PWR_KEY = GPIO 6` (active LOW), `PWR_HOLD = GPIO 7` (latched HIGH on battery boot; hold PWR ~2 s to shut down)
- **Pinout**:
  - QSPI: `CS=21`, `CLK=40`, `D0=46`, `D1=45`, `D2=42`, `D3=41`, `TE=18`
  - I2C Bus: `SDA=11`, `SCL=10` (400 kHz)

---

## Full-Screen Circular UI (Rotatable 180° / 0°)

Every screen fills the entire circular bezel (`394 × 394` hero circle inside the `410 × 410` progress ring) for maximum readability and easy tapping. Display & touch default to **180°** (`DISPLAY_ROTATE_180 = 1` in [`include/pin_config.h`](include/pin_config.h)) for top-USB mounting and can be flipped live anytime under **Menu → System → Rotation** (persisted in NVS).

### Fixed Overlays
- **Outer Progress Arc**: Shows live `weight / target_weight` in amber (emerald at target, sky blue during flush, rose on fault), or a white sweep (`300 → 650 ms`) while holding the main screen for the Menu.
- **Translucent Top Status Pill**: Espresso controller portafilter icon (emerald/rose), small scale dot + `SCALE` label, and `SIM` badge when simulation mode is active.

### Main Brew Screen (Single-Tap Start / Stop, Hold for Menu)
- **Idle**: Full-screen emerald **START** circle showing the active profile name and target/last-shot weight (`HOLD FOR MENU` cue at the bottom).
  - **Quick 1-tap** (`< 300 ms`) starts brewing immediately.
  - **Hold 0.65 s** (silent first `300 ms`, white outer ring sweeps `300 → 650 ms`) opens the **Menu**. Releasing between `300–650 ms` cancels silently without starting a brew.
- **Brewing**: Full-screen crimson circle showing elapsed time, `scale weight / target weight`, and pressure (`bar`). **Single-tap** anywhere to **STOP** immediately.

### Menu (Spinning Wheel Picker)
1. **PROFILE**: Borderless timer-style spinning picker wheel (`lv_roller`) with magnified center selection (`montserrat_36`) and dimmed neighbors (`montserrat_20`); spin to browse, then tap the centered item or **SELECT** to activate and return to the main screen.
2. **FLUSH**: Dedicated flush screen with a large 1-tap **START FLUSH** (`5.0 s`) button. While flushing, the full screen turns crimson with a live countdown; **single-tap** anywhere to stop.
3. **TARE**: Dedicated tare screen showing live scale weight and a large 1-tap **TARE SCALE** button (flashes `TARED!`).
4. **SYSTEM**: Timer-style spinning picker wheel with live status readout and dynamic action pill for 6 items (tap the centered item or action pill to open/toggle):
   - **Find Controller** — Opens a full-screen teal controller picker.
   - **Wi-Fi Setup** — Combined screen showing current SSID, 1-tap **Wi-Fi Setup Portal** (`SmartBrew-Display-XXXX`), and two-tap **Reset Wi-Fi**.
   - **Brightness** — Cycles screen brightness (`40% / 60% / 80% / 100%`).
   - **Sound** — Toggles speaker feedback chimes (`ON / OFF`).
   - **Rotation** — Flips screen and touch live between **180°** and **0°** (saved in NVS).
   - **Simulation** — Toggles dry-run simulation mode (`ON / OFF`).

---

## Audio Feedback

The onboard PCM5101A speaker plays short non-blocking chimes via a dedicated FreeRTOS task on Core 0:
- **Touch**: Crisp ~22 ms tap tick on button presses and screensaver wake.
- **Brew Start**: Ascending 2-note chime (`C6 → E6`) whether started on-screen or remotely.
- **Brew Complete**: Warm 3-note chime (`E6 → G6 → C7`) when a shot finishes.
- **Manual Stop / Abort / Fault**: Gentle descending 2-note tone (`A5 → E5`).

Mute or re-enable audio anytime in **Settings → SOUND: ON / OFF** (saved in NVS).

---

## Screen Saver

After **10 minutes without touch**, the display switches to a floating espresso cup screen saver bounded inside the circular bezel. Any touch returns to the previous screen intact. While the controller reports `STARTING`, `BREWING`, `FLUSHING`, or `STOPPING`, the screen saver stays off.

---

## Building and Flashing

### 1. Build Firmware
```bash
pio run -d display-waveshare-1.46
```

### 2. Flash to Waveshare 1.46" Board
```bash
chmod +x display-waveshare-1.46/flash.sh
./display-waveshare-1.46/flash.sh            # Interactive menu or remembered port
./display-waveshare-1.46/flash.sh --list     # List detected serial devices
./display-waveshare-1.46/flash.sh -p 2 --no-monitor
./display-waveshare-1.46/flash.sh --build-only
```

### 3. Wi-Fi & Controller Setup
Tap the gear icon at the bottom of the screen to:
- Launch the **Wi-Fi Setup Portal** (`SmartBrew-Display-XXXX` -> `http://192.168.4.1`).
- Tap **Find Controller** to scan the LAN and pick your SmartBrew Controller.
- Cycle screen **Brightness** (40% / 60% / 80% / 100%).
- Toggle **Simulation Mode** on/off.
