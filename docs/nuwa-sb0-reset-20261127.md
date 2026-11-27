# nuwa SB0 RESET — host-only candidate, 2026-11-27

**Host work was self-checked; at that point no device was connected or
flashed.** Independent verification remains pending. The subsequent
deep-review relay, device authorization and flash observation are recorded
separately in [the observation](nuwa-sb0-reset-flash-20261127-observation.md).
The candidate does not change disposable overlay write, replay or normal
Provider gates.

## Contract

- Exclusive `NUWA_SB0_PROFILE=5` uses the existing boot-entry claim, retained
  host lock and `RetainedWritePort`. Root, partition, Data publication and
  RamBlock entry points return refusal.
- The user clarified that live primary/backup GPT validation is the sole
  exception to the no-outside-LBA-read rule: absolute 1, 2, 61850623, and
  the validated backup-entry location (fixture 61850619). All reset reads and
  all writes are limited to `[57393401, 57394171)`. RESET removes the retained
  setup's unrelated LBA 0 fingerprint read. A TUR failure no longer causes a
  follow-up REQUEST SENSE in this profile.
- After geometry, placement and live GPT validation, read all 770 pages and
  display their SHA-256 before any write; inability to record both digest
  lines refuses the write. Sequentially write 770 zero pages, read all 770
  and require zero; write the pinned 4096-byte `commit-sb0.bin` at 57393401;
  read all 770 and compare page 0 exactly and every other byte to zero.
- Each page is a separate fully attributed `WRITE(10)` with FUA=1. The user
  accepted a **conditional protocol-level** FUA completion in lieu of a
  separately qualified fsync operation for this offline candidate. Actual
  nuwa media honoring FUA and power-loss durability have not been verified;
  no SYNCHRONIZE CACHE command is claimed. The normal Provider FUA gate
  remains false.
- Any failure, partial transfer, read mismatch or uncertain completion stops
  without retry or rollback. The software once-claim is per boot, not a
  cross-reset ledger. The outer defaults to shutdown and its RESET menu entry
  requires explicit selection and confirmation; this is not a write grant.
- Screen digest rows `NUWA SB0-RESET PRE-SHA256-A=` and `...-B=` hold the
  first and last 16 bytes of the pre-reset SHA-256. Terminal row format:
  `NUWA SB0-RESET PHASE=<DONE|FAIL> LBA=<8-hex> PAGES=<n> WRITES=<n> RESULT=<OK|FAILED|UNKNOWN> AT=<stage>`.
  `PAGES` is successful pages in the current stage; `WRITES` counts submitted
  write doorbells, including an uncertain one. A marker write is not evidence
  that the physical panel displayed it.

The exact SB0 input SHA-256 is
`b227e878961df9b0d30ccdd73663206e396d3d2a0466141377439d11f74a86f5`.
Prior `out/RESET-package-20261127-r2/vendor_boot.img` is superseded because it
retained a REQUEST SENSE after a failed TUR.

## Self-check results

`tests/test-nuwa-sb0-reset.py` compiles (1) the production transaction with a
mock medium and (2) the real `Sb0ResetPort` / `RetainedWritePort`, Slot,
staged `CombinedRead` encoder and completion code with mock hardware. The
latter checks every issued CDB is single-page FUA and every LBA belongs to
the window or the four GPT reads.

| Scenario | Mock write commands | Result |
| --- | ---: | --- |
| normal reset | 770 sequential zero + 1 SB0 | R2 `ANCHOR=EXACT-SB0 HDR=1 FAULT=NONE PAGES=0` |
| short write at zero-page index 37 | first 38 only | UNKNOWN, no retry |
| zero-verification mismatch at index 123 | 770 only | FAILED, no SB0 |
| read failure after SB0 at index 11 | 771 only | UNKNOWN, no further write |
| invalid window | 0 | no reads or writes |
| repeated entry | unchanged | no new reads or writes |
| invalid backup GPT | 0 | four GPT reads, then stop |
| snapshot failure / digest-record refusal | 0 | stop before erase |
| final SB0 mismatch | 771 only | FAILED, no further write |

