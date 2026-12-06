#!/usr/bin/env python3
"""Generate docs/images/wiring-diy.svg, the DIY (DevKit + breakout modules) wiring diagram.

Drawn as a drawing sheet: modules are cards with a coloured header, every wire carries a numbered
tag, and the numbers match the soldering checklist in docs/Hardware.md section 10. Pin numbers
follow include/pins.h. Edit the coordinates or text here and re-run:

    python3 tools/gen_wiring_svg.py
"""
from pathlib import Path
from xml.sax.saxutils import escape

OUT = Path(__file__).resolve().parent.parent / "docs" / "images" / "wiring-diy.svg"
W, H = 1280, 1640
SANS = "'Avenir Next', 'Segoe UI', Helvetica, Arial, sans-serif"
MONO = "'SF Mono', Menlo, Consolas, 'DejaVu Sans Mono', monospace"
INK = "#2b2b2b"
PAPER = "#fbfaf6"

C = {
    "live": "#d9480f",     # switched live from the machine
    "pump": "#f59f00",     # live to the pump, after the TRIAC
    "neutral": "#3b5bdb",
    "v5": "#e64980",
    "v33": "#fab005",
    "gnd": "#343a40",
    "zc": "#37b24d",
    "psm": "#ae3ec9",
    "btn": "#1098ad",
    "sda": "#f06595",
    "scl": "#94d82d",
    "sig": "#9c6644",
    "uart": "#748ffc",
    "mbtn": "#868e96",
}

out = []
add = out.append


def text(x, y, s, size=12, weight="normal", fill=INK, anchor="start", mono=False, italic=False):
    fam = f' font-family="{MONO}"' if mono else ""
    st = ' font-style="italic"' if italic else ""
    add(f'<text x="{x}" y="{y}" font-size="{size}" font-weight="{weight}" fill="{fill}" '
        f'text-anchor="{anchor}"{fam}{st}>{escape(s)}</text>')


def card(x, y, w, h, title, color, dashed=False):
    """Module card: square corners, coloured header strip, drop shadow."""
    d = ' stroke-dasharray="5 4"' if dashed else ""
    add(f'<rect x="{x + 4}" y="{y + 4}" width="{w}" height="{h}" fill="#000" opacity="0.07"/>')
    add(f'<rect x="{x}" y="{y}" width="{w}" height="{h}" fill="#fff" stroke="{INK}" '
        f'stroke-width="1.4"{d}/>')
    add(f'<rect x="{x}" y="{y}" width="{w}" height="24" fill="{color}"{d}/>')
    text(x + 10, y + 17, title.upper(), 12, "bold", "#fff")


def path_rounded(points, r=10):
    """Orthogonal polyline with rounded corners as an SVG path."""
    d = f"M{points[0][0]},{points[0][1]}"
    for i in range(1, len(points) - 1):
        (x0, y0), (x1, y1), (x2, y2) = points[i - 1], points[i], points[i + 1]
        def toward(ax, ay, bx, by, dist):
            dx, dy = bx - ax, by - ay
            ln = max(abs(dx), abs(dy)) or 1
            dd = min(dist, ln / 2)
            return ax + dx / ln * dd, ay + dy / ln * dd
        ax, ay = toward(x1, y1, x0, y0, r)
        bx, by = toward(x1, y1, x2, y2, r)
        d += f" L{ax:.1f},{ay:.1f} Q{x1},{y1} {bx:.1f},{by:.1f}"
    d += f" L{points[-1][0]},{points[-1][1]}"
    return d


def wire(points, color, dash=False, halo=True, width=3.2):
    d = path_rounded(points)
    da = ' stroke-dasharray="8 5"' if dash else ""
    if halo:
        add(f'<path d="{d}" fill="none" stroke="{PAPER}" stroke-width="{width + 5}"/>')
    add(f'<path d="{d}" fill="none" stroke="{color}" stroke-width="{width}" '
        f'stroke-linecap="round"{da}/>')


