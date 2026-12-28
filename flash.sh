#!/usr/bin/env bash
# =================================================================================================
#  flash.sh - build, flash and monitor the Smart Brew MCU with serial-port selection
#
#  Why this exists: PlatformIO picks the first /dev/cu.* it finds, which on a developer machine is
#  usually a Bluetooth pseudo-terminal. This script enumerates the ports, identifies the Espressif
#  ones by USB VID:PID, lets you choose explicitly, and then drives the right build/upload targets.
#  Port discovery lives in scripts/portlib.sh, shared with monitor.sh.
#
#  Usage
#    ./flash.sh                          auto-detect; prompt only if genuinely ambiguous
#    ./flash.sh --list                   show every port with ESP32 markers, then exit
#    ./flash.sh -p /dev/cu.usbmodem101    flash an explicit port
#    ./flash.sh -p 2                     flash by index from the --list numbering
#    ./flash.sh -H smartbrew.local       build and flash firmware over Wi-Fi OTA (HTTP)
#    ./flash.sh --host 192.168.1.50      same, by IP (also accepts hostname, host:port, http://...)
#    ./flash.sh --forget-port            forget the remembered port, then detect as usual
#    (after a successful flash the port is saved to .last_port and reused while it is plugged in;
#     -p or -i overrides it, and the new choice is remembered in its place)
#    ./flash.sh --app-only               push firmware only (this is the default)
#    ./flash.sh --fs                     ALSO push a fresh LittleFS image  (destroys data)
#    ./flash.sh --fs-only                push LittleFS only                (destroys data)
#    ./flash.sh --erase                  wipe flash before writing           (destroys data)
#    ./flash.sh --no-backup              do not take a LittleFS backup before a destructive step
#    ./flash.sh --yes                    do not ask before a destructive step
#    ./flash.sh --no-reset               flash without toggling DTR/RTS (for ROM bootloader mode)
#    ./flash.sh --16mb                   build/flash the 16 MB layout (N16R8: esp32s3-16mb)
#    ./flash.sh -e esp32s3-pcb-16mb      build/flash an explicit PlatformIO environment
#    (on USB, flash size is auto-detected via esptool to suggest 8 MB vs 16 MB layout and
#     guard against flashing a 16 MB layout onto an 8 MB chip; OTA reads flash_mb from status)
#    ./flash.sh --no-monitor             flash without opening the console
#    ./flash.sh -m                       open the monitor afterwards (same as ./monitor.sh)
#    (the console opens automatically after a successful flash, on the same port)
#    (upload speed is set by 'upload_speed' in platformio.ini, currently 921600)
#    ./flash.sh --dry-run                print the commands, run nothing
#
#  DATA SAFETY
#    The LittleFS partition holds the brew ledger (/history), the brew profiles (/profiles) and
#    the controller config (/config.json). It is NOT just web assets: the web UI is compiled
#    into the firmware as a gzip blob (src/network/web_assets.h), so pushing the filesystem
#    image gains the UI nothing and costs the user their data.
#
#      pio run -t uploadfs   writes a freshly built image over the WHOLE partition and does
#                            not merge - every recorded shot, every profile and the config
#                            are gone. That is what --fs and --fs-only do.
#      pio run -t erase      takes the entire flash, LittleFS included.
#      pio run -t upload     touches the firmware only. The ledger survives it.
#
#    A normal restart loses nothing: the controller re-reads /history at every boot.
#
#    Before any destructive step this script saves the partition to backups/ (override with
#    --no-backup) and puts the backup back with:
#        tools/fs_backup.py restore --port <port> --file backups/littlefs-<stamp>.bin
#
#  Exit codes
#    0 success   1 usage error   2 no usable port / host unreachable   3 upload failed
# =================================================================================================
set -uo pipefail

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
cd "$SCRIPT_DIR" || exit 1

# shellcheck source=scripts/portlib.sh
. "$SCRIPT_DIR/scripts/portlib.sh"

# -------------------------------------------------------------------------------------------------
# Defaults
# -------------------------------------------------------------------------------------------------
DO_APP=1
DO_FS=0
DO_ERASE=0
DO_BACKUP=1
ASSUME_YES=0
NO_RESET=0
USE_16MB=0
OPEN_MONITOR=1
OPEN_MONITOR_SET=0
UPLOAD_SPEED="921600"
DRY_RUN=0
LIST_ONLY=0
SB_WANT_PORT=""
SB_WANT_INDEX=""
SB_WANT_HOST=""
SB_WANT_ENV=""
FORGET_PORT=0
# The port of the last successful flash. Per machine, so it is git-ignored.
LAST_PORT_FILE="$SCRIPT_DIR/.last_port"

usage() {
    cat <<'EOF'
flash.sh - build, flash and monitor the Smart Brew controller

  ./flash.sh                          auto-detect; prompt only if genuinely ambiguous
  ./flash.sh --list                   show every port with ESP32 markers, then exit
  ./flash.sh -p /dev/cu.usbmodem101    flash an explicit port
  ./flash.sh -p 2                     flash by index from the --list numbering
  ./flash.sh -H|--host <host>         build and flash firmware over Wi-Fi OTA (HTTP)
                                      accepts smartbrew.local, smartbrew, IP, host:port, http://...
                                      uploads .pio/build/<env>/firmware.bin to /api/v1/ota/upload
                                      (keeps LittleFS ledger, profiles and config intact)
  ./flash.sh --forget-port            forget the remembered port, then detect as usual
  ./flash.sh --app-only               push firmware only (this is the default)
  ./flash.sh --fs                     ALSO push a fresh LittleFS image  (destroys data)
  ./flash.sh --fs-only                push LittleFS only                (destroys data)
  ./flash.sh --erase                  wipe flash before writing           (destroys data)
  ./flash.sh --no-backup              skip the LittleFS backup taken before a destructive step
  ./flash.sh --yes                    do not ask before a destructive step
  ./flash.sh --no-reset               flash without toggling DTR/RTS (for ROM bootloader mode)
  ./flash.sh --16mb                   build/flash the 16 MB layout (N16R8: esp32s3-16mb)
  ./flash.sh -e|--env <env>           build/flash an explicit PlatformIO environment
                                      (auto-detects 8 MB / 16 MB flash size on USB and via
                                      /api/v1/status flash_mb on OTA to suggest the right layout)
  ./flash.sh --no-monitor             flash without opening the console
  ./flash.sh -m                       open the monitor afterwards (same as ./monitor.sh)
  ./flash.sh --dry-run                print the commands, run nothing
  ./flash.sh -h|--help                this text

  DATA SAFETY
    The LittleFS partition holds the brew ledger (/history), the brew profiles
    (/profiles) and the controller config (/config.json). Pushing a filesystem image
    overwrites the WHOLE partition - it does not merge - so every recorded shot is
    lost. The web UI needs none of this: it is compiled into the firmware as a gzip
    blob. A plain firmware flash (the default) and a plain restart both keep the
    ledger. A backup of the partition is taken automatically before a destructive step.

  REMEMBERED PORT
    After a successful flash the port is saved to .last_port. The next run uses it
    without asking as long as it is plugged in; otherwise it detects as usual.
    -p / -i pick another port, which is then remembered instead.

  Exit codes: 0 success  1 usage error  2 no usable port / host unreachable  3 upload failed
EOF
    exit "${1:-0}"
}

