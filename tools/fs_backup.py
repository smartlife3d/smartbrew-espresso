#!/usr/bin/env python3
"""fs_backup.py - save and restore the controller's LittleFS partition.

The LittleFS partition is not just a bag of web assets. It is where the controller keeps
everything the user owns:

    /history/*.json    the brew ledger - every recorded shot, with its measured curve
    /profiles/*.json   the brew profiles, including any the user edited or added
    /config.json       the controller configuration

`pio run -t uploadfs` writes a freshly built filesystem image over the WHOLE partition
(0x610000 / 0x1E0000 bytes on 8 MB, 0x810000 / 0x7E0000 bytes on 16 MB). It does not merge:
everything that was in there is gone.
`pio run -t erase` takes the whole flash with it. A plain `pio run -t upload` touches
neither, so a normal firmware update keeps the ledger.

This tool makes the destructive paths recoverable:

    tools/fs_backup.py backup  --port /dev/cu.usbmodem101
    tools/fs_backup.py restore --port /dev/cu.usbmodem101 --file backups/littlefs-....bin

`backup` reads the partition off the board into a file (auto-detecting the 8 MB or 16 MB
partition offset/size from the board unless `--16mb` is passed). `restore` writes such a file
back, putting the ledger, the profiles and the config exactly as they were.

Run:  ~/.platformio/penv/bin/python tools/fs_backup.py backup --port /dev/cu.usbmodemXXXX [--16mb]
"""

import argparse
import hashlib
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ESPTOOL = os.path.expanduser(
    "~/.platformio/packages/tool-esptoolpy/esptool.py")
PY = os.path.expanduser("~/.platformio/penv/bin/python")

# The 'spiffs' partition from partitions_8MB.csv / partitions_16MB.csv - the same entry PlatformIO
# names "littlefs" because board_build.filesystem = littlefs.
FS_OFFSET_8MB, FS_SIZE_8MB = 0x610000, 0x1E0000
FS_OFFSET_16MB, FS_SIZE_16MB = 0x810000, 0x7E0000
FS_LABEL = "littlefs"

PARTITION_TABLE_MAX_LEN = 0xC00
PARTITION_MIN_OFFSET = 0x9000
SECTOR_ALIGN = 0x1000
APP_OFFSET_ALIGN = 0x10000
MAX_UNBOUNDED_FLASH = 0x10000000

# esptool's default of 115200 baud takes about 3.5 minutes for the 1.9 MB partition through a
# USB-UART bridge. 921600 matches upload_speed in platformio.ini. Native USB ignores the value.
DEFAULT_BAUD = 921600

BACKUP_DIR = os.path.join(ROOT, "backups")

GREEN, RED, YEL, DIM, OFF = "\033[32m", "\033[31m", "\033[33m", "\033[2m", "\033[0m"
if not sys.stdout.isatty() or os.environ.get("NO_COLOR"):
    GREEN = RED = YEL = DIM = OFF = ""


def find_esptool():
    """Return command prefix list for esptool (prefer v5 CLI over deprecated esptool.py)."""
    penv_bin = os.path.expanduser("~/.platformio/penv/bin/esptool")
    if os.path.isfile(penv_bin) and os.access(penv_bin, os.X_OK):
        return [penv_bin]
    which_bin = shutil.which("esptool")
    if which_bin:
        return [which_bin]
    if os.path.isfile(ESPTOOL):
        return [PY, ESPTOOL]
    penv_py = os.path.expanduser("~/.platformio/penv/bin/esptool.py")
    if os.path.isfile(penv_py) and os.access(penv_py, os.X_OK):
        return [penv_py]
    which_py = shutil.which("esptool.py")
    if which_py:
        return [which_py]
    return [PY, ESPTOOL]


def esptool_is_v5(cmd_prefix):
    """Return True if the esptool binary reports major version >= 5."""
    try:
        r = subprocess.run([*cmd_prefix, "version"], capture_output=True, text=True, timeout=10)
        text = (r.stdout or "") + "\n" + (r.stderr or "")
        m = re.search(r"esptool(?:\.py)?\s+v?(\d+)\.", text, re.IGNORECASE)
        if not m:
            m = re.search(r"^\s*(\d+)\.\d+\.\d+", text, re.MULTILINE)
        return bool(m and int(m.group(1)) >= 5)
    except Exception:
        return False


def esptool_cmd_name(is_v5, name):
    """Map underscored esptool v4 names to hyphenated v5 names."""
    return name.replace("_", "-") if is_v5 else name.replace("-", "_")