def pad(x, y):
    add(f'<circle cx="{x}" cy="{y}" r="4" fill="#fff" stroke="{INK}" stroke-width="1.5"/>')


def joint(x, y):
    add(f'<rect x="{x - 4.5}" y="{y - 4.5}" width="9" height="9" fill="{INK}" '
        f'transform="rotate(45 {x} {y})"/>')


tags = []


def tag(x, y, n):
    tags.append((x, y, n))


def draw_tags():
    for x, y, n in tags:
        add(f'<circle cx="{x}" cy="{y}" r="10" fill="{INK}"/>')
        text(x, y + 4, str(n), 10, "bold", "#fff", "middle")


def resistor_box_h(x1, x2, y, color, label):
    """IEC resistor (rectangle), drawn over a wire."""
    add(f'<rect x="{x1}" y="{y - 7}" width="{x2 - x1}" height="14" fill="#fff" '
        f'stroke="{color}" stroke-width="2.5"/>')
    text((x1 + x2) / 2, y - 12, label, 11, "bold", color, "middle", mono=True)


def resistor_box_v(x, y1, y2, color):
    add(f'<rect x="{x - 7}" y="{y1}" width="14" height="{y2 - y1}" fill="#fff" '
        f'stroke="{color}" stroke-width="2.5"/>')


# ---- sheet --------------------------------------------------------------------------------------
add(f'<svg xmlns="http://www.w3.org/2000/svg" width="{W}" height="{H}" viewBox="0 0 {W} {H}" '
    f'font-family="{SANS}">')
add('<defs>'
    '<pattern id="grid" width="20" height="20" patternUnits="userSpaceOnUse">'
    '<path d="M20 0 L0 0 0 20" fill="none" stroke="#ece8dc" stroke-width="1"/></pattern>'
    '<pattern id="hatch" width="10" height="10" patternUnits="userSpaceOnUse" '
    'patternTransform="rotate(45)"><line x1="0" y1="0" x2="0" y2="10" stroke="#ffd8cc" '
    'stroke-width="4"/></pattern></defs>')
add(f'<rect width="{W}" height="{H}" fill="{PAPER}"/>')
add(f'<rect x="24" y="24" width="{W - 48}" height="{H - 48}" fill="url(#grid)"/>')
add(f'<rect x="14" y="14" width="{W - 28}" height="{H - 28}" fill="none" stroke="{INK}" '
    f'stroke-width="2"/>')
add(f'<rect x="24" y="24" width="{W - 48}" height="{H - 48}" fill="none" stroke="{INK}" '
    f'stroke-width="0.8"/>')
# edge grid references
cols, rows = 8, 10
for i in range(cols):
    cx = 24 + (W - 48) * (i + 0.5) / cols
    text(cx, 22, str(i + 1), 9, "bold", "#888", "middle", mono=True)
    text(cx, H - 15, str(i + 1), 9, "bold", "#888", "middle", mono=True)
for i in range(rows):
    cy = 24 + (H - 48) * (i + 0.5) / rows
    text(19, cy + 3, "ABCDEFGHJK"[i], 9, "bold", "#888", "middle", mono=True)
    text(W - 19, cy + 3, "ABCDEFGHJK"[i], 9, "bold", "#888", "middle", mono=True)

# ---- zones ---------------------------------------------------------------------------------------
add('<rect x="36" y="40" width="386" height="512" fill="url(#hatch)" stroke="#e8590c" '
    'stroke-width="1.2" stroke-dasharray="10 5"/>')
add('<rect x="36" y="40" width="250" height="22" fill="#e8590c"/>')
text(46, 56, "⚡ MAINS ZONE · UNPLUG FIRST", 12, "bold", "#fff")
add('<rect x="436" y="40" width="190" height="22" fill="#2b8a3e"/>')
text(446, 56, "LOW VOLTAGE · 3.3 / 5 V", 12, "bold", "#fff")
text(640, 56, "Numbered tags = soldering checklist rows in docs/Hardware.md §10",
     12, fill="#555", italic=True)