# -------------------------------------------------------------------------------------------------
# Argument parsing
# -------------------------------------------------------------------------------------------------
while [[ $# -gt 0 ]]; do
    case "$1" in
        -p|--port)    SB_WANT_PORT="${2:-}"; shift 2 ;;
        -p=*|--port=*) SB_WANT_PORT="${1#*=}"; shift ;;
        -i|--index)   SB_WANT_INDEX="${2:-}"; shift 2 ;;
        -H|--host)    [[ -n "${2:-}" ]] || die "option '$1' requires a hostname or IP" 1; SB_WANT_HOST="$2"; shift 2 ;;
        -H=*|--host=*) SB_WANT_HOST="${1#*=}"; [[ -n "$SB_WANT_HOST" ]] || die "option '${1%%=*}' requires a hostname or IP" 1; shift ;;
        -b|--baud)    UPLOAD_SPEED="${2:-}"; shift 2 ;;   # see the note below: advisory only
        -m|--monitor) OPEN_MONITOR=1; OPEN_MONITOR_SET=1; shift ;;
        --no-monitor) OPEN_MONITOR=0; OPEN_MONITOR_SET=1; shift ;;
        -l|--list)    LIST_ONLY=1; shift ;;
        --app-only)   DO_APP=1; DO_FS=0; shift ;;
        --fs)         DO_FS=1; shift ;;
        --fs-only)    DO_APP=0; DO_FS=1; shift ;;
        --erase)      DO_ERASE=1; shift ;;
        --no-backup)  DO_BACKUP=0; shift ;;
        -y|--yes)     ASSUME_YES=1; shift ;;
        --no-reset)   NO_RESET=1; shift ;;
        --16mb)       USE_16MB=1; shift ;;
        -e|--env)     [[ -n "${2:-}" ]] || die "option '$1' requires an environment name" 1; SB_WANT_ENV="$2"; shift 2 ;;
        -e=*|--env=*) SB_WANT_ENV="${1#*=}"; [[ -n "$SB_WANT_ENV" ]] || die "option '${1%%=*}' requires an environment name" 1; shift ;;
        --dry-run)    DRY_RUN=1; shift ;;
        --forget-port) FORGET_PORT=1; shift ;;
        -h|--help)    usage 0 ;;
        *) die "unknown option '$1'  (try --help)" 1 ;;
    esac
done

# -------------------------------------------------------------------------------------------------
# Preflight
# -------------------------------------------------------------------------------------------------
command -v pio  >/dev/null 2>&1 || die "pio not found on PATH (pip install platformio)" 1
command -v awk  >/dev/null 2>&1 || die "awk not found" 1

# -------------------------------------------------------------------------------------------------
# Helpers
# -------------------------------------------------------------------------------------------------
run() {
    if (( DRY_RUN )); then
        printf '%s[dry-run]%s %s\n' "$Y" "$N" "$*"
        return 0
    fi
    "$@"
}

sb_json_str() {
    printf '%s' "$1" | sed -nE "s/.*\"$2\"[[:space:]]*:[[:space:]]*\"([^\"]*)\".*/\1/p" | head -n 1
}

sb_json_bool() {
    printf '%s' "$1" | sed -nE "s/.*\"$2\"[[:space:]]*:[[:space:]]*(true|false).*/\1/p" | head -n 1
}

sb_json_num() {
    printf '%s' "$1" | sed -nE "s/.*\"$2\"[[:space:]]*:[[:space:]]*([0-9]+).*/\1/p" | head -n 1
}

sb_env_is_16mb() {
    case "$1" in
        *16mb*) return 0 ;;
        *)      return 1 ;;
    esac
}

sb_validate_controller_status() {
    local json="$1"
    [[ -n "$json" ]] || return 1
    local fw build chip state owner ac
    fw="$(sb_json_str "$json" "fw")"
    build="$(sb_json_str "$json" "build")"
    chip="$(sb_json_str "$json" "chip")"
    state="$(sb_json_str "$json" "state")"
    owner="$(sb_json_str "$json" "pump_owner")"
    ac="$(sb_json_bool "$json" "ac_present")"
    [[ -n "$fw" && -n "$build" ]] || return 1
    case "$chip" in
        ESP32-S3*) ;;
        *) return 1 ;;
    esac
    case "$state" in
        IDLE|PREPARING|STARTING|BREWING|FLUSHING|STOPPING|FAULT) ;;
        *) return 1 ;;
    esac
    case "$owner" in
        PASSIVE|PROFILE|STOPPING|FAULT) ;;
        *) return 1 ;;
    esac
    case "$ac" in
        true|false) ;;
        *) return 1 ;;
    esac
    return 0
}

sb_expected_fw_version() {
    sed -nE 's/.*-DSB_FW_VERSION="\\"([^\\"]+)\\"".*/\1/p' "$SCRIPT_DIR/platformio.ini" 2>/dev/null | head -n 1
}

