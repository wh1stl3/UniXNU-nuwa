#!/usr/bin/env python3
"""Host mock, staged transport and linked RESET candidate checks."""
import argparse
import hashlib
import os
from pathlib import Path
import re
import subprocess

ROOT = Path(__file__).resolve().parents[1]


def transport_fixture(stage, output):
    """Compile the real RESET adapter, Slot, encoder and issue() with mock hardware."""
    original = (ROOT / "tests/test-nuwa-retained-response.cpp").read_text()
    text = original.split("// Minimal kernel-only glue", 1)[0]

    def replace(old, new):
        nonlocal text
        assert text.count(old) == 1, old
        text = text.replace(old, new)

    replace("#include <vector>\n", "#include <vector>\n#include <openssl/sha.h>\n")
    replace("  MediaPage existing{}, persisted{};",
            "  MediaPage existing{}, persisted{};\n"
            "  std::vector<MediaPage> pages = std::vector<MediaPage>(770);\n"
            "  std::vector<uint64_t> writes;\n"
            "  unsigned shortAt = ~0U, failReadAt = ~0U, corruptReadAt = ~0U;")
    start = text.index("      if (sb0) {\n", text.index("} else if (writing) {"))
    end = text.index("    } else if (sb0) {", start)
    text = text[:start] + r"""      if (sb0) {
        assert(preparedLba >= 57393401 && preparedLba < 57394171);
        assert(virt[4112] == 0x2a && virt[4113] == 0x08 &&
               CombinedRead::be32(virt + 4114) == preparedLba &&
               virt[4119] == 0 && virt[4120] == 1);
        sb0->writes.push_back(preparedLba);
        auto &page = sb0->pages[preparedLba - 57393401];
        memcpy(page.data(), data, wire.residual ? NuwaData::Block / 2 : NuwaData::Block);
      }
""" + text[end:]
    replace("      const auto *page = gpt->at(preparedLba);\n"
            "      if (page) memcpy(data, page, NuwaData::Block);\n"
            "      else if (preparedLba == sb0->corruptAt) memcpy(data, sb0->existing.data(), NuwaData::Block);\n"
            "      else memset(data, 0, NuwaData::Block);",
            "      const auto *page = preparedLba == 61850619 ? gpt->be : gpt->at(preparedLba);\n"
            "      if (page) memcpy(data, page, NuwaData::Block);\n"
            "      else { assert(preparedLba >= 57393401 && preparedLba < 57394171);\n"
            "        memcpy(data, sb0->pages[preparedLba - 57393401].data(), NuwaData::Block); }\n"
            "      if (sb0->reads.size() - 1 == sb0->corruptReadAt) data[37] ^= 0x80;")
    replace("      wire = writing ? sb0->writeWire : Response{};",
            "      wire = writing ? sb0->writeWire : Response{};\n"
            "      if (writing && sb0->writes.size() == sb0->shortAt) { wire.flags = 0x20; wire.residual = 2048; }\n"
            "      if (!writing && sb0->reads.size() == sb0->failReadAt) { wire.status = 2; wire.dl = 16; }")
    candidate = (ROOT / "package/nuwa-data-write/Sb0CandidatePort.inc").read_text()
    sb0_port = candidate[candidate.index("struct Sb0Port"):candidate.index("#if NUWA_SB0_PROFILE == 1")]
    reset_port = (ROOT / "package/nuwa-data-write/Sb0ResetPort.inc").read_text()
    reset_port = reset_port[:reset_port.index("__attribute__((noinline, noreturn)) static void sb0ResetStop")]
    text += r"""
#include "package/nuwa-data-write/Sb0Candidate.h"
namespace Sb0 = NuwaData::Sb0;
static const auto nuwaDataIdentity = NuwaData::FixtureGpt{}.id;
static bool nuwa_ufs_marker(unsigned, unsigned, unsigned, uint64_t, uint32_t) { return true; }
""" + sb0_port + reset_port + r"""
} // namespace
int main() {
  using namespace NuwaData;
  for (unsigned test = 0; test < 7; ++test) {
    combined_hardware = {};
    combined_state = {};
    combined_state.block = Block; combined_state.blocks = nuwaDataIdentity.capacity;
    combined_state.capacity = combined_state.blocks * Block;
    combined_state.setup.dma = Hardware::Dma;
    assert(PreservedNop::domain(combined_hardware, combined_state.setup));
    gHost = {true, false, &hostLock};
    new (&retainedSlot) Slot;
    FixtureGpt disk;
    putLE(disk.b + 72, 61850619, 8); disk.repair();
    if (test == 6) disk.be[0] ^= 1;
    Sb0Media media;
    for (unsigned i = 0; i < 770; ++i) media.pages[i].fill(uint8_t(i + 1));
    if (test == 1) media.shortAt = 37;
    if (test == 2) media.corruptReadAt = 4 + 770 + 123;
    if (test == 3) media.failReadAt = 4 + 1540 + 11;
    combined_hardware.sb0 = &media; combined_hardware.gpt = &disk;
    GptBuffers g{};
    Sb0ResetPort port{g};
    Sb0Reset::Once once;
    MediaPage scratch{};
    IOLockLock(gHost.lock);
    const auto r = test == 5 ? Sb0Reset::run(port, once, scratch.data(), {57393400, 770})
                             : Sb0Reset::run(port, once, scratch.data());
    const auto reads = media.reads.size(), writes = media.writes.size();
    if (test == 4) {
      const auto repeat = Sb0Reset::run(port, once, scratch.data());
      assert(repeat.stage == Sb0Reset::Stage::Once && repeat.result == Sb0Reset::Result::Failed);
      assert(reads == media.reads.size() && writes == media.writes.size());
    }
    IOLockUnlock(gHost.lock);
    unsigned zeroWrites = test == 1 ? 38 : (test == 5 || test == 6) ? 0 : 770;
    bool sb = test == 0 || test == 3 || test == 4;
    assert(media.writes.size() == zeroWrites + unsigned(sb));
    for (unsigned i = 0; i < zeroWrites; ++i) assert(media.writes[i] == 57393401 + i);
    if (sb) assert(media.writes.back() == 57393401);
    for (auto lba : media.reads)
      assert(lba == 1 || lba == 2 || lba == 61850619 || lba == 61850623 ||
             (lba >= 57393401 && lba < 57394171));
    if (test == 0 || test == 4) {
      assert(r.result == Sb0Reset::Result::Ok && r.writes == 771);
      assert(!memcmp(media.pages[0].data(), Sb0::Payload, Block));
      for (unsigned i = 1; i < 770; ++i) assert(zero(media.pages[i].data(), Block));
    } else if (test == 1) {
      assert(r.stage == Sb0Reset::Stage::Erase && r.result == Sb0Reset::Result::Unknown &&
             r.lba == 57393401 + 37 && r.writes == 38);
    } else if (test == 2) {
      assert(r.stage == Sb0Reset::Stage::Verify && r.result == Sb0Reset::Result::Failed &&
             r.lba == 57393401 + 123 && r.writes == 770);
    } else if (test == 3) {
      assert(r.stage == Sb0Reset::Stage::Final && r.result == Sb0Reset::Result::Unknown &&
             r.lba == 57393401 + 11 && r.writes == 771);
    } else {
      assert(r.stage == Sb0Reset::Stage::Preflight && r.result == Sb0Reset::Result::Failed);
    }
    printf("PASS retained RESET transport case=%u writes=%zu reads=%zu\n", test, writes, reads);
  }
}
"""
    source = output / "host-only-reset-transport.cpp"
    source.write_text(text.replace('#include "../package/', '#include "package/'))
    base = ROOT / "out/nuwa-ufs-apfs-root-integration-20261114/run-r5-visible-candidate/source"
    binary = output / "HOST-ONLY-RESET-TRANSPORT"
    subprocess.run([
        os.environ.get("CXX", "c++"), "-std=c++17", "-O2", "-Wall", "-Wextra", "-Werror",
        "-Wno-unused-function", "-Wno-unused-variable", "-Wno-deprecated-declarations",
        "-Wno-missing-field-initializers", "-no-pie", "-fsanitize=address,undefined",
        "-fno-sanitize-recover=all", "-I", str(ROOT), "-I", str(ROOT / "tests"),
        "-I", str(ROOT / "package/nuwa-data-write"), "-I", str(stage), "-I", str(base),
        "-I", str(ROOT.parent.parent / "UniXNU/drivers/RamBlock"),
        str(source), "-lcrypto", "-pthread", "-o", str(binary)
    ], check=True)
    result = subprocess.run([str(binary)], text=True, capture_output=True, check=True)
    (output / "transport.log").write_text(result.stdout + result.stderr)
    print(result.stdout, end="")