# ---- rails ---------------------------------------------------------------------------------------
X5, X33, XG = 790, 815, 840
wire([(X33, 215), (X33, 860)], C["v33"], halo=False, width=4)
wire([(XG, 330), (XG, 1170)], C["gnd"], halo=False, width=4)
wire([(X5, 1045), (X5, 1170)], C["v5"], halo=False, width=4)
for x, y, lbl, col, rot in [(X33 - 12, 520, "+3V3 RAIL", "#c08a00", -90),
                            (XG + 14, 420, "GND RAIL", "#555", 90),
                            (X5 - 12, 1102, "+5V", C["v5"], -90)]:
    add(f'<text x="{x}" y="{y}" font-size="10" font-weight="bold" fill="{col}" '
        f'font-family="{MONO}" transform="rotate({rot} {x} {y})">{lbl}</text>')

# ---- espresso machine ----------------------------------------------------------------------------
card(50, 130, 210, 150, "Espresso machine", "#495057")
text(62, 176, "Take the two wires off the", 11, fill="#555")
text(62, 191, "pump and bring them here.", 11, fill="#555")
text(250, 219, "pump A", 11, "bold", C["live"], "end", mono=True)
text(250, 264, "pump B", 11, "bold", C["neutral"], "end", mono=True)
text(62, 272, "BTN B", 10, "bold", "#666", mono=True)
text(104, 254, "BTN A", 10, "bold", "#666", mono=True)

# ---- RobotDyn dimmer -----------------------------------------------------------------------------
card(420, 130, 280, 240, "RobotDyn AC dimmer", "#1864ab")
text(560, 176, "1 channel · TRIAC + zero-cross", 11, fill="#555", anchor="middle")
text(560, 192, "screw terminals ◂  ▸ logic header", 11, fill="#555", anchor="middle")
for y, lbl in [(215, "AC-IN L"), (260, "AC-IN N"), (300, "LOAD L"), (340, "LOAD N")]:
    add(f'<rect x="420" y="{y - 9}" width="14" height="18" fill="#ced4da" stroke="{INK}"/>')
    add(f'<line x1="423" y1="{y - 4}" x2="431" y2="{y + 4}" stroke="{INK}" stroke-width="1.2"/>')
    text(442, y + 4, lbl, 12, "bold", mono=True)
for y, lbl in [(215, "VCC"), (245, "Z-C"), (275, "PSM/DIM"), (330, "GND")]:
    text(690, y + 4, lbl, 12, "bold", anchor="end", mono=True)
text(560, 360, "names vary by board revision: follow the silkscreen", 10, fill="#888",
     anchor="middle", italic=True)

# ---- pump + snubber ------------------------------------------------------------------------------
card(130, 450, 200, 95, "Pump", "#495057")
text(170, 492, "A", 12, "bold", C["pump"], "middle", mono=True)
text(290, 492, "B", 12, "bold", C["neutral"], "middle", mono=True)
text(230, 508, "vibratory (Ulka-style)", 11, fill="#555", anchor="middle")
text(230, 523, "rotary pumps: not supported", 10, fill="#888", anchor="middle")

add('<rect x="185" y="374" width="90" height="32" fill="#fff" stroke="#b5651d" '
    'stroke-width="1.4"/>')
add('<rect x="193" y="384" width="30" height="12" fill="#fff" stroke="#333" stroke-width="2"/>')
add('<line x1="223" y1="390" x2="236" y2="390" stroke="#333" stroke-width="2"/>')
add('<line x1="236" y1="381" x2="236" y2="399" stroke="#333" stroke-width="2.5"/>')
add('<line x1="243" y1="381" x2="243" y2="399" stroke="#333" stroke-width="2.5"/>')
add('<line x1="243" y1="390" x2="267" y2="390" stroke="#333" stroke-width="2"/>')
text(302, 386, "SN1 snubber across the pump", 11, "bold", "#8a4b12")
text(302, 401, "39 Ω 1 W flameproof + 10 nF X2", 11, fill="#8a4b12", mono=True)
text(302, 415, "(X2 rated ≥ 275 VAC)", 10, fill="#8a4b12")