sb_expected_build_rev() {
    local rev="" dirty=""
    rev="$(git -C "$SCRIPT_DIR" rev-parse --short=7 HEAD 2>/dev/null || true)"
    if [[ -n "$rev" ]]; then
        dirty="$(git -C "$SCRIPT_DIR" status --porcelain --untracked-files=no -- \
            src include data platformio.ini ':!src/network/web_assets.h' ':!data/index.html.gz' 2>/dev/null || true)"
        [[ -n "$dirty" ]] && rev="${rev}-dirty"
    fi
    printf '%s' "$rev"
}

sb_file_size_bytes() {
    stat -f%z "$1" 2>/dev/null || stat -c%s "$1" 2>/dev/null || printf ''
}

sb_bin_app_sha256() {
    local bin="$1" py=""
    if [[ -x "$HOME/.platformio/penv/bin/python" ]]; then
        py="$HOME/.platformio/penv/bin/python"
    else
        py="$(command -v python3 2>/dev/null || true)"
    fi
    if [[ -n "$py" ]]; then
        "$py" - "$bin" <<'PY' 2>/dev/null || true
import hashlib, sys
data = open(sys.argv[1], "rb").read()
if len(data) < 64 or data[23] != 1:
    sys.exit(1)
tail = data[-32:]
if hashlib.sha256(data[:-32]).digest() != tail:
    sys.exit(1)
print(tail.hex()[:16])
PY
        return 0
    fi
    tail -c 32 "$bin" 2>/dev/null | od -An -tx1 2>/dev/null | tr -d ' \n' | cut -c1-16
}

sb_esptool_is_v5() {
    local bin="$1" ver_out=""
    ver_out="$("$bin" version 2>&1 || true)"
    printf '%s\n' "$ver_out" | grep -Eq 'esptool(\.py)?[[:space:]]+v?([5-9]|[1-9][0-9]+)\.|^[[:space:]]*([5-9]|[1-9][0-9]+)\.[0-9]+\.[0-9]+'
}

sb_env_suggest_16mb() {
    case "$1" in
        esp32s3)            printf 'esp32s3-16mb' ;;
        esp32s3-pcb)        printf 'esp32s3-pcb-16mb' ;;
        esp32s3-bootloader) printf 'esp32s3-16mb-bootloader' ;;
        *)                  printf 'esp32s3-16mb' ;;
    esac
}

sb_env_suggest_8mb() {
    case "$1" in
        esp32s3-16mb)            printf 'esp32s3' ;;
        esp32s3-pcb-16mb)        printf 'esp32s3-pcb' ;;
        esp32s3-16mb-bootloader) printf 'esp32s3-bootloader' ;;
        *)                       printf 'esp32s3' ;;
    esac
}

sb_find_esptool() {
    local cand
    for cand in \
        "$HOME/.platformio/penv/bin/esptool" \
        "$HOME/.platformio/penv/bin/esptool.py"
    do
        if [[ -x "$cand" ]]; then
            printf '%s' "$cand"
            return 0
        fi
    done
    for cand in esptool esptool.py; do
        if command -v "$cand" >/dev/null 2>&1; then
            command -v "$cand"
            return 0
        fi
    done
    return 1
}

sb_detect_usb_flash() {
    local port="$1"
    local no_reset="${2:-0}"
    DETECTED_FLASH_MB=""
    DETECTED_PSRAM=""

    local esptool_bin=""
    esptool_bin="$(sb_find_esptool 2>/dev/null || true)"
    [[ -z "$esptool_bin" ]] && return 1

    local before_mode="default_reset"
    local after_mode="hard_reset"
    local cmd_flash_id="flash_id"
    if sb_esptool_is_v5 "$esptool_bin"; then
        before_mode="default-reset"
        after_mode="hard-reset"
        cmd_flash_id="flash-id"
        if (( no_reset )); then
            before_mode="no-reset"
            after_mode="no-reset"
        fi
    elif (( no_reset )); then
        before_mode="no_reset"
        after_mode="no_reset"
    fi

    local out=""
    out="$("$esptool_bin" --chip esp32s3 --port "$port" --before "$before_mode" --after "$after_mode" "$cmd_flash_id" 2>&1 || true)"
    if [[ -z "$out" ]]; then
        return 1
    fi

    DETECTED_FLASH_MB="$(printf '%s\n' "$out" | sed -nE 's/.*Detected flash size:[[:space:]]*([0-9]+)MB.*/\1/p' | head -n 1)"
    DETECTED_PSRAM="$(printf '%s\n' "$out" | sed -nE 's/^Features:.*,[[:space:]]*(Embedded PSRAM [^,]+|PSRAM [^,]+).*/\1/p' | head -n 1)"
    [[ -n "$DETECTED_FLASH_MB" ]]
}

sb_probe_usb_board() {
    local port="$1"
    local no_reset="${2:-0}"
    DETECTED_FLASH_MB=""
    DETECTED_PSRAM=""
    INSTALLED_LAYOUT="unknown"

    local py=""
    if [[ -x "$HOME/.platformio/penv/bin/python" ]]; then
        py="$HOME/.platformio/penv/bin/python"
    else
        py="$(command -v python3 2>/dev/null || true)"
    fi

    if [[ -n "$py" && -r "$SCRIPT_DIR/tools/fs_backup.py" ]]; then
        local probe_args=( "$SCRIPT_DIR/tools/fs_backup.py" probe --port "$port" )
        (( no_reset )) && probe_args+=( --no-reset )
        local out=""
        out="$("$py" "${probe_args[@]}" 2>/dev/null || true)"
        DETECTED_FLASH_MB="$(printf '%s\n' "$out" | sed -nE 's/^flash_mb=([0-9]+)$/\1/p' | head -n 1)"
        DETECTED_PSRAM="$(printf '%s\n' "$out" | sed -nE 's/^psram=(.*)$/\1/p' | head -n 1)"
        local lay=""
        lay="$(printf '%s\n' "$out" | sed -nE 's/^layout=(8mb|16mb|custom|none|invalid|unknown)$/\1/p' | head -n 1)"
        [[ -n "$lay" ]] && INSTALLED_LAYOUT="$lay"
        [[ -n "$DETECTED_FLASH_MB" ]] && return 0
    fi

    sb_detect_usb_flash "$port" "$no_reset"
}