def main():
    p = argparse.ArgumentParser()
    p.add_argument("build", type=Path)
    p.add_argument("output", type=Path)
    p.add_argument("--fixture-only", action="store_true")
    a = p.parse_args()
    a.output.mkdir(parents=True, exist_ok=True)
    stage = a.build / "nuwa-data-provider"
    binary = a.output / "HOST-ONLY-SB0-RESET"
    subprocess.run([
        os.environ.get("CXX", "c++"), "-std=c++17", "-O2", "-Wall", "-Wextra",
        "-Werror", "-Wno-unused-function", "-no-pie",
        "-fsanitize=address,undefined", "-fno-sanitize-recover=all",
        "-I", str(stage), "-I", str(ROOT.parent.parent / "UniXNU/drivers/RamBlock"),
        str(ROOT / "tests/test-nuwa-sb0-reset.cpp"), "-lcrypto", "-o", str(binary)
    ], check=True)
    result = subprocess.run([str(binary)], text=True, capture_output=True, check=True)
    (a.output / "fixture.log").write_text(result.stdout + result.stderr)
    print(result.stdout, end="")
    transport_fixture(stage, a.output)
    if a.fixture_only:
        return
    combined = (stage / "CombinedRead.h").read_text()
    assert "WriteFua" in combined and "WriteVolatile" not in combined
    assert "NuwaData::write10(cdb, uint32_t(lba))" in combined
    run = combined[combined.index("static End run("):]
    assert "issue(p, s, Command::Read)" not in run
    assert "issue(p, s, Command::Sense)" not in run
    gate = (ROOT / "package/nuwa-data-write/Gate.h").read_text()
    assert "{0x2a, 0x08," in gate
    native = (stage / "NativeUfs.cpp").read_text()
    assert "#define NUWA_SB0_PROFILE" not in native  # selected by compile argument
    argv = (a.build / "data-provider-argv.json").read_text()
    assert "-DNUWA_SB0_PROFILE=5" in argv
    kernel = a.build / "kernel.macho"
    symbols = subprocess.check_output(["llvm-nm", "--format=darwin", "-n", str(kernel)], text=True)
    (a.output / "symbols.txt").write_text(symbols)
    for name in ("sb0Run", "sb0ResetRun", "sb0ResetStop", "CombinedRead"):
        assert name in symbols, name
    refused = ("NativeUfs9startRoot", "NativeUfsBlock5start", "NativeRamBlock5start",
               "_native_ufs_store_mode", "_native_ufs_store_open", "_native_ufs_store_read",
               "_native_ufs_store_write", "_native_ufs_store_order", "_native_ufs_store_sync",
               "_native_ufs_log_write", "_native_ufs_log_sync", "_native_ufs_log_panic",
               "_native_ufs_export_write", "_native_ufs_export_blocks",
               "_native_ufs_part_find", "_native_ufs_part_read")
    wanted = refused + ("NativeUfs5start", "sb0Run", "sb0ResetRun", "sb0ResetStop")
    names = [line.split()[-1] for line in symbols.splitlines()
             if " (__TEXT_EXEC,__text) " in line and any(n in line for n in wanted)]
    dis = subprocess.check_output(
        ["llvm-objdump", "--disassemble-symbols=" + ",".join(names), str(kernel)], text=True)
    (a.output / "final-disasm.txt").write_text(dis)
    bodies = dict(re.findall(r"^[0-9a-f]+ <([^>]+)>:\n((?:[0-9a-f]+:.*\n)+)", dis, re.M))
    for name in refused:
        body, = (v for k, v in bodies.items() if name in k)
        assert re.findall(r"\s((?:mov|ret)\b.*)", body) in (
            ["mov\tw0, #0", "ret"], ["mov\tx0, #0", "ret"]), name
    entry, = (v for k, v in bodies.items() if "NativeUfs5start" in k)
    assert re.search(r"\bldaxr\b[\s\S]*\bstlxr\b[\s\S]*\bbl\s+.*sb0Run", entry)
    assert "startRoot" not in entry
    stop, = (v for k, v in bodies.items() if "sb0ResetStop" in k)
    assert re.search(r"\bwfe\b", stop) and "_panic" not in stop
    blob = kernel.read_bytes()
    assert b"NUWA SB0-RESET\0" in blob
    assert b"PRE-SHA256-A=" in blob and b"PRE-SHA256-B=" in blob
    print("PASS staged RESET: FUA encoding retained, LBA0 fingerprint removed")
    print("PASS linked RESET: exclusive claimed entry, root/store/part refusals, terminal WFE")
    print("kernel_sha256=" + hashlib.sha256(blob).hexdigest())
    print("fixture_sha256=" + hashlib.sha256(binary.read_bytes()).hexdigest())


if __name__ == "__main__":
    main()