# mains wiring
wire([(260, 215), (420, 215)], C["live"])
text(272, 207, "switched live", 10, fill=C["live"], italic=True)
wire([(260, 260), (420, 260)], C["neutral"])
text(272, 252, "neutral", 10, fill=C["neutral"], italic=True)
wire([(420, 300), (170, 300), (170, 450)], C["pump"])
text(300, 293, "new wire → pump A", 10, fill="#b07000", italic=True)
wire([(420, 340), (290, 340), (290, 450)], C["neutral"])
text(300, 333, "new wire → pump B", 10, fill=C["neutral"], italic=True)
wire([(170, 390), (185, 390)], "#333", halo=False, width=2)
wire([(275, 390), (290, 390)], "#333", halo=False, width=2)
for x, y in [(260, 215), (260, 260), (170, 450), (290, 450)]:
    pad(x, y)
joint(170, 390)
joint(290, 390)
tag(345, 215, 21)
tag(345, 260, 21)
tag(395, 300, 22)
tag(395, 340, 22)
tag(230, 428, 23)

# ---- U3 opto relay + R3 --------------------------------------------------------------------------
card(480, 560, 160, 110, "U3 opto relay", "#0b7285")
text(560, 624, "TLP222A / AQY212EH", 11, fill="#555", anchor="middle", mono=True)
text(560, 639, "dot / notch = pin 1", 10, fill="#888", anchor="middle")
text(490, 604, "4", 11, "bold", mono=True)
text(490, 649, "3", 11, "bold", mono=True)
text(632, 604, "1 +", 11, "bold", anchor="end", mono=True)
text(632, 649, "2 −", 11, "bold", anchor="end", mono=True)
wire([(100, 280), (100, 600), (480, 600)], C["mbtn"], dash=True)
wire([(60, 280), (60, 645), (480, 645)], C["mbtn"], dash=True)
text(120, 592, "across the machine's brew button, in parallel", 10, fill="#666", italic=True)
text(120, 637, "low-voltage button only · never a mains switch", 10, fill="#666", italic=True)
wire([(640, 600), (900, 600)], C["btn"])
resistor_box_h(665, 715, 600, C["btn"], "R3 330Ω")
wire([(640, 645), (XG, 645)], C["gnd"])
for x, y in [(480, 600), (480, 645), (640, 600), (640, 645)]:
    pad(x, y)
tag(440, 600, 7)
tag(440, 645, 6)
tag(750, 600, 4)
tag(740, 645, 5)

# ---- optional UART display -----------------------------------------------------------------------
card(480, 700, 200, 105, "UART display · optional", "#868e96", dashed=True)
text(492, 748, "3.3 V logic", 10, fill="#666")
text(492, 762, "Wi-Fi displays", 10, fill="#888")
text(492, 775, "need no wires", 10, fill="#888")
for y, lbl in [(735, "RX"), (765, "TX"), (790, "GND")]:
    text(670, y + 4, lbl, 12, "bold", anchor="end", mono=True)
    pad(680, y)
wire([(680, 735), (900, 735)], C["uart"], dash=True)
wire([(680, 765), (900, 765)], C["uart"], dash=True)
wire([(680, 790), (XG, 790)], C["gnd"], dash=True)

# ---- ADS1115 -------------------------------------------------------------------------------------
card(480, 828, 200, 167, "ADS1115 · optional", "#5f3dc4")
text(492, 880, "16-bit ADC", 10, fill="#666")
text(490, 909, "AIN0", 12, "bold", mono=True)
text(492, 945, "ADDR → GND", 10, fill="#666", mono=True)
text(492, 958, "= I²C 0x48", 10, fill="#666", mono=True)
for y, lbl in [(860, "VDD"), (890, "SDA"), (920, "SCL"), (950, "GND"), (975, "ADDR")]:
    text(670, y + 4, lbl, 12, "bold", anchor="end", mono=True)
