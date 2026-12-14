# nuwa Retained V1-NODUR Persistence Observation (2026-12-14)

- **Status**: `device/self-checked` (real `userdata` persistence verified across reset -> daily boots on `<nuwa-serial>`; interactive lockscreen/desktop still unreached).
- **Variant Configuration**: `profiles/nuwa/variant.json` (`data_layer="retained"`, `data_persist=true`, `data_reset` toggle, `halt_hold` toggle).

## 1. Reset Boot (`reset-hold.bin`)
- **Outer image**: `out/variants-20261214/reset-hold.bin` (`vendor_boot_a`, SHA-256 `2430436795cb267925dd47f47499335b15d3d4d3b9866a390ee57c8414ebf489`, Reviewer `PASS WITH CONDITIONS`).
- **Observed screen (`t=640s`, user-provided photo `media_1797220846192_824f77d4.jpg`)**:
  - Apple logo displayed without migration progress bar.
  - `UniXNU live diagnostics t=640s crashes=0 exits=6`
  - `GPU1 DATA st=3 hdr=3 gpt=0/0 lba=38bc3ba` (`st=3` = fresh store formatted/anchored at LBA `59,491,258`, primary+backup GPT check `0/0`).
  - `GPU2 pres=41683 ld=1 wr=43177 sy=2876 er=0` (43,177 4K writes, 2,876 sync barriers, zero errors).

## 2. Daily Resume Boot (`daily-hold.bin`)
- **Outer image**: `out/variants-20261214/daily-hold.bin` (`vendor_boot_a`, SHA-256 `db8f492126911c8e2e68be644088e8b3921afc9b6b303235e6b53a4e4203ca39`, Reviewer `PASS WITH CONDITIONS`; identical kernel `cc90551a...`, `sheng-data-reset=1` omitted).
- **Observed screen (`t=120s`, user-provided photo `media_1797221232246_430ac3e3.jpg`)**:
  - Apple logo displayed; `crashes=0 exits=5`.
  - `UFS since last: verify=34ms read=620ms blocks=4833 reqs=3341 | total verify=50`
  - `GPU1 DATA st=2 hdr=0 gpt=0/0 lba=38bc3ba` (`st=2` = resumed from persisted store).
  - `GPU2 pres=43846 ld=1463 wr=1623 sy=192 er=0` (`41,683` pages preserved across reboot and actively read/written with zero I/O errors).

## 3. Committed Default (`daily-nohold.bin`)
- `profiles/nuwa/variant.json` defaults: `{"data_layer": "retained", "data_persist": true, "data_reset": false, "halt_hold": false}`.
- `out/variants-20261214/daily-nohold.bin` (SHA-256 `d834f5cfe1f3986f2671ab4b0b7508c43eb5e189a413ee886d83b7c4f7503134`, Reviewer `PASS`), restoring PSCI `SYSTEM_RESET` (`0x84000009`) on `kPERestartCPU`.