Self-check exits: RESET fixture + staged/linked audit `0`; legacy R, W, WX,
R2 tests `0`; existing disposable and dualbank fixtures `0`; packaging audit
`0`; `fsck.fat -vn` `0`. The linked audit checks the exclusive boot claim,
root/store/part refusal stubs, and terminal `wfe`.

## Artifacts

| Artifact | Digest |
| --- | --- |
| `out/RESET-package-20261127-r3/vendor_boot.img` SHA-256 | `1c9e7ec9c5d898e6550b17e6c166600378423e58516139ffda1e69f19fd6928f` |
| `out/RESET-build-20261127-r3/kernel.macho` SHA-256 | `b52a0f5edb2660a995adefb8fbc8635870b90eb44c38de80c222bbca937549c8` |
| `out/RESET-package-20261127-r3/readback-fat.img` SHA-256 | `4ecb070dd1a8514b62cc49655d4ae312703d03244d359d1adc000b36df780e55` |
| rebound CHMH SHA-384 | `880b413bee1baf6f12c58093640dcc783fbcfcbeda8ec353c8d5c92cfcf608fe49772b72b572439e6c6e2c199e53731d` |
| ADT SHA-256 | `a68c11208141daf836dfb739a66f7cff1ee5964fd1e21aef03c8bf54937dd16e` |

Outer 100663296 B; FAT free 11041792 B; only kernel, ADT and config differ
from template `6695da9842f4da4d26c1f028adc48f3ffb8f6f369420653492028a74bf362fa5`.
CHMH is experimental binding, not authentication. UniXNU upstream HEAD
before and after the build: `e7bddb9a7eecdcf81f36da9fa38bd9d4d3f155c2`; local
base remains `693f5d9cae8a408dd18b39f3f9fdc4228c934241`.

## Reproduction / verifier handoff

From this worktree in WSL Ubuntu-22.04 as root:

```sh
PY=/home/wh1stl3/.local/bin/python3.11
BASE=/mnt/d/Code/PortingiOS/UniXNU
CPO=/root/nuwa-pmap-ret-native-20261111/nuwa/ios-16.7.16-20H392/nuwa_pmap_ret/tree/build/xnu/ios-obj/DEVELOPMENT_ARM64_BCM2837/iokit/DEVELOPMENT/IOPMGR.cpo.json
U=../worktree-ufs-owner-api-20261126
taskset -c 0 "$PY" -B scripts/build-nuwa-display-native.py --base "$BASE" --cpo "$CPO" \
  --linker-dir /opt/unixnu-linux/CommandLineTools/usr/bin --r35-dir out/nuwa-r35-20261119 \
  --r35l-dir out/nuwa-r35l-regs-full-20261121 --cpu-only --no-software-vsync --candidate \
  --mg-reset --hid-standin --crashcap --pixsig --data-persist-diag \
  --data-candidate-gpt out/gpt-input.bin --disposable-data --sb0-profile RESET \
  --sb0-payload "$U/out/nuwa-disposable-data-init/commit-sb0.bin" --out out/RESET-build-verifier
taskset -c 0 "$PY" -B scripts/package-nuwa-crashcap.py --base "$BASE" \
  --kernel out/RESET-build-verifier/kernel.macho --sb0-profile RESET \
  --sb0-template "$U/out/nuwa-disposable-data-package-r2/vendor_boot.img" \
  --out out/RESET-package-verifier
"$PY" -B tests/test-nuwa-sb0-reset.py out/RESET-build-verifier out/RESET-audit-verifier
"$PY" -B tests/test-nuwa-sb0-r2.py out/R2-build-r8 out/RESET-regress-r2-verifier
"$PY" -B tests/test-nuwa-sb0-candidate.py R out/R-build-r4 out/RESET-regress-r-verifier
"$PY" -B tests/test-nuwa-sb0-candidate.py W out/W-build-r8 out/RESET-regress-w-verifier
"$PY" -B tests/test-nuwa-sb0-candidate.py WX out/WX-build out/RESET-regress-wx-verifier
fsck.fat -vn out/RESET-package-verifier/readback-fat.img
```

Mock evidence does not establish physical command ownership, firmware producer
exclusion, FUA persistence, display visibility or watchdog behavior. The actual
Data window and device were not read or written in this work item.