def esptool(port, baud, *args):
    # Output goes straight to the terminal so esptool's progress and errors stay visible.
    prefix = find_esptool()
    is_v5 = esptool_is_v5(prefix)
    mapped = []
    i = 0
    while i < len(args):
        tok = args[i]
        if tok in ("--before", "--after") and i + 1 < len(args):
            mapped.append(tok)
            mapped.append(esptool_cmd_name(is_v5, args[i + 1]))
            i += 2
            continue
        if tok in ("read_flash", "write_flash", "flash_id", "chip_id",
                   "read-flash", "write-flash", "flash-id", "chip-id"):
            mapped.append(esptool_cmd_name(is_v5, tok))
            i += 1
            continue
        mapped.append(tok)
        i += 1
    cmd = [*prefix, "--port", port, "--chip", "esp32s3", "--baud", str(baud), *mapped]
    return subprocess.run(cmd)


def resolve_port(explicit):
    if explicit:
        return explicit
    env_port = os.environ.get("PORT", "")
    if env_port:
        return env_port
    # Fall back to whatever the project scripts would pick.
    awk = "cd " + ROOT + " && ./flash.sh --list | awk '$NF==\"ESP32\"{print $2}'"
    r = subprocess.run(["bash", "-c", awk], capture_output=True, text=True)
    lines = [ln for ln in r.stdout.strip().splitlines() if ln.startswith("/")]
    return lines[0] if lines else ""


def default_out():
    os.makedirs(BACKUP_DIR, exist_ok=True)
    stamp = time.strftime("%Y%m%d-%H%M%S")
    return os.path.join(BACKUP_DIR, "littlefs-%s.bin" % stamp)


def port_busy(port):
    """True when something else already holds the serial port.

    esptool needs the port to itself: it drives DTR/RTS to reset the board into the downloader.
    A console session (tools/brewmon.py) holding the same port makes that fail with the
    unhelpful "device reports readiness to read but returned no data".
    """
    try:
        out = subprocess.run(["lsof", port], capture_output=True, text=True).stdout
    except (FileNotFoundError, OSError):
        return False
    rows = [ln for ln in out.strip().splitlines()[1:] if ln.strip()]
    if not rows:
        return False
    print(f"  {RED}the port is in use{OFF}")
    for ln in rows[:5]:
        print(f"        {DIM}{ln.strip()[:120]}{OFF}")
    print("\n  Close the console (tools/brewmon.py) or the monitor holding it, then try again.")
    return True


def probe_flash_info(port, baud, before_mode="default_reset", after_mode="no_reset"):
    """Run esptool flash_id and return (flash_mb_int_or_None, psram_str)."""
    prefix = find_esptool()
    is_v5 = esptool_is_v5(prefix)
    cmd = [
        *prefix,
        "--chip", "esp32s3",
        "--port", port,
        "--baud", str(baud),
        "--before", esptool_cmd_name(is_v5, before_mode),
        "--after", esptool_cmd_name(is_v5, after_mode),
        esptool_cmd_name(is_v5, "flash_id"),
    ]
    r = subprocess.run(cmd, capture_output=True, text=True)
    out = (r.stdout or "") + "\n" + (r.stderr or "")
    m_flash = re.search(r"Detected flash size:\s*(\d+)MB", out)
    flash_mb = int(m_flash.group(1)) if m_flash else None
    m_psram = re.search(r"^Features:.*,\s*(Embedded PSRAM [^,\n]+|PSRAM [^,\n]+)", out, re.MULTILINE)
    psram = m_psram.group(1).strip() if m_psram else ""
    return (flash_mb, psram)


def detect_fs_partition(port, baud, before_mode=None, after_mode=None, flash_bytes=None):
    """Read the on-flash partition table at 0x8000 and return (status, offset, size):
    - ("ok", offset, size) when a valid partition table with a LittleFS/SPIFFS entry is found
    - ("blank", 0, 0) ONLY when the entire 0x1000 sector is erased (all 0xFF)
    - ("no_fs", 0, 0) when a valid partition table exists but has no LittleFS/SPIFFS entry
    - ("invalid", 0, 0) when data at 0x8000 is non-blank but invalid / bad MD5 / bad geometry
    - ("read_error", 0, 0) when esptool failed or returned a short read
    """
    fd, tmp = tempfile.mkstemp(prefix="sb_part_", suffix=".bin")
    os.close(fd)
    try:
        prefix = find_esptool()
        is_v5 = esptool_is_v5(prefix)
        cmd = [*prefix, "--port", port, "--chip", "esp32s3", "--baud", str(baud)]
        if before_mode:
            cmd += ["--before", esptool_cmd_name(is_v5, before_mode)]
        if after_mode:
            cmd += ["--after", esptool_cmd_name(is_v5, after_mode)]
        cmd += [esptool_cmd_name(is_v5, "read_flash"), "0x8000", "0x1000", tmp]
        r = subprocess.run(cmd, capture_output=True, text=True)
        if r.returncode != 0 or not os.path.exists(tmp):
            return ("read_error", 0, 0)
        d = open(tmp, "rb").read()
        return parse_partition_table(d, flash_bytes=flash_bytes)
    finally:
        if os.path.exists(tmp):
            os.remove(tmp)


