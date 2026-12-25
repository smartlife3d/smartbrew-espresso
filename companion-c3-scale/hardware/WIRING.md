# Companion ESP32-C3 Espresso Scale — Hardware Wiring Guide

![Wiring Diagram](wiring_diagram.png)

*(Vector source: [`wiring_diagram.svg`](wiring_diagram.svg))*

---

## 1. Power & Slide Switch (`AETHER LI-M-1P-D` → `SUNGMUN-21` → `ESP32-C3 SuperMini`)

| From | To | Wire / Net | Notes |
| ---- | -- | ---------- | ----- |
| `LI-M-1P-D` `UPS输出+` (5V) | `SUNGMUN-21` **Pin 1** (center common) | Switched 5V in | Confirm `R8 = 75k` (5V version) on the UPS PCB |
| `SUNGMUN-21` **Pin 2** (Side A) | `ESP32-C3` **`5V`** | Switched 5V out | Slide toward A = ON; leave Pin 3 unconnected |
| `LI-M-1P-D` `UPS输出-` | `ESP32-C3` **`G` (GND)** | Common GND | Star ground for all modules |
| `LI-M-1P-D` `5V输入` (USB-C) | Left wall `CHG` cutout | Charging input | Charges the 18650 cell anytime |

### Optional: 18650 Battery `%` Sensing (`电池输出+` → `GPIO0`)

Do **not** wire `电池输出+` (`3.0–4.2 V`) straight to `GPIO0` (ESP32-C3 ADC max safe voltage is `3.3 V`). Build a simple 1:1 voltage divider:

```text
电池输出+ (3.0–4.2 V) ──[ R1: 220 kΩ ]──┬──[ R2: 220 kΩ ]── GND
                                        │
                                  (optional 100 nF to GND)
                                        │
                                  ESP32-C3 GPIO0 (0)
```

- If you skip the divider, leave `GPIO0` unconnected; the OLED and setup portal cleanly show `--` for battery.

---

## 2. 3.3 V Peripherals (`ESP32-C3` → `OLED`, `HW-763 Touch`, `XFW-HX711`)

> **Important:** Power all three peripherals from the ESP32-C3 **`3.3`** pin — **never** from `5V` — so their logic signals stay at `3.3 V`.

### 0.91" OLED (`SSD1306 128×32`)

| OLED Pin | ESP32-C3 Pin | Notes |
| -------- | ------------ | ----- |
| `GND` | `G` (GND) | |
| `VCC` | `3.3` (3V3) | |
| `SCL` | `3` (`GPIO3`) | 400 kHz I2C |
| `SDA` | `2` (`GPIO2`) | Auto-detected at `0x3C` or `0x3D` |

### Touch Sensor (`HW-763` Red Mini TTP223)

| HW-763 Pad | ESP32-C3 Pin | Notes |
| ---------- | ------------ | ----- |
| `GND` | `G` (GND) | |
| `I/O` | `1` (`GPIO1`) | Tap `< 0.9 s` = Tare / Wake; Hold `≥ 0.9 s` = Deep Sleep |
| `VCC` | `3.3` (3V3) | Keep jumpers **`A` OPEN** and **`B` OPEN** (momentary active-high) |

### ADC (`XFW-HX711`) & 1 kg Load Cell (`YZC-131`)

| XFW-HX711 Pin | Destination | Notes |
| ------------- | ----------- | ----- |
| `GND` | `ESP32-C3` `G` (GND) | |
| `DT` | `ESP32-C3` `4` (`GPIO4`) | 24-bit DOUT |
| `SCK` | `ESP32-C3` `5` (`GPIO5`) | Held HIGH in deep sleep (`< 1 µA`) |
| `VCC` | `ESP32-C3` `3.3` (3V3) | |
| `E+` | Load Cell **Red (`红线`)** | Excitation + |
| `E-` | Load Cell **Black (`黑线`)** | Excitation - |
| `A-` | Load Cell **White (`白线`)** | Signal - |
| `A+` | Load Cell **Green (`绿线`)** | Signal + (swap `A+`/`A-` if weight reads negative) |
| `B-`, `B+` | — | Unconnected |

- **80 SPS mod (recommended):** On the `XFW-HX711` PCB, move the `000` (0 Ω) jumper resistor from `10Hz` to `80Hz` for fast 80 SPS espresso shot cutoff response (the firmware works with either setting).

---

## 3. Bench Checklist Before Closing the Case

1. **Always turn the right-side Power Switch OFF** before plugging a USB-C data cable into the ESP32-C3 (`MCU` port) so USB `5V` never back-feeds `UPS输出+`.
2. Flash and monitor over the `MCU` USB-C port (`pio run -t upload && pio device monitor`), then verify `[boot] HX711 responding` and `[oled] SSD1306 128x32 found`.
3. Press down on the load cell: if grams go negative, swap the Green (`A+`) and White (`A-`) wires.
4. Tare empty pan (`tare` or touch tap), place a known weight (e.g. `100` g), and run `cal 100` (or calibrate via the opt-in Wi-Fi portal by holding the touch pad during cold power-on).