# -------------------------------------------------------------------------------------------------
# Environment selection (shared by USB serial and OTA)
# -------------------------------------------------------------------------------------------------
if [[ -n "$SB_WANT_ENV" ]]; then
    if (( USE_16MB || NO_RESET )); then
        die "cannot combine -e/--env with --16mb or --no-reset (pick the full env name with -e)" 1
    fi
    PIO_ENV="$SB_WANT_ENV"
elif (( USE_16MB && NO_RESET )); then
    PIO_ENV="esp32s3-16mb-bootloader"
elif (( USE_16MB )); then
    PIO_ENV="esp32s3-16mb"
elif (( NO_RESET )); then
    PIO_ENV="esp32s3-bootloader"
else
    PIO_ENV="esp32s3"
fi

# -------------------------------------------------------------------------------------------------
# Network OTA mode (-H / --host)
#
# Runs before USB port enumeration so OTA works with no board plugged into USB and never touches
# .last_port. Uses the controller's existing GET /api/v1/status and POST /api/v1/ota/upload API.
# -------------------------------------------------------------------------------------------------
if [[ -n "$SB_WANT_HOST" ]]; then
    if (( LIST_ONLY )); then
        die "cannot combine --host with --list" 1
    fi
    if [[ -n "$SB_WANT_PORT" || -n "$SB_WANT_INDEX" ]]; then
        die "cannot combine --host with -p/--port or -i/--index" 1
    fi
    if (( FORGET_PORT )); then
        die "cannot combine --host with --forget-port" 1
    fi
    if (( DO_FS || DO_ERASE )) || (( ! DO_APP )); then
        die "OTA over --host only updates firmware (use USB serial for --fs / --fs-only / --erase)" 1
    fi
    if (( NO_RESET )); then
        die "--no-reset only applies to USB serial flashing" 1
    fi
    if (( OPEN_MONITOR_SET && OPEN_MONITOR )); then
        warn "serial monitor is not available over --host OTA; skipping monitor."
    fi

    command -v curl >/dev/null 2>&1 || die "curl not found on PATH (required for --host OTA)" 1

    # Normalise host / URL (trim whitespace & trailing '/', reject https://, strip http://)
    OTA_RAW="$(printf '%s' "$SB_WANT_HOST" | sed -e 's/^[[:space:]]*//' -e 's/[[:space:]]*$//')"
    while [[ "$OTA_RAW" == */ ]]; do
        OTA_RAW="${OTA_RAW%/}"
    done
    OTA_LOWER="$(printf '%s' "$OTA_RAW" | tr '[:upper:]' '[:lower:]')"
    if [[ "$OTA_LOWER" == https://* ]]; then
        die "HTTPS is not supported by the controller OTA endpoint; use a hostname, IP, or http:// URL" 1
    fi
    if [[ "$OTA_LOWER" == http://* ]]; then
        OTA_HOST="${OTA_RAW:7}"
    else
        OTA_HOST="$OTA_RAW"
    fi
    if [[ -z "$OTA_HOST" ]] || ! [[ "$OTA_HOST" =~ ^[A-Za-z0-9._:-]+$ ]]; then
        die "invalid host '$SB_WANT_HOST' (allowed characters: letters, digits, '.', '_', ':', '-')" 1
    fi
    OTA_BASE_URL="http://${OTA_HOST}"

    EXPECTED_FW="$(sb_expected_fw_version)"
    EXPECTED_BUILD="$(sb_expected_build_rev)"

    if (( ! DRY_RUN )); then
        status_json="$(curl -g -fsS --connect-timeout 5 --max-time 8 "${OTA_BASE_URL}/api/v1/status" 2>/dev/null || true)"
        if [[ -z "$status_json" && "$OTA_HOST" != *.* && "$OTA_HOST" != *:* ]]; then
            OTA_HOST_LOWER="$(printf '%s' "$OTA_HOST" | tr '[:upper:]' '[:lower:]')"
            if [[ "$OTA_HOST_LOWER" != "localhost" ]]; then
                status_json="$(curl -g -fsS --connect-timeout 5 --max-time 8 "http://${OTA_HOST}.local/api/v1/status" 2>/dev/null || true)"
                if [[ -n "$status_json" ]]; then
                    OTA_HOST="${OTA_HOST}.local"
                    OTA_BASE_URL="http://${OTA_HOST}"
                    info "Resolved '${SB_WANT_HOST}' -> '${OTA_HOST}'"
                fi
            fi
        fi
        if [[ -z "$status_json" ]]; then
            die "could not reach controller at ${OTA_BASE_URL}/api/v1/status (check hostname/IP, Wi-Fi, or try adding .local)" 2
        fi
        if ! sb_validate_controller_status "$status_json"; then
            die "target at ${OTA_BASE_URL} is not a Smart Brew ESP32-S3 controller (unexpected /api/v1/status payload)" 2
        fi

        cur_fw="$(sb_json_str "$status_json" "fw")"
        cur_build="$(sb_json_str "$status_json" "build")"
        cur_state="$(sb_json_str "$status_json" "state")"
        cur_ac="$(sb_json_bool "$status_json" "ac_present")"
        cur_flash_mb="$(sb_json_num "$status_json" "flash_mb")"
        cur_littlefs_kb="$(sb_json_num "$status_json" "littlefs_kb")"
        cur_slot="$(sb_json_str "$status_json" "ota_slot")"
        cur_sha="$(sb_json_str "$status_json" "app_sha256")"
        cur_uptime_ms="$(sb_json_num "$status_json" "uptime_ms")"
        cur_layout="unknown"
        if [[ -n "$cur_littlefs_kb" ]] && (( cur_littlefs_kb > 0 )); then
            if (( cur_littlefs_kb == 1920 )); then
                cur_layout="8mb"
            elif (( cur_littlefs_kb == 8064 )); then
                cur_layout="16mb"
            else
                cur_layout="custom"
            fi
        fi

        say ""
        printf '%s==>%s Target host : %s\n' "$B" "$N" "$OTA_HOST"
        printf '%s    upload URL  : %s/api/v1/ota/upload%s\n' "$D" "$OTA_BASE_URL" "$N"
        printf '%s    environment : %s%s\n' "$D" "$PIO_ENV" "$N"
        [[ -n "$cur_flash_mb" ]] && printf '%s    flash       : %s MB%s\n' "$D" "$cur_flash_mb" "$N"
        [[ "$cur_layout" != "unknown" ]] && printf '%s    layout      : %s (%s kB LittleFS)%s\n' "$D" "$cur_layout" "$cur_littlefs_kb" "$N"
        [[ -n "$cur_slot" ]] && printf '%s    ota slot    : %s%s\n' "$D" "$cur_slot" "$N"
        printf '%s    current fw  : %s (build %s%s)%s\n' "$D" "${cur_fw:-?}" "${cur_build:-?}" "${cur_sha:+, sha256 ${cur_sha}}" "$N"
        printf '%s    expected fw : %s (build %s)%s\n' "$D" "${EXPECTED_FW:-?}" "${EXPECTED_BUILD:-?}" "$N"
        printf '%s    state       : %s%s\n' "$D" "${cur_state:-?}" "$N"
        say ""

        if sb_env_is_16mb "$PIO_ENV"; then
            if [[ -z "$cur_flash_mb" ]]; then
                die "target did not report flash_mb in /api/v1/status; refusing 16 MB env '$PIO_ENV' without confirming >= 16 MB flash" 1
            elif (( cur_flash_mb < 16 )); then
                suggested_env="$(sb_env_suggest_8mb "$PIO_ENV")"
                die "board reports ${cur_flash_mb} MB flash; refusing 16 MB env '$PIO_ENV' (use -e ${suggested_env})" 1
            fi
        elif [[ -n "$cur_flash_mb" ]] && (( cur_flash_mb >= 16 )) && [[ "$cur_layout" != "16mb" ]]; then
            info "Note: board has ${cur_flash_mb} MB flash (OTA preserves the installed partition table; use USB './flash.sh --16mb' to switch layout)."
        fi

        if [[ -n "$cur_state" && "$cur_state" != "IDLE" ]]; then
            warn "controller state is '${cur_state}' - OTA requires IDLE (upload will likely be rejected with 409)."
        fi
        if [[ "$cur_ac" == "true" ]]; then
            warn "AC/pump appears active (ac_present=true) - OTA requires AC/pump inactive (upload will likely be rejected with 409)."
        fi
    else
        say ""
        printf '%s==>%s Target host : %s\n' "$B" "$N" "$OTA_HOST"
        printf '%s    upload URL  : %s/api/v1/ota/upload%s\n' "$D" "$OTA_BASE_URL" "$N"
        printf '%s    environment : %s%s\n' "$D" "$PIO_ENV" "$N"
        say ""
    fi

    info "Environment: $PIO_ENV"
    info "Building firmware ($PIO_ENV)..."
    if ! run pio run -e "$PIO_ENV"; then
        say ""
        warn "firmware build failed."
        exit 3
    fi

    BIN_PATH="$SCRIPT_DIR/.pio/build/$PIO_ENV/firmware.bin"
    if (( DRY_RUN )); then
        printf '%s[dry-run]%s curl -g --progress-bar -S -H "Expect:" --connect-timeout 10 --max-time 180 -F "firmware=@%s;filename=firmware.bin;type=application/octet-stream" "%s/api/v1/ota/upload"\n' \
            "$Y" "$N" "$BIN_PATH" "$OTA_BASE_URL"
        exit 0
    fi

    [[ -r "$BIN_PATH" ]] || die "firmware binary not found: $BIN_PATH" 3
    BIN_BYTES="$(sb_file_size_bytes "$BIN_PATH")"
    if [[ "$cur_layout" != "16mb" && -n "$BIN_BYTES" ]] && (( BIN_BYTES > 3145728 )); then
        die "firmware binary (${BIN_BYTES} B) exceeds the 8 MB layout OTA slot (3,145,728 B) and 16 MB layout is not confirmed (cur_layout=${cur_layout})" 1
    fi
    EXPECTED_APP_SHA256="$(sb_bin_app_sha256 "$BIN_PATH")"
    if [[ -z "$EXPECTED_APP_SHA256" ]]; then
        warn "could not read appended ESP32 image SHA-256 from $BIN_PATH"
        exit 3
    fi
    BIN_SIZE="$(ls -lh "$BIN_PATH" | awk '{print $5}')"
    info "Uploading $BIN_PATH ($BIN_SIZE, sha256 ${EXPECTED_APP_SHA256}) to ${OTA_BASE_URL}/api/v1/ota/upload..."

    resp_file="$(mktemp)"
    http_code="$(curl -g --progress-bar -S \
        -H "Expect:" \
        --connect-timeout 10 \
        --max-time 180 \
        -o "$resp_file" \
        -w '%{http_code}' \
        -F "firmware=@${BIN_PATH};filename=firmware.bin;type=application/octet-stream" \
        "${OTA_BASE_URL}/api/v1/ota/upload")"
    curl_rc=$?
    resp_body="$(cat "$resp_file" 2>/dev/null || true)"
    rm -f "$resp_file"

    if (( curl_rc != 0 )); then
        say ""
        warn "OTA upload failed (curl exit $curl_rc)${resp_body:+: $resp_body}"
        exit 3
    fi
    if [[ "$http_code" != "200" ]]; then
        say ""
        warn "OTA upload rejected (HTTP ${http_code})${resp_body:+: $resp_body}"
        if [[ "$http_code" == "409" ]]; then
            warn "Make sure the controller is IDLE with AC/pump inactive and no other OTA in progress."
        fi
        exit 3
    fi

    ok "firmware uploaded (${BIN_SIZE}) - waiting for reboot and verifying image sha256 ${EXPECTED_APP_SHA256}..."
    sleep 3
    saw_offline=0
    verified_json=""
    new_fw=""
    new_build=""
    new_slot=""
    new_sha=""
    for (( i = 1; i <= 18; i++ )); do
        cand_json="$(curl -g -fsS --connect-timeout 2 --max-time 3 "${OTA_BASE_URL}/api/v1/status" 2>/dev/null || true)"
        if ! sb_validate_controller_status "$cand_json"; then
            saw_offline=1
            sleep 2
            continue
        fi
        cand_fw="$(sb_json_str "$cand_json" "fw")"
        cand_build="$(sb_json_str "$cand_json" "build")"
        cand_slot="$(sb_json_str "$cand_json" "ota_slot")"
        cand_sha="$(sb_json_str "$cand_json" "app_sha256")"
        cand_uptime_ms="$(sb_json_num "$cand_json" "uptime_ms")"

        rebooted=0
        if [[ -n "$cur_slot" && -n "$cand_slot" && "$cand_slot" != "$cur_slot" ]]; then
            rebooted=1
        elif [[ -n "$cur_uptime_ms" && -n "$cand_uptime_ms" ]] && (( cand_uptime_ms < cur_uptime_ms )); then
            rebooted=1
        elif [[ -z "$cur_sha" && -n "$cand_sha" && "$cand_sha" == "$EXPECTED_APP_SHA256" ]]; then
            rebooted=1
        elif (( saw_offline )) && [[ -z "$cur_uptime_ms" && -n "$cand_uptime_ms" ]] && (( cand_uptime_ms < 60000 )); then
            rebooted=1
        fi

        if (( ! rebooted )); then
            sleep 2
            continue
        fi

        verified_json="$cand_json"
        new_fw="$cand_fw"
        new_build="$cand_build"
        new_slot="$cand_slot"
        new_sha="$cand_sha"
        if [[ -z "$cand_slot" ]] || ! [[ "$cand_slot" =~ ^[A-Za-z0-9._-]+$ ]] || \
           [[ "$cand_sha" != "$EXPECTED_APP_SHA256" ]] || \
           [[ -n "$EXPECTED_FW" && "$cand_fw" != "$EXPECTED_FW" ]] || \
           [[ -n "$EXPECTED_BUILD" && "$cand_build" != "$EXPECTED_BUILD" ]] || \
           [[ -n "$cur_slot" && "$cand_slot" == "$cur_slot" ]]; then
            warn "post-reboot firmware mismatch (possible rollback or missing ota_slot): running slot=${new_slot:-?} fw=${new_fw:-?} build=${new_build:-?} sha256=${new_sha:-?}, expected non-empty slot${cur_slot:+!=${cur_slot}} fw=${EXPECTED_FW:-?} build=${EXPECTED_BUILD:-?} sha256=${EXPECTED_APP_SHA256}"
            exit 3
        fi
        ok "verified reboot into ${new_slot} fw ${new_fw} (build ${new_build}, sha256 ${new_sha})"
        exit 0
    done

    warn "could not verify reboot into sha256 ${EXPECTED_APP_SHA256} within 36s (timed out or still running pre-reboot firmware)"
    exit 3
fi

if (( ! DO_APP && DO_FS && DO_ERASE )); then
    die "cannot combine --fs-only with --erase (use --erase --fs to wipe and reflash firmware + LittleFS)" 1
fi

# -------------------------------------------------------------------------------------------------
# Enumerate once - both --list and the picker need it
# -------------------------------------------------------------------------------------------------
ALL_PORTS="$(sb_ports_enumerate)"

if (( LIST_ONLY )); then
    if [[ -z "$ALL_PORTS" ]]; then
        warn "pio device list returned nothing - is the board plugged in?"
    else
        sb_ports_print_table
    fi
    exit 0
fi

[[ -z "$ALL_PORTS" ]] && die "pio device list returned nothing. Is the board plugged in?" 2

SB_PROG="flash.sh"
if (( FORGET_PORT )); then
    rm -f "$LAST_PORT_FILE"
    info "Forgot the remembered port."
fi
SB_LAST_PORT=""
[[ -r "$LAST_PORT_FILE" ]] && SB_LAST_PORT="$(head -n 1 "$LAST_PORT_FILE")"
sb_ports_select || exit 2
if (( PORT_REMEMBERED )); then
    sb_ports_banner "$UPLOAD_SPEED" "Remembered port"
    printf '%s    (from the last flash; -p <port> picks another, --forget-port clears it)%s\n\n' "$D" "$N"
else
    sb_ports_banner "$UPLOAD_SPEED"
fi
sb_ports_warn_unknown "flash.sh"

# A console session (tools/brewmon.py) or any other monitor holds the serial port open, and esptool
# then fails with "device reports readiness to read but returned no data (multiple access on
# port)". Release the port before writing anything.
SB_LOCKED="$(lsof -t "$PORT" 2>/dev/null || true)"
if [[ -n "$SB_LOCKED" ]]; then
    info "Releasing $PORT (held by PID $SB_LOCKED)..."
    kill $SB_LOCKED 2>/dev/null || true
    sleep 1
fi

# `pio run` has no --upload-speed option in PlatformIO 6; the wire speed is set by the
# upload_speed key in platformio.ini. Tell the user rather than pretending we applied it.
if [[ "$UPLOAD_SPEED" != "921600" ]]; then
    warn "note: pio run has no --upload-speed option - the upload speed comes from"
    warn "      'upload_speed' in platformio.ini (currently 921600)."
    warn "      Edit that line if you need ${UPLOAD_SPEED} baud."
    say ""
fi

# -------------------------------------------------------------------------------------------------
# Data safety
#
# The LittleFS partition holds the brew ledger, the brew profiles and the controller config.
# Both destructive steps below rewrite it wholesale, and `uploadfs` does not merge: everything
# that was in there is gone. So ask before doing it, and try to save the partition first.
# -------------------------------------------------------------------------------------------------

# Ask for the confirmation. Non-interactive runs without --yes are refused outright: a script
# that cannot ask must not guess.
sb_confirm_destructive() {
    local headline="${1:-These steps destroy the recorded shots, the profiles and the config.}"

    say ""
    warn "$headline"
    warn "The brew ledger (/history), the brew profiles (/profiles) and the controller"
    warn "config (/config.json) live in the LittleFS partition and will be destroyed."
    warn "This cannot be undone from the board - only from a backup."
    say ""

    if (( ASSUME_YES )); then
        warn "--yes given, continuing."
        say ""
        return 0
    fi
    if (( DRY_RUN )); then
        return 0
    fi
    if [[ ! -t 0 ]]; then
        die "refusing to destroy data without confirmation. Re-run with --yes to proceed." 1
    fi

    local answer
    read -r -p "type 'wipe' to continue: " answer
    if [[ "$answer" != "wipe" ]]; then
        die "aborted - nothing was written." 1
    fi
    say ""
}

# Save the LittleFS partition off the board so the destructive step is recoverable.
sb_backup_littlefs() {
    # fs_backup.py only needs the standard library, and it drives the PlatformIO esptool with the
    # PlatformIO interpreter itself, so any python3 can run it. Prefer the PlatformIO one anyway.
    local py=""
    if [[ -x "$HOME/.platformio/penv/bin/python" ]]; then
        py="$HOME/.platformio/penv/bin/python"
    else
        py="$(command -v python3 2>/dev/null)"
    fi
    if [[ -z "$py" ]]; then
        warn "no python3 found - the partition cannot be saved."
        return 1
    fi

    info "Saving the LittleFS partition (ledger, profiles, config)..."
    if "$py" "$SCRIPT_DIR/tools/fs_backup.py" backup --port "$PORT"; then
        return 0
    fi
    warn "the backup did not succeed."
    return 1
}

FAILED=0
LAYOUT_CHANGE=0
DETECTED_FLASH_MB=""
DETECTED_PSRAM=""
INSTALLED_LAYOUT="unknown"

if (( ! DRY_RUN )); then
    sb_probe_usb_board "$PORT" "$NO_RESET" || true

    # 1. Fail-closed physical capacity guard (non-overridable even by --yes or declining downgrade)
    if sb_env_is_16mb "$PIO_ENV"; then
        if [[ -z "$DETECTED_FLASH_MB" ]]; then
            die "could not verify chip flash size via esptool; refusing to flash 16 MB layout ($PIO_ENV) without confirming 16 MB flash." 1
        elif (( DETECTED_FLASH_MB < 16 )); then
            suggested_env="$(sb_env_suggest_8mb "$PIO_ENV")"
            warn "$PIO_ENV uses the 16 MB partition table (LittleFS at 0x810000), which exceeds ${DETECTED_FLASH_MB} MB flash."
            if [[ -t 0 ]] && (( ! ASSUME_YES )); then
                read -r -p "Switch to 8 MB layout (${suggested_env})? [Y/n]: " switch_choice
                case "${switch_choice:-y}" in
                    [nN]|[nN][oO])
                        die "aborted: refusing to flash 16 MB layout ($PIO_ENV) onto a ${DETECTED_FLASH_MB} MB chip." 1
                        ;;
                    *)
                        PIO_ENV="$suggested_env"
                        info "Switched environment to $PIO_ENV."
                        ;;
                esac
                say ""
            else
                die "refusing to flash 16 MB layout ($PIO_ENV) onto a ${DETECTED_FLASH_MB} MB chip (use -e $suggested_env)." 1
            fi
        fi
    fi

    if [[ -z "$DETECTED_FLASH_MB" ]]; then
        warn "could not auto-detect flash size; continuing with $PIO_ENV"
    else
        info "Detected flash: ${DETECTED_FLASH_MB} MB${DETECTED_PSRAM:+ ($DETECTED_PSRAM)}, installed layout: ${INSTALLED_LAYOUT}"
    fi

    # 2. Layout-aware suggestion when chip is >= 16 MB and user didn't explicitly pick -e or --16mb
    if [[ -n "$DETECTED_FLASH_MB" ]] && (( DETECTED_FLASH_MB >= 16 )) && [[ -z "$SB_WANT_ENV" ]] && (( ! USE_16MB )); then
        suggested_16="$(sb_env_suggest_16mb "$PIO_ENV")"
        if [[ "$INSTALLED_LAYOUT" == "16mb" ]]; then
            if [[ -t 0 ]] && (( ! ASSUME_YES )); then
                say ""
                say "  This 16 MB board already has the 16 MB layout installed:"
                say "    [1] Keep installed 16 MB layout ($suggested_16)  - preserves existing 16 MB LittleFS  (default)"
                say "    [2] Switch to 8 MB layout ($PIO_ENV)  - moves LittleFS 0x810000 -> 0x610000 (requires backup + confirmation)"
                read -r -p "layout choice [1]: " layout_choice
                if [[ "${layout_choice:-1}" != "2" ]]; then
                    PIO_ENV="$suggested_16"
                    info "Switched environment to $PIO_ENV (matches installed layout)."
                fi
                say ""
            elif (( ! DO_ERASE )); then
                warn "board has installed 16 MB layout while target env is 8 MB ($PIO_ENV) - pass --16mb to keep it."
            fi
        elif [[ "$INSTALLED_LAYOUT" == "8mb" ]]; then
            if [[ -t 0 ]] && (( ! ASSUME_YES )); then
                say ""
                say "  This 16 MB board currently has the 8 MB layout installed:"
                say "    [1] Keep installed 8 MB layout ($PIO_ENV)  - preserves existing 8 MB LittleFS  (default)"
                say "    [2] Switch to 16 MB layout ($suggested_16)  - moves LittleFS 0x610000 -> 0x810000 (backs up + confirms first)"
                read -r -p "layout choice [1]: " layout_choice
                if [[ "${layout_choice:-1}" == "2" ]]; then
                    PIO_ENV="$suggested_16"
                    info "Switched environment to $PIO_ENV."
                fi
                say ""
            else
                info "Hint: this 16 MB board currently uses the 8 MB layout (pass --16mb or -e ${suggested_16} to switch layouts)."
            fi
        elif [[ "$INSTALLED_LAYOUT" == "none" ]]; then
            if [[ -t 0 ]] && (( ! ASSUME_YES )); then
                say ""
                say "  Blank/erased 16 MB board detected (no partition table yet):"
                say "    [1] Use 16 MB layout ($suggested_16)  - recommended for blank 16 MB chip  (default)"
                say "    [2] Use 8 MB layout ($PIO_ENV)"
                read -r -p "layout choice [1]: " layout_choice
                if [[ "${layout_choice:-1}" != "2" ]]; then
                    PIO_ENV="$suggested_16"
                    info "Switched environment to $PIO_ENV."
                fi
                say ""
            else
                info "Hint: blank 16 MB board detected (pass --16mb or -e ${suggested_16} to use the 16 MB layout)."
            fi
        elif [[ "$INSTALLED_LAYOUT" == "unknown" ]] && (( ! DO_ERASE )); then
            warn "could not read installed partition table at 0x8000; proceeding carefully with $PIO_ENV."
        fi
    fi

    # 3. Re-check fail-closed physical capacity guard after any interactive choice
    if sb_env_is_16mb "$PIO_ENV"; then
        if [[ -z "$DETECTED_FLASH_MB" ]] || (( DETECTED_FLASH_MB < 16 )); then
            die "refusing to flash 16 MB layout ($PIO_ENV) without verified 16 MB flash." 1
        fi
    fi

    # 4. Determine whether flashing could change or corrupt the installed LittleFS partition offset.
    #    Fail closed: only matching known layouts (8mb->8mb, 16mb->16mb) or a verified blank (all-0xFF)
    #    sector skip the destructive backup/confirmation gate.
    TARGET_LAYOUT="8mb"
    sb_env_is_16mb "$PIO_ENV" && TARGET_LAYOUT="16mb"
    if (( ! DO_APP && DO_FS )); then
        if [[ "$INSTALLED_LAYOUT" != "$TARGET_LAYOUT" ]]; then
            die "refusing --fs-only across layouts (installed=${INSTALLED_LAYOUT}, target=${TARGET_LAYOUT}, env=${PIO_ENV}): --fs-only does not update the partition table and can corrupt OTA app slots. Match the installed layout or drop --fs-only." 1
        fi
    fi
    if (( ! DO_ERASE )); then
        if [[ "$INSTALLED_LAYOUT" == "8mb" && "$TARGET_LAYOUT" == "8mb" ]] || \
           [[ "$INSTALLED_LAYOUT" == "16mb" && "$TARGET_LAYOUT" == "16mb" ]] || \
           [[ "$INSTALLED_LAYOUT" == "none" ]]; then
            LAYOUT_CHANGE=0
        else
            LAYOUT_CHANGE=1
        fi
    fi
fi

info "Environment: $PIO_ENV"

# --- data safety ------------------------------------------------------------------------------
# --erase takes the whole flash, --fs/--fs-only replace the whole LittleFS partition, and a
# partition layout change (or unknown/invalid installed table) can strand existing LittleFS data.
# All of these risk losing the ledger, so ask and back up the existing partition before writing.
if (( DO_FS || DO_ERASE || LAYOUT_CHANGE )); then
    DATA_SAFETY_MSG="This step rewrites the LittleFS partition."
    if (( LAYOUT_CHANGE )); then
        DATA_SAFETY_MSG="Partition layout change (${INSTALLED_LAYOUT} -> ${TARGET_LAYOUT}) may move or overwrite LittleFS - existing data will become unreadable unless backed up."
    fi
    if (( DRY_RUN )); then
        warn "dry run: the LittleFS partition would be replaced (ledger, profiles and config lost)."
    elif [[ "$INSTALLED_LAYOUT" == "none" ]] && (( DO_ERASE || DO_FS )) && (( ! LAYOUT_CHANGE )); then
        sb_confirm_destructive "$DATA_SAFETY_MSG"
        info "Partition table is blank (erased chip); no existing LittleFS partition to back up."
    elif (( DO_BACKUP )); then
        sb_confirm_destructive "$DATA_SAFETY_MSG"
        # A failed backup is not a warning - it means the data is about to be destroyed with no way
        # back. Stop, and say why, rather than continuing and losing it.
        if ! sb_backup_littlefs; then
            warn "the backup failed, so nothing was written."
            warn "Close whatever is holding the serial port (the console) and try again, or pass"
            warn "--no-backup to skip the backup on purpose."
            die "no backup, no flash." 1
        fi
        ok "the partition was saved - restore it with tools/fs_backup.py restore"
    else
        sb_confirm_destructive "$DATA_SAFETY_MSG (--no-backup was given)"
    fi
fi

# --- firmware -------------------------------------------------------------------------------
# Run erase and upload in separate `pio run` calls: combining `-t erase -t upload` in a single
# PlatformIO invocation disables LDF (Finder ~ off), which breaks header discovery on clean builds.
if (( DO_APP )); then
    if (( DO_ERASE )); then
        info "Erasing flash ($PIO_ENV)..."
        run pio run -e "$PIO_ENV" -t erase --upload-port "$PORT" || FAILED=1
    fi
    if (( ! FAILED )); then
        info "Building and uploading firmware ($PIO_ENV)..."
        run pio run -e "$PIO_ENV" -t upload --upload-port "$PORT" || FAILED=1
    fi
    if (( FAILED )); then
        say ""
        warn "firmware upload failed."
        sb_recovery_hints "flash.sh"
        exit 3
    fi
fi

# --- filesystem -----------------------------------------------------------------------------
if (( DO_FS )); then
    info "Building and replacing the LittleFS image (this wipes the ledger, profiles and config)..."
    run pio run -e "$PIO_ENV" -t buildfs -t uploadfs --upload-port "$PORT" || FAILED=1
fi

# --- remember the port ------------------------------------------------------------------------
# Only a port that was actually flashed is worth remembering.
if (( ! FAILED )) && (( ! DRY_RUN )); then
    printf '%s\n' "$PORT" > "$LAST_PORT_FILE" 2>/dev/null || warn "could not save $LAST_PORT_FILE"
fi

# --- monitor --------------------------------------------------------------------------------
if (( OPEN_MONITOR )) && (( ! DRY_RUN )); then
    # Hand over to the same monitor script users get from ./monitor.sh, so there is one
    # implementation of the console, not two. It opens on the SAME port the firmware was just
    # written to - which matters, because the board resets on native USB and the port briefly
    # disappears and comes back.
    info "Opening the console on $PORT (Ctrl-C to exit)..."
    say ""
    exec "$SCRIPT_DIR/monitor.sh" -p "$PORT"
fi

if (( FAILED )); then
    say ""
    warn "one or more steps failed."
    sb_recovery_hints "flash.sh"
    exit 3
fi

say ""
ok "done."
exit 0