def parse_partition_table(d, flash_bytes=None):
    """Parse a 4096-byte ESP-IDF partition table sector with strict geometry validation.

    Returns (status, offset, size) where status is one of:
      'ok', 'blank', 'no_fs', 'invalid', 'read_error'.
    """
    if len(d) != 0x1000:
        return ("read_error", 0, 0)
    if d == b"\xFF" * len(d):
        return ("blank", 0, 0)

    if flash_bytes is not None:
        if flash_bytes <= PARTITION_MIN_OFFSET:
            return ("invalid", 0, 0)
        max_end = flash_bytes
    else:
        max_end = MAX_UNBOUNDED_FLASH

    fs_entry = None
    seen_labels = set()
    ranges = []
    terminated = False
    off = 0
    while off + 32 <= PARTITION_TABLE_MAX_LEN:
        entry = d[off:off + 32]
        if entry[0:2] == b"\xAA\x50":
            ptype = entry[2]
            subtype = entry[3]
            if ptype == 0xFF:
                return ("invalid", 0, 0)
            lbl_bytes = entry[12:28].split(b"\x00", 1)[0]
            if not lbl_bytes or any(b < 0x20 or b > 0x7E for b in lbl_bytes):
                return ("invalid", 0, 0)
            lbl = lbl_bytes.decode("ascii")
            if lbl in seen_labels:
                return ("invalid", 0, 0)
            seen_labels.add(lbl)
            poff = int.from_bytes(entry[4:8], "little")
            psize = int.from_bytes(entry[8:12], "little")
            if psize == 0 or poff < PARTITION_MIN_OFFSET:
                return ("invalid", 0, 0)
            if poff % SECTOR_ALIGN != 0 or psize % SECTOR_ALIGN != 0:
                return ("invalid", 0, 0)
            if ptype == 0x00 and poff % APP_OFFSET_ALIGN != 0:
                return ("invalid", 0, 0)
            pend = poff + psize
            if pend <= poff or pend > max_end:
                return ("invalid", 0, 0)
            ranges.append((poff, pend))
            if ptype == 0x01 and subtype in (0x82, 0x83):
                if fs_entry is not None:
                    return ("invalid", 0, 0)
                fs_entry = (poff, psize)
            off += 32
            continue
        if entry[0:2] == b"\xEB\xEB":
            if off == 0 or entry[2:16] != b"\xFF" * 14:
                return ("invalid", 0, 0)
            if hashlib.md5(d[:off]).digest() != entry[16:32]:
                return ("invalid", 0, 0)
            if d[off + 32:] != b"\xFF" * (len(d) - (off + 32)):
                return ("invalid", 0, 0)
            terminated = True
            break
        if entry == b"\xFF" * 32:
            if off == 0:
                return ("invalid", 0, 0)
            if d[off:] != b"\xFF" * (len(d) - off):
                return ("invalid", 0, 0)
            terminated = True
            break
        return ("invalid", 0, 0)

    if not terminated or off == 0:
        return ("invalid", 0, 0)

    ranges.sort()
    for i in range(1, len(ranges)):
        if ranges[i - 1][1] > ranges[i][0]:
            return ("invalid", 0, 0)

    if fs_entry is not None:
        return ("ok", fs_entry[0], fs_entry[1])
    return ("no_fs", 0, 0)


