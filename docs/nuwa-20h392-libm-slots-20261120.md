# 20H392 Libm indirect slots: bounded offline evidence

Status: **self-checked**, not closed. No image, baseline, authentication,
scanner or device changes.

Reproduce (WSL; pinned input setup reused from `audit-nuwa-20h392-libm.py`):

```sh
/home/wh1stl3/.local/bin/python3.11 -B /mnt/d/Code/PortingiOS/nuwa/out/display-20h392-libm/scripts/audit-nuwa-libm-slots-host.py
```

The parent-backed slots are `0xfffffff007a3d488` and
`0xfffffff007a3d490`, file offsets `0x2bed488` and `0x2bed490`.
Both are in Libm `__DATA/__data`, offset `0xc8` and `0xd0` from its
segment start `0xfffffff007a3d3c0`, and in parent
`__PRELINK_DATA/__data`. Both segment commands specify initprot=maxprot=3
(read/write). Embedded module file offsets are not the parent-backed offsets.
This is a load-command property, not evidence of actual page-table protection
or a later transition to read-only.

The script asserts the five instruction words for each load/null-test/branch,
the two donor slot values and their unique packed relocation entries. The
initial target at each of `0xfffffff005b8b000` and `0xfffffff005b8b008`
is `mov w0,#0; ret`. These are donor image initial values, not a complete
runtime target set; null is also explicitly handled by the entry sequences.

For the pinned native tooling, `native_prelink.py:197-228` constructs a
binding for each selected owned relocation site; a target within a selected
component becomes `target + slide`. `emit_prelink.py:181-204` copies selected
component bytes and retains the parent segment's initial protection;
`emit_prelink.py:209-210` writes binding values, and lines 263-268 generate
the new packed offset table. These are source-level conditional steps, not a
claim that strict emit reached them, or that the OS has completed relocation
or protection. The current strict emit refusal precedes emission.

**First missing evidence:** no exhaustive writer/alias and lifecycle proof for
the writable slots after loader relocation and before either indirect call.
In particular neither the existence nor timing of a runtime read-only
transition is established, and no complete runtime target set follows from
the initial bytes. The copy and binding writes above are the statically
identified host-side writes, conditional on successful emission; no complete
inventory of kernel/driver runtime writers is claimed. Therefore neither edge
is proven unable to reach the candidate pool; do not add an exclusion.
