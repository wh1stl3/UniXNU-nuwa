# nuwa 20H392 display Libm: offline evidence

Status: **self-checked**, static metadata and bytes only. No device, link, or
runtime test. Worktree is based on `3b37b661f47da5fdac996cb7175a28cc75571896`.

## Reproduction and inputs

Run in WSL:

```sh
/home/wh1stl3/.local/bin/python3.11 -B \
  /mnt/d/Code/PortingiOS/nuwa/out/display-20h392-libm/scripts/audit-nuwa-20h392-libm.py
```

The script reads device `board.toml` and donor
`/mnt/d/Code/PortingiOS/UniXNU/out/ipsw/20H392/kernelcache.decompressed`,
SHA256 `2ec297bac95bcba01046fd0148e97e7e5885c05a6c18827f39f534ba375c1221`.
It pins byte hashes of the two imported XnuPrelink tools. Base checkout is
`693f5d9cae8a408dd18b39f3f9fdc4228c934241`, XnuPrelink HEAD
`f1d80d37528a33e24643583787123c652b70a268`; other XnuPrelink patch files are
already dirty and are not used or modified by this analysis.

## Metadata closure

Donor `OSBundleLibraries` contains the direct edges:

- `com.apple.iokit.IOMobileGraphicsFamily` 343.0.0, load
  `0xfffffff004f60400` → `com.apple.iokit.IOAVFamily` 1.0.0.
- `com.apple.iokit.IOAVFamily` 1.0.0, load `0xfffffff004f3c640` →
  `com.apple.kec.Libm` 1.0.
- `com.apple.kec.Libm` version 1, load `0xfffffff004f35800` → KPI libkern.

Recursive metadata traversal from the 28 board roots visits 35 identifiers;
adding IOMobileGraphicsFamily visits 38. The exact added set is the above
three, with no unresolved metadata identifiers in either traversal. This is
metadata closure, not proof that symbols, versions or the actual linker close.

## Candidate inline pool, not an approved exclusion

Libm `__TEXT_EXEC` starts `0xfffffff005b8b000`, size 14820. The candidate is
`[0xfffffff005b8c054, 0xfffffff005b8c51c)`, 1224 bytes; prefix
`0000807f0000004100008040db0f493f`, complete SHA256
`12d22dca8e3a79e476ab128f73e28f630bf902d5189ed1d5317589930c0c8622`,
one occurrence in that segment. Previous instruction is RET `c0035fd6`;
following bytes `00000000fd7bbfa9fd030091` are padding and next prologue.
Independent instruction anchors include `0xfffffff005b8be68` ADR into
`0xfffffff005b8c0c4`, followed by indexed ADD and LDP, and
`0xfffffff005b8bf5c` literal load at `0xfffffff005b8c4c4`; the script
prints the other decoded in-Libm PC-relative references. Bounds were
suggested by the existing `scripts/qualify-libm-literal-pool.py` layout;
the bytes, boundary and references are recomputed from this donor.

This establishes a fingerprint and supporting anchors, not a safe change
to instruction classification. In particular this script scans only
in-Libm PC-relative references, not all selected-module direct branches or
relocation/indirect targets. Full negative controls and actual prelink
inventory are not run. Existing qualification script is tied to another
profile and fixed local inputs; it is not evidence of a successful run here.

## Relink gate

No relink attempted: the device-side strictly pinned pool integration and
full branch/pointer and mutation/refusal controls are absent; the display
builder and its donor ABI bindings are also incomplete. First establish those
controls without weakening unknown-instruction rejection, then supply the
complete device display archive and isolated native kernel inputs, and run an
isolated prelink with exact input/tool pins. No authentication logic changed.
