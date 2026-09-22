# `bin/` — Closed-Source Blobs

Tracked metadata + extract-only firmware. No binaries committed: each
`BLOB.yml` records origin, SHA256, and extraction steps, and `mkrootfs.sh`
pulls them at image-build time.

## Layout

```text
bin/
  SPEC.md
  <vendor>/<soc>/
    BLOB.yml          # manifest (required)
    extract.sh        # extraction helper (optional)
```

## `BLOB.yml` spec (v1)

```yaml
name: qcom-msm7201a-fw
files: [amss.mbn, adsp.mbn]
origin: stock HTC Dream OTA (update.zip)
sha256: { amss.mbn: <hex>, adsp.mbn: <hex> }
license: proprietary-redist-extract-only
boards: [htc-dream]
```

## Rules

1. Never commit binaries. Manifest + extraction script only.
2. Record SHA256 of every blob. Extraction must verify before staging.
3. `boards:` scopes which `device.yml` may reference the blob.
4. WiFi NVS/calibration data is per-device: extract from the live
   device at bring-up, never ship a copy.