wire([(680, 860), (X33, 860)], C["v33"])
wire([(680, 890), (900, 890)], C["sda"])
wire([(680, 920), (900, 920)], C["scl"])
wire([(680, 950), (XG, 950)], C["gnd"])
wire([(680, 975), (XG, 975)], C["gnd"])
for y in (860, 890, 920, 950, 975):
    pad(680, y)
tag(745, 860, 13)
tag(875, 890, 15)
tag(875, 920, 16)
tag(760, 962, 14)

# ---- pressure transducer + divider ---------------------------------------------------------------
card(40, 850, 260, 110, "Pressure transducer S1", "#9c6644")
text(52, 893, "0.5–4.5 V out · 5 V supply", 11, fill="#555")
text(52, 908, "on a brass tee after the pump", 11, fill="#555")
text(290, 909, "OUT", 12, "bold", anchor="end", mono=True)
text(120, 950, "VCC red", 10, "bold", C["v5"], "middle", mono=True)
text(200, 950, "GND black", 10, "bold", INK, "middle", mono=True)
wire([(300, 905), (480, 905)], C["sig"])
resistor_box_h(318, 368, 905, C["sig"], "R1 10k")
wire([(395, 905), (395, 1110)], C["sig"], halo=False)
resistor_box_v(395, 940, 1000, C["sig"])
text(383, 968, "R2", 11, "bold", C["sig"], "end", mono=True)
text(383, 982, "20k", 11, "bold", C["sig"], "end", mono=True)
wire([(425, 905), (425, 1015), (900, 1015)], C["sig"])
text(440, 1008, "junction → GPIO 1 (fallback ADC)", 10, fill=C["sig"], italic=True)
text(410, 893, "junction", 10, fill=C["sig"], anchor="middle", italic=True)
wire([(200, 960), (200, 1110), (XG, 1110)], C["gnd"])
wire([(120, 960), (120, 1140), (X5, 1140)], C["v5"])
for x, y in [(300, 905), (480, 905), (120, 960), (200, 960)]:
    pad(x, y)
for x, y in [(395, 905), (425, 905), (395, 1110)]:
    joint(x, y)
tag(343, 928, 10)
tag(412, 1060, 11)
tag(455, 905, 12)
tag(600, 1015, 12)
tag(560, 1140, 8)
tag(560, 1110, 9)

# ---- power supply --------------------------------------------------------------------------------
card(720, 1170, 190, 72, "Isolated 5 V PSU", "#c2255c")
text(735, 1212, "≥ 1 A · HLK-5M05 or USB charger", 10, fill="#555")
text(735, 1226, "never a capacitive dropper", 10, fill="#888")
text(X5 - 12, 1164, "+", 14, "bold", C["v5"], "middle")
text(XG + 12, 1164, "−", 14, "bold", INK, "middle")
pad(X5, 1170)
pad(XG, 1170)

# ---- ESP32-S3 DevKitC-1 --------------------------------------------------------------------------
card(900, 130, 230, 975, "ESP32-S3-DevKitC-1", "#2b8a3e")
text(1120, 176, "N8R8 · 8 MB flash / 8 MB PSRAM", 10, fill="#555", anchor="end")
pins = [
    (215, "3V3", "J1-1"), (245, "GPIO4", "J1-4"), (275, "GPIO5", "J1-5"),
    (600, "GPIO6", "J1-6"), (735, "GPIO17", "J1-10"), (765, "GPIO18", "J1-11"),
    (890, "GPIO8", "J1-12"), (920, "GPIO9", "J1-15"), (1015, "GPIO1", "J3-4"),
    (1045, "5V", "J1-21"), (1075, "GND", "J1-22"),
]
for y, lbl, hdr in pins:
    pad(900, y)
    text(912, y + 4, lbl, 12, "bold", mono=True)
    add(f'<rect x="980" y="{y - 8}" width="40" height="15" rx="7" fill="#d3f9d8"/>')
    text(1000, y + 3, hdr, 9, "bold", "#2b8a3e", "middle", mono=True)
