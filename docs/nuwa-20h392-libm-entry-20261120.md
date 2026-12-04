# 20H392 display Libm entry gate

Status: **self-checked; replacement not qualified**. This is a bounded
offline inventory, not a proof of every runtime edge.

## Inputs and method

Device revision `bb6ff5f488e587e49194a115bb5b728ca1c0daee`; actual linked
display native `out/nuwa-display-ignore-loh-02/HOST-ONLY-display-native.unstripped`
SHA256 `c690783526424828e23aae3e279f0db0b0141bb60af21a98233c13162b9a7c1c`;
20H392 decompressed donor SHA256
`2ec297bac95bcba01046fd0148e97e7e5885c05a6c18827f39f534ba375c1221`.
Native is only a host link artifact, not a prelinked or running image.

Run in WSL:

```
cd /mnt/d/Code/PortingiOS/nuwa/out/display-20h392-libm-entry
/home/wh1stl3/.local/bin/python3.11 -B scripts/audit-nuwa-libm-entry-host.py
```

Reuses pinned XnuPrelink `native_prelink.py` Mach-O, metadata, symbols and
backing parsers, and `emit_prelink.py` PC-relative decoder; verifies their
hashes and both binary hashes. It does not call `emit` or `plan`. It traverses
the board roots plus IOMobileGraphicsFamily using donor dependencies, finds 38
metadata entries and 30 executable components, and inspects their packed
pointer relocation sites and `__TEXT_EXEC` words (excluding Libm as source).
Native `__TEXT_EXEC` is separately scanned for decoded targets in original
and slide `-0x1000000` Libm extents. These are pattern scans, not a complete
data-flow or runtime reachability analysis; native data pointers, computed
addresses, indirect aliases and non-selected donor components are not covered.

## Confirmed edges, original donor VAs

Metadata: IOMobileGraphicsFamily `343.0.0` declares IOAVFamily `1.0.0`;
IOAVFamily `1.0.0` declares `com.apple.kec.Libm` version `1.0`; Libm version
`1` declares libkern. The planner selects by these bundle identifiers
(`native_prelink.py:146-159`); the Libm `_PrelinkKmodInfo` is
`0xfffffff007a3d3c0`. Thus identity/dependency metadata matters to this
loader path; same function names alone do not establish replaceability.

| IOAV packed pointer site | donor target in Libm | IOAV stub | IOAV BL sites |
|---|---|---|---|
| `0xfffffff006dd3890` | `0xfffffff005b8e1c0` | `0xfffffff005bee190` | `0xfffffff005bc42d4`, `0xfffffff005bc430c`, `0xfffffff005bc4354` |
| `0xfffffff006dd38a0` | `0xfffffff005b8b068` | `0xfffffff005bee1a8` | `0xfffffff005bc4328`, `0xfffffff005bc4370` |

Both stubs are `ADRP x16; LDR x16,[x16,#offset]; BR x16`; BL sets the
return address before the tail branch. The latter Libm entry starts
`frinta d0,d0; ret` (decoded with LLVM 14); the former starts with a frame
prologue and moves `d0`/`d1` bit patterns to `x0`/`x1`, but its complete
numeric contract has not been established. Neither the parent nor embedded
Libm export-table parser exposes a name for either address. Do **not** infer
the former's name or claim a complete symbol-name inventory.

Within the stated scans there are exactly these two selected non-Libm packed
pointer entries into Libm and no decoded direct PC-relative targets into its
segments; native scan likewise printed none. A decoder-page candidate is not
automatically a reference to the final address. This result does not exclude
unscanned references or establish that the listed calls execute.

## Remaining gate

Unknown: complete symbols/ABI and numerical/FP-environment semantics, all
incoming native data/computed edges, all runtime identity or kmod lookups,
object/initialization state and whether any alias rewrites the pointers.
Prior independent research `9484ca2` documents writable Libm indirect slots
`0xfffffff007a3d488` and `0xfffffff007a3d490` and lacks writer/lifecycle
closure; those are internal Libm slots, distinct from the IOAV sites above.
No assertion is made that a replacement can preserve or bypass that state.
No same-name substitute, roots, scanner, authentication, strict emit or
device operation was changed or run. Independent verifier has not rerun this
inventory.
