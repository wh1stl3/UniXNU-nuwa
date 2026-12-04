# nuwa Data metadata and claim investigation — 2026-11-26

Status: self-checked; no device writes, bank reads, mount changes or reboot.
The fixed device was the sole enumerated nuwa in adb recovery; product nuwa,
hardware qcom and uid 0 were checked. Serial is intentionally not recorded.
The binary reads used the native Linux ADB shell_v2 transport and GPT validator
from `d947c719ee3ee7266664baaf666df26584e4e297`, including its binary/status
probe, fixed-serial check, and identity recheck.

## Live geometry and metadata

LU0 has 61,850,624 4096-byte blocks. Both GPT headers and entry arrays passed
their CRC and location checks, arrays matched and partitions did not overlap.
The userdata entry is number 32, `[3110976,61850619)`; its by-name node resolved
to `/dev/block/sda32`, major:minor `259:16`, with matching sysfs start and size.
SHA-256: primary header `5da0934e38031178980c684e86c495f7f838f675e03963461ea169284726a16c`;
backup header `3cc5d9b00bf0236d8683d9d68fa7a2ddcbc25fb2415a9fed6d4d316450fc698d`;
each entry array `6e97160f0943bbaaba43b8980e93caa779d1b2f5552d2184d7a422697406de69`.

Only the authorized LU0 metadata interval `[57393401,57394171)` was read:
3,153,920 bytes, all zero, SHA-256
`6bdcd73dcf47f64038afbce5c14c7fb2817da9e2074a2597acb8852898e6c3d2`.
Both anchors, both map pairs and ring were zero. Under disposable
`9dee6fe46fdb122a38051681dabbb66e1d78a0e7`,
`DualBankLogOverlay.h:240–261`, an empty SB0 is rejected: this is not an
initialized or resumable anchor. No data bank was read; zero metadata does not
establish ownership, a blank full window, restoration capability or durability.

## Claim and producer observations

Recovery Linux reports `5.15.215-KylinKernel-260925-Release`. A read-only
snapshot found no `sda` or `sda32` holders or slaves; sda31 had dm-0 through
dm-7 holders. A separate process snapshot counted 324 processes with accessible
fd directories and mountinfo, and 323 readable mount namespace links; these
counts are transient. Earlier enumeration of readable namespace links showed
one mount namespace. No matching `8:0` or `259:16` mountinfo entry was emitted
in the 324-process scan. A separate fd scan used `stat -L` on accessible
`/proc/[pid]/fd/*` entries, selecting block-device rdev `8:0` and `259:16`;
it emitted no target matches. `lsof` for the two nodes also emitted none.
Processes and descriptors can appear, disappear or change between checks;
the scans do not prove continuous exclusion or kernel/firmware producer absence.

Toybox 0.8.4 and BusyBox 1.34.1 `dd` help list no exclusive block open flag.
No existing tool was demonstrated to claim the partition and retain a single
read/write fd through both verification phases. Linux upstream v5.15
`block/bdev.c`, `bd_may_claim`, `bd_prepare_to_claim` and
`blkdev_get_by_dev`, shows exclusive holder arbitration only when
`FMODE_EXCL` is requested: ordinary raw opens, including whole-device aliases,
are not excluded by this claim. This upstream reference is not proof of the
running vendor kernel's exact implementation or actual claim availability.
Neither an empty holders snapshot nor advisory flock is an exclusive claim.

## Remaining gate

The observed state does not establish an atomic end-to-end exclusive
transaction. A prospective implementation needs a reviewed and independently
tested one-process helper which acquires the real partition claim, retains
the same fd, verifies device identity/geometry and live GPT and rechecks the
authorized metadata preimage, then, only with separate write authorization,
performs bounded prepare, full readback, SB0 commit last and full readback.
It must fail closed on errors, short transfers, changed identity, lost
exclusion or uncertain completion. Actual ordinary raw openers and whole-disk
aliases need separate enforced producer exclusion for the entire transaction,
not merely a preflight process scan; kernel/firmware producer and transport
assumptions also remain open. Readback does not establish power-loss durability.

Existing local artifacts `worktree-ufs-owner-api-20261126/out/nuwa-disposable-data-init/`
have prepare SHA-256 equal to the all-zero digest above and commit-SB0
SHA-256 `b227e878961df9b0d30ccdd73663206e396d3d2a0466141377439d11f74a86f5`.
Their presence is not authorization. Userdata writing remains blocked on
applicable authorization, disposition of unrecoverable prior contents or a
verified full-window preimage, final review and independent verifier rerun.
