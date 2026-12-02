#!/usr/bin/env python3
"""Exercise the actual p_comm linked-instruction provenance check."""
from pathlib import Path
import runpy

ROOT = Path(__file__).resolve().parents[1]
check = runpy.run_path(str(ROOT / "scripts/derive-nuwa-waitchain-abi.py"))["proc_comm_anchor"]


def disasm(*instructions):
    return "\n".join(f"{4 * i:016x}: 00 00 00 00  {insn}" for i, insn in enumerate(instructions))


prefix = (
    "stp x20, x19, [sp, #-32]!",
    "stp x29, x30, [sp, #16]",
    "add x29, sp, #16",
    "mov x19, x1",
    "mov x20, x0",
)
old = disasm(*prefix, "adrp x1, 0x1000", "add x1, x1, #266", "add x0, x0, #1464")
new = disasm(*prefix, "ldr w8, [x1, #8]", "cbnz w8, 0x100",
             "adrp x1, 0x1000", "add x1, x1, #3338", "add x0, x20, #1464")
line, save = check(old, 1464)
assert "add x0, x0, #1464" in line and save is None
line, save = check(new, 1464)
assert "add x0, x20, #1464" in line and "mov x20, x0" in save

bad = (
    disasm(*prefix[:-1], "add x0, x20, #1464"),                    # no save
    disasm(*prefix[:-1], "mov x20, x1", "add x0, x20, #1464"),   # wrong source
    disasm(*prefix, "mov x20, x1", "add x0, x20, #1464"),         # clobber
    disasm(*prefix, "mov w20, #0", "add x0, x20, #1464"),         # partial clobber
    disasm(*prefix, "add x0, x20, #1465"),                        # wrong offset
    disasm(*prefix, "add x1, x20, #1464"),                        # wrong destination
    disasm(*prefix, "add x0, x21, #1464"),                        # wrong base
    disasm(*prefix[:-1], "mov x0, x1", "mov x20, x0", "add x0, x20, #1464"),
    disasm(*prefix, "bl 0x200 <_unrelated>", "add x0, x20, #1464"),
    disasm(*prefix, "ldr x8, [x20, #8]!", "add x0, x20, #1464"),
    disasm(*prefix[:-1], "cbnz x1, 0x100", "mov x20, x0", "add x0, x20, #1464"),
)
for body in bad:
    try:
        check(body, 1464)
    except ValueError:
        continue
    raise AssertionError(f"accepted invalid proc.p_comm evidence:\n{body}")
try:
    check(new, 1465)
except ValueError:
    pass
else:
    raise AssertionError("accepted an instruction with a different probed offset")
print("proc.p_comm anchor: 2 linked forms and 12 provenance/offset negatives self-checked")
