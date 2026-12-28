## Summary

<!-- Describe what this pull request changes and why. -->

## Testing

<!-- Describe how you tested the change: host tests, bench board, HIL simulator, or real machine. -->

- [ ] Host regression tests pass (`(cd simulator-esp32s3 && ./test/host/run.sh)`)
- [ ] `brewmon` unit tests pass (`python3 tools/test_brewmon.py`)
- [ ] Affected firmware / app builds cleanly
- [ ] Safety-relevant power-stage changes tested on bench / simulator before a real machine (if applicable)

## Compatibility checklist

- [ ] If `include/telemetry_wire.h` changed: updated all decoders and bumped `SB_TELEMETRY_VERSION`
- [ ] If `include/config_schema.h` changed: appended new fields at the end, bumped `SB_CFG_VERSION`, updated `SB_CFG_APPEND_ONLY_SIZES`, `config_store.cpp`, and `web_api.cpp`
- [ ] If `data/index.html` changed: synced Android assets (`./android-app/sync_web_assets.sh`) and committed regenerated web assets
- [ ] If any third-party code or library was added: disclosed origin and license and updated [`THIRD_PARTY.md`](https://github.com/smartlife3d/smartbrew-espresso/blob/main/THIRD_PARTY.md)

## Licensing

By submitting this pull request, I confirm that I have the right to contribute this work under the
project's licenses: **GPL-3.0-or-later**
([`LICENSE`](https://github.com/smartlife3d/smartbrew-espresso/blob/main/LICENSE)) for software,
firmware, tools, and scripts, and **CC BY-SA 4.0**
([`docs/LICENSE`](https://github.com/smartlife3d/smartbrew-espresso/blob/main/docs/LICENSE),
[`3D print/LICENSE`](https://github.com/smartlife3d/smartbrew-espresso/blob/main/3D%20print/LICENSE))
for documentation (root, `docs/`, and sub-project docs) and 3D-printable enclosure/mount models, as
described in
[`CONTRIBUTING.md`](https://github.com/smartlife3d/smartbrew-espresso/blob/main/CONTRIBUTING.md).
