#!/usr/bin/env python3
"""Check actual adapted display source and provider with the 8796 CPO, syntax only."""
import importlib.util
import json
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
BASE = ROOT.parents[1] / "UniXNU"
TREE = Path("/root/nuwa-pmap-ret-native-20261111/nuwa/ios-16.7.16-20H392/nuwa_pmap_ret/tree")
CPO = TREE / "build/xnu/ios-obj/DEVELOPMENT_ARM64_BCM2837/iokit/DEVELOPMENT/IOPMGR.cpo.json"
spec = importlib.util.spec_from_file_location("display_adapter", ROOT / "scripts/verify-nuwa-display-host-abi.py")
adapter = importlib.util.module_from_spec(spec)
sys.dont_write_bytecode = True
spec.loader.exec_module(adapter)
driver = BASE / "drivers/GopFramebuffer"
upstream = driver / "NativeLegacyDisplay.cpp"
text = adapter.adapt_source(upstream.read_text(), upstream)
text = adapter.cpu_only_source(text, upstream)
text = adapter.no_software_vsync_source(text, upstream)
text = adapter.pixsig_source(text, upstream)

blank = text[text.index("        if(!surface) {"):text.index('        if(!surface->metaCast("IOSurface"))')]
for a, b in zip(("native_legacy_prepare_scanout()", "nuwa_pix_scanout(", "native_legacy_fill_pixels(",
                 '__asm__ volatile("dsb sy"', "nuwa_pix_scanout(", "nuwa_pix_blank("),
                ("nuwa_pix_scanout(", "native_legacy_fill_pixels(", '__asm__ volatile("dsb sy"',
                 "nuwa_pix_scanout(", "nuwa_pix_blank(", "native_legacy_transfer_observed(kIOReturnSuccess")):
    start = blank.index(a)
    assert blank.index(b, start + len(a)) > start, (a, b)
assert blank.count("nuwa_pix_scanout(") == 2 and blank.count("nuwa_pix_blank(") == 1
assert ("nuwa_pix_blank(&nuwa_pix_state,mach_absolute_time(),&blankBefore,&blankAfter);\n"
        "            native_legacy_transfer_observed(kIOReturnSuccess,request,blankLength);") in blank
client = text[text.index("    IOReturn newUserClient("):text.index("    bool startHardware()")]
assert client.index("IOMobileFramebufferLegacy::newUserClient") < client.index("nuwa_cli_client_open(task)")
assert "status==kIOReturnSuccess && client && *client" in client

record = json.loads(CPO.read_text().rstrip().rstrip(","))
with tempfile.TemporaryDirectory(prefix="nuwa-scanout-cli-syntax-") as tmp:
    temp = Path(tmp)
    staged = temp / "NativeLegacyDisplay.cpp"
    staged.write_text(text)
    for label, source, defines in (
        ("adapted GOP", staged, ()),
        ("provider pixsig", ROOT / "package/NuwaLegacyDisplay.cpp",
         ("NUWA_DISPLAY_HOST_CPU_ONLY=1", "NUWA_DISPLAY_HOST_NO_SOFTWARE_VSYNC=1",
          "NUWA_DISPLAY_HOST_PIXSIG=1")),
        ("provider without pixsig", ROOT / "package/NuwaLegacyDisplay.cpp",
         ("NUWA_DISPLAY_HOST_CPU_ONLY=1", "NUWA_DISPLAY_HOST_NO_SOFTWARE_VSYNC=1")),
    ):
        command = adapter.compile_args(record, source, temp / "unused.o", driver)
        command[command.index("-c")] = "-fsyntax-only"
        out = command.index("-o")
        del command[out:out + 2]
        command.extend(("-iquote", str(ROOT / "scripts/host")))
        command.extend("-D" + define for define in defines)
        done = subprocess.run(command, cwd=record["directory"], text=True,
                              stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        if done.returncode:
            first = next((line for line in done.stdout.splitlines() if " error: " in line),
                         f"compiler exited {done.returncode}")
            raise SystemExit(f"{label}: {first}")
        print(f"{label}: syntax-only self-checked")
print("scanout before/after anchors and successful-open hook: self-checked")
