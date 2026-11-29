#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Derive wait-chain field offsets from the recorded XNU compile configuration.

The probe is never linked.  The output must also be corroborated against the
linked input kernel; offsets from the Apple donor are deliberately not used.
"""
import argparse
import hashlib
import json
from pathlib import Path
import re
import shlex
import struct
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
DONOR_SHA256 = "2ec297bac95bcba01046fd0148e97e7e5885c05a6c18827f39f534ba375c1221"
FIELDS = (
    "ipc_port.ip_receiver", "ipc_space.is_task", "task.bsd_info_ro",
    "task.threads", "thread.state", "thread.wait_event", "thread.ith_object",
    "thread.c_switch", "proc.p_pid", "proc.p_comm", "thread.thread_id",
    "thread.task_threads",
)
MACH_FIELDS = FIELDS[:8] + FIELDS[10:]
PROC_FIELDS = FIELDS[8:10]
PROBES = (
    "ip_receiver", "is_task", "bsd_info_ro", "threads", "state",
    "wait_event", "ith_object", "c_switch", "p_pid", "p_comm",
    "thread_id", "task_threads",
)
# Final linked instructions are checked as well as the separate probe object.
# Register constraints make accidental matches against unrelated struct loads
# in a large function less likely; a changed compiler must be reviewed anew.
ANCHORS = {
    "ipc_port.ip_receiver": ("_ipc_port_get_receiver_task_locked", r"ldr\s+x8,\s*\[x19,\s*#{n}\]"),
    "ipc_space.is_task": ("_ipc_port_get_receiver_task_locked", r"ldr\s+x19,\s*\[x8,\s*#{n}\]"),
    "task.bsd_info_ro": ("_task_pid", r"ldr\s+x20,\s*\[x0,\s*#{n}\]"),
    "task.threads": ("_task_findtid", r"ldr\s+x20,\s*\[x8,\s*#{n}\]!"),
    "thread.state": ("_thread_invoke", r"ldr\s+w8,\s*\[x19,\s*#{n}\]"),
    "thread.wait_event": ("_waitq_assert_wait64_locked", r"str\s+x25,\s*\[x21,\s*#{n}\]"),
    "thread.ith_object": ("_mach_msg_trap_receive", r"str\s+x8,\s*\[x21,\s*#{n}\]"),
    "thread.c_switch": ("_thread_invoke", r"str\s+w8,\s*\[x20,\s*#{n}\]"),
    "proc.p_pid": ("_nuwa_sb_cb", r"ldr\s+w8,\s*\[x20,\s*#{n}\]"),
    "proc.p_comm": ("_nuwa_sb_cb", None),  # Checked by proc_comm_anchor below.
    "thread.thread_id": ("_thread_tid", r"ldr\s+x0,\s*\[x0,\s*#{n}\]"),
    "thread.task_threads": ("_task_findtid", r"ldr\s+x20,\s*\[x20,\s*#{n}\]"),
}
LINKS = (
    ("_mach_msg_trap", "_mach_msg_overwrite_trap"),
    ("_mach_msg_overwrite_trap", "_mach_msg_trap_send"),
    ("_mach_msg_overwrite_trap", "_mach_msg_trap_receive"),
    ("_mach_msg2_trap", "_mach_msg_trap_send"),
    ("_mach_msg2_trap", "_mach_msg_trap_receive"),
    ("_mach_msg_trap_send", "_ipc_kmsg_send"),
    ("_mach_msg_trap_receive", "_ipc_mqueue_receive"),
    ("_mach_msg_trap_receive", "_mach_msg_receive_results_kevent"),
    ("_ipc_mqueue_receive_continue", "_mach_msg_receive_continue"),
    ("_mach_msg_receive_continue", "_mach_msg_receive_results_kevent"),
    ("_mach_msg_receive_continue", "_thread_syscall_return"),
)
SYMBOLS = sorted({a for a, _ in ANCHORS.values()} |
                 {a for pair in LINKS for a in pair} |
                 {"_ipc_mqueue_receive_on_thread_and_unlock", "_proc_best_name",
                  "_task_set_uniqueid"})


def sha256(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def recipe(path):
    record = json.loads(path.read_text().rstrip().rstrip(","))
    args = list(record["arguments"])
    if args.count(record["file"]) != 1 or args.count("-o") != 1:
        raise ValueError(f"{path}: expected one input and one output")
    return record, args


def verify_staged_task(mapped, manifest_path, item, pins):
    """Bind the final setter provider to the pinned, patched task recipe."""
    subdir, source_pin, object_pin, recipe_pin = pins
    if subdir != "kern" or (item["source_sha256"], item["object_sha256"],
                            item["recipe_sha256"]) != (source_pin, object_pin, recipe_pin):
        raise ValueError("task setter: manifest does not match the pinned task inputs")
    source, obj, rec = (Path(item[k]) for k in ("source", "object", "recipe"))
    if (sha256(source), sha256(obj), sha256(rec)) != (source_pin, object_pin, recipe_pin):
        raise ValueError("task setter: source/object/recipe hash mismatch")
    record, command = recipe(rec)
    if (Path(record["file"]).resolve() != source.resolve() or
            (Path(record["directory"]) / record["output"]).resolve() != obj.resolve()):
        raise ValueError("task setter: recipe does not describe the pinned inputs")
    staged_source = manifest_path.resolve().parent / "waitchain-source/osfmk/kern/task.c"
    compiled = Path(item["compiled"])
    if sha256(staged_source) != item["staged_sha256"] or sha256(compiled) != item["compiled_sha256"]:
        raise ValueError("task setter: staged source/object hash mismatch")
    atomic = (b"__atomic_store_n(&task->task_uniqueid,\n"
              b"\t    OSIncrementAtomic64(&next_taskuniqueid), __ATOMIC_RELAXED);")
    text = staged_source.read_bytes()
    if text.count(atomic) != 1 or b"task->task_uniqueid = OSIncrementAtomic64" in text:
        raise ValueError("task setter: staged source lacks the required atomic store")
    command[command.index(record["file"])] = str(staged_source)
    command[command.index("-o") + 1] = str(compiled)
    command.extend(("-DNUWA_WAITCHAIN=1", "-I", str(ROOT / "package/nuwa-waitchain")))
    if item["argv"] != command:
        raise ValueError("task setter: staged compile command differs from the pinned recipe")
    if Path(mapped["_task_set_uniqueid"]["provider"]).resolve() != compiled.resolve():
        raise ValueError("task setter: link-map provider is not the staged task object")


def parse_args():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--base", required=True, type=Path)
    parser.add_argument("--kernelcache", required=True, type=Path)
    parser.add_argument("--native", required=True, type=Path)
    parser.add_argument("--kernel", required=True, type=Path)
    parser.add_argument("--link-map", required=True, type=Path)
    parser.add_argument("--recipe", required=True, type=Path, action="append")
    parser.add_argument("--proc-recipe", required=True, type=Path)
    parser.add_argument("--staged-inputs", type=Path,
                        help="waitchain-inputs.json for a newly instrumented final kernel")
    parser.add_argument("--work-dir", required=True, type=Path)
    parser.add_argument("--out", default=ROOT / "package", type=Path)
    parser.add_argument("--probe-only", action="store_true",
                        help="compile and print offsets without publishing bindings")
    return parser.parse_args()


def tool(*argv):
    return subprocess.check_output([str(a) for a in argv], text=True)


def map_symbols(path):
    objects, found = {}, {}
    for line in path.read_text(encoding="utf-8", errors="surrogateescape").splitlines():
        obj = re.match(r"^\[\s*(\d+)\]\s+(.+)$", line)
        if obj:
            objects[int(obj.group(1))] = obj.group(2)
            continue
        sym = re.match(r"^(0x[0-9A-Fa-f]+)\s+(0x[0-9A-Fa-f]+)\s+\[\s*(\d+)\]\s+(\S+)$", line)
        if sym and sym.group(4) in SYMBOLS:
            name = sym.group(4)
            if name in found:
                raise ValueError(f"multiple map entries for {name}")
            found[name] = {"address": int(sym.group(1), 16), "size": int(sym.group(2), 16),
                           "provider": objects[int(sym.group(3))]}
    missing = set(SYMBOLS) - found.keys()
    if missing:
        raise ValueError(f"map missing symbol {sorted(missing)[0]}")
    return found


def nm_symbols(path):
    result = {}
    for line in tool("llvm-nm", "-P", path).splitlines():
        parts = line.split()
        if len(parts) >= 3 and parts[0] in SYMBOLS:
            if parts[0] in result:
                raise ValueError(f"{path}: duplicate symbol {parts[0]}")
            result[parts[0]] = (parts[1], int(parts[2], 16))
    return result


def linked_bodies(path):
    text = tool("llvm-objdump", "-d", "--disassemble-symbols=" + ",".join(SYMBOLS), path)
    chunks = re.split(r"(?m)^([0-9a-f]+) <([^>]+)>:\n", text)
    bodies = {chunks[i + 1]: chunks[i + 2] for i in range(1, len(chunks), 3)}
    missing = set(SYMBOLS) - bodies.keys()
    if missing:
        raise ValueError(f"linked disassembly missing {sorted(missing)[0]}")
    return bodies


def matching_line(body, pattern, label):
    for line in body.splitlines():
        if re.search(pattern, line):
            return line.strip()
    raise ValueError(f"{label}: linked instruction not found")


def proc_comm_anchor(body, offset):
    """Check the first process-name address against the callback's input x0."""
    incoming_x0, saved_x20, save_line = True, False, None
    for line in body.splitlines():
        insn = re.match(r"^\s*[0-9a-f]+:\s+(?:[0-9a-f]{2}\s+){4}"
                        r"([a-z0-9.]+)\s*(.*?)\s*$", line)
        if not insn:
            continue
        op, operands = insn.groups()
        address = re.fullmatch(rf"x0,\s*(x0|x20),\s*#{offset}", operands) if op == "add" else None
        if address:
            base = address.group(1)
            if base == "x0" and incoming_x0:
                return line.strip(), None
            if base == "x20" and saved_x20:
                return line.strip(), save_line

        # Both compiler forms address the same input proc: the old callback
        # used x0 directly; the snapshot callback first saves x0 in x20.
        # Stop at unknown instructions or transfers, and invalidate either
        # register on writes, rather than accepting an unrelated immediate.
        if op == "stp" and re.search(r"\[sp(?:,\s*#-?\d+)?\]!?$", operands):
            continue
        if op in ("cbz", "cbnz", "tbz", "tbnz") and saved_x20:
            continue
        if op not in ("mov", "add", "ldr", "ldrb", "adrp") or (
                op in ("ldr", "ldrb") and ("!" in operands or "]," in operands)):
            break
        if op == "mov" and re.fullmatch(r"x20,\s*x0", operands) and incoming_x0:
            saved_x20, save_line = True, line.strip()
            continue
        dest = operands.split(",", 1)[0].strip()
        if dest in ("x0", "w0"):
            incoming_x0 = False
        if dest in ("x20", "w20"):
            saved_x20, save_line = False, None
    raise ValueError("proc.p_comm: linked process-pointer instruction not found")