def resolve_fs_layout(port, baud, force_8mb=False, force_16mb=False):
    """Return (offset, size, source_label) for the board's LittleFS partition, or None on error."""
    if force_16mb or force_8mb:
        if force_16mb:
            req_off, req_size, label = FS_OFFSET_16MB, FS_SIZE_16MB, "16 MB (--16mb)"
        else:
            req_off, req_size, label = FS_OFFSET_8MB, FS_SIZE_8MB, "8 MB (--8mb)"
        flash_mb, _ = probe_flash_info(port, baud, before_mode="default_reset", after_mode="hard_reset")
        if flash_mb is None:
            print(f"{RED}cannot verify physical flash size{OFF} for {label}")
            print(f"{DIM}  refusing to use an unverified LittleFS geometry{OFF}")
            return None
        flash_bytes = flash_mb * 1024 * 1024
        if req_off + req_size > flash_bytes:
            print(f"{RED}layout exceeds physical flash{OFF}: {label} ends at 0x{req_off + req_size:X} > {flash_mb} MB")
            return None
        return req_off, req_size, label

    flash_mb, _ = probe_flash_info(port, baud, before_mode="default_reset", after_mode="no_reset")
    if flash_mb is None:
        print(f"{RED}cannot determine physical flash size{OFF}")
        print(f"{DIM}  refusing to guess LittleFS geometry without verifying flash size{OFF}")
        return None
    flash_bytes = flash_mb * 1024 * 1024
    status, poff, psize = detect_fs_partition(
        port, baud, before_mode="no_reset", after_mode="hard_reset", flash_bytes=flash_bytes
    )
    if status == "ok":
        return poff, psize, "detected from partition table"
    print(f"{RED}cannot determine LittleFS partition layout{OFF} (status={status})")
    print(f"{DIM}  refusing to guess 8 MB geometry; pass --8mb or --16mb explicitly if you know the layout{OFF}")
    return None


def do_probe(port, baud, no_reset=False):
    """Probe physical flash size, PSRAM, and installed LittleFS partition layout."""
    if not port:
        print("flash_mb=")
        print("psram=")
        print("layout=unknown")
        print("fs_offset=")
        print("fs_size=")
        return 1
    if port_busy(port):
        return 1

    before_first = "no_reset" if no_reset else "default_reset"
    after_last = "no_reset" if no_reset else "hard_reset"

    flash_mb, psram = probe_flash_info(port, baud, before_mode=before_first, after_mode="no_reset")

    layout = "unknown"
    fs_offset = ""
    fs_size = ""
    if flash_mb is not None:
        flash_bytes = flash_mb * 1024 * 1024
        status, poff, psize = detect_fs_partition(
            port, baud, before_mode="no_reset", after_mode=after_last, flash_bytes=flash_bytes
        )
        if status == "blank":
            layout = "none"
        elif status in ("invalid", "no_fs"):
            layout = "invalid"
        elif status == "ok":
            fs_offset = hex(poff)
            fs_size = hex(psize)
            if poff == FS_OFFSET_8MB and psize == FS_SIZE_8MB:
                layout = "8mb"
            elif poff == FS_OFFSET_16MB and psize == FS_SIZE_16MB:
                layout = "16mb"
            else:
                layout = "custom"
        else:
            layout = "unknown"
    else:
        # Leave chip in normal running state if first step failed and reset is allowed.
        if not no_reset:
            prefix = find_esptool()
            is_v5 = esptool_is_v5(prefix)
            subprocess.run(
                [*prefix, "--chip", "esp32s3", "--port", port,
                 "--before", esptool_cmd_name(is_v5, "default_reset"),
                 "--after", esptool_cmd_name(is_v5, "hard_reset"),
                 esptool_cmd_name(is_v5, "chip_id")],
                capture_output=True, text=True,
            )

    print(f"flash_mb={flash_mb if flash_mb is not None else ''}")
    print(f"psram={psram}")
    print(f"layout={layout}")
    print(f"fs_offset={fs_offset}")
    print(f"fs_size={fs_size}")
    return 0 if flash_mb is not None else 1


def do_backup(port, out, baud, force_8mb=False, force_16mb=False):
    if not port:
        print("  no port - pass --port or set PORT")
        return 2
    if port_busy(port):
        return 1

    layout = resolve_fs_layout(port, baud, force_8mb=force_8mb, force_16mb=force_16mb)
    if layout is None:
        return 1
    fs_offset, fs_size, layout_src = layout
    print(f"{DIM}reading the {FS_LABEL} partition @0x{fs_offset:X} ({fs_size:,} B, {layout_src}) off {port} ...{OFF}\n")
    tmp = out + ".part"
    r = esptool(port, baud, "read_flash", hex(fs_offset), hex(fs_size), tmp)
    if r.returncode != 0 or not os.path.exists(tmp):
        print(f"\n{RED}read failed{OFF}")
        print("\n  If the board is not in the downloader: hold BOOT, tap RESET, release BOOT.")
        print("  If the link is unreliable at this speed, retry with --baud 115200.")
        return 1

    size = os.path.getsize(tmp)
    if size != fs_size:
        print(f"{RED}short read{OFF}: got {size:,} B, expected {fs_size:,} B")
        os.remove(tmp)
        return 1

    if os.path.exists(out):
        os.remove(out)
    os.rename(tmp, out)
    print(f"\n  {GREEN}saved{OFF}  {out}  ({size:,} B)")
    print(f"{DIM}  the ledger, the profiles and the config live in this image{OFF}")
    print(f"{DIM}  restore it with: tools/fs_backup.py restore --port {port} --file {out}{OFF}")
    return 0


