#!/usr/bin/env python3
"""Run 8796 syntax-only checks; never link a kernel or create a package."""
import argparse
import hashlib
import json
from pathlib import Path
import runpy
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
TREE = Path("/root/nuwa-pmap-ret-native-20261111/nuwa/ios-16.7.16-20H392/nuwa_pmap_ret/tree")


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def syntax(record, source, defines, includes=()):
    args = list(record["arguments"] if "arguments" in record else record["argv"])
    original = record.get("file")
    if not original:
        original, = (s for s in args if s.endswith("/" + source.name))
    args[args.index(original)] = str(source)
    index = args.index("-o")
    del args[index:index + 2]
    args[args.index("-c")] = "-fsyntax-only"
    args.extend("-D" + d for d in defines)
    for include in includes:
        args.extend(("-I", str(include)))
    done = subprocess.run(args, cwd=record.get("directory", record.get("cwd")),
                          stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    if done.returncode:
        first = next((line for line in done.stdout.splitlines() if " error: " in line),
                     f"compiler exited {done.returncode}")
        raise SystemExit(f"{source}: {first}")


def renderer_syntax(tree, r35, source, temp):
    from generate_r35_display_diag import margin_display_header

    startup = tree / "build/xnu/ios-obj/DEVELOPMENT_ARM64_BCM2837/osfmk/DEVELOPMENT/startup.o.json"
    record = json.loads(startup.read_text().rstrip().rstrip(","))
    staged = temp / "BootProgress.c"
    shutil.copyfile(source, staged)
    (temp / "BootProgressDisplay.h").write_bytes(margin_display_header(
        (r35 / "BootProgressDisplay.h").read_bytes()))
    shutil.copyfile(ROOT / "package/NuwaPixelSig.h", temp / "NuwaPixelSig.h")
    argv, result, i = record["arguments"], [], 0
    while i < len(argv):
        arg = argv[i]
        if arg == record["file"]:
            result.append(str(staged))
        elif arg in ("-o", "-MF", "-MT", "-MJ"):
            i += 1
        elif arg == "-c":
            result.append("-fsyntax-only")
        elif arg == "-Xclang" and i + 1 < len(argv) and argv[i + 1].startswith("-W"):
            i += 1
        elif arg == "-D" and i + 1 < len(argv) and argv[i + 1].startswith("XNU_BOOT_PROGRESS="):
            i += 1
        elif not arg.startswith(("-W", "-DXNU_BOOT_PROGRESS=")):
            result.append(arg)
        i += 1
    font = ROOT.parent / "uefi-nuwa/Silicon/Silicium/SiliciumPkg/Library/FrameBufferSerialPortLib"
    result += ["-DXNU_BOOT_PROGRESS=1", "-mgeneral-regs-only", "-Wall", "-Wextra", "-Werror",
               "-I", str(tree / ".cache/xnu-work/osfmk"), "-I", str(r35 / "tree/osfmk"),
               "-I", str(ROOT / "package/boot-progress"), "-I", str(font),
               "-DNUWA_VIRTIO_STUBS=1", "-DNUWA_RENDER_FIXES=1",
               "-DNUWA_BOLD_GLYPHS=1", "-DNUWA_HID_STANDIN=1"]
    done = subprocess.run(result, cwd=record["directory"], text=True,
                          stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    if done.returncode:
        first = next((line for line in done.stdout.splitlines() if " error: " in line),
                     f"compiler exited {done.returncode}")
        raise SystemExit(f"renderer: {first}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--tree", type=Path, default=TREE)
    parser.add_argument("--r35-dir", type=Path, default=ROOT / "out/nuwa-cfx-r35l-copy-20261128")
    parser.add_argument("--renderer", type=Path, required=True)
    args = parser.parse_args()
    import sys
    sys.path.insert(0, str(ROOT / "scripts"))
    pins = runpy.run_path(str(ROOT / "scripts/build-nuwa-display-native.py"))["WAITCHAIN_INPUTS"]
    objdir = args.tree / "build/xnu/ios-obj/DEVELOPMENT_ARM64_BCM2837/osfmk/DEVELOPMENT"
    package = ROOT / "package/nuwa-waitchain"
    with tempfile.TemporaryDirectory(prefix="nuwa-waitchain-syntax-") as directory:
        temp = Path(directory)
        for subdir in ("ipc", "kern"):
            (temp / "osfmk" / subdir).mkdir(parents=True)
        records = {}
        staged_sources = {}
        for name, (subdir, src_pin, obj_pin, rec_pin) in pins.items():
            source = args.tree / f".cache/xnu-work/osfmk/{subdir}/{name}.c"
            obj = objdir / (name + ".o")
            recipe = objdir / (name + ".o.json")
            if (digest(source), digest(obj), digest(recipe)) != (src_pin, obj_pin, rec_pin):
                raise SystemExit(f"{name}: pinned source/object/recipe mismatch")
            staged_sources[name] = temp / "osfmk" / subdir / source.name
            shutil.copyfile(source, staged_sources[name])
            records[name] = json.loads(recipe.read_text().rstrip().rstrip(","))
        subprocess.run(["patch", "--batch", "--fuzz=0", "-p1", "-d", str(temp),
                        "-i", str(ROOT / "patches/xnu/8796-nuwa-waitchain.patch")], check=True)
        for name, record in records.items():
            for enabled in (0, 1):
                syntax(record, staged_sources[name], [f"NUWA_WAITCHAIN={enabled}"], [package])
                print(f"{name} waitchain={enabled}: syntax-only self-checked")
        syntax(records["mach_msg"], package / "NuwaWaitchain.c", ["NUWA_WAITCHAIN=1"], [package])
        print("recorder: syntax-only self-checked")
        recipes = json.loads((args.r35_dir / "commands.json").read_text())
        sysos, = (r for r in recipes if r["label"] == "compile-nuwa_systemos" and r["exit"] == 0)
        data, = (r for r in recipes if r["label"] == "compile-nuwa_data_mount" and r["exit"] == 0)
        for sb, wc in ((0, 0), (1, 0), (1, 1)):
            syntax(data, ROOT / "package/nuwa-data/nuwa_data_mount.c",
                   [f"NUWA_SB_THREADS={sb}", f"NUWA_WAITCHAIN={wc}"])
            print(f"data snapshot sb={sb} waitchain={wc}: syntax-only self-checked")
            syntax(sysos, ROOT / "package/nuwa-systemos/nuwa_systemos.c",
                   [f"NUWA_SB_THREADS={sb}", f"NUWA_WAITCHAIN={wc}"],
                   [ROOT / "package/nuwa-systemos", package])
            print(f"systemos sb={sb} waitchain={wc}: syntax-only self-checked")
        renderer_syntax(args.tree, args.r35_dir, args.renderer, temp)
        print("combined waitchain renderer: syntax-only self-checked")


if __name__ == "__main__":
    main()