def main():
    args = parse_args()
    sys.path.insert(0, str(args.base / "kits/XnuPrelink"))
    from native_prelink import exports, macho

    if sha256(args.kernelcache) != DONOR_SHA256:
        raise ValueError("expected the pinned 20H392 donor kernelcache")
    records = {p.name: (p, *recipe(p)) for p in args.recipe}
    expected = {"mach_msg.o.json", "ipc_kmsg.o.json", "ipc_mqueue.o.json"}
    if set(records) != expected or len(args.recipe) != len(expected):
        raise ValueError("supply each of the three IPC object recipes exactly once")
    source = ROOT / "package/NuwaWaitchainAbiProbe.c"
    args.work_dir.mkdir(parents=True, exist_ok=True)
    offsets = {}
    probes = ((records["mach_msg.o.json"][1:], MACH_FIELDS, "mach", False),
              (recipe(args.proc_recipe), PROC_FIELDS, "proc", True))
    probe_objects, compile_commands = {}, {}
    for (record, command), fields, label, proc in probes:
        obj = (args.work_dir / f"NuwaWaitchainAbiProbe-{label}.o").resolve()
        command[command.index(record["file"])] = str(source)
        command[command.index("-o") + 1] = str(obj)
        command.append(f"-DNUWA_WAITCHAIN_PROC_PROBE={int(proc)}")
        done = subprocess.run(command, cwd=record["directory"], text=True,
                              stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        (args.work_dir / f"compile-{label}.log").write_text(done.stdout)
        if done.returncode:
            first = next((line for line in done.stdout.splitlines() if " error: " in line),
                         f"compiler exited {done.returncode}")
            raise ValueError(f"{label} probe: {first}")
        blob = obj.read_bytes()
        image = macho(blob)
        sections = [sec for seg in image["segments"] for sec in seg["sections"]
                    if sec["name"] == "__waitabi"]
        if len(sections) != 1 or sections[0]["size"] != len(fields) * 16:
            raise ValueError(f"{label} probe object has an unexpected __waitabi section")
        values = struct.unpack_from(f"<{len(fields) * 2}Q", blob, sections[0]["fileoff"])
        offsets.update({field: {"offset": values[i * 2], "width": values[i * 2 + 1]}
                        for i, field in enumerate(fields)})
        probe_objects[label] = obj
        compile_commands[label] = {"directory": record["directory"], "argv": command}
    print(json.dumps(offsets, indent=2))
    if args.probe_only:
        return

    mapped, native_nm, final_nm = map_symbols(args.link_map), nm_symbols(args.native), nm_symbols(args.kernel)
    native_bytes = args.native.read_bytes()
    native_exports = {name for names in exports(native_bytes, macho(native_bytes)).values() for name in names}
    for name in SYMBOLS:
        address = mapped[name]["address"]
        if name not in native_nm or name not in final_nm:
            raise ValueError(f"{name}: absent from native or final symbol table")
        if native_nm[name][1] != address or final_nm[name][1] != address:
            raise ValueError(f"{name}: native, map, and linked addresses disagree")
        mapped[name]["address"] = hex(address)
        mapped[name]["visibility"] = "external" if name in native_exports else "local"
        mapped[name]["final_nm_type"] = final_nm[name][0]
    staged = json.loads(args.staged_inputs.read_text()) if args.staged_inputs else None
    if staged is not None:
        from runpy import run_path
        pins = run_path(str(ROOT / "scripts/build-nuwa-display-native.py"))["WAITCHAIN_INPUTS"]["task"]
        verify_staged_task(mapped, args.staged_inputs, staged["task"], pins)
    for name, rec_name in (("_mach_msg2_trap", "mach_msg.o.json"),
                           ("_ipc_kmsg_send", "ipc_kmsg.o.json"),
                           ("_ipc_mqueue_receive_continue", "ipc_mqueue.o.json")):
        record = records[rec_name][1]
        original = Path(record["directory"]) / record["output"]
        provider = original
        if staged is not None:
            item = staged[rec_name.removesuffix(".o.json")]
            provider = Path(item["compiled"])
            if (Path(item["object"]).resolve() != original.resolve() or
                    item["recipe_sha256"] != sha256(records[rec_name][0]) or
                    sha256(provider) != item["compiled_sha256"]):
                raise ValueError(f"{name}: staged input manifest does not match its object/recipe")
            staged_source = args.staged_inputs.parent / "waitchain-source/osfmk/ipc" / (rec_name.removesuffix(".o.json") + ".c")
            if sha256(staged_source) != item["staged_sha256"]:
                raise ValueError(f"{name}: staged source does not match its manifest")
        if Path(mapped[name]["provider"]).resolve() != provider.resolve():
            raise ValueError(f"{name}: link-map provider is not the supplied recipe object")

    bodies = linked_bodies(args.kernel)
    probe_text = {name: tool("llvm-objdump", "--macho", "--disassemble", obj)
                  for name, obj in probe_objects.items()}
    evidence = [
        "Nuwa wait-chain ABI; baseline evidence only; rederive after any final link.",
        f"donor sha256: {DONOR_SHA256}",
        f"native sha256: {sha256(args.native)}",
        f"kernel sha256: {sha256(args.kernel)}",
        f"link-map sha256: {sha256(args.link_map)}",
        "",
    ]
    for field, probe in zip(FIELDS, PROBES):
        item = offsets[field]
        label = "proc" if field in PROC_FIELDS else "mach"
        chunks = re.split(r"(?m)^(_wc_probe_[a-z_]+):\n", probe_text[label])
        probe_bodies = {chunks[i]: chunks[i + 1] for i in range(1, len(chunks), 2)}
        symbol = "_wc_probe_" + probe
        if symbol not in probe_bodies:
            raise ValueError(f"probe disassembly missing {symbol}")
        num = item["offset"]
        probe_line = matching_line(probe_bodies[symbol], rf"#{num}(?:\]|\s|$)", symbol)
        linked_symbol, pattern = ANCHORS[field]
        saved_line = None
        if field == "proc.p_comm":
            linked_line, saved_line = proc_comm_anchor(bodies[linked_symbol], num)
        else:
            linked_line = matching_line(bodies[linked_symbol], pattern.format(n=num), field)
        item.update(recipe=str(args.proc_recipe if label == "proc" else records["mach_msg.o.json"][0]),
                    checked_by={"probe_symbol": symbol, "probe_instruction": probe_line,
                                "linked_symbol": linked_symbol, "linked_instruction": linked_line})
        if saved_line:
            item["checked_by"]["linked_proc_save"] = saved_line
        evidence.extend((f"{field}: offset={num}, width={item['width']}",
                         f"  probe {symbol}: {probe_line}",
                         *([f"  final {linked_symbol} proc save: {saved_line}"] if saved_line else []),
                         f"  final {linked_symbol}: {linked_line}", ""))
    best_name = matching_line(bodies["_proc_best_name"],
                              rf"add\s+x10,\s*x0,\s*#{offsets['proc.p_comm']['offset']}(?:\s|$)",
                              "proc.p_comm independent _proc_best_name")
    offsets["proc.p_comm"]["checked_by"]["independent_best_name"] = best_name
    evidence.extend(("proc.p_comm additional final _proc_best_name:", f"  {best_name}", ""))
    for caller, target in LINKS:
        line = matching_line(bodies[caller], rf"\bb(?:l)?\s+0x[0-9a-f]+\s+<{re.escape(target)}>",
                             f"{caller} -> {target}")
        evidence.extend((f"{caller} -> {target}:", f"  {line}", ""))
    evidence.append("Complete disassembly command:")
    evidence.append(shlex.join(["llvm-objdump", "-d", "--disassemble-symbols=" + ",".join(SYMBOLS),
                                str(args.kernel)]))
    result = {
        "status": "baseline-only; rederive and recheck the final linked kernel",
        "donor_sha256": DONOR_SHA256,
        "native_sha256": sha256(args.native), "kernel_sha256": sha256(args.kernel),
        "link_map_sha256": sha256(args.link_map), "probe_source_sha256": sha256(source),
        "staged_inputs_sha256": sha256(args.staged_inputs) if args.staged_inputs else None,
        "probe_objects": {k: {"sha256": sha256(v), "path": str(v)} for k, v in probe_objects.items()},
        "recipes": {str(p): sha256(p) for p in [*args.recipe, args.proc_recipe]},
        "compile_commands": compile_commands, "offsets": offsets, "symbols": mapped,
        "coverage": [{"caller": a, "callee": b} for a, b in LINKS],
    }
    header = ["/* SPDX-License-Identifier: BSD-2-Clause-Patent */",
              "/* Generated baseline only; do not use with a different kernel. */",
              "#ifndef NUWA_WAITCHAIN_ABI_H", "#define NUWA_WAITCHAIN_ABI_H"]
    for field in FIELDS:
        macro = re.sub(r"[^A-Za-z0-9]", "_", field).upper()
        header.extend((f"#define NUWA_WC_{macro}_OFFSET {offsets[field]['offset']}u",
                       f"#define NUWA_WC_{macro}_WIDTH {offsets[field]['width']}u"))
    header.extend(("#endif", ""))
    args.out.mkdir(parents=True, exist_ok=True)
    (args.out / "NuwaWaitchainAbi.json").write_text(json.dumps(result, indent=2) + "\n")
    (args.out / "NuwaWaitchainAbi.h").write_text("\n".join(header))
    (args.out / "NuwaWaitchainAbi.disasm.txt").write_text("\n".join(evidence) + "\n")


if __name__ == "__main__":
    main()
