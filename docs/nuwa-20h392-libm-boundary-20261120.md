# 20H392 Libm candidate boundary: bounded offline follow-up

Status **self-checked**; boundary **not established**, research only. Input,
hash and pinned parser/emitter are those in `nuwa-20h392-libm-closure-20261120.md`.
No scanner, authentication, baseline, image or device changes.

## Metadata and coordinate check

Run:

```sh
/home/wh1stl3/.local/bin/python3.11 -B /mnt/d/Code/PortingiOS/nuwa/out/display-20h392-libm/scripts/audit-nuwa-libm-boundary-host.py
```

The parent and embedded Libm load command inventories contain no
`LC_DATA_IN_CODE` (`0x29`). Both identify the candidate as part of their
executable `__text` section; neither section gives a data/code partition.
The parent has `LC_FUNCTION_STARTS` (`0x26`, file offset `0x930668`,
size `0x7240`); Libm has no such command. Function-start metadata is not
data-in-code coverage and was not decoded here. No other equivalent
data-range metadata has been established; absence of this command is not
proof that the bytes are instructions or data.

The embedded Libm header is at donor file offset `0xae9800`. The parent
`__PLK_TEXT_EXEC` maps file offset `0x1140000` to its segment VA; applying
`fileoff + (VA - segment VA)` gives candidate donor file range
`[0x1740054,0x174051c)`. Libm's `__TEXT_EXEC/__text` VA begins
`0xfffffff005b8b000`, with module command fileoff `0xc55800`; the parent
mapping gives its actual bytes at `0x173f000`, not `0xc55800`. The module
VA delta `0x1054` therefore maps to donor file offset `0x1740054`; range
length `0x4c8`, and pinned candidate SHA256, are independently checked by
the prerequisite script. Treat module load-command file offsets as distinct
from parent-backed file offsets in this prelinked image.

## Bounded address and indirect-edge investigation

Across the 30 selected executable modules' `__TEXT_EXEC` segments, the script
enumerates aligned raw ADRP encodings targeting the candidate's 4 KiB page
`0xfffffff005b8c000`: **zero**, excluding candidate bytes themselves. This
is a raw encoding inventory, not general register-dataflow analysis; in
particular ADRP to a different page followed by arithmetic, other address
constructions, nonselected code and runtime-generated addresses are outside
scope. Earlier direct PC-relative and packed-relocation results are in
`nuwa-20h392-libm-host-20261120.md`.

The Libm aligned `BR`/`BLR` encoding inventory outside the candidate finds
two `BR x2` sites. Reproduce the bounded decoding:

```sh
aarch64-linux-gnu-objdump -D -b binary -m aarch64 \
  --adjust-vma=0xfffffff00444c000 \
  --start-address=0xfffffff005b8e97c --stop-address=0xfffffff005b8e9e4 \
  /mnt/d/Code/PortingiOS/UniXNU/out/ipsw/20H392/kernelcache.decompressed
```

At `0xfffffff005b8e98c` and `0xfffffff005b8e9d8`, x2 respectively
comes from slots `0xfffffff007a3d488` and `0xfffffff007a3d490`; null skips
the branch. Their donor initial values are `0xfffffff005b8b000` and
`0xfffffff005b8b008`, both outside the candidate, and both slots appear in
the packed relocation table. The slot writers and runtime values are not
resolved, so neither indirect edge is proven unable to enter the candidate.
Indirect branches in other selected or nonselected modules, non-relocation
pointers, and branch encodings outside the explicit BR/BLR mask are not
closed. Raw instruction decoding can include inline data; no claim of complete
executable reachability follows.

**Decision:** stop in research. No exclusion is justified until those
unresolved incoming control-flow paths and a defensible data boundary are
established. Actual final ABI, link and runtime remain unverified.
