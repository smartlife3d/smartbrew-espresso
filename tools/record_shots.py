#!/usr/bin/env python3
"""
Save shots from the controller together with the profile and the settings they ran with.

    python3 tools/record_shots.py                      # newest non-passive shot
    python3 tools/record_shots.py --slots 8 9          # specific history slots
    python3 tools/record_shots.py --slots 8 --set pumpFlowScale=1.0 --note "before calibration"

Each shot goes to  shot-records/<UTC date>_<profileId>_slot<N>/  with:
    shot.json      the history record from /api/v1/history?slot=N (rows: tMs, pBar, pTarget,
                   flowVirt, psmPct, weightG, flowWeight, phaseIdx)
    profile.json   the profile as it is on the device NOW (check it if you edited it since)
    config.json    the device settings NOW (gains, pumpFlowScale, compliance, ...)
    status.json    firmware version and state NOW
    summary.md     key numbers per phase, the settings, and your notes

The history ring holds 15 shots and is overwritten, so record a shot before it is pushed out.
The profile and the settings are read at recording time. If they changed after the shot, record
right after the shot, or correct them with --set KEY=VALUE (stored under "overrides" in
config.json and listed in summary.md). Standard library only.
"""
import argparse
import json
import os
import statistics as st
import sys
import urllib.request
from datetime import datetime, timezone

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, "shot-records")
COLS = ["tMs", "pBar", "pTarget", "flowVirt", "psmPct", "weightG", "flowWeight", "phaseIdx"]


def get(host, path):
    with urllib.request.urlopen("http://%s%s" % (host, path), timeout=15) as r:
        return json.loads(r.read().decode("utf-8"))


def parse_value(v):
    try:
        return json.loads(v)
    except ValueError:
        return v


def summarize(shot, profile):
    rows = shot.get("s") or []
    if not rows:
        return ["(no samples)"]
    out = []
    names = {i: p.get("name", "phase %d" % i) for i, p in enumerate((profile or {}).get("phases", []))}
    # After the stop the target reads 0 and the pressure is frozen while the cup finishes filling
    # (the settling tail). It would skew the last phase, so the table stops at the last row with a
    # target. A pause phase in the middle also has target 0, which is why only the end is trimmed.
    last = max((i for i, r in enumerate(rows) if r[2] > 0.01), default=len(rows) - 1)
    tail = rows[last + 1:]
    rows = rows[:last + 1]
    phases = {}
    for r in rows:
        phases.setdefault(r[7], []).append(r)
    out.append("| Phase | Time (s) | Pressure mean / max (bar) | Target mean (bar) | Mean error (bar) | Duty mean (%) | Duty at 100 % | Flow model / cup (ml/s) | Weight end (g) |")
    out.append("|---|---|---|---|---|---|---|---|---|")
    for idx in sorted(phases):
        rs = phases[idx]
        t0, t1 = rs[0][0] / 1000.0, rs[-1][0] / 1000.0
        p = [r[1] for r in rs]
        tg = [r[2] for r in rs]
        err = [r[2] - r[1] for r in rs]
        duty = [r[4] for r in rs]
        sat = sum(1 for d in duty if d >= 99) / len(duty)
        cup = st.mean(r[6] for r in rs) / 1.03
        out.append("| %s | %.1f-%.1f | %.2f / %.2f | %.2f | %+.2f | %.0f | %.0f %% | %.2f / %.2f | %.1f |" % (
            names.get(idx, str(idx)), t0, t1, st.mean(p), max(p), st.mean(tg), st.mean(err),
            st.mean(duty), sat * 100, st.mean(r[3] for r in rs), cup, rs[-1][5]))
    if tail:
        out.append("")
        out.append("Settling tail after the stop (not in the table): %.1f s, weight %.1f -> %.1f g." % (
            (tail[-1][0] - tail[0][0]) / 1000.0, tail[0][5], tail[-1][5]))
    return out


def record(host, slot, overrides, note, status, config, profiles):
    shot = get(host, "/api/v1/history?slot=%d" % slot)
    pid = shot.get("profileId", "unknown")
    when = datetime.fromtimestamp(shot.get("epochMs", 0) / 1000.0, tz=timezone.utc)
    folder = os.path.join(OUT, "%s_%s_slot%d" % (when.strftime("%Y-%m-%d_%H%M%S"), pid, slot))
    os.makedirs(folder, exist_ok=True)
    profile = next((p for p in profiles.get("items", []) if p.get("id") == pid), None)
    cfg = dict(config)
    if overrides:
        cfg["overrides"] = overrides
        cfg.update(overrides)
    files = {"shot.json": shot, "profile.json": profile, "config.json": cfg, "status.json": status}
    for name, data in files.items():
        with open(os.path.join(folder, name), "w") as f:
            json.dump(data, f, indent=1)
    lines = ["# %s (slot %d)" % (shot.get("profileName", pid), slot), "",
             "- Recorded: %s UTC" % datetime.now(timezone.utc).strftime("%Y-%m-%d %H:%M"),
             "- Shot started: %s UTC" % when.strftime("%Y-%m-%d %H:%M:%S"),
             "- Firmware (at recording): %s, build %s" % (status.get("fw"), status.get("build")),
             "- Duration %.1f s, peak %.2f bar, yield %.1f g" % (
                 shot.get("durationMs", 0) / 1000.0, shot.get("peakBar", 0), shot.get("doseG", 0)),
             "- Profile target %s g, max time %s s" % ((profile or {}).get("targetWeightG"),
                                                       (profile or {}).get("maxTotalTimeSec")),
             "", "## Settings that matter", ""]
    for k in ("pump", "pumpFlowScale", "pumpFlowAutoCal", "pumpPqExponentActive", "complianceMlPerBar",
              "kp", "ki", "kd", "headspaceBar", "emaAlpha", "pressureCtrlMode", "scaleLagSec"):
        if k in cfg:
            mark = "  (overridden, not the live value)" if k in overrides else ""
            lines.append("- %s = %s%s" % (k, cfg[k], mark))
    lines += ["", "## Phases", ""] + summarize(shot, profile)
    if note:
        lines += ["", "## Notes", "", note]
    with open(os.path.join(folder, "summary.md"), "w") as f:
        f.write("\n".join(lines) + "\n")
    print("saved", os.path.relpath(folder, ROOT))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--host", default="smartbrew-lelit.local")
    ap.add_argument("--slots", type=int, nargs="*", help="history slots to save (default: newest real shot)")
    ap.add_argument("--set", action="append", default=[], metavar="KEY=VALUE",
                    help="settings that differed when the shot ran (repeatable)")
    ap.add_argument("--note", default="", help="free text stored in summary.md")
    a = ap.parse_args()
    overrides = {}
    for kv in a.set:
        if "=" not in kv:
            sys.exit("--set expects KEY=VALUE, got %r" % kv)
        k, v = kv.split("=", 1)
        overrides[k] = parse_value(v)
    status, config, profiles = get(a.host, "/api/v1/status"), get(a.host, "/api/v1/config"), get(a.host, "/api/v1/profiles")
    slots = a.slots
    if not slots:
        shots = sorted(get(a.host, "/api/v1/history")["shots"], key=lambda s: -s["epochMs"])
        real = [s for s in shots if s.get("profileId") != "passive"]
        if not real:
            sys.exit("no recorded shot on the device")
        slots = [real[0]["slot"]]
    for slot in slots:
        record(a.host, slot, overrides, a.note, status, config, profiles)


if __name__ == "__main__":
    main()
