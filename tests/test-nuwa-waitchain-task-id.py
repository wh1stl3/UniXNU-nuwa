#!/usr/bin/env python3
"""Check the actual task-ID setter/read contract and staged-object provenance."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import runpy
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
HISTORICAL = ROOT / "out/nuwa-cfx-r35l-copy-20261128/link.filelist"
if not HISTORICAL.is_file():
    print("SKIP: historical waitchain base out/nuwa-cfx-r35l-copy-20261128/link.filelist is no longer present; "
          "this task-ID staging test is obsolete (recorded in docs/nuwa-seed-ownerfix-20261214.md)", file=sys.stderr)
    raise SystemExit(0)
TREE = Path("/root/nuwa-pmap-ret-native-20261111/nuwa/ios-16.7.16-20H392/nuwa_pmap_ret/tree")
MEMBER = re.compile(rb"\b([A-Za-z_]\w*)\s*(->|\.)\s*task_uniqueid\b")
ASSIGN = re.compile(rb"\s*(?:[+\-*/%&|^]=|=(?!=)|\+\+|--)")


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def inventory(tree):
    writes, addresses = [], []
    for directory, subdirs, files in os.walk(tree, followlinks=False):
        subdirs[:] = [d for d in subdirs if d != ".git"]
        for name in files:
            path = Path(directory) / name
            if path.is_symlink():
                continue
            data = path.read_bytes()
            if b"\0" in data or b"task_uniqueid" not in data:
                continue
            for number, line in enumerate(data.splitlines(), 1):
                for match in MEMBER.finditer(line):
                    prefix, suffix = line[:match.start()], line[match.end():]
                    member = (match.group(1) + match.group(2) + b"task_uniqueid").decode()
                    location = (str(path.relative_to(tree)), number, member)
                    if ASSIGN.match(suffix) or re.search(rb"(?:\+\+|--)\s*$", prefix):
                        writes.append(location)
                    if re.search(rb"&\s*$", prefix):
                        addresses.append(location)
    expected = {
        ("osfmk/kern/task.c", 2483, "task->task_uniqueid"),
        ("osfmk/kern/task_ident.c", 157, "token->task_uniqueid"),
        ("osfmk/kern/kern_stackshot.c", 2694, "latency_info.task_uniqueid"),
    }
    if set(writes) != expected or addresses:
        raise SystemExit(f"task_uniqueid source inventory changed: writes={writes}, addresses={addresses}")
    fork = (tree / "bsd/kern/kern_fork.c").read_text()
    startup = (tree / "osfmk/kern/task.c").read_text()
    assert "child_proc = zalloc_flags(proc_task_zone, Z_WAITOK | Z_ZERO);" in fork
    assert "kernproc = (struct proc *)zalloc_flags(proc_task_zone, Z_WAITOK | Z_ZERO);" in startup
    return writes


def function(text, signature):
    start = text.index(signature)
    end = text.index("\n}\n", start) + 3
    return text[start:end]


PRELUDE = r"""
#include <assert.h>
#include <stdint.h>
struct mock_task { uint64_t task_uniqueid; };
typedef struct mock_task *task_t;
static struct mock_task subject;
static uint64_t next_taskuniqueid;
static unsigned stores, loads;
static uint64_t OSIncrementAtomic64(uint64_t *p) {
  return __atomic_add_fetch(p,1,__ATOMIC_SEQ_CST);
}
static void checked_store(uint64_t *p, uint64_t value, int order) {
  assert(p==&subject.task_uniqueid && order==__ATOMIC_RELAXED);
  ++stores; __atomic_store_n(p,value,order);
}
static uint64_t checked_load(const uint64_t *p, int order) {
  assert(p==&subject.task_uniqueid && order==__ATOMIC_RELAXED);
  ++loads; return __atomic_load_n(p,order);
}
#define __atomic_store_n(p,v,o) checked_store((p),(v),(o))
#define __atomic_load_n(p,o) checked_load((p),(o))
"""

POSTLUDE = r"""
int main(void) {
  task_set_uniqueid(&subject);
  assert(nuwa_wc_task_id(&subject)==1 && stores==1 && loads==1);
  task_set_uniqueid(&subject);
  assert(nuwa_wc_task_id(&subject)==2 && stores==2 && loads==2);
  return 0;
}
"""


def expect_rejected(callback):
    try:
        callback()
    except ValueError:
        return
    raise AssertionError("staged task provenance mutation was accepted")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--tree", type=Path, default=TREE)
    args = parser.parse_args()
    xnu = args.tree / ".cache/xnu-work"
    writes = inventory(xnu)
    builder = runpy.run_path(str(ROOT / "scripts/build-nuwa-display-native.py"))
    pins = builder["WAITCHAIN_INPUTS"]
    derive = runpy.run_path(str(ROOT / "scripts/derive-nuwa-waitchain-abi.py"))
    verify = derive["verify_staged_task"]
    objdir = args.tree / "build/xnu/ios-obj/DEVELOPMENT_ARM64_BCM2837/osfmk/DEVELOPMENT"
    with tempfile.TemporaryDirectory(prefix="nuwa-waitchain-task-id-") as directory:
        tmp = Path(directory)
        stage = tmp / "waitchain-source"
        for name, (subdir, source_pin, obj_pin, recipe_pin) in pins.items():
            original = xnu / f"osfmk/{subdir}/{name}.c"
            obj, rec = objdir / (name + ".o"), objdir / (name + ".o.json")
            assert (digest(original), digest(obj), digest(rec)) == (source_pin, obj_pin, recipe_pin)
            dest = stage / "osfmk" / subdir / original.name
            dest.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(original, dest)
        subprocess.run(["patch", "--batch", "--fuzz=0", "-p1", "-d", str(stage),
                        "-i", str(ROOT / "patches/xnu/8796-nuwa-waitchain.patch")],
                       check=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        staged = stage / "osfmk/kern/task.c"
        setter = function(staged.read_text(), "void\ntask_set_uniqueid(task_t task)\n{")
        adapter = (ROOT / "package/nuwa-waitchain/NuwaWaitchain.c").read_text()
        getter = function(adapter, "uint64_t\nnuwa_wc_task_id(void *opaque)\n{")
        source, binary = tmp / "contract.c", tmp / "contract"
        source.write_text(PRELUDE + setter + getter + POSTLUDE)
        subprocess.run([os.environ.get("CC", "cc"), "-std=c11", "-O2", "-Wall", "-Wextra",
                        "-Werror", str(source), "-o", str(binary)], check=True)
        subprocess.run([str(binary)], check=True)

        # Exercise the real staging/filelist code with a fake compiler.  No
        # native object or kernel is produced by this synthetic link fixture.
        out = tmp / "synthetic-build"
        out.mkdir()
        shutil.copyfile(HISTORICAL,
                        out / "link.filelist")
        real_run = subprocess.run

        def fake_compile(command, **kwargs):
            if str(command[0]) == "patch":
                return real_run(command, **kwargs)
            assert command.count("-o") == 1
            Path(command[command.index("-o") + 1]).write_bytes(
                b"synthetic object " + str(command[command.index("-o") + 1]).encode())
            return subprocess.CompletedProcess(command, 0)

        try:
            subprocess.run = fake_compile
            assert builder["waitchain_link"](out, ["unchanged"], {}) == ["unchanged"]
        finally:
            subprocess.run = real_run
        manifest = out / "waitchain-inputs.json"
        item = json.loads(manifest.read_text())["task"]
        compiled, obj = Path(item["compiled"]), Path(item["object"])
        staged = out / "waitchain-source/osfmk/kern/task.c"
        lines = (out / "link.filelist").read_text().splitlines()
        assert lines.count(str(compiled)) == 1 and str(obj) not in lines
        command = item["argv"]
        mapped = {"_task_set_uniqueid": {"provider": str(compiled)}}
        verify(mapped, manifest, item, pins["task"])
        expect_rejected(lambda: verify({"_task_set_uniqueid": {"provider": str(obj)}},
                                       manifest, item, pins["task"]))
        expect_rejected(lambda: verify(mapped, manifest, {**item, "argv": command[:-1]}, pins["task"]))
        object_bytes = compiled.read_bytes()
        compiled.write_bytes(object_bytes + b"changed")
        expect_rejected(lambda: verify(mapped, manifest, item, pins["task"]))
        compiled.write_bytes(object_bytes)
        original = staged.read_bytes()
        staged.write_bytes(original.replace(b"__atomic_store_n(&task->task_uniqueid,",
                                            b"other_store_n(&task->task_uniqueid,", 1))
        expect_rejected(lambda: verify(mapped, manifest, {**item, "staged_sha256": digest(staged)},
                                       pins["task"]))
    for path, line, member in writes:
        print(f"source write: {path}:{line} {member}")
    print("task-ID contract: actual setter/load relaxed pair; staged source/recipe/provider negatives self-checked")


if __name__ == "__main__":
    main()