add('<rect x="1030" y="400" width="88" height="120" fill="#f4fbf5" stroke="#b2f2bb"/>')
text(1074, 418, "HEADERS", 9, "bold", "#2b8a3e", "middle", mono=True)
text(1074, 434, "J1 = left row", 9, fill="#555", anchor="middle")
text(1074, 447, "J3 = right row", 9, fill="#555", anchor="middle")
text(1074, 463, "pin 1 = end", 9, fill="#555", anchor="middle")
text(1074, 476, "away from USB", 9, fill="#555", anchor="middle")
text(1074, 495, "RGB LED: GPIO48", 9, fill="#555", anchor="middle")
text(1074, 508, "(v1.1: GPIO38)", 9, fill="#888", anchor="middle")
text(1015, 1094, "http://smartbrew.local", 10, fill="#555", anchor="middle", mono=True)
add(f'<rect x="1130" y="548" width="26" height="24" rx="5" fill="#adb5bd" stroke="{INK}"/>')
text(1164, 556, "USB-C", 11, "bold", mono=True)
text(1164, 570, "flash + console", 9, fill="#666")
text(1164, 583, "PSU and USB", 9, fill="#666")
text(1164, 595, "together only if", 9, fill="#666")
text(1164, 607, "the board has a", 9, fill="#666")
text(1164, 619, "5 V diode", 9, fill="#666")

# ---- RobotDyn <-> ESP32 logic wires --------------------------------------------------------------
wire([(700, 215), (900, 215)], C["v33"])
text(708, 207, "3.3 V, not 5 V", 10, fill="#b07c00", italic=True)
wire([(700, 245), (900, 245)], C["zc"])
text(708, 238, "pulses in", 10, fill=C["zc"], italic=True)
wire([(700, 275), (900, 275)], C["psm"])
text(708, 268, "gate drive out", 10, fill=C["psm"], italic=True)
wire([(700, 330), (XG, 330)], C["gnd"])
text(708, 322, "F-F jumpers", 10, fill="#666", italic=True)
wire([(X5, 1045), (900, 1045)], C["v5"])
wire([(XG, 1075), (900, 1075)], C["gnd"])
for y in (215, 245, 275, 330):
    pad(700, y)
tag(785, 215, 17)
tag(870, 215, 3)
tag(875, 245, 19)
tag(875, 275, 20)
tag(785, 330, 18)
tag(870, 1045, 1)
tag(870, 1075, 2)

for x, y in [(X33, 215), (X33, 860), (XG, 330), (XG, 645), (XG, 790), (XG, 950), (XG, 975),
             (XG, 1075), (XG, 1110), (X5, 1045), (X5, 1140)]:
    joint(x, y)
draw_tags()

# ---- wire list -----------------------------------------------------------------------------------
Y = 1272
add(f'<line x1="36" y1="{Y - 18}" x2="{W - 36}" y2="{Y - 18}" stroke="{INK}" stroke-width="1"/>')
text(40, Y + 4, "WIRE LIST", 14, "bold", mono=True)
text(140, Y + 4, "from → to (tag = checklist row)", 11, fill="#777", italic=True)
wl = [
    (1, "PSU + → 5 V rail → DevKit 5V"), (2, "PSU − → GND rail → DevKit GND"),
    (3, "DevKit 3V3 → 3V3 rail"), (4, "GPIO6 → R3 330 Ω → U3 pin 1"),
    (5, "U3 pin 2 → GND rail"), (6, "U3 pin 3 → brew button B"),
    (7, "U3 pin 4 → brew button A"), (8, "Transducer red → 5 V rail"),
    (9, "Transducer black → GND rail"), (10, "Transducer OUT → R1 10 kΩ → junction"),
    (11, "Junction → R2 20 kΩ → GND"), (12, "Junction → ADS1115 AIN0 and GPIO1"),
    (13, "ADS1115 VDD → 3V3 rail"), (14, "ADS1115 GND and ADDR → GND rail"),
    (15, "ADS1115 SDA → GPIO8"), (16, "ADS1115 SCL → GPIO9"),
    (17, "RobotDyn VCC → 3V3 rail"), (18, "RobotDyn GND → GND rail"),
    (19, "RobotDyn Z-C → GPIO4"), (20, "RobotDyn PSM/DIM → GPIO5"),
    (21, "Machine pump wires → AC-IN L, N  (mains)"), (22, "LOAD L, N → pump A, B  (mains)"),
    (23, "Snubber across the pump terminals"), ("—", "Optional display: GPIO17 → RX, GPIO18 → TX"),
]
per = 8
for i, (n, s) in enumerate(wl):
    col, row = divmod(i, per)
    x, y = 44 + col * 300, Y + 34 + row * 24
    add(f'<circle cx="{x + 10}" cy="{y - 4}" r="10" fill="{INK}"/>')
    text(x + 10, y, str(n), 10, "bold", "#fff", "middle")
    text(x + 28, y, s, 11)