def do_restore(port, path, baud, force_8mb=False, force_16mb=False):
    if not port:
        print("  no port - pass --port or set PORT")
        return 2
    if not os.path.exists(path):
        print(f"{RED}no such file{OFF}: {path}")
        return 1
    if port_busy(port):
        return 1

    layout = resolve_fs_layout(port, baud, force_8mb=force_8mb, force_16mb=force_16mb)
    if layout is None:
        return 1
    fs_offset, fs_size, layout_src = layout
    size = os.path.getsize(path)
    if size != fs_size:
        print(f"{RED}wrong size{OFF}: {path} is {size:,} B, expected {fs_size:,} B ({layout_src})")
        return 1

    print(f"{DIM}writing {size:,} B back to {FS_LABEL} at 0x{fs_offset:X} ({layout_src}) on {port} ...{OFF}\n")
    r = esptool(port, baud, "write_flash", hex(fs_offset), path)
    if r.returncode != 0:
        print(f"\n{RED}write failed{OFF}")
        print("\n  If the board is not in the downloader: hold BOOT, tap RESET, release BOOT.")
        print("  If the link is unreliable at this speed, retry with --baud 115200.")
        return 1

    print(f"\n  {GREEN}restored{OFF}  {path} -> {FS_LABEL} on {port}")
    print(f"{DIM}  reset the board; the controller will re-read /history at boot{OFF}")
    return 0


def main() -> int:
    ap = argparse.ArgumentParser(
        description="Back up and restore the controller's LittleFS partition "
                    "(brew ledger, profiles and config).")
    sub = ap.add_subparsers(dest="cmd", required=True)

    b = sub.add_parser("backup", help="read the partition off the board into a file")
    b.add_argument("--port", default=os.environ.get("PORT", ""))
    b.add_argument("--baud", type=int, default=DEFAULT_BAUD,
                   help="serial speed (default: %(default)s)")
    b.add_argument("--out", default="", help="output file (default: backups/littlefs-<time>.bin)")
    b_grp = b.add_mutually_exclusive_group()
    b_grp.add_argument("--8mb", dest="flash_8mb", action="store_true",
                       help="use the 8 MB LittleFS layout (0x610000, 0x1E0000) instead of auto-detecting")
    b_grp.add_argument("--16mb", dest="flash_16mb", action="store_true",
                       help="use the 16 MB LittleFS layout (0x810000, 0x7E0000) instead of auto-detecting")

    r = sub.add_parser("restore", help="write a saved partition image back to the board")
    r.add_argument("--port", default=os.environ.get("PORT", ""))
    r.add_argument("--baud", type=int, default=DEFAULT_BAUD,
                   help="serial speed (default: %(default)s)")
    r.add_argument("--file", required=True, help="image produced by 'backup'")
    r_grp = r.add_mutually_exclusive_group()
    r_grp.add_argument("--8mb", dest="flash_8mb", action="store_true",
                       help="use the 8 MB LittleFS layout (0x610000, 0x1E0000) instead of auto-detecting")
    r_grp.add_argument("--16mb", dest="flash_16mb", action="store_true",
                       help="use the 16 MB LittleFS layout (0x810000, 0x7E0000) instead of auto-detecting")

    p = sub.add_parser("probe", help="detect physical flash size, PSRAM, and installed LittleFS layout")
    p.add_argument("--port", default=os.environ.get("PORT", ""))
    p.add_argument("--baud", type=int, default=DEFAULT_BAUD,
                   help="serial speed (default: %(default)s)")
    p.add_argument("--no-reset", action="store_true",
                   help="do not toggle DTR/RTS (board already in ROM bootloader)")

    args = ap.parse_args()

    if args.cmd == "backup":
        out = args.out or default_out()
        return do_backup(resolve_port(args.port), out, args.baud, args.flash_8mb, args.flash_16mb)
    if args.cmd == "probe":
        return do_probe(resolve_port(args.port), args.baud, args.no_reset)
    return do_restore(resolve_port(args.port), args.file, args.baud, args.flash_8mb, args.flash_16mb)


if __name__ == "__main__":
    raise SystemExit(main())