# ---- legend + title block --------------------------------------------------------------------------
LX, LY = 944, 1262
add(f'<rect x="{LX}" y="{LY}" width="300" height="130" fill="#fff" stroke="{INK}" '
    f'stroke-width="1"/>')
text(LX + 10, LY + 18, "COLOURS", 10, "bold", mono=True)
leg = [("switched live", "live", False), ("live to pump", "pump", False),
       ("neutral", "neutral", False), ("5 V", "v5", False), ("3.3 V", "v33", False),
       ("GND", "gnd", False), ("zero-cross", "zc", False), ("gate (PSM)", "psm", False),
       ("button trigger", "btn", False), ("I²C SDA", "sda", False), ("I²C SCL", "scl", False),
       ("pressure", "sig", False), ("UART, optional", "uart", True),
       ("machine button", "mbtn", True)]
for i, (lbl, key, dash) in enumerate(leg):
    col, row = divmod(i, 7)
    x, y = LX + 12 + col * 145, LY + 36 + row * 13
    wire([(x, y - 3), (x + 22, y - 3)], C[key], dash=dash, halo=False, width=3)
    text(x + 30, y + 1, lbl, 10)

TX, TY = 944, 1400
add(f'<rect x="{TX}" y="{TY}" width="300" height="200" fill="#fff" stroke="{INK}" '
    f'stroke-width="1.5"/>')
add(f'<line x1="{TX}" y1="{TY + 58}" x2="{TX + 300}" y2="{TY + 58}" stroke="{INK}"/>')
text(TX + 12, TY + 26, "SMARTBREW CONTROLLER", 15, "bold", mono=True)
text(TX + 12, TY + 46, "DIY wiring · breakout modules", 12, fill="#555")
rowsb = [("Board", "ESP32-S3-DevKitC-1"), ("Pins", "include/pins.h"),
         ("Mains", "110–120 V 60 Hz / 220–240 V 50 Hz"), ("Guide", "docs/Hardware.md"),
         ("Source", "tools/gen_wiring_svg.py")]
for i, (k, v) in enumerate(rowsb):
    y = TY + 80 + i * 20
    text(TX + 12, y, k.upper(), 9, "bold", "#888", mono=True)
    text(TX + 70, y, v, 11, mono=(k in ("Pins", "Guide", "Source")))
add(f'<line x1="{TX + 60}" y1="{TY + 58}" x2="{TX + 60}" y2="{TY + 200}" stroke="#ccc"/>')

add('<g>')
joint(60, 1587)
text(74, 1591, "= wires joined", 11)
add(f'<circle cx="190" cy="1587" r="4" fill="#fff" stroke="{INK}" stroke-width="1.5"/>')
text(200, 1591, "= module pin / terminal", 11)
text(370, 1591, "Wires crossing a rail without a ◆ are not connected to it.", 11,
     fill="#555", italic=True)
add('</g>')

add("</svg>")
OUT.write_text("\n".join(out) + "\n", encoding="utf-8")
print(f"wrote {OUT}")
