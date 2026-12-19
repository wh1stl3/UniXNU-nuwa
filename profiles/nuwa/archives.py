#!/usr/bin/env python3
"""Compile board/component archives from source."""

import argparse
import concurrent.futures
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import sys
import tarfile
import zlib


DEVICE = Path(__file__).resolve().parents[2]
WORKSPACE = DEVICE.parent
BASE = WORKSPACE.parent / "UniXNU"
TOOL = Path("/opt/unixnu-linux")
CLANG = TOOL / "llvm/bin/clang"
CLANGXX = TOOL / "llvm/bin/clang++"
AR = Path("/usr/bin/llvm-ar")
SHENGUFS_TAR = WORKSPACE / "offline-sources/nuwa-core/ShengUfs-99d8bcd3-git-archive.tar"
CORECRYPTO_TAR = WORKSPACE / "offline-sources/apple/nuwa-core/corecrypto-2023-11fba65b.tar"
LIBDISPATCH_TAR = WORKSPACE / "offline-sources/apple/nuwa-core/libdispatch-30fe6a7d.tar"
FONT_DIR = WORKSPACE / "uefi-nuwa/Silicon/Silicium/SiliciumPkg/Library/FrameBufferSerialPortLib"
KERNELCACHE = DEVICE / "out/apple-inputs/kernelcache.decompressed"
VARIANT_JSON = DEVICE / "profiles/nuwa/variant.json"
GPT_SDA = WORKSPACE / ".cache/device-evidence/20261107-recovery/gpt-sda.bin"
GPT_HEADER_SHA = "5da0934e38031178980c684e86c495f7f838f675e03963461ea169284726a16c"
GPT_ENTRIES_SHA = "6e97160f0943bbaaba43b8980e93caa779d1b2f5552d2184d7a422697406de69"


SEED_SHNGSEED2 = {
    "default": "f42781b4fc9871dd35854090761b4f0f67a4f862f97b4f266836f7e74ceb8cd4",
    "skip_setup": "a826f6c7744e1e1bc0a77a56956a07bb4f4ce516fbe04e8e74a140f6be2f7434",
}


def load_variant(path=VARIANT_JSON):
    cfg = json.loads(Path(path).read_text(encoding="utf-8"))
    expected_keys = {"battery", "data_layer", "data_persist", "data_reset", "diag_banner", "diag_sb", "gpu", "halt_hold", "hid_kf", "hid_rpt", "ls_fixup", "madgate_fixup", "sb_fixup", "seed_profile", "smp_cpus", "touch_stage", "usb_debug"}
    if not isinstance(cfg, dict) or set(cfg) != expected_keys:
        raise ValueError(f"variant.json must have exact keys {sorted(expected_keys)}: {cfg!r}")
    if cfg["data_layer"] not in ("retained", "candidate"):
        raise ValueError(f"invalid data_layer in variant.json: {cfg['data_layer']!r}")
    for key in ("battery", "data_persist", "data_reset", "diag_banner", "diag_sb", "gpu", "halt_hold", "hid_kf", "hid_rpt", "ls_fixup", "madgate_fixup", "sb_fixup", "usb_debug"):
        if type(cfg[key]) is not bool:
            raise ValueError(f"{key} in variant.json must be boolean: {cfg[key]!r}")
    if type(cfg["touch_stage"]) is not int or not (0 <= cfg["touch_stage"] <= 4):
        raise ValueError(f"touch_stage in variant.json must be 0..4: {cfg['touch_stage']!r}")
    if type(cfg["smp_cpus"]) is not int or not (0 <= cfg["smp_cpus"] <= 8):
        raise ValueError(f"smp_cpus in variant.json must be 0..8: {cfg['smp_cpus']!r}")
    if cfg["seed_profile"] not in SEED_SHNGSEED2:
        raise ValueError(f"invalid seed_profile in variant.json: {cfg['seed_profile']!r}")
    return cfg


def format_c_seed_bytes(hex_digest):
    raw = bytes.fromhex(hex_digest)
    if len(raw) != 32:
        raise ValueError(f"expected 32-byte SHNGSEED2 digest, got {len(raw)}")
    return "\n".join("  " + ", ".join(f"0x{b:02x}" for b in row) + "," for row in (raw[:16], raw[16:]))


def native_ram_block_flags(variant):
    if variant["data_layer"] == "retained":
        return ["-DNUWA_V1_NODUR=1"]
    return ["-DNUWA_DATA_CANDIDATE=1"]


def halt_restart_flags(variant):
    flags = ["-I", str(DEVICE / "package/nuwa-halt-restart")]
    if variant["halt_hold"]:
        flags.append("-DNUWA_HALT_HOLD=1")
    return flags


def replace_exact(text, old, new, label, count=1):
    actual = text.count(old)
    if actual != count:
        raise ValueError(f"unexpected {label} anchor count {actual} != {count}: {old[:100]!r}")
    return text.replace(old, new, count)


def load_gpt_identity(gpt_path=GPT_SDA):
    raw = Path(gpt_path).read_bytes()
    h, table = raw[4096:8192], raw[8192:12288]
    if hashlib.sha256(h).hexdigest() != GPT_HEADER_SHA:
        raise ValueError("nuwa primary GPT header SHA-256 mismatch")
    if hashlib.sha256(table).hexdigest() != GPT_ENTRIES_SHA:
        raise ValueError("nuwa primary GPT entry array SHA-256 mismatch")
    u = table[31 * 128:]

    def num(buf, pos, width=8):
        return int.from_bytes(buf[pos:pos + width], "little")

    if (len(table) != 4096 or h[:8] != b"EFI PART" or
            (num(h, 8, 4), num(h, 12, 4), num(h, 24), num(h, 32), num(h, 40),
             num(h, 48), num(h, 72), num(h, 80, 4), num(h, 84, 4),
             num(u, 32), num(u, 40)) !=
            (0x10000, 92, 1, 61850623, 6, 61850618, 2, 32, 128, 3110976, 61850618) or
            zlib.crc32(h[:16] + b"\0" * 4 + h[20:92]) != num(h, 16, 4) or
            zlib.crc32(table) != num(h, 88, 4) or
            u[56:128] != "userdata".encode("utf-16-le").ljust(72, b"\0") or
            not all(any(x) for x in (h[56:72], u[:16], u[16:32]))):
        raise ValueError("local nuwa GPT identity capture failed validation")
    return ", ".join("{" + ",".join(map(str, value)) + "}" for value in (h[56:72], u[:16], u[16:32]))


def splice_smmu_takeover(ufs_src):
    smmu_h = ufs_src / "SmmuTakeover.h"
    smmu_txt = smmu_h.read_text()
    smmu_txt = replace_exact(
        smmu_txt,
        "    if (match) {\n"
        "      ++matches;\n"
        "      if (matches > 1 || mask || !ourBank) {\n"
        "        p.slot = i; p.smr = smr; p.s2cr = s2cr;\n"
        '        p.error = "conflicting UFS stream mapping"; return p;\n'
        "      }\n"
        "      p.reuse = true; p.slot = i;\n"
        "    }",
        "    if (match) {\n"
        "      ++matches;\n"
        "      if (matches == 1 && !mask && ((s2cr >> 16) & 3) == 0 && (s2cr & 255) < banks &&\n"
        "          !(read((p.pages + (s2cr & 255)) * 4096) & 1)) {\n"
        "        p.bank = s2cr & 255;\n"
        "        p.reuse = true; p.slot = i;\n"
        "      } else if (matches > 1 || mask || !ourBank) {\n"
        "        p.slot = i; p.smr = smr; p.s2cr = s2cr;\n"
        '        p.error = "conflicting UFS stream mapping"; return p;\n'
        "      } else {\n"
        "        p.reuse = true; p.slot = i;\n"
        "      }\n"
        "    }",
        "SmmuTakeover.h match",
    )
    smmu_txt = replace_exact(
        smmu_txt,
        "  if ((sctlr & 1) || (p.reuse && (sctlr || read(0x1000 + 4 * p.bank) != 0x10000 ||\n"
        "                                (read(0x1800 + 4 * p.bank) & ~1U)))) {\n",
        "  if (sctlr & 1) {\n",
        "SmmuTakeover.h sctlr",
    )
    smmu_txt = replace_exact(
        smmu_txt,
        "  if (p.error) return p.error;\n",
        "  if (p.error) return p.error;\n"
        "  if (p.reuse) return nullptr;\n",
        "SmmuTakeover.h configure reuse",
    )
    smmu_h.write_text(smmu_txt)


def splice_retained_shengufs(ufs_src, data_write_dir, gpt_path=GPT_SDA, seed_profile="default"):
    """Adapt 99d8bcd3 ShengUfs source to V1-NODUR retained single-slot store with all RetainedPersist gates."""
    if seed_profile not in SEED_SHNGSEED2:
        raise ValueError(f"invalid seed_profile: {seed_profile!r}")
    guids = load_gpt_identity(gpt_path)

    disp_h = data_write_dir / "DisposableData.h"
    disp_txt = replace_exact(
        disp_h.read_text(encoding="utf-8"),
        format_c_seed_bytes(SEED_SHNGSEED2["default"]),
        format_c_seed_bytes(SEED_SHNGSEED2[seed_profile]),
        "DisposableData.h Seed",
    )
    if "inline bool seedMatches(const uint8_t *seed) { return !memcmp(Seed, seed, sizeof Seed); }" not in disp_txt:
        raise ValueError("DisposableData.h seedMatches invariant missing")
    (ufs_src / "DisposableData.h").write_text(disp_txt, encoding="utf-8")
    shutil.copyfile(data_write_dir / "RetainedPersist.inc", ufs_src / "RetainedPersist.inc")

    layout_h = ufs_src / "RootTransportLayout.h"
    layout_txt = replace_exact(
        layout_h.read_text(),
        "  kDataOffset = 8192,\n"
        "  kDataMax = 131072,\n",
        "  kDataOffset = 12288,\n"
        "  kDataMax = 524288,\n",
        "RootTransportLayout.h 512 KiB kDataMax + 4-slot UCD room",
    )
    layout_h.write_text(layout_txt)

    poll_h = ufs_src / "TransferPoll.h"
    poll_txt = replace_exact(
        poll_h.read_text(),
        "    if (state.interruptSeen & kUfsFatalStatus) return UfsTransferEnd::Fatal;\n",
        "    if ((state.doorbellSeen & ~1U) || (state.interruptSeen & kUfsFatalStatus)) return UfsTransferEnd::Fatal;\n",
        "TransferPoll.h foreign doorbell",
    )
    poll_h.write_text(poll_txt)

    resp_inc = data_write_dir / "RetainedResponse.inc"
    resp_txt = replace_exact(
        resp_inc.read_text(),
        "length(s.command, s.block);",
        "length(s.command, s.block, s.readBlocks);",
        "RetainedResponse.inc multi-block length",
    )
    (ufs_src / "RetainedResponse.inc").write_text(resp_txt)

    cmd_h = ufs_src / "RootCommands.h"
    cmd_txt = cmd_h.read_text()
    cmd_txt = replace_exact(
        cmd_txt,
        "struct HardwareTransferPort {\n"
        "  uint64_t deadline;\n"
        "  uint32_t doorbell () { return read32 (gHost.hc, 0x58); }\n"
        "  uint32_t interrupt () { return read32 (gHost.hc, 0x20); }\n"
        "  uint32_t completedOcs () {\n"
        "    cacheInvalidate (gHost.virt, 64);\n"
        "    return *reinterpret_cast<volatile uint32_t *> (gHost.virt + 8) & 0xff;\n"
        "  }\n"
        "  bool expired () { return mach_absolute_time () >= deadline; }\n"
        "  void delay () { IODelay (2); }\n"
        "};\n",
        "",
        "RootCommands.h HardwareTransferPort",
    )
    cmd_txt = replace_exact(
        cmd_txt,
        "// the UTRD data direction (0 none, 1 from host, 2 to host). Direction 1 is reachable only through hostWrite4k, which\n"
        "// confines it to the persistent store window. Returns the overall command status\n",
        "// the UTRD data direction (0 none, 2 to host). Bring-up path is read-only.\n"
        "// Returns the overall command status\n",
        "RootCommands.h hostSubmit comment",
    )
    cmd_txt = replace_exact(
        cmd_txt,
        "  if (!timeoutUs || dataBytes > kDataMax || (dataBytes & 3) ||\n"
        "      (dataBytes ? (direction != 1 && direction != 2) : direction != 0)) return kIOReturnBadArgument;\n",
        "  if (!timeoutUs || dataBytes > kDataMax || (dataBytes & 3) ||\n"
        "      (dataBytes ? direction != 2 : direction != 0)) return kIOReturnBadArgument;\n",
        "RootCommands.h hostSubmit direction",
    )
    cmd_txt = replace_exact(
        cmd_txt,
        "// -> host into the DMA data area. Callers other than hostWrite4k never pass direction 1.\n",
        "// -> host into the DMA data area. Retained mode forbids direction 1 here.\n",
        "RootCommands.h hostScsiDir comment",
    )
    cmd_txt = replace_exact(
        cmd_txt,
        "    gHost.poisoned = true;\n    gHost.ready = false;\n",
        "    combined_state.quarantined = true;\n    gHost.poisoned = true;\n    gHost.ready = false;\n",
        "RootCommands.h quarantine",
        count=5,
    )
    cmd_txt = replace_exact(
        cmd_txt,
        "  gHost.ready = false;\n  gHost.poisoned = true;\n",
        "  combined_state.quarantined = true;\n  gHost.ready = false;\n  gHost.poisoned = true;\n",
        "RootCommands.h protocol quarantine",
    )
    cmd_txt = replace_exact(
        cmd_txt,
        "static IOReturn hostNop (void)\n{\n  if (!hostClearUcd ()) return kIOReturnNotReady;\n",
        "static IOReturn hostNop (void)\n{\n  if (gHost.ready) return kIOReturnNotReady;\n  if (!hostClearUcd ()) return kIOReturnNotReady;\n",
        "RootCommands.h hostNop",
    )
    cmd_txt = replace_exact(
        cmd_txt,
        "  if (!cdb || !cdbLength || cdbLength > 16 || dataBytes > kDataMax || direction > 2 ||\n"
        "      (dataBytes & 3) || (dataBytes ? !direction : direction)) return kIOReturnBadArgument;\n",
        "  if (gHost.ready) return kIOReturnNotReady;\n"
        "  if (!cdb || !cdbLength || cdbLength > 16 || dataBytes > kDataMax || direction == 1 || direction > 2 ||\n"
        "      (dataBytes & 3) || (dataBytes ? !direction : direction)) return kIOReturnBadArgument;\n",
        "RootCommands.h hostScsiDir",
    )
    cmd_txt = replace_exact(
        cmd_txt,
        "  if (!value || (opcode != 3 && opcode != 5)) return kIOReturnBadArgument;\n",
        "  if (gHost.ready) return kIOReturnNotReady;\n"
        "  if (!value || (opcode != 3 && opcode != 5)) return kIOReturnBadArgument;\n",
        "RootCommands.h hostQueryRead",
    )
    read_anchor = "// Read `blocks` (<= kDataMax / 4096) 4096-byte blocks of LUN `lun` starting at `lba` into dst.\n"
    store_anchor = "\n// ---- Persistent store and log windows"
    if cmd_txt.count(read_anchor) != 1 or cmd_txt.count(store_anchor) != 1:
        raise ValueError("RootCommands.h read/store anchor changed")
    read_start = cmd_txt.index(read_anchor)
    store_start = cmd_txt.index(store_anchor, read_start)
    if "hostWrite4k" not in cmd_txt[store_start:] or "hostSyncCache" not in cmd_txt[store_start:]:
        raise ValueError("RootCommands.h store tail anchor mismatch")
    retained_read_fn = (
        "// Read `blocks` (<= kDataMax / 4096) 4096-byte blocks of LUN `lun` starting at `lba` into dst.\n"
        "static IOReturn hostRead4k (uint8_t lun, uint64_t lba, uint32_t blocks, void *dst)\n"
        "{\n"
        "  if (lun != 0 || !dst || !blocks || blocks > kDataMax / 4096 ||\n"
        "      lba > 0xffffffffULL - (blocks - 1) || !gHost.lock) {\n"
        "    return kIOReturnBadArgument;\n"
        "  }\n"
        "  IOLockLock (gHost.lock);\n"
        "  IOReturn result = kIOReturnNotReady;\n"
        "  if (retainedReadyLocked ()) {\n"
        "    gRootDiagnostic.lba = lba;\n"
        "    const auto end = retainedReadLocked (lba, blocks);\n"
        "    if (end == CombinedRead::End::Success && combined_state.returned == blocks * 4096U) {\n"
        "      memcpy (dst, combined_hardware.virt + CombinedRead::Data, blocks * 4096U);\n"
        "      result = kIOReturnSuccess;\n"
        "    } else if (end == CombinedRead::End::Capacity) {\n"
        "      result = kIOReturnBadArgument;\n"
        "    } else if (end == CombinedRead::End::Guard || end == CombinedRead::End::Scsi) {\n"
        "      result = kIOReturnNotReady;\n"
        "    } else {\n"
        "      result = retainedSlot.state () == NuwaData::State::TIMEOUT_ORPHAN ?\n"
        "               kIOReturnTimeout : kIOReturnIOError;\n"
        "    }\n"
        "  }\n"
        "  IOLockUnlock (gHost.lock);\n"
        "  return result;\n"
        "}\n"
    )
    cmd_txt = cmd_txt[:read_start] + retained_read_fn
    if any(forbidden in cmd_txt for forbidden in ("0x35", "hostSyncCache", "hostWrite4k", "WriteFua")):
        raise ValueError("RootCommands.h retained splice left forbidden write/sync symbol")
    cmd_h.write_text(cmd_txt)

    ufs_cpp = ufs_src / "NativeUfs.cpp"
    text = ufs_cpp.read_text()
    text = replace_exact(
        text,
        '#include "RootDiagnostics.h"\n#include "TransferPoll.h"\n#include "SmmuTakeover.h"\n',
        '#include "Provider.h"\n#include "Descriptor.h"\n#include "RootDiagnostics.h"\n#include "TransferPoll.h"\n#include "SmmuTakeover.h"\n',
        "NativeUfs.cpp top includes",
    )
    text = replace_exact(
        text,
        "static void smmuBypassStream (uint16_t stream, OSSharedPtr<IOMemoryMap> &keep, uint32_t *report,\n"
        "                              uint64_t dma, uint64_t bytes)\n",
        "struct UfsSmmuCaptured {\n"
        "  uint32_t scr0 = 0, slot = 0, bank = 0, pages = 0, smr = 0, s2cr = 0, cbar = 0, cba2r = 0, sctlr = 0;\n"
        "};\n\n"
        "static void smmuBypassStream (uint16_t stream, OSSharedPtr<IOMemoryMap> &keep, uint32_t *report,\n"
        "                              uint64_t dma, uint64_t bytes, UfsSmmuCaptured *captured = nullptr)\n",
        "NativeUfs.cpp smmuBypassStream signature",
    )
    text = replace_exact(
        text,
        "  report[0] = index | (bank << 16);\n"
        "  report[1] = cbar;\n"
        "  report[2] = sctlr;\n"
        "}\n",
        "  if (captured) {\n"
        "    captured->scr0 = read32 (smmu, 0x0);\n"
        "    captured->slot = index;\n"
        "    captured->bank = bank;\n"
        "    captured->pages = plan.pages;\n"
        "    captured->smr = smr;\n"
        "    captured->s2cr = s2cr;\n"
        "    captured->cbar = cbar;\n"
        "    captured->cba2r = read32 (smmu, 0x1800 + 4 * bank);\n"
        "    captured->sctlr = sctlr;\n"
        "  }\n"
        "  report[0] = index | (bank << 16);\n"
        "  report[1] = cbar;\n"
        "  report[2] = sctlr;\n"
        "}\n",
        "NativeUfs.cpp smmuBypassStream capture",
    )

    combined_glue = (
        '#include "RootQueue.h"\n\n'
        "static UfsHost &combined_hardware = gHost;\n\n"
        "extern \"C\" int get_preemption_level (void);\n"
        "struct HardwareTransferPort {\n"
        "  uint64_t deadline;\n"
        "  uint32_t spinPolls = 0;\n"
        "  uint32_t doorbell () { return read32 (gHost.hc, 0x58); }\n"
        "  uint32_t interrupt () { return read32 (gHost.hc, 0x20); }\n"
        "  uint32_t completedOcs () {\n"
        "    cacheInvalidate (gHost.virt, 64);\n"
        "    return *reinterpret_cast<volatile uint32_t *> (gHost.virt + 8) & 0xff;\n"
        "  }\n"
        "  bool expired () { return mach_absolute_time () >= deadline; }\n"
        "  void delay () {\n"
        "    if (spinPolls < 32U) {\n"
        "      ++spinPolls;\n"
        "      __asm__ volatile (\"yield\" ::: \"memory\");\n"
        "    } else if (spinPolls < 80U) {\n"
        "      ++spinPolls;\n"
        "      __asm__ volatile (\"yield\" ::: \"memory\");\n"
        "      IODelay (1);\n"
        "    } else if (spinPolls < 160U) {\n"
        "      ++spinPolls;\n"
        "      IODelay (5);\n"
        "    } else if (!ml_at_interrupt_context () && ml_get_interrupts_enabled () && get_preemption_level () == 0) {\n"
        "      IOSleep (1);\n"
        "    } else {\n"
        "      IODelay (50);\n"
        "    }\n"
        "  }\n"
        "};\n\n"
        "namespace CombinedRead {\n"
        "  static constexpr uint32_t Bytes = kDmaBytes;\n"
        "  static constexpr uint32_t Data = kDataOffset;\n"
        "  static constexpr uint32_t Max = kDataMax;\n"
        "  enum class Command { Capacity, Read, Sense, WriteVolatile, QueryDesc, ModeSense, Query };\n"
        "  enum class End { Success, Guard, Capacity, Transport, Response, Scsi, Claimed, QueryError };\n"
        "  struct Setup {\n"
        "    uint64_t dma = 0;\n"
        "    uint32_t utmrRsr = 0;\n"
        "    UfsSmmuCaptured smmu{};\n"
        "  };\n"
        "  struct State {\n"
        "    Setup setup{};\n"
        "    NuwaUfsDesc::Request desc{};\n"
        "    Command command = Command::Read;\n"
        "    uint8_t tag = 0;\n"
        "    uint8_t readLun = 0;\n"
        "    uint32_t block = NuwaData::Block;\n"
        "    uint64_t blocks = 0;\n"
        "    uint64_t capacity = 0;\n"
        "    uint64_t readLba = 0;\n"
        "    unsigned readBlocks = 1;\n"
        "    UfsTransferPoll poll{};\n"
        "    uint32_t finaldb = 0;\n"
        "    uint32_t status = 0;\n"
        "    uint32_t residual = 0;\n"
        "    uint32_t returned = 0;\n"
        "    uint32_t sense = 0;\n"
        "    uint32_t queryResult = 0;\n"
        "    uint32_t power = 0;\n"
        "    uint32_t readGuardCounter = 0;\n"
        "    bool quarantined = false;\n"
        "  };\n"
        "  static uint32_t be32 (const volatile uint8_t *p) {\n"
        "    return (uint32_t (p[0]) << 24) | (uint32_t (p[1]) << 16) | (uint32_t (p[2]) << 8) | p[3];\n"
        "  }\n"
        "  static void put32 (uint8_t *p, uint32_t v) {\n"
        "    p[0] = uint8_t (v >> 24); p[1] = uint8_t (v >> 16); p[2] = uint8_t (v >> 8); p[3] = uint8_t (v);\n"
        "  }\n"
        "  static unsigned lun (Command c, uint8_t rl = 0) {\n"
        "    return (c == Command::Read || c == Command::Capacity) ? rl : 0;\n"
        "  }\n"
        "  static unsigned length (Command c, unsigned block, unsigned blocks = 1) {\n"
        "    if (c == Command::Capacity) return 8;\n"
        "    if (c == Command::ModeSense) return NuwaUfsDesc::ModeBytes;\n"
        "    if (c == Command::Read || c == Command::WriteVolatile) return block * blocks;\n"
        "    if (c == Command::Sense) return 18;\n"
        "    return 0;\n"
        "  }\n"
        "  static bool senseValid (const volatile uint8_t *s, unsigned n) {\n"
        "    const unsigned code = s[0] & 0x7fU;\n"
        "    if (code == 0x70 || code == 0x71) return n >= 14;\n"
        "    if (code == 0x72 || code == 0x73) return n >= 4;\n"
        "    return false;\n"
        "  }\n"
        "  static unsigned senseCode (const volatile uint8_t *s, unsigned) {\n"
        "    const unsigned code = s[0] & 0x7fU;\n"
        "    if (code == 0x70 || code == 0x71)\n"
        "      return (unsigned (s[2] & 0x0fU) << 16) | (unsigned (s[12]) << 8) | s[13];\n"
        "    return (unsigned (s[1] & 0x0fU) << 16) | (unsigned (s[2]) << 8) | s[3];\n"
        "  }\n"
        '#include "RetainedResponse.inc"\n'
        "  static bool guard (const UfsHost &hw, const State &s) {\n"
        "    if (!hw.hc || !hw.virt || !hw.smmu || !hw.cb || hw.poisoned || s.quarantined ||\n"
        "        !s.setup.dma || hw.phys != s.setup.dma) return false;\n"
        "    if ((read32 (hw.hc, 0x34) & 1U) != 1U) return false;\n"
        "    if ((read32 (hw.hc, 0x30) & 0x0bU) != 0x0bU) return false;\n"
        "    if ((read32 (hw.hc, 0x60) & 1U) != 1U) return false;\n"
        "    if (read32 (hw.hc, 0x50) != uint32_t (s.setup.dma) ||\n"
        "        read32 (hw.hc, 0x54) != uint32_t (s.setup.dma >> 32)) return false;\n"
        "    if (read32 (hw.hc, 0x58) || read32 (hw.hc, 0x78)) return false;\n"
        "    if (read32 (hw.hc, 0x80) != s.setup.utmrRsr) return false;\n"
        "    if ((read32 (hw.hc, 0x20) & kUfsFatalStatus) || read32 (hw.hc, 0x24)) return false;\n"
        "    if (s.setup.smmu.sctlr & 1U) return false;\n"
        "    if (read32 (hw.smmu, 0x0) != s.setup.smmu.scr0) return false;\n"
        "    if (read32 (hw.smmu, 0x800 + 4 * s.setup.smmu.slot) != s.setup.smmu.smr) return false;\n"
        "    if (read32 (hw.smmu, 0xc00 + 4 * s.setup.smmu.slot) != s.setup.smmu.s2cr) return false;\n"
        "    if (read32 (hw.smmu, 0x1000 + 4 * s.setup.smmu.bank) != s.setup.smmu.cbar) return false;\n"
        "    if (read32 (hw.smmu, 0x1800 + 4 * s.setup.smmu.bank) != s.setup.smmu.cba2r) return false;\n"
        "    if (read32 (hw.cb, 0) != s.setup.smmu.sctlr) return false;\n"
        "    return true;\n"
        "  }\n"
        "  static bool encode (uint8_t *virt, uint64_t pa, Command c, unsigned tag, unsigned block,\n"
        "                      uint64_t lba, unsigned blocks = 1, const uint8_t *writeSource = nullptr,\n"
        "                      NuwaUfsDesc::Request desc = {}, uint8_t readLun = 0) {\n"
        "    if (!virt || !pa || (pa & 4095) || block != NuwaData::Block || tag == 0 || tag > 255)\n"
        "      return false;\n"
        "    if (c == Command::QueryDesc && !desc.valid ()) return false;\n"
        "    if ((c == Command::WriteVolatile) != bool (writeSource)) return false;\n"
        "    if (c == Command::Read || c == Command::WriteVolatile) {\n"
        "      if (!blocks || blocks > Max / NuwaData::Block || lba > UINT32_MAX ||\n"
        "          blocks - 1 > UINT32_MAX - lba) return false;\n"
        "    } else if (blocks != 1 || lba > UINT32_MAX) {\n"
        "      return false;\n"
        "    }\n"
        "    const unsigned n = length (c, block, blocks);\n"
        "    uint32_t *utrd = reinterpret_cast<uint32_t *> (virt);\n"
        "    uint8_t *ucd = virt + kUcdOffset;\n"
        "    uint32_t *ucdWords = reinterpret_cast<uint32_t *> (ucd);\n"
        "    for (unsigned i = 0; i < 8; ++i) utrd[i] = 0;\n"
        "    for (unsigned i = 0; i < (kPrdtOffset + 32) / 4; ++i) ucdWords[i] = 0;\n"
        "    const uint64_t ucdPhys = pa + kUcdOffset;\n"
        "    utrd[0] = 0x10000000U | (n ? (writeSource ? 1U : 2U) << 25 : 0);\n"
        "    utrd[2] = 0x0fU;\n"
        "    utrd[4] = uint32_t (ucdPhys);\n"
        "    utrd[5] = uint32_t (ucdPhys >> 32);\n"
        "    utrd[6] = (512U >> 2) | ((kRspOffset >> 2) << 16);\n"
        "    const unsigned prdCount = n ? ((n + 262143U) / 262144U) : 0U;\n"
        "    utrd[7] = prdCount | ((kPrdtOffset >> 2) << 16);\n"
        "    if (n) {\n"
        "      uint32_t *prd = reinterpret_cast<uint32_t *> (ucd + kPrdtOffset);\n"
        "      unsigned rem = n, off = 0;\n"
        "      for (unsigned idx = 0; idx < prdCount; ++idx) {\n"
        "        const unsigned seg = rem > 262144U ? 262144U : rem;\n"
        "        const uint64_t dataPhys = pa + Data + off;\n"
        "        prd[idx * 4 + 0] = uint32_t (dataPhys);\n"
        "        prd[idx * 4 + 1] = uint32_t (dataPhys >> 32);\n"
        "        prd[idx * 4 + 2] = 0;\n"
        "        prd[idx * 4 + 3] = seg - 1;\n"
        "        off += seg;\n"
        "        rem -= seg;\n"
        "      }\n"
        "    }\n"
        "    ucd[0] = (c == Command::Query || c == Command::QueryDesc) ? 0x16 : 0x01;\n"
        "    ucd[1] = n ? (writeSource ? 0x20 : 0x40) : 0;\n"
        "    ucd[2] = uint8_t (lun (c, readLun));\n"
        "    ucd[3] = uint8_t (tag);\n"
        "    put32 (ucd + 12, n);\n"
        "    switch (c) {\n"
        "      case Command::Capacity:\n"
        "        ucd[16] = 0x25;\n"
        "        break;\n"
        "      case Command::Read:\n"
        "        ucd[16] = 0x28;\n"
        "        put32 (ucd + 18, uint32_t (lba));\n"
        "        ucd[23] = uint8_t (blocks >> 8);\n"
        "        ucd[24] = uint8_t (blocks);\n"
        "        break;\n"
        "      case Command::WriteVolatile: {\n"
        "        uint8_t cdb[10];\n"
        "        NuwaData::write10 (cdb, uint32_t (lba), uint8_t (blocks));\n"
        "        cdb[1] = 0; // V1-NODUR: no FUA\n"
        "        memcpy (ucd + 16, cdb, sizeof cdb);\n"
        "        memcpy (virt + Data, writeSource, n);\n"
        "        break;\n"
        "      }\n"
        "      case Command::Sense:\n"
        "        ucd[16] = 0x03;\n"
        "        ucd[20] = 18;\n"
        "        break;\n"
        "      case Command::ModeSense:\n"
        "        memcpy (ucd + 16, NuwaUfsDesc::ModeCdb, sizeof NuwaUfsDesc::ModeCdb);\n"
        "        break;\n"
        "      case Command::QueryDesc:\n"
        "        return NuwaUfsDesc::encode (desc, ucd);\n"
        "      case Command::Query:\n"
        "        ucd[5] = 0x01;\n"
        "        ucd[12] = 0x03;\n"
        "        ucd[13] = 0x02;\n"
        "        break;\n"
        "    }\n"
        "    return true;\n"
        "  }\n"
        "  static bool fastGuard (const UfsHost &hw, const State &s) {\n"
        "    if (!hw.hc || !hw.virt || hw.poisoned || s.quarantined ||\n"
        "        !s.setup.dma || hw.phys != s.setup.dma) return false;\n"
        "    if (read32 (hw.hc, 0x58) || (read32 (hw.hc, 0x20) & kUfsFatalStatus)) return false;\n"
        "    return true;\n"
        "  }\n"
        "  static End issue (UfsHost &hw, State &s, Command c, const uint8_t *writeSource = nullptr) {\n"
        "    const bool isHotRead = (c == Command::Read) && ((++s.readGuardCounter & 0xFFU) != 0U);\n"
        "    if (s.quarantined || !(isHotRead ? fastGuard (hw, s) : guard (hw, s))) {\n"
        "      s.quarantined = true;\n"
        "      hw.poisoned = true;\n"
        "      hw.ready = false;\n"
        "      return End::Guard;\n"
        "    }\n"
        "    s.tag = s.tag == 255 ? 1 : uint8_t (s.tag + 1);\n"
        "    s.command = c;\n"
        "    s.status = 0;\n"
        "    s.residual = 0;\n"
        "    s.returned = 0;\n"
        "    s.sense = 0;\n"
        "    s.queryResult = 0;\n"
        "    s.poll = {};\n"
        "    s.finaldb = 0;\n"
        "    const uint64_t lba = (c == Command::Read || c == Command::WriteVolatile) ? s.readLba : 0;\n"
        "    const unsigned blocks = (c == Command::Read || c == Command::WriteVolatile) ? s.readBlocks : 1;\n"
        "    if (!encode (hw.virt, hw.phys, c, s.tag, s.block, lba, blocks, writeSource, s.desc, s.readLun)) {\n"
        "      s.quarantined = true;\n"
        "      hw.poisoned = true;\n"
        "      hw.ready = false;\n"
        "      return End::Capacity;\n"
        "    }\n"
        "    const uint32_t dataBytes = length (c, s.block, blocks);\n"
        "    const bool toHost = !writeSource && dataBytes != 0;\n"
        "    gRootDiagnostic.command++;\n"
        "    gRootDiagnostic.type = hw.virt[kUcdOffset];\n"
        "    gRootDiagnostic.lun = hw.virt[kUcdOffset + 2];\n"
        "    gRootDiagnostic.opcode = hw.virt[kUcdOffset + (gRootDiagnostic.type == 1 ? 16 : 12)];\n"
        "    gRootDiagnostic.scsi = 0xffff;\n"
        "    gRootDiagnostic.response = 0;\n"
        "    gRootDiagnostic.protocol = 0;\n"
        "    gRootDiagnostic.residual = 0;\n"
        "    gRootDiagnostic.sense = 0;\n"
        "    cacheCivac (hw.virt, 64);\n"
        "    cacheCivac (hw.virt + kUcdOffset, 64);\n"
        "    if (dataBytes) cacheCivac (hw.virt + kUcdOffset + kPrdtOffset, 64);\n"
        "    cacheInvalidate (hw.virt + kUcdOffset + kRspOffset, 512);\n"
        "    if (dataBytes && !toHost) {\n"
        "      cacheCivac (hw.virt + kDataOffset, dataBytes);\n"
        "    }\n"
        "    if (!isHotRead && !guard (hw, s)) {\n"
        "      s.quarantined = true;\n"
        "      hw.poisoned = true;\n"
        "      hw.ready = false;\n"
        "      return End::Guard;\n"
        "    }\n"
        "    hostWrite (0x20, 1);\n"
        "    HardwareTransferPort port;\n"
        "    const uint32_t timeoutUs = (c == Command::WriteVolatile) ? 2000000U : 1000000U;\n"
        "    clock_interval_to_deadline (timeoutUs, kMicrosecondScale, &port.deadline);\n"
        "    hostWrite (0x58, 1);\n"
        "    const UfsTransferEnd pollEnd = pollUfsTransfer (port, s.poll);\n"
        "    gRootDiagnostic.polls = s.poll.polls;\n"
        "    gRootDiagnostic.dbSeen = s.poll.doorbellSeen;\n"
        "    gRootDiagnostic.isSeen = s.poll.interruptSeen;\n"
        "    gRootDiagnostic.ocs = s.poll.ocs;\n"
        "    s.finaldb = read32 (hw.hc, 0x58);\n"
        "    const uint32_t finalIs = read32 (hw.hc, 0x20);\n"
        "    s.poll.interruptSeen |= finalIs;\n"
        "    if (pollEnd != UfsTransferEnd::Completed || (s.poll.doorbellSeen & ~1U) ||\n"
        "        s.finaldb || s.poll.ocs || (finalIs & kUfsFatalStatus)) {\n"
        "      s.quarantined = true;\n"
        "      hw.poisoned = true;\n"
        "      hw.ready = false;\n"
        "      recordTransport (pollEnd == UfsTransferEnd::Timeout ? kIOReturnTimeout : kIOReturnIOError, s.poll.ocs);\n"
        "      return End::Transport;\n"
        "    }\n"
        "    cacheInvalidate (hw.virt + kUcdOffset + kRspOffset, 512);\n"
        "    if (toHost) cacheInvalidate (hw.virt + kDataOffset, dataBytes);\n"
        "    const volatile uint8_t *rsp = hw.virt + kUcdOffset + kRspOffset;\n"
        "    gRootDiagnostic.response = be32 (rsp);\n"
        "    const End end = response (s, rsp);\n"
        "    if (end == End::Success) {\n"
        "      s.returned = (s.command == Command::Read ? s.block * s.readBlocks :\n"
        "                    length (s.command, s.block, s.readBlocks)) - s.residual;\n"
        "      gRootDiagnostic.scsi = s.status;\n"
        "      gRootDiagnostic.residual = s.residual;\n"
        "      gRootDiagnostic.result = static_cast<uint32_t> (kIOReturnSuccess);\n"
        "      return End::Success;\n"
        "    }\n"
        "    if (end == End::Scsi || end == End::QueryError) {\n"
        "      gRootDiagnostic.scsi = (uint32_t (rsp[6]) << 8) | rsp[7];\n"
        "      gRootDiagnostic.residual = s.residual;\n"
        "      gRootDiagnostic.sense = s.sense;\n"
        "      gRootDiagnostic.result = static_cast<uint32_t> (kIOReturnNotReady);\n"
        "      return end;\n"
        "    }\n"
        "    s.quarantined = true;\n"
        "    hw.poisoned = true;\n"
        "    hw.ready = false;\n"
        "    gRootDiagnostic.scsi = (uint32_t (rsp[6]) << 8) | rsp[7];\n"
        "    gRootDiagnostic.residual = s.residual;\n"
        "    gRootDiagnostic.result = static_cast<uint32_t> (kIOReturnIOError);\n"
        "    return end;\n"
        "  }\n"
        "}\n\n"
        "namespace RootReadSession {\n"
        "  static bool media (const CombinedRead::State &s, unsigned lun) {\n"
        "    return lun == 0 && s.block == NuwaData::Block && s.blocks >= 4 &&\n"
        "           s.blocks - 1 <= UINT32_MAX && s.blocks <= UINT64_MAX / s.block &&\n"
        "           s.capacity == s.blocks * s.block;\n"
        "  }\n"
        "  static bool span (const CombinedRead::State &s, unsigned lun, uint64_t lba, unsigned blocks) {\n"
        "    return media (s, lun) && blocks && blocks <= CombinedRead::Max / s.block &&\n"
        "           lba < s.blocks && blocks <= s.blocks - lba &&\n"
        "           lba <= UINT32_MAX && blocks - 1 <= UINT32_MAX - lba;\n"
        "  }\n"
        "}\n\n"
        "static CombinedRead::State combined_state;\n"
        '#include "RetainedRead.inc"\n'
        '#include "RootCommands.h"\n'
    )
    text = replace_exact(
        text,
        '#include "RootQueue.h"\n\n#include "RootCommands.h"\n',
        combined_glue,
        "NativeUfs.cpp CombinedRead/RetainedRead glue",
    )
    text = replace_exact(
        text,
        "  smmuBypassStream (0x60, gHost.smmuMap, report, gHost.phys, kDmaBytes);\n",
        "  smmuBypassStream (0x60, gHost.smmuMap, report, gHost.phys, kDmaBytes, &combined_state.setup.smmu);\n",
        "NativeUfs.cpp smmuBypassStream call",
    )
    text = replace_exact(
        text,
        "    if (hostScsi (0, tur, 6, false, 0, 200000, &scsi) == kIOReturnSuccess) {\n"
        "      gHost.ready = true;\n"
        "      return true;\n"
        "    }\n",
        "    if (hostScsi (0, tur, 6, false, 0, 200000, &scsi) == kIOReturnSuccess) {\n"
        "      combined_state.setup.dma = gHost.phys;\n"
        "      combined_state.setup.utmrRsr = read32 (gHost.hc, 0x80);\n"
        "      if (CombinedRead::issue (combined_hardware, combined_state, CombinedRead::Command::Capacity) != CombinedRead::End::Success ||\n"
        "          combined_state.returned != 8) {\n"
        "        gHost.ready = false;\n"
        '        *why = "LUN 0 capacity";\n'
        "        return false;\n"
        "      }\n"
        "      const uint32_t capLast = getBe32 (gHost.virt + kDataOffset);\n"
        "      const uint32_t capBlock = getBe32 (gHost.virt + kDataOffset + 4);\n"
        "      if (capBlock != NuwaData::Block || capLast < 3) {\n"
        "        gHost.ready = false;\n"
        '        *why = "LUN 0 geometry";\n'
        "        return false;\n"
        "      }\n"
        "      combined_state.block = capBlock;\n"
        "      combined_state.blocks = uint64_t (capLast) + 1;\n"
        "      combined_state.capacity = combined_state.blocks * capBlock;\n"
        "      if (!RootReadSession::media (combined_state, 0)) {\n"
        "        gHost.ready = false;\n"
        '        *why = "LUN 0 capacity range";\n'
        "        return false;\n"
        "      }\n"
        "      gHost.ready = true;\n"
        "      return true;\n"
        "    }\n",
        "NativeUfs.cpp hostBringUp capacity",
    )
    text = replace_exact(
        text,
        "StoreGeometry gStoreGeometry;\n"
        "uint64_t gStoreRegionFirst, gStoreRegionBlocks;\n",
        "StoreGeometry gStoreGeometry;\n"
        "static NuwaData::GptIdentity nuwaDataIdentity = "
        "{61850624, 6, 61850618, 3110976, 61850618, " + guids + "};\n",
        "NativeUfs.cpp nuwaDataIdentity",
    )
    text = replace_exact(
        text,
        "uint64_t gLogRegionFirst, gLogRegionBlocks;\n",
        "",
        "NativeUfs.cpp gLogRegion",
    )
    store_start_marker = "static uint64_t reserveBlocks (void)"
    store_end_marker = "// ---- Read-only access to other partitions, by GPT name"
    if text.count(store_start_marker) != 1 or text.count(store_end_marker) != 1:
        raise ValueError("NativeUfs.cpp RetainedPersist splice anchor changed")
    s_idx = text.index(store_start_marker)
    e_idx = text.index(store_end_marker, s_idx)
    text = text[:s_idx] + '}\n\n#include "RetainedPersist.inc"\n\n' + text[e_idx:]

    text = replace_exact(
        text,
        "  struct vr_view verified = {};\n"
        "  vm_offset_t verifiedStorage = 0;\n"
        "  vm_size_t verifiedStorageBytes = 0;\n"
        "  bool configureVerification ();\n",
        "  struct vr_view verified = {};\n"
        "  vm_offset_t verifiedStorage = 0;\n"
        "  vm_size_t verifiedStorageBytes = 0;\n"
        "  uint64_t *verifiedBitmap = nullptr;\n"
        "  uint64_t verifiedWords = 0;\n"
        "  bool configureVerification ();\n",
        "NativeUfsBlock verifiedBitmap fields",
    )
    text = replace_exact(
        text,
        "  // Reads are served only after each 4096-byte integrity block verifies against the owner-signed\n"
        "  // policy; without a matching policy the device is never published.\n"
        "  return configureVerification ();\n",
        "  // Reads are served only after each 4096-byte integrity block verifies against the owner-signed\n"
        "  // policy; without a matching policy the device is never published.\n"
        "  if (!configureVerification ()) return false;\n"
        "  const uint64_t total4k = (bytes + 4095ULL) / 4096ULL;\n"
        "  if (total4k > 0 && total4k <= (1ULL << 24)) {\n"
        "    verifiedWords = (total4k + 63ULL) / 64ULL;\n"
        "    verifiedBitmap = static_cast<uint64_t *> (IOMallocZeroData (verifiedWords * sizeof (uint64_t)));\n"
        "    if (!verifiedBitmap) verifiedWords = 0;\n"
        "  }\n"
        "  return true;\n",
        "NativeUfsBlock verifiedBitmap alloc",
    )
    text = replace_exact(
        text,
        "    const vr_view *view;\n"
        "#endif\n"
        "    void lock () { IOLockLock (mutex); }\n"
        "    void unlock () { IOLockUnlock (mutex); }\n"
        "    IOReturn read (uint64_t lba, uint32_t blocks, void *out) {\n"
        "      uint64_t t0 = timerTicks ();\n"
        "      IOReturn r = hostRead4k (0, lba, blocks, out);\n"
        "      __atomic_fetch_add (&native_ufs_read_ticks, timerTicks () - t0, __ATOMIC_RELAXED);\n"
        "      return r;\n"
        "    }\n"
        "    IOReturn verify (uint64_t index, const void *data, size_t length) {\n"
        "#if defined(NATIVE_VERIFIED_BLOCK) && NATIVE_VERIFIED_BLOCK\n"
        "      uint64_t t0 = timerTicks ();\n"
        "      int status = vr_verify_block (view, index, data, length, &vr_xnu_crypto);\n"
        "      __atomic_fetch_add (&native_ufs_verify_ticks, timerTicks () - t0, __ATOMIC_RELAXED);\n"
        "      if (status != VR_OK) {\n"
        "        gRootDiagnostic.stage = \"read block integrity\";\n"
        "        gRootDiagnostic.verify = static_cast<uint32_t> (status);\n"
        "        __atomic_fetch_add (&native_ufs_integrity_failures, 1, __ATOMIC_RELAXED);\n"
        "        return kIOReturnNotPrivileged;\n"
        "      }\n"
        "      __atomic_fetch_add (&native_ufs_verified_blocks, 1, __ATOMIC_RELAXED);\n",
        "    const vr_view *view;\n"
        "    uint64_t *vbm;\n"
        "    uint64_t vbmWords;\n"
        "#endif\n"
        "    void lock () { IOLockLock (mutex); }\n"
        "    void unlock () { IOLockUnlock (mutex); }\n"
        "    IOReturn read (uint64_t lba, uint32_t blocks, void *out) {\n"
        "      uint64_t t0 = timerTicks ();\n"
        "      IOReturn r = hostRead4k (0, lba, blocks, out);\n"
        "      __atomic_fetch_add (&native_ufs_read_ticks, timerTicks () - t0, __ATOMIC_RELAXED);\n"
        "      return r;\n"
        "    }\n"
        "    IOReturn verify (uint64_t index, const void *data, size_t length) {\n"
        "#if defined(NATIVE_VERIFIED_BLOCK) && NATIVE_VERIFIED_BLOCK\n"
        "      const uint64_t widx = index >> 6;\n"
        "      const uint64_t wbit = 1ULL << (index & 63ULL);\n"
        "      if (vbm && widx < vbmWords && (__atomic_load_n (&vbm[widx], __ATOMIC_ACQUIRE) & wbit)) {\n"
        "        return kIOReturnSuccess;\n"
        "      }\n"
        "      uint64_t t0 = timerTicks ();\n"
        "      int status = vr_verify_block (view, index, data, length, &vr_xnu_crypto);\n"
        "      __atomic_fetch_add (&native_ufs_verify_ticks, timerTicks () - t0, __ATOMIC_RELAXED);\n"
        "      if (status != VR_OK) {\n"
        "        gRootDiagnostic.stage = \"read block integrity\";\n"
        "        gRootDiagnostic.verify = static_cast<uint32_t> (status);\n"
        "        __atomic_fetch_add (&native_ufs_integrity_failures, 1, __ATOMIC_RELAXED);\n"
        "        return kIOReturnNotPrivileged;\n"
        "      }\n"
        "      if (vbm && widx < vbmWords) {\n"
        "        __atomic_or_fetch (&vbm[widx], wbit, __ATOMIC_RELEASE);\n"
        "      }\n"
        "      __atomic_fetch_add (&native_ufs_verified_blocks, 1, __ATOMIC_RELAXED);\n",
        "NativeUfsBlock verifiedBitmap check/set",
    )
    text = replace_exact(
        text,
        "  } operations = { windowLock, buffer\n"
        "#if defined(NATIVE_VERIFIED_BLOCK) && NATIVE_VERIFIED_BLOCK\n"
        "    , &verified\n"
        "#endif\n"
        "  };\n",
        "  } operations = { windowLock, buffer\n"
        "#if defined(NATIVE_VERIFIED_BLOCK) && NATIVE_VERIFIED_BLOCK\n"
        "    , &verified, verifiedBitmap, verifiedWords\n"
        "#endif\n"
        "  };\n",
        "NativeUfsBlock verifiedBitmap pass",
    )
    text = replace_exact(
        text,
        "  if (verifiedStorage) {\n"
        "    kmem_free (kernel_map, verifiedStorage, verifiedStorageBytes);\n"
        "    verifiedStorage = 0;\n"
        "  }\n",
        "  if (verifiedBitmap) {\n"
        "    IOFreeData (verifiedBitmap, verifiedWords * sizeof (uint64_t));\n"
        "    verifiedBitmap = nullptr;\n"
        "    verifiedWords = 0;\n"
        "  }\n"
        "  if (verifiedStorage) {\n"
        "    kmem_free (kernel_map, verifiedStorage, verifiedStorageBytes);\n"
        "    verifiedStorage = 0;\n"
        "  }\n",
        "NativeUfsBlock verifiedBitmap free",
    )

    text = replace_exact(
        text,
        '  PE_parse_boot_argn ("sheng-dpu-scanout", &scanout, sizeof (scanout));\n',
        '  if (!PE_parse_boot_argn ("dpu-scanout", &scanout, sizeof (scanout)))\n'
        '    PE_parse_boot_argn ("sheng-dpu-scanout", &scanout, sizeof (scanout));\n',
        "NativeUfs.cpp dpu-scanout boot-arg",
    )
    text = replace_exact(
        text,
        "  if (!gHost.ready || !name || !lun || !first || !blocks) return 0;\n",
        "  if (!name || !lun || !first || !blocks || !retainedReadySnapshot ()) return 0;\n",
        "NativeUfs.cpp native_ufs_part_find",
    )
    text = replace_exact(
        text,
        "  if (!gHost.ready || !dst || !blocks || lun > 5) return 0;\n",
        "  if (!dst || !blocks || lun > 5 || !retainedReadySnapshot ()) return 0;\n",
        "NativeUfs.cpp native_ufs_part_read",
    )

    log_start_marker = "// ---- Diagnostic log window (sheng-log=1)"
    log_end_marker = "// One read-only window of the root image"
    if text.count(log_start_marker) != 1 or text.count(log_end_marker) != 1:
        raise ValueError("NativeUfs.cpp log/gpt_check anchor changed")
    l_idx = text.index(log_start_marker)
    g_idx = text.index(log_end_marker, l_idx)
    disabled_log_and_gpt = (
        'extern "C" int native_ufs_log_open (uint64_t *, uint64_t *, const char **why)\n'
        "{\n"
        '  if (why) *why = "UFS diagnostics disabled";\n'
        "  return 0;\n"
        "}\n"
        'extern "C" int native_ufs_log_write (uint64_t, uint32_t, const void *) { return 0; }\n'
        'extern "C" uint64_t native_ufs_export_blocks (void) { return 0; }\n'
        'extern "C" int native_ufs_export_write (uint64_t, uint32_t, const void *) { return 0; }\n'
        'extern "C" int native_ufs_log_sync (void) { return 0; }\n'
        'extern "C" int native_ufs_log_panic (void) { return 0; }\n\n'
        "// Snapshot only: successful root layout qualification already checked GPT.\n"
        "// Publish before the block services. This is not a fresh media observation.\n"
        'extern "C" unsigned native_ufs_store_gpt_check (void)\n'
        "{\n"
        "  return gStoreGeometry.valid ? 0 : 1;\n"
        "}\n\n"
    )
    text = text[:l_idx] + disabled_log_and_gpt + text[g_idx:]
    text = replace_exact(
        text,
        "        sig[index][0] = le32 (gScratch + 512);\n"
        "        sig[index][1] = le32 (gScratch + 516);\n",
        "        sig[index][0] = NuwaData::le32 (gScratch + 512);\n"
        "        sig[index][1] = NuwaData::le32 (gScratch + 516);\n",
        "NativeUfs.cpp probe 11 le32",
    )
    text = replace_exact(
        text,
        "bool NativeUfsBlock::start (IOService *provider)\n"
        "{\n"
        "  if (!bounce || !windowLock || !IOBlockStorageDevice::start (provider)) {\n"
        "    return false;\n"
        "  }\n"
        "  online = true;\n"
        "  registerService ();\n"
        "  return true;\n"
        "}\n",
        "bool NativeUfsBlock::start (IOService *provider)\n"
        "{\n"
        "  if (!bounce || !windowLock || !IOBlockStorageDevice::start (provider)) {\n"
        "    return false;\n"
        "  }\n"
        "  OSDictionary *characteristics = OSDictionary::withCapacity (1);\n"
        "  OSString *medium = OSString::withCString (\"Solid State\");\n"
        "  if (characteristics && medium && characteristics->setObject (\"Medium Type\", medium)) {\n"
        "    setProperty (\"Device Characteristics\", characteristics);\n"
        "  }\n"
        "  OSSafeReleaseNULL (medium);\n"
        "  OSSafeReleaseNULL (characteristics);\n"
        "  static const struct { const char *key; uint64_t value; } kReadLimits[] = {\n"
        "    {\"IOMaximumBlockCountRead\", (4ull << 20) / 512},\n"
        "    {\"IOMaximumByteCountRead\", 4ull << 20},\n"
        "    {\"IOMaximumSegmentCountRead\", (4ull << 20) / 4096},\n"
        "  };\n"
        "  for (const auto &limit : kReadLimits) {\n"
        "    if (OSNumber *number = OSNumber::withNumber (limit.value, 64)) { setProperty (limit.key, number); number->release (); }\n"
        "  }\n"
        "  online = true;\n"
        "  registerService ();\n"
        "  return true;\n"
        "}\n",
        "NativeUfsBlock::start SSD and 4 MiB read limits",
    )
    if any(forbidden in text for forbidden in ("WriteFua", "SyncCache", "hostWrite4k", "hostSyncCache")):
        raise ValueError("NativeUfs.cpp retained splice left forbidden write/sync symbol")
    ufs_cpp.write_text(text)
    return guids



def sha256(path):
    with path.open("rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest()


def load_mod(name, path):
    spec = importlib.util.spec_from_file_location(name, path)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def cflags_common(sdk, xnu_src, storage_hdr):
    return [
        "-target", "arm64-apple-ios16.0",
        "-arch", "arm64",
        "-isysroot", str(sdk),
        "-mkernel", "-ffreestanding", "-fno-builtin", "-fno-stack-check",
        "-DKERNEL=1", "-DKERNEL_PRIVATE=1", "-DBUILDKERNEL=1",
        "-I", str(sdk / "System/Library/Frameworks/Kernel.framework/PrivateHeaders"),
        "-I", str(sdk / "System/Library/Frameworks/Kernel.framework/Headers"),
        "-I", str(sdk / "usr/local/include"),
        "-I", str(sdk / "usr/include"),
        "-I", str(xnu_src / "EXTERNAL_HEADERS"),
        "-I", str(storage_hdr),
        "-Wno-deprecated-declarations",
    ]


def write_bindings_asm(path, symbols):
    lines = ["// Generated donor symbol bindings"]
    for sym, addr in sorted(symbols.items()):
        lines.append(f".globl {sym}")
        lines.append(f".set {sym}, 0x{addr:x}")
    path.write_text("\n".join(lines) + "\n")


def late_transform(src, dst, init_name):
    """Globalize one local static initializer and empty __mod_init_func."""
    prelink_dir = str(BASE / "kits/XnuPrelink")
    if prelink_dir not in sys.path:
        sys.path.insert(0, prelink_dir)
    import native_prelink as np

    blob = bytearray(src.read_bytes())
    info = np.macho(bytes(blob))
    sym_at = next(at for cmd, at, _ in info["commands"] if cmd == 2)
    dysym_at = next(at for cmd, at, _ in info["commands"] if cmd == 0x0b)
    symoff, nsyms, stroff, strsize = struct.unpack_from("<4I", blob, sym_at + 8)
    d = struct.unpack_from("<18I", blob, dysym_at + 8)
    ilocalsym, nlocalsym, iextdefsym, nextdefsym = d[0], d[1], d[2], d[3]
    strings = bytes(blob[stroff:stroff + strsize])

    init_idx = None
    for idx in range(nsyms):
        ix = struct.unpack_from("<I", blob, symoff + idx * 16)[0]
        end = strings.find(b"\0", ix)
        if end >= 0 and strings[ix:end].decode() == init_name:
            init_idx = idx
            break
    if init_idx is None:
        raise ValueError(f"Static initializer {init_name} missing from {src}")
    init_kind = blob[symoff + init_idx * 16 + 4]
    if init_kind & 0x01:
        raise ValueError(f"Static initializer {init_name} is already external in {src}")
    if nlocalsym == 0 or not (ilocalsym <= init_idx < ilocalsym + nlocalsym) or iextdefsym != ilocalsym + nlocalsym:
        raise ValueError(f"Static initializer {init_name} not inside expected local partition in {src}")

    mod_init_secs = [
        sec for seg in info["segments"] for sec in seg["sections"]
        if sec["name"] == "__mod_init_func"
    ]
    if len(mod_init_secs) != 1:
        raise ValueError(f"Expected 1 __mod_init_func section in {src}, got {len(mod_init_secs)}")
    mod_sec = mod_init_secs[0]
    mod_reloff, mod_nrel = struct.unpack_from("<2I", blob, mod_sec["command_offset"] + 56)
    if mod_nrel != 1:
        raise ValueError(f"Expected 1 relocation in __mod_init_func of {src}, got {mod_nrel}")
    mod_bits = struct.unpack_from("<I", blob, mod_reloff + 4)[0]
    if not ((mod_bits >> 27) & 1) or (mod_bits & 0xffffff) != init_idx:
        raise ValueError(f"__mod_init_func relocation does not target {init_name} in {src}")

    swap_idx = ilocalsym + nlocalsym - 1
    if init_idx != swap_idx:
        a = blob[symoff + init_idx * 16:symoff + init_idx * 16 + 16]
        b = blob[symoff + swap_idx * 16:symoff + swap_idx * 16 + 16]
        blob[symoff + init_idx * 16:symoff + init_idx * 16 + 16] = b
        blob[symoff + swap_idx * 16:symoff + swap_idx * 16 + 16] = a
        for seg in info["segments"]:
            for sec in seg["sections"]:
                rel_off, nrel = struct.unpack_from("<2I", blob, sec["command_offset"] + 56)
                for r in range(nrel):
                    r_off = rel_off + r * 8
                    bits = struct.unpack_from("<I", blob, r_off + 4)[0]
                    if (bits >> 27) & 1:
                        sym_i = bits & 0xffffff
                        if sym_i == init_idx:
                            struct.pack_into("<I", blob, r_off + 4, (bits & ~0xffffff) | swap_idx)
                        elif sym_i == swap_idx:
                            struct.pack_into("<I", blob, r_off + 4, (bits & ~0xffffff) | init_idx)
        init_idx = swap_idx

    kind_off = symoff + init_idx * 16 + 4
    blob[kind_off] |= 0x01
    struct.pack_into("<I", blob, dysym_at + 8 + 4, nlocalsym - 1)
    struct.pack_into("<I", blob, dysym_at + 8 + 8, iextdefsym - 1)
    struct.pack_into("<I", blob, dysym_at + 8 + 12, nextdefsym + 1)

    struct.pack_into("<2Q", blob, mod_sec["command_offset"] + 32, 0, 0)
    struct.pack_into("<2I", blob, mod_sec["command_offset"] + 48, 0, 0)
    struct.pack_into("<2I", blob, mod_sec["command_offset"] + 56, 0, 0)
    struct.pack_into("<I", blob, mod_sec["command_offset"] + 64, 0)
    dst.write_bytes(bytes(blob))
    return dst


def inject_boot_progress_hooks(text, diag_sb=False):
    """Add real post-event exit/critical-paint and sync-draw hooks to BootProgress.c."""
    state_anchor = "static char build_tag[32];\nconst char *boot_progress_tag(void) { return build_tag; }\n"
    if text.count(state_anchor) != 1:
        raise ValueError("BootProgress.c state anchor changed")
    hooks = (
        state_anchor +
        "\nextern int nuwa_data_mount_summary(char *, size_t) __attribute__((weak_import));\n"
        "extern volatile uint32_t nuwa_pid1_present __attribute__((weak_import));\n"
        "extern volatile uint32_t nuwa_pid1_state __attribute__((weak_import));\n"
        "extern volatile uint64_t nuwa_sb_public __attribute__((weak_import));\n"
        "extern volatile int32_t nuwa_reboot_pid __attribute__((weak_import));\n"
        "extern char nuwa_reboot_comm[17] __attribute__((weak_import));\n"
        "extern volatile uint32_t nuwa_aks_state __attribute__((weak_import));\n"
        "extern volatile uint32_t nuwa_aks_opens __attribute__((weak_import));\n"
        "extern volatile uint32_t nuwa_aks_ring_selector[4] __attribute__((weak_import));\n"
        "extern volatile int32_t nuwa_aks_ring_result[4] __attribute__((weak_import));\n"
        "extern volatile uint32_t nuwa_aks_ring_count __attribute__((weak_import));\n"
        "static volatile uint64_t bp_post_parent;\n"
        "static struct {\n"
        "  unsigned valid, pid, status, ns;\n"
        "  int ppid;\n"
        "  char comm[17];\n"
        "} bp_critical;\n"
        "static volatile unsigned bp_critical_valid;\n"
        "struct bp_r35_exit { unsigned pid, sig, count; uint64_t code; char comm[17]; };\n"
        "static struct { unsigned count; struct bp_r35_exit entries[4]; } bp_r35_ring;\n"
        "static void bp_r35_ring_note(int pid, const char *name, int status, unsigned ns, uint64_t code) {\n"
        "  unsigned sig = (unsigned)status & 127u;\n"
        "  if (!sig && !ns) return;\n"
        "  const char *c = (name && name[0]) ? name : \"?\";\n"
        "  for (unsigned i = 0; i < bp_r35_ring.count && i < 4; ++i) {\n"
        "    if (bp_r35_ring.entries[i].pid == (unsigned)pid && bp_r35_ring.entries[i].sig == sig &&\n"
        "        !strncmp(bp_r35_ring.entries[i].comm, c, 16)) {\n"
        "      if (bp_r35_ring.entries[i].count < 65535u) ++bp_r35_ring.entries[i].count;\n"
        "      bp_r35_ring.entries[i].code = code;\n"
        "      return;\n"
        "    }\n"
        "  }\n"
        "  for (unsigned i = 3; i > 0; --i) bp_r35_ring.entries[i] = bp_r35_ring.entries[i - 1];\n"
        "  bp_r35_ring.entries[0].pid = (unsigned)pid;\n"
        "  bp_r35_ring.entries[0].sig = sig;\n"
        "  bp_r35_ring.entries[0].count = 1u;\n"
        "  bp_r35_ring.entries[0].code = code;\n"
        "  strlcpy(bp_r35_ring.entries[0].comm, c, sizeof bp_r35_ring.entries[0].comm);\n"
        "  if (bp_r35_ring.count < 4u) ++bp_r35_ring.count;\n"
        "}\n"
        "void boot_progress_exit_parent(int pid, int ppid) {\n"
        "  __atomic_store_n(&bp_post_parent, ((uint64_t)(uint32_t)pid << 32) | (uint32_t)ppid, __ATOMIC_RELEASE);\n"
        "}\n"
        "void boot_progress_critical_capture(int pid, const char *name, int status, unsigned ns, uint64_t code, int ppid) {\n"
        "  (void)code;\n"
        "  bp_critical.valid = 1;\n"
        "  bp_critical.pid = (unsigned)pid;\n"
        "  bp_critical.ppid = ppid;\n"
        "  bp_critical.status = (unsigned)status;\n"
        "  bp_critical.ns = ns;\n"
        "  strlcpy(bp_critical.comm, name ? name : \"?\", sizeof bp_critical.comm);\n"
        "  __atomic_store_n(&bp_critical_valid, 1, __ATOMIC_RELEASE);\n"
        "}\n"
    )
    if diag_sb:
        hooks += (
            "\nextern volatile uint64_t nuwa_bbd_public __attribute__((weak_import));\n"
            "extern volatile uint64_t nuwa_lsd_public __attribute__((weak_import));\n"
            "extern volatile uint64_t nuwa_mcm_public __attribute__((weak_import));\n"
            "extern int nprocs;\n"
            "extern volatile uint64_t nuwa_diag_sb_epoch __attribute__((weak_import));\n"
            "extern volatile uint64_t nuwa_wc_epoch __attribute__((weak_import));\n"
            "extern volatile uint32_t nuwa_wc_banner_visible __attribute__((weak_import));\n"
            "extern volatile uint32_t nuwa_container_ready __attribute__((weak_import));\n"
            "extern void nuwa_madf_worker(void) __attribute__((weak_import));\n"
            "extern void nuwa_sbu_worker(void) __attribute__((weak_import));\n"
            "extern uint32_t nuwa_hid_stage __attribute__((weak_import));\n"
            "extern uint32_t nuwa_hid_kbd_first __attribute__((weak_import));\n"
            "extern uint32_t nuwa_hid_rpt_optin __attribute__((weak_import));\n"
            "extern volatile uint32_t nuwa_hid_rpt_ok __attribute__((weak_import));\n"
            "extern volatile uint32_t nuwa_hid_rpt_offline __attribute__((weak_import));\n"
            "extern volatile uint32_t nuwa_hid_rpt_err __attribute__((weak_import));\n"
            "extern volatile int32_t nuwa_hid_rpt_last_err __attribute__((weak_import));\n"
            "extern int32_t nuwa_hid_hss __attribute__((weak_import));\n"
            "extern char nuwa_hid_child_cls[24] __attribute__((weak_import));\n"
            "extern char nuwa_hid_uc_cls[24] __attribute__((weak_import));\n"
            "extern char nuwa_fts_row[120] __attribute__((weak_import));\n"
            "extern void nuwa_diag_sb_worker(void) __attribute__((weak_import));\n"
            "extern unsigned nuwa_diag_sb_rows(char (*)[120], unsigned, unsigned) __attribute__((weak_import));\n"
            "extern unsigned nuwa_waitchain_rows(char (*)[120], unsigned, unsigned) __attribute__((weak_import));\n"
            "extern unsigned nuwa_sbu_rows(char (*)[120], unsigned, unsigned, unsigned) __attribute__((weak_import));\n"
            "extern unsigned nuwa_madf_row(char *, unsigned, unsigned) __attribute__((weak_import));\n"
            "extern unsigned nuwa_dsv_row(char *, size_t) __attribute__((weak_import));\n"
            "extern unsigned nuwa_crash_rows(char (*)[120], unsigned, unsigned) __attribute__((weak_import));\n"
            "extern unsigned nuwa_ark_row(char *, size_t) __attribute__((weak_import));\n"
            "extern unsigned nuwa_ucrt_row(char *, size_t) __attribute__((weak_import));\n"
            "static const char *bp_dsb_stat_name(unsigned st) {\n"
            "  static const char *const names[] = { \"IDL\", \"RUN\", \"SLP\", \"STP\", \"ZMB\" };\n"
            "  return (st >= 1u && st <= 5u) ? names[st - 1u] : \"?\";\n"
            "}\n"
            "static void bp_dsb_fmt_word(uint64_t word, int is_sb, char *out, size_t sz) {\n"
            "  if (!(word & (1ull << 63))) { snprintf(out, sz, \"-\"); return; }\n"
            "  if (!(word & (1ull << 62))) { snprintf(out, sz, \"%s\", is_sb ? \"EXITED\" : \"-\"); return; }\n"
            "  snprintf(out, sz, \"%u:%s\", (unsigned)((word >> 32) & 0x3fffffffu), bp_dsb_stat_name((unsigned)word));\n"
            "}\n"
            "static void bp_dsb_fmt_pid(uint64_t word, char *out, size_t sz) {\n"
            "  if ((word & (1ull << 63)) && (word & (1ull << 62))) {\n"
            "    snprintf(out, sz, \"%u\", (unsigned)((word >> 32) & 0x3fffffffu));\n"
            "  } else {\n"
            "    snprintf(out, sz, \"-\");\n"
            "  }\n"
            "}\n"
            "static void bp_dsb_append_proc(char rows[48][120], unsigned *np, unsigned limit) {\n"
            "  uint64_t sb = (&nuwa_sb_public) ? __atomic_load_n(&nuwa_sb_public, __ATOMIC_ACQUIRE) : 0;\n"
            "  uint64_t bbd = (&nuwa_bbd_public) ? __atomic_load_n(&nuwa_bbd_public, __ATOMIC_ACQUIRE) : 0;\n"
            "  uint64_t lsd = (&nuwa_lsd_public) ? __atomic_load_n(&nuwa_lsd_public, __ATOMIC_ACQUIRE) : 0;\n"
            "  uint64_t mcm = (&nuwa_mcm_public) ? __atomic_load_n(&nuwa_mcm_public, __ATOMIC_ACQUIRE) : 0;\n"
            "  char sb_s[16], bbd_s[16], lsd_s[16], mcm_s[16];\n"
            "  char sb_p[12], bbd_p[12], lsd_p[12], mcm_p[12];\n"
            "  bp_dsb_fmt_word(sb, 1, sb_s, sizeof sb_s);\n"
            "  bp_dsb_fmt_word(bbd, 0, bbd_s, sizeof bbd_s);\n"
            "  bp_dsb_fmt_word(lsd, 0, lsd_s, sizeof lsd_s);\n"
            "  bp_dsb_fmt_word(mcm, 0, mcm_s, sizeof mcm_s);\n"
            "  bp_dsb_fmt_pid(sb, sb_p, sizeof sb_p);\n"
            "  bp_dsb_fmt_pid(bbd, bbd_p, sizeof bbd_p);\n"
            "  bp_dsb_fmt_pid(lsd, lsd_p, sizeof lsd_p);\n"
            "  bp_dsb_fmt_pid(mcm, mcm_p, sizeof mcm_p);\n"
            "  if (*np < limit) {\n"
            "    snprintf(rows[(*np)++], 120, \"SB    %s bbd=%s lsd=%s mcm=%s\", sb_s, bbd_s, lsd_s, mcm_s);\n"
            "  }\n"
            "  if (*np < limit) {\n"
            "    snprintf(rows[(*np)++], 120, \"PROC  n=%d SB=%s bbd=%s lsd=%s mcm=%s\",\n"
            "      nprocs, sb_p, bbd_p, lsd_p, mcm_p);\n"
            "  }\n"
            "}\n"
            "static unsigned bp_dsb_tier(const char *r) {\n"
            "  if (r[0] == ' ') return 0u; /* CRASH/REASON/PANIC continuation rows */\n"
            "  if (!strncmp(r, \"CRASH\", 5) || !strncmp(r, \"PANIC\", 5) || !strncmp(r, \"REASON\", 6) ||\n"
            "      !strncmp(r, \"EXIT\", 4) || !strncmp(r, \"SB    \", 6) || !strncmp(r, \"SB \", 3) ||\n"
            "      !strncmp(r, \"PROC\", 4) || !strncmp(r, \"SHOT\", 4) ||\n"
            "      !strncmp(r, \"T0 \", 3) || !strncmp(r, \"T1 \", 3) || !strncmp(r, \"T2 \", 3) || !strncmp(r, \"T3 \", 3) ||\n"
            "      !strncmp(r, \"DEAD\", 4) || !strncmp(r, \"DT0 \", 4) || !strncmp(r, \"DF0 \", 4) || !strncmp(r, \"DF1 \", 4) ||\n"
            "      !strncmp(r, \"DF2 \", 4) || !strncmp(r, \"DF3 \", 4) ||\n"
            "      !strncmp(r, \"F0 \", 3) || !strncmp(r, \"F1 \", 3) || !strncmp(r, \"F2 \", 3) || !strncmp(r, \"F3 \", 3) ||\n"
            "      !strncmp(r, \"X0 \", 3) || !strncmp(r, \"DX0 \", 4) ||\n"
            "      !strncmp(r, \"GPU1\", 4) || !strncmp(r, \"GPU2\", 4)) return 0u;\n"
            "  if (!strncmp(r, \"CR \", 3) || !strncmp(r, \"CR\\t\", 3)) {\n"
            "    return !strncmp(r, \"CR n=0\", 6) ? 1u : 0u;\n"
            "  }\n"
            "  if (!strncmp(r, \"SBU\", 3) || !strncmp(r, \"SBW\", 3) || !strncmp(r, \"ARK\", 3) ||\n"
            "      !strncmp(r, \"U1 \", 3) || !strncmp(r, \"U2 \", 3) || !strncmp(r, \"U3 \", 3) ||\n"
            "      !strncmp(r, \"LSD\", 3) || !strncmp(r, \"TOUCH\", 5) || !strncmp(r, \"FTS\", 3)) return 1u;\n"
            "  if (!strncmp(r, \"MADF\", 4) || !strncmp(r, \"DSV\", 3) || !strncmp(r, \"UCRT\", 4) ||\n"
            "      !strncmp(r, \"UFS\", 3) || !strncmp(r, \"LOAD\", 4) || !strncmp(r, \"SCHED\", 5)) return 2u;\n"
            "  return 3u;\n"
            "}\n"
            "static int bp_dsb_compact_enabled(void) {\n"
            "  static int bp_compact = -1;\n"
            "  if (bp_compact < 0) {\n"
            "    unsigned v = 1;\n"
            "    PE_parse_boot_argn(\"banner-compact\", &v, sizeof(v));\n"
            "    bp_compact = (v != 0);\n"
            "  }\n"
            "  return bp_compact;\n"
            "}\n"
            "static void bp_dsb_compact(char rows[48][120], unsigned *countp) {\n"
            "  unsigned n = *countp, out = 0u;\n"
            "  int in_crash = 0, in_reason = 0;\n"
            "  for (unsigned i = 0u; i < n; ++i) {\n"
            "    const char *r = rows[i];\n"
            "    int keep = 1;\n"
            "    if (!strncmp(r, \"CRASH\", 5)) { in_crash = 1; in_reason = 0; }\n"
            "    else if (!strncmp(r, \"REASON\", 6)) { in_crash = 0; in_reason = 1; }\n"
            "    else if (r[0] == ' ' && r[1] == ' ' && (in_crash || in_reason)) { }\n"
            "    else {\n"
            "      in_crash = 0; in_reason = 0;\n"
            "      if (!strncmp(r, \"EXIT\", 4) ||\n"
            "          !strncmp(r, \"T1 \", 3) || !strncmp(r, \"T2 \", 3) || !strncmp(r, \"T3 \", 3) ||\n"
            "          !strncmp(r, \"F0 \", 3) || !strncmp(r, \"F1 \", 3) || !strncmp(r, \"F2 \", 3) || !strncmp(r, \"F3 \", 3) ||\n"
            "          !strncmp(r, \"U1 \", 3) || !strncmp(r, \"U2 \", 3) || !strncmp(r, \"U3 \", 3) ||\n"
            "          !strncmp(r, \"X0 \", 3) || !strncmp(r, \"DX0 \", 4) ||\n"
            "          !strncmp(r, \"SBU\", 3) || !strncmp(r, \"SBW\", 3) ||\n"
            "          !strncmp(r, \"CR \", 3) || !strncmp(r, \"CR\\t\", 3) ||\n"
            "          !strncmp(r, \"ARK\", 3) || !strncmp(r, \"LSD\", 3) ||\n"
            "          !strncmp(r, \"UFS\", 3) || !strncmp(r, \"SCHED\", 5) ||\n"
            "          !strncmp(r, \"GPU1\", 4) || !strncmp(r, \"GPU2\", 4)) keep = 0;\n"
            "    }\n"
            "    if (keep) { if (out != i) memcpy(rows[out], rows[i], 120u); ++out; }\n"
            "  }\n"
            "  *countp = out;\n"
            "}\n"
            "static void bp_dsb_select(char rows[48][120], unsigned *countp, unsigned fit) {\n"
            "  unsigned n = *countp;\n"
            "  unsigned budget = fit > 2u ? fit - 2u : 0u;\n"
            "  if (budget > 44u) budget = 44u;\n"
            "  if (!budget || !n) { *countp = 0u; return; }\n"
            "  if (n > budget) {\n"
            "    unsigned char keep[48] = {0};\n"
            "    unsigned kept = 0u;\n"
            "    for (unsigned tier = 0u; tier <= 3u && kept < budget; ++tier) {\n"
            "      for (unsigned i = 0u; i < n && kept < budget; ++i) {\n"
            "        if (!keep[i] && bp_dsb_tier(rows[i]) == tier) { keep[i] = 1u; ++kept; }\n"
            "      }\n"
            "    }\n"
            "    unsigned out = 0u;\n"
            "    for (unsigned i = 0u; i < n; ++i) {\n"
            "      if (keep[i]) {\n"
            "        if (out != i) memcpy(rows[out], rows[i], 120u);\n"
            "        ++out;\n"
            "      }\n"
            "    }\n"
            "    *countp = out;\n"
            "  }\n"
            "  if (&nuwa_wc_banner_visible) {\n"
            "    for (unsigned i = 0u; i < *countp; ++i) {\n"
            "      if (!strncmp(rows[i], \"SBW\", 3)) {\n"
            "        __atomic_store_n(&nuwa_wc_banner_visible, 1u, __ATOMIC_RELEASE);\n"
            "        break;\n"
            "      }\n"
            "    }\n"
            "  }\n"
            "}\n"
        )
    text = text.replace(state_anchor, hooks, 1)

    poll_anchor = "void boot_progress_poll(void) {\n"
    if text.count(poll_anchor) != 1:
        raise ValueError("BootProgress.c poll anchor changed")
    paint_and_sync = (
        "static void px_text(unsigned, unsigned, const char *, unsigned, uint32_t, uint32_t);\n"
        "void boot_progress_critical_paint(void) {\n"
        "  if (!display.frame || !display.scale || !display.stride || !display.width || !display.height) return;\n"
        "  char data[120], summary[120];\n"
        "  if (&nuwa_data_mount_summary) (void)nuwa_data_mount_summary(data, sizeof data);\n"
        "  else strlcpy(data, \"DATA0 -\", sizeof data);\n"
        "  uint32_t p1_pres = (&nuwa_pid1_present) ? nuwa_pid1_present : 0;\n"
        "  uint32_t p1_st = (&nuwa_pid1_state) ? nuwa_pid1_state : 0;\n"
        "  uint64_t sb = (&nuwa_sb_public) ? nuwa_sb_public : 0;\n"
        "  if (__atomic_load_n(&bp_critical_valid, __ATOMIC_ACQUIRE))\n"
        "    snprintf(summary, sizeof summary, \"S p1=%u:%u sb=%llu EX=%u:%s:%u/%u:pp=%d\",\n"
        "      p1_pres, p1_st, (unsigned long long)sb, bp_critical.pid, bp_critical.comm,\n"
        "      bp_critical.ns, bp_critical.status, bp_critical.ppid);\n"
        "  else\n"
        "    snprintf(summary, sizeof summary, \"S p1=%u:%u sb=%llu EX=none\", p1_pres, p1_st, (unsigned long long)sb);\n"
        "  unsigned cols = display.width / (6u * display.scale);\n"
        "  if (cols > 119u) cols = 119u;\n"
        "  unsigned fit = bp_safe_rows(&display);\n"
        "  if (fit < 2u) return;\n"
        "  unsigned row_data = fit > 8u ? 7u : fit - 2u;\n"
        "  unsigned row_summary = row_data + 1u;\n"
        "  px_text(0, bp_row_y(&display, row_data), data, cols, 0xffffaa00, 0xff000000);\n"
        "  px_text(0, bp_row_y(&display, row_summary), summary, cols, 0xffffff00, 0xff000000);\n"
        "  __asm__ volatile(\"dsb sy\" ::: \"memory\");\n"
        "}\n"
        "void boot_progress_sync_draw(void) {\n"
        "  if (!enabled || state.frozen || !take()) return;\n"
        "  unsigned now = seconds();\n"
        "  render_snapshot = state;\n"
        "  draw(now);\n"
        "  release();\n"
        "}\n"
    )
    text = text.replace(poll_anchor, paint_and_sync + poll_anchor, 1)

    line_anchor = "static void line(unsigned row, const char *text, uint32_t color) {\n  capture(row,text);\n"
    bar_anchor = "static void bar(unsigned row, const char *text, uint32_t color, uint32_t background) {\n  capture(row,text);\n"
    if text.count(line_anchor) != 1 or text.count(bar_anchor) != 1:
        raise ValueError("BootProgress.c line/bar anchor changed")
    text = text.replace(line_anchor, "static void line(unsigned row, const char *text, uint32_t color) {\n  if (!row) return;\n  capture(row,text);\n", 1)
    text = text.replace(bar_anchor, "static void bar(unsigned row, const char *text, uint32_t color, uint32_t background) {\n  if (!row) return;\n  capture(row,text);\n", 1)

    hdr_old = (
        '  snprintf(b,sizeof(b)," %s",title);\n'
        '  bar(0, b, 0xffffffff, visible->reason && !visible->continuous ? BP_BAR_STOP : BP_BAR_LIVE);\n'
        '  snprintf(b,sizeof(b),"time=%us idle=%us IRQ=%llu monitor=%llu lost=%u root=%d procs=%d free=%u",\n'
        '    now, now-visible->activity_at, irq_count, thread_count, visible->dropped,\n'
        '    native_owner_root_accepted, nprocs, vm_page_free_count); line(1,b,0xffffffff);\n'
    )
    hdr_new = (
        '  (void)title;\n'
        '  snprintf(b,sizeof(b),"[nuwa] t=%us m=%llu np=%d i=%us q=%llu l=%u r=%d f=%u",\n'
        '    now, thread_count, nprocs, now-visible->activity_at, irq_count, visible->dropped,\n'
        '    native_owner_root_accepted, vm_page_free_count);\n'
        '  if (strlen(b) > 80) snprintf(b,sizeof(b),"[nuwa] t=%us m=%llu np=%d",now,thread_count,nprocs);\n'
        '  line(1,b,0xffffffff);\n'
        '  for (unsigned i = 0; i < 4; ++i) {\n'
        '    if (i < bp_r35_ring.count) {\n'
        '      const struct bp_r35_exit *e = &bp_r35_ring.entries[i];\n'
        '      snprintf(b,sizeof(b),"EX%u p%u %-6.6s sig=%u code=0x%08x n=%u",\n'
        '        i+1, e->pid, e->comm[0]?e->comm:"?", e->sig, (unsigned)e->code, e->count);\n'
        '      line(i+2,b,0xffffffff);\n'
        '    } else line(i+2,"",0xffffffff);\n'
        '  }\n'
    )
    if text.count(hdr_old) != 1:
        raise ValueError("BootProgress.c header anchor changed")
    text = text.replace(hdr_old, hdr_new, 1)

    ufs_old = '  line(2,b,0xffffffff);\n'
    ufs_new = '  line(6,b,0xffffffff);\n'
    if text.count(ufs_old) != 1:
        raise ValueError("BootProgress.c ufs line anchor changed")
    text = text.replace(ufs_old, ufs_new, 1)

    pid1_old = (
        '  if(nuwa_pid1_row[0]) line_or_wrap(3,4,nuwa_pid1_row,0xff00ffcc);\n'
        '  else line(3,"PID1 row not sampled yet",0xff00ffcc);\n'
    )
    pid1_new = (
        '  if(nuwa_pid1_row[0]) line(7,nuwa_pid1_row,0xff00ffcc);\n'
        '  else line(7,"PID1 row not sampled yet",0xff00ffcc);\n'
        '  {\n'
        '    uint32_t ak_st = (&nuwa_aks_state) ? nuwa_aks_state : 0;\n'
        '    uint32_t ak_op = (&nuwa_aks_opens) ? nuwa_aks_opens : 0;\n'
        '    uint32_t ak_cnt = (&nuwa_aks_ring_count) ? nuwa_aks_ring_count : 0;\n'
        '    if (&nuwa_aks_ring_selector && ak_cnt) {\n'
        '      snprintf(b,sizeof(b),"AKS %u:%d %u:%d %u:%d %u:%d n=%u ak=%u/%u",\n'
        '        nuwa_aks_ring_selector[0], nuwa_aks_ring_result[0],\n'
        '        nuwa_aks_ring_selector[1], nuwa_aks_ring_result[1],\n'
        '        nuwa_aks_ring_selector[2], nuwa_aks_ring_result[2],\n'
        '        nuwa_aks_ring_selector[3], nuwa_aks_ring_result[3], ak_cnt, ak_st, ak_op);\n'
        '    } else {\n'
        '      snprintf(b,sizeof(b),"AKS ak=%u/%u n=%u", ak_st, ak_op, ak_cnt);\n'
        '    }\n'
        '    line(8,b,0xff00ffcc);\n'
        '  }\n'
    )
    if text.count(pid1_old) != 1:
        raise ValueError("BootProgress.c pid1 anchor changed")
    text = text.replace(pid1_old, pid1_new, 1)

    irq_old = '  snprintf(b,sizeof(b),"last IRQ PC=%llx PSR=%llx SP=%llx (sample, not a fault diagnosis)",last_pc,last_psr,last_sp); line(34,b,0xffaaaaaa);\n'
    irq_new = (
        '  snprintf(b,sizeof(b),"last IRQ PC=%llx PSR=%llx SP=%llx boot=%d/%.6s",\n'
        '    last_pc, last_psr, last_sp,\n'
        '    (&nuwa_reboot_pid) ? nuwa_reboot_pid : -1,\n'
        '    (&nuwa_reboot_comm && nuwa_reboot_comm[0]) ? nuwa_reboot_comm : "-");\n'
        '  line(34,b,0xffaaaaaa);\n'
    )
    if text.count(irq_old) != 1:
        raise ValueError("BootProgress.c irq anchor changed")
    text = text.replace(irq_old, irq_new, 1)

    stage_old = '  snprintf(b,sizeof(b),"stage: %.70s",visible->history[latest].text); line(5,b,0xff00ffff);\n'
    stage_new = '  snprintf(b,sizeof(b),"stg %.74s",visible->history[latest].text); line(9,b,0xff00ffff);\n'
    if text.count(stage_old) != 1:
        raise ValueError("BootProgress.c stage anchor changed")
    text = text.replace(stage_old, stage_new, 1)

    data_old = '    line(6+i,b,0xff00ffff);\n'
    data_new = '    if (10+i < 16) line(10+i,b,0xff00ffff);\n'
    if text.count(data_old) != 1:
        raise ValueError("BootProgress.c history anchor changed")
    text = text.replace(data_old, data_new, 1)

    exit_old = '  bp_exit_add(&exit_records,pid,name,status,ns,code);\n'
    exit_new = '  bp_exit_add(&exit_records,pid,name,status,ns,code);\n  bp_r35_ring_note(pid,name,status,ns,code);\n'
    if text.count(exit_old) != 1:
        raise ValueError("BootProgress.c exit anchor changed")
    text = text.replace(exit_old, exit_new, 1)

    if diag_sb:
        proc_old = '      boot_process_capture();\n'
        if text.count(proc_old) != 1:
            raise ValueError("BootProgress.c process_monitor anchor changed")
        proc_new = (
            '      boot_process_capture();\n'
            '      if(&nuwa_madf_worker)nuwa_madf_worker();\n'
            '      if(&nuwa_sbu_worker)nuwa_sbu_worker();\n'
            '      if(&nuwa_diag_sb_worker)nuwa_diag_sb_worker();\n'
        )
        text = text.replace(proc_old, proc_new, 1)

        sig_old = (
            '  uint64_t swaps=(&native_legacy_swap_validation_calls?native_legacy_swap_validation_calls:0)*31ULL+(&native_gop_gpu_offers?native_gop_gpu_offers+native_gop_gpu_completions*3:0);\n'
            '  uint64_t signature=(&native_legacy_copy_n?native_legacy_copy_n:0)*1000003ULL+swaps*1009ULL+now*977ULL+(&native_wi_count?native_wi_count:0)*7919ULL+exit_records.crashes*131ULL+exit_records.failed+gpu_sig*17ULL;\n'
        )
        if text.count(sig_old) != 1:
            raise ValueError("BootProgress.c crash_banner signature anchor changed")
        sig_new = (
            '  if(&nuwa_sb_public)gpu_sig=gpu_sig*131ULL+nuwa_sb_public;\n'
            '  if(&nuwa_bbd_public)gpu_sig=gpu_sig*131ULL+nuwa_bbd_public;\n'
            '  if(&nuwa_lsd_public)gpu_sig=gpu_sig*131ULL+nuwa_lsd_public;\n'
            '  if(&nuwa_mcm_public)gpu_sig=gpu_sig*131ULL+nuwa_mcm_public;\n'
            '  if(&nuwa_diag_sb_epoch)gpu_sig=gpu_sig*131ULL+nuwa_diag_sb_epoch;\n'
            '  if(&nuwa_wc_epoch)gpu_sig=gpu_sig*131ULL+nuwa_wc_epoch;\n'
            '  if(&nuwa_container_ready)gpu_sig=gpu_sig*131ULL+nuwa_container_ready;\n'
            '  if(&native_data_persist_state)gpu_sig=gpu_sig*131ULL+native_data_persist_state+(&native_data_persist_writes?native_data_persist_writes:0)*17ULL;\n'
            '  uint64_t swaps=(&native_legacy_swap_validation_calls?native_legacy_swap_validation_calls:0)*31ULL+(&native_gop_gpu_offers?native_gop_gpu_offers+native_gop_gpu_completions*3:0);\n'
            '  uint64_t signature=(&native_legacy_copy_n?native_legacy_copy_n:0)*1000003ULL+swaps*1009ULL+now*977ULL+(&native_wi_count?native_wi_count:0)*7919ULL+exit_records.crashes*131ULL+exit_records.failed+gpu_sig*17ULL;\n'
        )
        text = text.replace(sig_old, sig_new, 1)

        exit_unlock_old = (
            '  for(unsigned i=0;i<3 && i<failed;++i)snprintf(rows[n++],120,"EXIT  %.100s",exit_records.failures[(failed-1-i)%3]);\n'
            '  __atomic_store_n(&exit_lock,0,__ATOMIC_RELEASE);\n'
        )
        if text.count(exit_unlock_old) != 1:
            raise ValueError("BootProgress.c crash_banner exit_lock anchor changed")
        sb_block = (
            exit_unlock_old +
            '  {\n'
            '    int bp_compact=bp_dsb_compact_enabled();\n'
            '    unsigned bcols=display.width/(6u*display.scale);if(bcols>119u)bcols=119u;if(bcols<40u)bcols=80u;\n'
            '    bp_dsb_append_proc(rows,&n,40u);\n'
            '    if(&nuwa_diag_sb_rows && n<40u)n+=nuwa_diag_sb_rows(rows+n,40u-n<22u?40u-n:22u,bcols);\n'
            '    if(!bp_compact && &nuwa_sbu_rows && n<40u)n+=nuwa_sbu_rows(rows+n,40u-n<2u?40u-n:2u,bcols,now);\n'
            '    if(!bp_compact && &nuwa_waitchain_rows && n<40u)n+=nuwa_waitchain_rows(rows+n,40u-n<3u?40u-n:3u,bcols);\n'
            '    if(!bp_compact && &nuwa_crash_rows && n<40u)n+=nuwa_crash_rows(rows+n,40u-n<2u?40u-n:2u,now);\n'
            '    if(!bp_compact && &nuwa_ark_row && n<40u && nuwa_ark_row(rows[n],120u))++n;\n'
            '    if(!bp_compact && &nuwa_madf_row) {\n'
            '      for(unsigned k=0;k<6u && n<40u;++k) {\n'
            '        if(!nuwa_madf_row(rows[n],bcols,now+2u*k))break;\n'
            '        ++n;\n'
            '      }\n'
            '    }\n'
            '  }\n'
        )
        text = text.replace(exit_unlock_old, sb_block, 1)

        render_old = (
            '  if(!n)return;\n'
            '  unsigned cols=display.width/(6*display.scale);if(cols>119)cols=119;\n'
        )
        if text.count(render_old) != 1:
            raise ValueError("BootProgress.c crash_banner render anchor changed")
        render_new = (
            '  if(bp_dsb_compact_enabled())bp_dsb_compact(rows,&n);\n'
            '  if(&nuwa_hid_stage && n<48u) {\n'
            '    unsigned st=__atomic_load_n(&nuwa_hid_stage,__ATOMIC_RELAXED);\n'
            '    unsigned kf=&nuwa_hid_kbd_first?__atomic_load_n(&nuwa_hid_kbd_first,__ATOMIC_RELAXED):0u;\n'
            '    unsigned ro=&nuwa_hid_rpt_optin?__atomic_load_n(&nuwa_hid_rpt_optin,__ATOMIC_RELAXED):0u;\n'
            '    unsigned ok=&nuwa_hid_rpt_ok?__atomic_load_n(&nuwa_hid_rpt_ok,__ATOMIC_RELAXED):0u;\n'
            '    unsigned off=&nuwa_hid_rpt_offline?__atomic_load_n(&nuwa_hid_rpt_offline,__ATOMIC_RELAXED):0u;\n'
            '    unsigned err=&nuwa_hid_rpt_err?__atomic_load_n(&nuwa_hid_rpt_err,__ATOMIC_RELAXED):0u;\n'
            '    int last=&nuwa_hid_rpt_last_err?__atomic_load_n(&nuwa_hid_rpt_last_err,__ATOMIC_RELAXED):0;\n'
            '    const char *cls=(&nuwa_hid_child_cls&&nuwa_hid_child_cls[0])?nuwa_hid_child_cls:"-";\n'
            '    const char *uc=(&nuwa_hid_uc_cls&&nuwa_hid_uc_cls[0])?nuwa_hid_uc_cls:"-";\n'
            '    int hss=&nuwa_hid_hss?__atomic_load_n(&nuwa_hid_hss,__ATOMIC_RELAXED):-1;\n'
            '    snprintf(rows[n++],120,"TOUCH st=%u kf=%u ro=%u ok=%u off=%u err=%u last=%x cls=%s uc=%s hss=%d",st,kf,ro,ok,off,err,(unsigned)last,cls,uc,hss);\n'
            '  }\n'
            '  if(&nuwa_fts_row && nuwa_fts_row[0] && n<48u) {\n'
            '    snprintf(rows[n++],120,"%s",nuwa_fts_row);\n'
            '  }\n'
            '  bp_dsb_select(rows,&n,bp_safe_rows(&display));\n'
            '  if(!n)return;\n'
            '  unsigned cols=display.width/(6*display.scale);if(cols>119)cols=119;\n'
        )
        text = text.replace(render_old, render_new, 1)

        color_old = (
            '    uint32_t color=!strncmp(r,"CRASH",5)||!strncmp(r,"PANIC",5)?0xffff5a5a:!strncmp(r,"REASON",6)?0xffff9a70:\n'
            '      !strncmp(r,"EXIT",4)?0xffffe066:!strncmp(r,"GPU",3)?0xff66e0ff:r[0]==\' \'?0xffff8a8a:0xffb4bcc6;\n'
        )
        if text.count(color_old) != 1:
            raise ValueError("BootProgress.c crash_banner color anchor changed")
        color_new = (
            '    uint32_t color=!strncmp(r,"CRASH",5)||!strncmp(r,"PANIC",5)||!strncmp(r,"DEAD",4)?0xffff5a5a:!strncmp(r,"REASON",6)||!strncmp(r,"CR ",3)?0xffff9a70:\n'
            '      !strncmp(r,"EXIT",4)||!strncmp(r,"SB    ",6)||!strncmp(r,"PROC",4)?0xffffe066:\n'
            '      !strncmp(r,"SHOT",4)||!strncmp(r,"T0 ",3)||!strncmp(r,"T1 ",3)||!strncmp(r,"T2 ",3)||!strncmp(r,"T3 ",3)||!strncmp(r,"DT0 ",4)||!strncmp(r,"DF0 ",4)||!strncmp(r,"DF1 ",4)||!strncmp(r,"DF2 ",4)||!strncmp(r,"DF3 ",4)||!strncmp(r,"F0 ",3)||!strncmp(r,"F1 ",3)||!strncmp(r,"F2 ",3)||!strncmp(r,"F3 ",3)||!strncmp(r,"X0 ",3)||!strncmp(r,"DX0 ",4)||!strncmp(r,"U1 ",3)||!strncmp(r,"U2 ",3)||!strncmp(r,"U3 ",3)||!strncmp(r,"LSD",3)||!strncmp(r,"SBU",3)||!strncmp(r,"SBW",3)||!strncmp(r,"ARK",3)?0xff7ee787:\n'
            '      !strncmp(r,"GPU",3)||!strncmp(r,"TOUCH",5)||!strncmp(r,"FTS",3)?0xff66e0ff:r[0]==\' \'?0xffff8a8a:0xffb4bcc6;\n'
        )
        text = text.replace(color_old, color_new, 1)

    return text


def build(headers_archive, xnu_dir, output):
    output.mkdir(parents=True, exist_ok=True)
    work = output / "work"
    shutil.rmtree(work, ignore_errors=True)
    work.mkdir(parents=True)

    headers = work / "headers"
    xnu_src = headers / "source"
    sdk = headers / "fakeroot"
    storage_hdr = headers / "storage-headers"
    derived = headers / "derived"
    with tarfile.open(headers_archive, "r:") as tf:
        tf.extractall(headers, filter="data")

    xnu_extract = work / "xnu-hdrs"
    xnu_extract.mkdir(parents=True)
    with tarfile.open(xnu_dir / "xnu-objects.tar", "r:") as tf:
        for member in tf.getmembers():
            if member.name.startswith((
                "objects/",
                "export-hdrs/",
                "conf-hdrs/",
                "compile-records/osfmk/DEVELOPMENT/startup.o.json",
                "compile-records/bsd/DEVELOPMENT/bsd_init.o.json",
                "compile-records/iokit/DEVELOPMENT/IOPlatformExpert.cpo.json",
            )):
                tf.extract(member, xnu_extract, filter="data")

    base_path = [f"{TOOL}/CommandLineTools/usr/bin", f"{TOOL}/bin", "/usr/local/bin", "/usr/bin", "/bin"]
    env_path = os.environ.get("PATH", "")
    extra_prefix = [p for p in env_path.split(os.pathsep) if p and p not in base_path]
    env = dict(
        os.environ,
        PATH=os.pathsep.join([*extra_prefix, *base_path]),
        CCACHE_BASEDIR=str(work),
        CCACHE_NOHASHDIR="1",
        LC_ALL="C",
        TZ="UTC",
        PYTHONDONTWRITEBYTECODE="1",
    )
    cc_wrapper = os.environ.get("BK_OBJECT_CACHE_WRAPPER")

    def rel_work(path):
        p = Path(path)
        try:
            return os.path.relpath(p, work)
        except ValueError:
            return str(p)

    built_archives = {}
    base_flags = cflags_common(sdk, xnu_src, storage_hdr)

    def compile_obj(compiler, src, obj, extra=(), pre=()):
        obj.parent.mkdir(parents=True, exist_ok=True)
        cxx_flags = ["-mllvm", "-disable-atexit-based-global-dtor-lowering", "-fc++-static-destructors=none"] if compiler == CLANGXX else []
        prefix_flags = [
            f"-ffile-prefix-map={work}=/__nuwa_archives__",
            f"-fmacro-prefix-map={work}=/__nuwa_archives__",
            f"-fdebug-prefix-map={work}=/__nuwa_archives__",
        ]
        cmd = [str(compiler), *pre, *base_flags, *cxx_flags, *prefix_flags, *extra, "-c", rel_work(src), "-o", rel_work(obj)]
        if cc_wrapper:
            cmd = [cc_wrapper, *cmd]
        subprocess.run(cmd, env=env, cwd=str(work), check=True)
        return obj

    def compile_asm(src, obj, extra_flags=()):
        obj.parent.mkdir(parents=True, exist_ok=True)
        cmd = [str(CLANG), "-target", "arm64-apple-ios16.0", "-arch", "arm64", *extra_flags, "-c", rel_work(src), "-o", rel_work(obj)]
        if cc_wrapper:
            cmd = [cc_wrapper, *cmd]
        subprocess.run(cmd, env=env, cwd=str(work), check=True)
        return obj

    def make_archive(name, objs):
        ar_path = work / "out" / name
        ar_path.parent.mkdir(parents=True, exist_ok=True)
        subprocess.run([str(AR), "rcs", rel_work(ar_path), *(rel_work(o) for o in objs)], env=env, cwd=str(work), check=True)
        built_archives[name] = ar_path
        return ar_path

    startup_rec = json.loads(
        (xnu_extract / "compile-records/osfmk/DEVELOPMENT/startup.o.json").read_text().strip().rstrip(",")
    )
    bsd_rec = json.loads(
        (xnu_extract / "compile-records/bsd/DEVELOPMENT/bsd_init.o.json").read_text().strip().rstrip(",")
    )
    iokit_rec = json.loads(
        (xnu_extract / "compile-records/iokit/DEVELOPMENT/IOPlatformExpert.cpo.json").read_text().strip().rstrip(",")
    )
    export_hdrs = xnu_extract / "export-hdrs"
    conf_osfmk = xnu_extract / "conf-hdrs/osfmk"
    conf_bsd = xnu_extract / "conf-hdrs/bsd"
    conf_iokit = xnu_extract / "conf-hdrs/iokit"

    def replay_record(rec, conf_dir, src, obj, extra=()):
        obj.parent.mkdir(parents=True, exist_ok=True)
        argv = []
        raw_args = rec["arguments"]
        i = 0
        while i < len(raw_args):
            a = raw_args[i]
            if a == rec["file"]:
                argv.append(rel_work(src))
            elif a == "-o" and i + 1 < len(raw_args):
                argv.extend(["-o", rel_work(obj)])
                i += 1
            elif a == "-MJ" and i + 1 < len(raw_args):
                i += 1
            elif a.startswith("-fsanitize"):
                pass
            elif a.startswith("-ffile-prefix-map="):
                argv.append(f"-ffile-prefix-map={work}=/__nuwa_archives__")
            elif a.startswith("-fmacro-prefix-map="):
                argv.append(f"-fmacro-prefix-map={work}=/__nuwa_archives__")
            elif a.startswith("-fdebug-prefix-map="):
                argv.append(f"-fdebug-prefix-map={work}=/__nuwa_archives__")
            elif a == "-I" and i + 1 < len(raw_args):
                inc = raw_args[i + 1]
                if inc == ".":
                    inc = str(conf_dir)
                elif "/.cache/xnu-work/" in inc:
                    inc = str(xnu_src / inc.split("/.cache/xnu-work/", 1)[1])
                elif inc.endswith("/.cache/xnu-work"):
                    inc = str(xnu_src)
                elif "/.cache/fakeroot/" in inc:
                    inc = str(sdk / inc.split("/.cache/fakeroot/", 1)[1].lstrip("/"))
                elif "/EXPORT_HDRS/" in inc:
                    inc = str(export_hdrs / inc.split("/EXPORT_HDRS/", 1)[1])
                argv.extend(["-I", inc])
                i += 1
            else:
                argv.append(a)
            i += 1
        bk_cache = str(DEVICE / ".bk-cache")
        argv.extend([
            f"-ffile-prefix-map={bk_cache}=/__nuwa_cache__",
            f"-fmacro-prefix-map={bk_cache}=/__nuwa_cache__",
            f"-fdebug-prefix-map={bk_cache}=/__nuwa_cache__",
            "-Wno-error", "-w", *extra,
        ])
        if cc_wrapper:
            argv = [cc_wrapper, *argv]
        subprocess.run(argv, env=env, cwd=str(work), check=True)
        return obj

    def replay_xnu_c(src, obj, extra=()):
        return replay_record(startup_rec, conf_osfmk, src, obj, extra)

    def replay_xnu_bsd(src, obj, extra=()):
        return replay_record(bsd_rec, conf_bsd, src, obj, extra)

    def replay_xnu_cpp(src, obj, extra=()):
        return replay_record(iokit_rec, conf_iokit, src, obj, extra)

    variant = load_variant()

    def pinned_base(rel):
        return BASE / rel

    # 1. ArmDTPlatform & ArmCpu (must replay IOPlatformExpert.cpo.json for XNU IOKit ABI/meta_features.h)
    armdt_o = replay_xnu_cpp(BASE / "drivers/ArmDTPlatform/ArmDTPlatform.cpp", work / "obj/ArmDTPlatform.o")
    make_archive("libArmDTPlatform.a", [armdt_o])

    armcpu_src = pinned_base("drivers/ArmCpu/ArmCpu.cpp")
    armcpu_o = replay_xnu_cpp(armcpu_src, work / "obj/ArmCpu.o")
    make_archive("libArmCpu.a", [armcpu_o])

    # 2. BootProgress (r12 renderer with boot-progress-scale=3 + r13 stubs + post-event/sync-draw hooks)
    bp_dir = DEVICE / "package/boot-progress"
    bp_r12_dir = DEVICE / "package/boot-progress-r12"
    bp_src = work / "src/BootProgress.c"
    bp_src.parent.mkdir(parents=True, exist_ok=True)
    bp_src.write_text(inject_boot_progress_hooks((bp_r12_dir / "BootProgress.c").read_text(), diag_sb=variant["diag_sb"]))
    bp_flags = [
        "-UXNU_BOOT_PROGRESS", "-DXNU_BOOT_PROGRESS=1",
        f"-DNUWA_DIAG_BANNER={1 if variant['diag_banner'] else 0}",
        "-mgeneral-regs-only", "-I", str(FONT_DIR), "-I", str(bp_r12_dir), "-I", str(bp_dir),
    ]
    bp_o = replay_xnu_c(bp_src, work / "obj/BootProgress.o", bp_flags)
    bp_stub_flags = ["-UXNU_BOOT_PROGRESS", "-DXNU_BOOT_PROGRESS=1", "-DNUWA_VIRTIO_STUBS=1", "-DNUWA_HID_STANDIN=1", "-mgeneral-regs-only", "-I", str(bp_r12_dir), "-I", str(bp_dir)]
    bp_objs = [bp_o]
    if variant["diag_sb"]:
        bp_stub_flags.append("-DNUWA_FAULT_PROBE=1")
    if variant["gpu"]:
        bp_stub_flags.append("-DNUWA_GPU_ENABLED=1")
    if variant["gpu"] and variant["usb_debug"]:
        bp_stub_flags.append("-DNUWA_USB_DEBUG=1")
    bp_stubs_o = replay_xnu_c(
        DEVICE / "package/boot-progress-r13/nuwa_boot_progress_stubs.c",
        work / "obj/nuwa_boot_progress_stubs.o",
        bp_stub_flags,
    )
    bp_objs.append(bp_stubs_o)
    if variant["diag_sb"]:
        bp_fault_o = replay_xnu_c(
            DEVICE / "package/boot-progress-r13/nuwa_fault_probe.c",
            work / "obj/nuwa_fault_probe.o",
            ["-UXNU_BOOT_PROGRESS", "-DXNU_BOOT_PROGRESS=1", "-mgeneral-regs-only", "-I", str(bp_r12_dir), "-I", str(bp_dir)],
        )
        bp_objs.append(bp_fault_o)
    make_archive("libBootProgress.a", bp_objs)

    # 3. NativeLegacyDisplay (+ GopFramebuffer/NativeLegacyDisplay.cpp adapted with --cpu-only --no-software-vsync + NuwaDisplayRefresh)
    verify_abi = load_mod("verify_nuwa_display_host_abi", DEVICE / "scripts/verify-nuwa-display-host-abi.py")
    gfb_src_path = pinned_base("drivers/GopFramebuffer/NativeLegacyDisplay.cpp")
    gfb_src_text = gfb_src_path.read_text()
    gfb_src_text = verify_abi.adapt_source(gfb_src_text, gfb_src_path)
    if not variant["gpu"]:
        gfb_src_text = verify_abi.cpu_only_source(gfb_src_text, gfb_src_path)
        gfb_src_text = verify_abi.no_software_vsync_source(gfb_src_text, gfb_src_path)
    else:
        # nuwa UEFI GOP (1440x3200x32bpp at 0xb8000000) stride is 5760 (0x1680), not sheng's 0x2fa0.
        assert "kBootStride=0x2fa0;" in gfb_src_text, "expected kBootStride=0x2fa0 in NativeLegacyDisplay.cpp"
        gfb_src_text = gfb_src_text.replace("kBootStride=0x2fa0;", "kBootStride=0x1680;", 1)
        # Lazy startDirect(): NativeLegacyDisplay::start() may run before ShengUfs sets native_ufs_dpu_state.
        direct_anchor = "if(nativeFull && directOn && !half && !gpuBypass && !latchRequest) {"
        if direct_anchor not in gfb_src_text:
            direct_anchor = "if(directOn && !half && !gpuBypass && !latchRequest) {"
        assert direct_anchor in gfb_src_text, "expected directOn branch in NativeLegacyDisplay.cpp"
        gfb_src_text = gfb_src_text.replace(
            direct_anchor,
            "if(!directOn && &native_ufs_dpu_state && (native_ufs_dpu_state>>31))startDirect();\n        " + direct_anchor,
            1,
        )
        # nuwa panel is fixed-rate 120Hz (no VRR); default vsync-fixed=1 so QuartzCore locks 120Hz without extra boot-arg bytes.
        locked_anchor = 'unsigned locked=0;PE_parse_boot_argn("vsync-fixed",&locked,sizeof(locked));'
        locked_repl = 'unsigned locked=1;PE_parse_boot_argn("vsync-fixed",&locked,sizeof(locked));'
        if locked_anchor not in gfb_src_text:
            locked_anchor = 'unsigned locked=0;PE_parse_boot_argn("sheng-vsync-fixed",&locked,sizeof(locked));'
            locked_repl = 'unsigned locked=1;PE_parse_boot_argn("sheng-vsync-fixed",&locked,sizeof(locked));'
        assert locked_anchor in gfb_src_text, "expected vsync-fixed anchor in NativeLegacyDisplay.cpp"
        gfb_src_text = gfb_src_text.replace(locked_anchor, locked_repl, 1)
        # Workloop-serialized safe snapshot helper + zero-overhead DPU trace hook for COM3 autotest.
        snap_anchor = 'extern "C" void native_legacy_direct_snapshot(void) {'
        assert snap_anchor in gfb_src_text, "expected native_legacy_direct_snapshot anchor in NativeLegacyDisplay.cpp"
        gfb_src_text = gfb_src_text.replace(
            'extern "C" void native_legacy_gpu_complete(void *display,int status)',
            'extern "C" void native_legacy_direct_snapshot_sync(void) { native_legacy_direct_snapshot(); }\n'
            'extern "C" void native_legacy_gpu_complete(void *display,int status)',
            1,
        )
        flip_tr_anchor = "flip(directSlots[slot].iova,uint32_t(sourceStride));directBoot=false;"
        if flip_tr_anchor in gfb_src_text:
            gfb_src_text = (
                'extern "C" { extern volatile unsigned int nuwa_trace_active; '
                'void nuwa_trace_emit_ts(unsigned long long ts, unsigned short cat, unsigned short op, unsigned int a0, unsigned long long a1); }\n'
                + gfb_src_text.replace(
                    flip_tr_anchor,
                    "if(__builtin_expect(__atomic_load_n(&nuwa_trace_active,__ATOMIC_RELAXED)!=0u,0))"
                    "nuwa_trace_emit_ts(mach_absolute_time(),4u,1u,uint32_t(slot),uint64_t(sourceStride));\n"
                    "                " + flip_tr_anchor,
                    1,
                )
            )
        dpu_scaler_mod = load_mod("apply_nuwa_dpu_scaler", DEVICE / "scripts/apply_nuwa_dpu_scaler.py")
        gfb_src_text = dpu_scaler_mod.apply_dpu_scaler(gfb_src_text)
    gfb_staged = work / "src/NativeLegacyDisplay.cpp"
    gfb_staged.parent.mkdir(parents=True, exist_ok=True)
    gfb_staged.write_text(gfb_src_text)
    gfb_o = replay_xnu_cpp(
        gfb_staged,
        work / "obj/NativeLegacyDisplay.o",
        ["-I", str(derived), "-I", str(pinned_base("drivers/GopFramebuffer")), "-iquote", str(DEVICE / "scripts/host")],
    )
    gfb_late_o = late_transform(gfb_o, work / "obj/NativeLegacyDisplay.late.o", "__GLOBAL__sub_I_NativeLegacyDisplay.cpp")
    verify_abi.inspect_initializers(BASE, gfb_o.read_bytes(), gfb_late_o.read_bytes())
    verify_abi.inspect_object(BASE, gfb_late_o.read_bytes())
    refresh_o = replay_xnu_cpp(
        DEVICE / "scripts/host/NuwaDisplayRefresh.cpp",
        work / "obj/NuwaDisplayRefresh.o",
        ["-iquote", str(DEVICE / "scripts/host")],
    )
    disp_flags = ["-I", str(derived), "-I", str(DEVICE / "package")]
    if not variant["gpu"]:
        disp_flags.insert(0, "-DNUWA_DISPLAY_HOST_NO_SOFTWARE_VSYNC=1")
        disp_flags.insert(0, "-DNUWA_DISPLAY_HOST_CPU_ONLY=1")
    disp_o = replay_xnu_cpp(
        DEVICE / "package/NuwaLegacyDisplay.cpp",
        work / "obj/NuwaLegacyDisplay.o",
        disp_flags,
    )
    disp_bind_o = compile_asm(derived / "original-bindings.S", work / "obj/disp-bindings.o")
    disp_addr_o = compile_asm(derived / "original-addresses.S", work / "obj/disp-addresses.o")
    for item in (gfb_o, gfb_late_o, disp_o, refresh_o, disp_bind_o, disp_addr_o):
        if not variant["gpu"]:
            verify_abi.inspect_cpu_only(BASE, item)
            verify_abi.inspect_no_software_vsync(
                BASE, item, driver=item in (gfb_o, gfb_late_o), allow_direct_timers=False
            )
    disp_ar = make_archive("libNativeLegacyDisplay.a", [gfb_late_o, disp_o, disp_bind_o, disp_addr_o, refresh_o])
    disp_audit = verify_abi.inspect_archive(
        BASE, disp_ar, [gfb_late_o, disp_o, disp_bind_o, disp_addr_o, refresh_o],
        no_software_vsync=not variant["gpu"],
        software_vsync_bound=bool(variant["gpu"]),
    )
    display_abi = json.loads((derived / "nuwa-display-abi.json").read_text())

    # 4. ShengUfs + VerifiedRoot + 20H392 IOBlockStorageDevice bindings
    ufs_src = work / "src/ShengUfs"
    ufs_src.mkdir(parents=True)
    with tarfile.open(SHENGUFS_TAR, "r:") as tf:
        tf.extractall(ufs_src, filter="data")
    splice_smmu_takeover(ufs_src)
    data_write_staged = work / "src/nuwa-data-write"
    shutil.copytree(DEVICE / "package/nuwa-data-write", data_write_staged)
    if variant["data_layer"] == "retained":
        splice_retained_shengufs(
            ufs_src,
            data_write_staged,
            seed_profile=variant["seed_profile"],
        )
        shutil.copyfile(ufs_src / "DisposableData.h", data_write_staged / "DisposableData.h")
    vr_inc = BASE / "kits/VerifiedRoot/include"
    ufs_o = replay_xnu_cpp(
        ufs_src / "NativeUfs.cpp",
        work / "obj/NativeUfs.o",
        ["-DNATIVE_VERIFIED_BLOCK=1", "-DNATIVE_VERIFIED_BLOCK_MULTI_POLICY=1",
         f"-DNUWA_SEED_PROFILE_{variant['seed_profile'].upper()}=1", "-mgeneral-regs-only",
         "-I", str(headers / "storage-headers"),
         "-I", rel_work(ufs_src), "-I", rel_work(data_write_staged),
         "-I", str(vr_inc), "-I", str(BASE / "drivers/VirtioMmioBlock")],
    )
    ufs_late_o = late_transform(ufs_o, work / "obj/NativeUfs.late.o", "__GLOBAL__sub_I_NativeUfs.cpp")
    ufs_init_cpp = work / "NuwaUfsInit.cpp"
    ufs_init_cpp.write_text(
        '#include <libkern/c++/OSMetaClass.h>\n'
        '#include <mach/kmod.h>\n'
        'extern "C" {\n'
        'extern kmod_info_t g_kernel_kmod_info;\n'
        'kern_return_t OSKextLoadKextWithIdentifier(const char *);\n'
        'void boot_progress_stage(const char *);\n'
        'void nuwa_ufs_static_init(void) __asm__("__GLOBAL__sub_I_NativeUfs.cpp");\n'
        '}\n'
        'extern "C" void nuwa_ufs_handoff_init(void)\n'
        '{\n'
        '  static bool done;\n'
        '  if (done) return;\n'
        '  done = true;\n'
        '  if (OSKextLoadKextWithIdentifier("com.apple.iokit.IOStorageFamily") != KERN_SUCCESS) return;\n'
        '  void *handle = OSMetaClass::preModLoad(g_kernel_kmod_info.name);\n'
        '  if (!handle) return;\n'
        '  nuwa_ufs_static_init();\n'
        '  OSMetaClass::postModLoad(handle);\n'
        '}\n'
    )
    ufs_init_o = replay_xnu_cpp(ufs_init_cpp, work / "obj/NuwaUfsInit.o")
    vr_o = compile_obj(CLANG, BASE / "kits/VerifiedRoot/src/verified_root.c", work / "obj/verified_root.o", ["-std=gnu99", "-I", str(vr_inc)])
    storage_slide = -0x1000000
    storage_bindings = {
        "__ZN20IOBlockStorageDevice10gMetaClassE": 0xfffffff007a091d0 + storage_slide,
        "__ZTV20IOBlockStorageDevice": 0xfffffff006c73f50 + storage_slide,
        "__ZN20IOBlockStorageDeviceC2EPK11OSMetaClass": 0xfffffff0055d9d98 + storage_slide,
        "__ZN20IOBlockStorageDeviceD2Ev": 0xfffffff0055d9d94 + storage_slide,
        "__ZN20IOBlockStorageDevice4initEP12OSDictionary": 0xfffffff0055d9e30 + storage_slide,
        "__ZNK20IOBlockStorageDevice11getPropertyEPK8OSSymbol": 0xfffffff0055d9e88 + storage_slide,
        "__ZN20IOBlockStorageDevice13setPropertiesEP8OSObject": 0xfffffff0055d9f38 + storage_slide,
        "__ZN20IOBlockStorageDevice11requestIdleEv": 0xfffffff0055da050 + storage_slide,
        "__ZN20IOBlockStorageDevice7doUnmapEP26IOBlockStorageDeviceExtentjj": 0xfffffff0055da05c + storage_slide,
        "__ZN20IOBlockStorageDevice13doSetPriorityEP26IOBlockStorageDeviceExtentjh": 0xfffffff0055da068 + storage_slide,
        "__ZN20IOBlockStorageDevice20doGetProvisionStatusEyyPjP35IOBlockStorageProvisionDeviceExtenty": 0xfffffff0055da08c + storage_slide,
    }
    storage_s = work / "storage-bindings.S"
    write_bindings_asm(storage_s, storage_bindings)
    storage_bind_o = compile_asm(storage_s, work / "obj/storage-bindings.o")

    # 5. corecrypto-2023 (pbxproj corecrypto_kext sources, without XNU EXTERNAL_HEADERS)
    sys.path.insert(0, str(BASE / "scripts"))
    import pbxproj
    cc_src = work / "src/corecrypto"
    cc_src.mkdir(parents=True)
    with tarfile.open(CORECRYPTO_TAR, "r:") as tf:
        tf.extractall(cc_src, filter="data")
    cc_inc = work / "cc_inc/corecrypto"
    cc_inc.mkdir(parents=True)
    for h in cc_src.glob("*/corecrypto/*.h"):
        shutil.copyfile(h, cc_inc / h.name)
    proj = pbxproj.load(cc_src / "corecrypto.xcodeproj/project.pbxproj")
    pbx_objs = proj["objects"]
    pbx_parents = {child: key for key, val in pbx_objs.items() for child in val.get("children", [])}

    def pbx_resolve(key):
        entry = pbx_objs[key]
        path = entry.get("path", "")
        if entry.get("sourceTree") == "SOURCE_ROOT" or key not in pbx_parents:
            return cc_src / path
        return pbx_resolve(pbx_parents[key]) / path

    cc_target = next(v for v in pbx_objs.values() if v.get("isa") == "PBXNativeTarget" and v.get("name") == "corecrypto_kext")
    cc_phase = next(pbx_objs[k] for k in cc_target["buildPhases"] if pbx_objs[k]["isa"] == "PBXSourcesBuildPhase")
    cc_sources = [pbx_resolve(pbx_objs[k]["fileRef"]) for k in cc_phase["files"] if pbx_objs[pbx_objs[k]["fileRef"]].get("path", "").endswith(".c")]
    cc_flags = [
        "-target", "arm64-apple-ios16.0", "-arch", "arm64", "-isysroot", str(sdk),
        "-mkernel", "-ffreestanding", "-fno-builtin", "-fno-stack-check",
        "-std=gnu99", "-fblocks", "-O2", "-fno-vectorize", "-fno-slp-vectorize",
        "-mno-implicit-float", "-DKERNEL=1", "-DKERNEL_PRIVATE=1", "-DBUILDKERNEL=1",
        "-DCC_USE_ASM=0", "-DNDEBUG=1", "-DCC_DISABLE_RSAKEYGEN=1",
        "-Wno-deprecated-declarations", "-Wno-incompatible-library-redeclaration",
        "-I", str(cc_inc.parent),
        "-I", str(sdk / "System/Library/Frameworks/Kernel.framework/PrivateHeaders"),
        "-I", str(sdk / "System/Library/Frameworks/Kernel.framework/Headers"),
    ]
    cc_inc_flags = []
    for folder in sorted({h.parent for h in cc_src.rglob("*.h") if "test" not in str(h.relative_to(cc_src)).lower()}):
        cc_inc_flags.extend(["-I", str(folder)])
    cc_flags.extend(cc_inc_flags)
    cc_sha256_hw_names = {"ccsha256_di.c", "ccsha256_vng_arm_di.c"}
    cc_sha256_asm_sources = [
        cc_src / "acceleratecrypto/Source/sha256/arm64/sha256_compress_arm64.s",
        cc_src / "acceleratecrypto/Source/sha256/arm64/sha256_compress_arm64neon.s",
    ]
    for asm_src in cc_sha256_asm_sources:
        if not asm_src.is_file():
            raise FileNotFoundError(f"missing corecrypto ARM64 SHA-256 asm: {asm_src}")
    cc_asm_flags = [
        "-target", "arm64-apple-ios16.0", "-arch", "arm64", "-march=armv8-a+crypto",
        "-isysroot", str(sdk), "-x", "assembler-with-cpp",
        "-DKERNEL=1", "-DKERNEL_PRIVATE=1", "-DBUILDKERNEL=1",
        "-D__apple_build_version__=14000000",
        "-I", str(cc_inc.parent),
        *cc_inc_flags,
    ]

    def compile_cc_batch(items, extra_flags):
        objs = [None] * len(items)

        def run_one(item):
            idx, src, obj = item
            obj.parent.mkdir(parents=True, exist_ok=True)
            if src.suffix == ".s":
                cmd = [str(CLANG), *cc_asm_flags, *extra_flags, "-c", str(src), "-o", str(obj)]
            else:
                per_file = ["-UCC_USE_ASM", "-DCC_USE_ASM=1", "-DCCSHA2_VNG_ARM=1"] if src.name in cc_sha256_hw_names else []
                cmd = [str(CLANG), *cc_flags, *per_file, *extra_flags, "-c", str(src), "-o", str(obj)]
            if cc_wrapper:
                cmd = [cc_wrapper, *cmd]
            subprocess.run(cmd, env=env, check=True)
            return idx, obj

        with concurrent.futures.ThreadPoolExecutor(max_workers=8) as pool:
            for idx, obj in pool.map(run_one, items):
                objs[idx] = obj
        return objs

    cc_all_sources = [*cc_sources, *cc_sha256_asm_sources]
    cc_objs = compile_cc_batch(
        [(idx, src, work / f"obj/cc/{idx}_{src.stem}.o") for idx, src in enumerate(cc_all_sources)],
        [],
    )
    make_archive("libcorecrypto_kernel_noasm.a", cc_objs)

    # Namespace colliding symbols against XNU objects (build-corecrypto-14.py --namespace)
    nm_bin = str(TOOL / "CommandLineTools/usr/bin/nm")
    cc_syms = {
        line.strip()
        for line in subprocess.check_output([nm_bin, "-g", "-U", "-j", str(work / "out/libcorecrypto_kernel_noasm.a")], env=env, text=True).splitlines()
        if line.startswith("_")
    }
    xnu_obj_paths = [str(xnu_extract / line) for line in (xnu_dir / "link.filelist").read_text().splitlines() if line.strip()]
    xnu_syms = set()
    for chunk_start in range(0, len(xnu_obj_paths), 200):
        out_nm = subprocess.check_output([nm_bin, "-g", "-U", "-j", *xnu_obj_paths[chunk_start:chunk_start + 200]], env=env, text=True)
        xnu_syms.update(line.strip() for line in out_nm.splitlines() if line.startswith("_"))
    collisions = sorted(cc_syms & xnu_syms)
    ns_h = work / "cc_namespace.h"
    ns_h.write_text("".join(f"#define {name[1:]} cc14_{name[1:]}\n" for name in collisions))
    cc_ns_objs = compile_cc_batch(
        [(idx, src, work / f"obj/cc-ns/{idx}_{src.stem}.o") for idx, src in enumerate(cc_all_sources)],
        ["-include", str(ns_h)],
    )
    make_archive("libcorecrypto_kernel_noasm-namespaced.a", cc_ns_objs)

    vr_crypto_o = compile_obj(
        CLANG,
        BASE / "kits/VerifiedRoot/adapters/xnu_crypto.c",
        work / "obj/xnu_crypto.o",
        ["-std=gnu99", "-I", str(vr_inc), "-I", str(cc_inc.parent)],
    )
    root_inputs_ar = DEVICE / "out/root-external-policies-20261113/libNuwaRootInputs.a"
    root_inputs_dir = work / "obj/root-inputs"
    root_inputs_dir.mkdir(parents=True, exist_ok=True)
    subprocess.run([str(AR), "x", str(root_inputs_ar)], cwd=root_inputs_dir, env=env, check=True)
    make_archive("libShengUfs.a", [
        ufs_late_o, ufs_init_o, vr_o, vr_crypto_o, storage_bind_o,
        root_inputs_dir / "RootAnchor.o", root_inputs_dir / "RootPolicies.o",
    ])

    # 6. NativeRamBlock (late_transform + nuwa_ram_block_init + watchdog policy)
    ram_flags = native_ram_block_flags(variant)
    ram_o = replay_xnu_cpp(
        DEVICE / "package/nuwa-ramblock/NativeRamBlock.cpp",
        work / "obj/NativeRamBlock.o",
        [*ram_flags,
         "-I", str(storage_hdr),
         "-I", str(DEVICE / "package/nuwa-ramblock"),
         "-I", str(DEVICE / "package/nuwa-data-write"),
         "-I", str(BASE / "drivers/RamBlock")],
    )
    ram_late_o = late_transform(ram_o, work / "obj/NativeRamBlock.late.o", "__GLOBAL__sub_I_NativeRamBlock.cpp")
    data_mount_o = replay_xnu_bsd(
        DEVICE / "package/nuwa-data/nuwa_data_mount.c",
        work / "obj/nuwa_data_mount.o",
        ['-DXNU_NUWA_DATA_VOLUME_UUID="B0E0F71F-A265-4038-8F5C-6D3632859DEF"', "-I", str(DEVICE / "package/nuwa-data")],
    )
    systemos_flags = ["-I", str(DEVICE / "package/nuwa-systemos")]
    if variant["diag_sb"]:
        systemos_flags.extend([
            "-DNUWA_SB_THREADS=1",
            "-DNUWA_WAITCHAIN=1",
            "-I", str(DEVICE / "package/nuwa-waitchain"),
        ])
    systemos_o = replay_xnu_bsd(
        DEVICE / "package/nuwa-systemos/nuwa_systemos.c",
        work / "obj/nuwa_systemos.o",
        systemos_flags,
    )
    systemos_iokit_o = replay_xnu_cpp(
        DEVICE / "package/nuwa-systemos/nuwa_systemos_iokit.cpp",
        work / "obj/nuwa_systemos_iokit.o",
        ["-I", str(DEVICE / "package/nuwa-systemos")],
    )
    watchdog_o = replay_xnu_bsd(
        DEVICE / "package/nuwa-watchdog/nuwa_watchdog_policy.c",
        work / "obj/nuwa_watchdog_policy.o",
        ["-DXNU_NUWA_MG_RESET=1"],
    )
    mg_reset_o = replay_xnu_bsd(
        DEVICE / "package/nuwa-watchdog/nuwa_mg_reset.c",
        work / "obj/nuwa_mg_reset.o",
    )
    boot_prefs_o = replay_xnu_bsd(
        DEVICE / "package/NuwaBootPrefs.c",
        work / "obj/NuwaBootPrefs.o",
        ["-I", str(DEVICE / "package")],
    )
    deltas_bin = DEVICE / "out/nuwa-data-deltas/data-deltas.bin"
    deltas_sha256 = "4441ac8bd302aecf80e3272a51fede4148a2b8293ad3733cb3b945a59dcd0fcf"
    deltas_bytes = deltas_bin.read_bytes()
    actual_deltas_sha = hashlib.sha256(deltas_bytes).hexdigest()
    if actual_deltas_sha != deltas_sha256:
        raise ValueError(f"data-deltas.bin sha256 mismatch: {actual_deltas_sha} != {deltas_sha256}")
    deltas_c = work / "src/nuwa_data_deltas_blob.c"
    deltas_c.parent.mkdir(parents=True, exist_ok=True)
    hex_bytes = ", ".join(f"0x{b:02x}" for b in deltas_bytes)
    deltas_c.write_text(
        "#include <stdint.h>\n"
        f"const uint32_t nuwa_data_deltas_size = {len(deltas_bytes)}U;\n"
        f"const uint8_t nuwa_data_deltas_blob[{len(deltas_bytes)}] = {{ {hex_bytes} }};\n",
        encoding="utf-8",
    )
    deltas_o = replay_xnu_bsd(deltas_c, work / "obj/nuwa_data_deltas_blob.o")
    make_archive("libNativeRamBlock.a", [ram_late_o, deltas_o, data_mount_o, systemos_o, systemos_iokit_o, watchdog_o, mg_reset_o, boot_prefs_o])

    # 7. NuwaPlatformPower (+ 20H392 ApplePMGR donor bindings)
    pmgr_inc = work / "pmgr-inc"
    pmgr_inc.mkdir(parents=True, exist_ok=True)
    pmgr_h = (
        "// Generated exact storage/slot ABI; private fields stay opaque.\n"
        "#pragma once\n"
        "#include <IOKit/IOPMGR.h>\n"
        "class ApplePMGR : public IOPMGR {\n"
        " OSDeclareAbstractStructors(ApplePMGR)\n"
        " unsigned char originalPrivate[0x36968-sizeof(IOPMGR)];\n"
        "public:\n"
    )
    pmgr_guards = ""
    for slot in range(177, 325):
        if slot == 312:
            pmgr_h += " virtual uint32_t readAon();\n"
        elif slot == 313:
            pmgr_h += " virtual void writeAon(uint64_t);\n"
        else:
            pmgr_h += f" virtual void opaque{slot}() = 0;\n"
            pmgr_guards += f" void opaque{slot}() override {{ unavailable({slot}); }}\n"
    pmgr_h += '};\nstatic_assert(sizeof(ApplePMGR)==0x36968,"Original provider storage");\n'
    (pmgr_inc / "OriginalPMGRABI.h").write_text(pmgr_h)
    (pmgr_inc / "GuardedPMGRSlots.inc").write_text(pmgr_guards)
    pmgr_o = replay_xnu_cpp(
        DEVICE / "package/NuwaPlatformPower.cpp",
        work / "obj/NuwaPlatformPower.o",
        ["-I", str(pmgr_inc), "-I", str(DEVICE / "package"), "-I", str(xnu_src / "osfmk")],
    )
    pmgr_late_o = late_transform(pmgr_o, work / "obj/NuwaPlatformPower.late.o", "__GLOBAL__sub_I_NuwaPlatformPower.cpp")
    pmgr_bindings = {
        "__ZN9ApplePMGRC2EPK11OSMetaClass": 0xfffffff00465703c,
        "__ZN9ApplePMGRD2Ev": 0xfffffff004657164,
        "__ZN9ApplePMGR10gMetaClassE": 0xfffffff006a0b410,
        "__ZN9ApplePMGR7readAonEv": 0xfffffff004681e04,
        "__ZN9ApplePMGR8writeAonEy": 0xfffffff004681e0c,
        "_nuwa_original_pmgr_nub_create": 0xfffffff0046832d4,
        "_nuwa_original_pmgr_nub_read": 0xfffffff004685734,
        "_nuwa_original_pmgr_nub_write": 0xfffffff004683dbc,
    }
    pmgr_s = work / "pmgr-bindings.S"
    write_bindings_asm(pmgr_s, pmgr_bindings)
    pmgr_bind_o = compile_asm(pmgr_s, work / "obj/pmgr-bindings.o")
    make_archive("libNuwaPlatformPower.a", [pmgr_late_o, pmgr_bind_o])

    # 8. AppleKeyStoreState
    aks_dir = DEVICE / "package/nuwa-aks"
    aks_raw_o = replay_xnu_cpp(aks_dir / "NativeKeyStoreEvents.cpp", work / "obj/NativeKeyStoreEvents.o", ["-I", str(aks_dir)])
    aks_late_o = late_transform(aks_raw_o, work / "obj/NativeKeyStoreEvents.late.o", "__GLOBAL__sub_I_NativeKeyStoreEvents.cpp")
    aks_objs = [
        aks_late_o,
        compile_obj(CLANG, aks_dir / "nuwa_aks.c", work / "obj/nuwa_aks.o", ["-I", str(aks_dir)]),
        replay_xnu_cpp(aks_dir / "nuwa_aks_wrap.cpp", work / "obj/nuwa_aks_wrap.o", ["-I", str(aks_dir)]),
    ]
    make_archive("libAppleKeyStoreState.a", aks_objs)

    # 9. NuwaHidStandin (+ 20H392 IOHIDDevice bindings and audit from derive-nuwa-hid-abi.py)
    hid_mod = load_mod("derive_nuwa_hid_abi", DEVICE / "scripts/derive-nuwa-hid-abi.py")
    hid_cpo_args = []
    raw_iokit_args = iokit_rec["arguments"]
    i = 0
    while i < len(raw_iokit_args):
        a = raw_iokit_args[i]
        if a == iokit_rec["file"]:
            hid_cpo_args.append(str(xnu_src / "iokit/Kernel/IOPlatformExpert.cpp"))
        elif a.startswith("-fsanitize"):
            pass
        elif a.startswith("-ffile-prefix-map="):
            hid_cpo_args.append(f"-ffile-prefix-map={work}=/__nuwa_archives__")
        elif a.startswith("-fmacro-prefix-map="):
            hid_cpo_args.append(f"-fmacro-prefix-map={work}=/__nuwa_archives__")
        elif a.startswith("-fdebug-prefix-map="):
            hid_cpo_args.append(f"-fdebug-prefix-map={work}=/__nuwa_archives__")
        elif a == "-I" and i + 1 < len(raw_iokit_args):
            inc = raw_iokit_args[i + 1]
            if inc == ".":
                inc = str(conf_iokit)
            elif "/.cache/xnu-work/" in inc:
                inc = str(xnu_src / inc.split("/.cache/xnu-work/", 1)[1])
            elif inc.endswith("/.cache/xnu-work"):
                inc = str(xnu_src)
            elif "/.cache/fakeroot/" in inc:
                inc = str(sdk / inc.split("/.cache/fakeroot/", 1)[1].lstrip("/"))
            elif "/EXPORT_HDRS/" in inc:
                inc = str(export_hdrs / inc.split("/EXPORT_HDRS/", 1)[1])
            hid_cpo_args.extend(["-I", inc])
            i += 1
        else:
            hid_cpo_args.append(a)
        i += 1
    hid_cpo = work / "hid.cpo.json"
    hid_cpo.write_text(json.dumps({
        "directory": str(conf_iokit),
        "file": str(xnu_src / "iokit/Kernel/IOPlatformExpert.cpp"),
        "arguments": hid_cpo_args,
    }) + "\n")
    hid_objs = hid_mod.compile_archive(BASE, KERNELCACHE, hid_cpo, work / "hid")
    hid_abi = json.loads((work / "hid/hid-abi.json").read_text())
    make_archive("libNuwaHidStandin.a", hid_objs)

    # 10. NuwaSupport (NuwaHaltRestart late_transform + NuwaHaltInstall + cc_kext PGO stubs)
    stubs_c = work / "nuwa_link_stubs.c"
    stubs_c.write_text(
        "#include <stdbool.h>\n"
        "#include <stdint.h>\n"
        "uint64_t __llvm_profile_get_size_for_buffer_internal(void) { return 0; }\n"
        "int __llvm_profile_write_buffer_internal(void) { return 0; }\n"
        "__attribute__((weak)) bool native_legacy_set_refresh_properties(void *display) { (void)display; return false; }\n"
        "__attribute__((weak)) void native_legacy_vsync_notify(void) {}\n"
        "__attribute__((weak)) void boot_progress_critical_capture(int pid, const char *name, int status, unsigned ns, uint64_t a5, int a6) { (void)pid; (void)name; (void)status; (void)ns; (void)a5; (void)a6; }\n"
        "__attribute__((weak)) void boot_progress_critical_paint(void) {}\n"
        "__attribute__((weak)) void boot_progress_exit_parent(int pid, int ppid) { (void)pid; (void)ppid; }\n"
        "__attribute__((weak)) void boot_progress_sync_draw(void) {}\n"
        "__attribute__((weak)) volatile uint32_t nuwa_dyld_flags_value = 0;\n"
        "__attribute__((weak)) volatile uint64_t nuwa_dyld_flags_read = 0;\n"
        "__attribute__((weak)) bool nuwa_battery_install(void) { return false; }\n"
        "__attribute__((weak)) void nuwa_gpu_boot_diag_rows(char *r44, unsigned long n44, char *r45, unsigned long n45, char *r47, unsigned long n47) { (void)r44; (void)n44; (void)r45; (void)n45; (void)r47; (void)n47; }\n"
        "__attribute__((weak)) void *arm64_platform_sleep_hook = 0;\n"
        "__attribute__((weak)) int iokit_physical_descriptor_close_notify(void *d, void (*cb)(void *), void *ctx) { (void)d; (void)cb; (void)ctx; return -1; }\n"
        "__attribute__((weak)) bool native_adreno_ring_done_lockfree(uint32_t ring_done[2], uint32_t *recovery_epoch) { (void)ring_done; (void)recovery_epoch; return false; }\n"
        "__attribute__((weak)) void sheng_gpu_note_display_wait(void) {}\n"
        "__attribute__((weak)) bool sheng_sched_has_active_gpu_render(void) { return false; }\n"
        "__attribute__((weak)) void sheng_sched_note_gpu_client_thread(void) {}\n"
        "__attribute__((weak)) volatile uint32_t sheng_system_sleeping = 0;\n"
    )
    halt_flags = halt_restart_flags(variant)
    halt_o = replay_xnu_cpp(DEVICE / "package/nuwa-halt-restart/NuwaHaltRestart.cpp", work / "obj/NuwaHaltRestart.o", halt_flags)
    halt_late_o = late_transform(halt_o, work / "obj/NuwaHaltRestart.late.o", "__GLOBAL__sub_I_NuwaHaltRestart.cpp")
    halt_install_o = replay_xnu_cpp(DEVICE / "package/nuwa-halt-restart/NuwaHaltInstall.cpp", work / "obj/NuwaHaltInstall.o", ["-I", str(DEVICE / "package/nuwa-halt-restart")])
    support_objs = [
        halt_late_o,
        halt_install_o,
        compile_obj(CLANG, stubs_c, work / "obj/nuwa_link_stubs.o"),
        compile_obj(CLANG, DEVICE / "package/nuwa-usb-debug/NuwaAutotestCore.c", work / "obj/NuwaAutotestCore.o"),
    ]
    make_archive("libNuwaSupport.a", support_objs)

    # 10b. NuwaBattery (IOPMPowerSource + SM8550 SPMI Observer, gated by nuwa-battery=1)
    bat_dir = DEVICE / "package/power"
    adsp_dir = DEVICE / "package/adsp"
    bat_o = replay_xnu_cpp(
        bat_dir / "NuwaBattery.cpp",
        work / "obj/NuwaBattery.o",
        ["-I", str(bat_dir), "-I", str(adsp_dir)],
    )
    bat_late_o = late_transform(
        bat_o,
        work / "obj/NuwaBattery.late.o",
        "__GLOBAL__sub_I_NuwaBattery.cpp",
    )
    rtc_persist_o = replay_xnu_cpp(
        bat_dir / "NuwaRtcPersist.cpp",
        work / "obj/NuwaRtcPersist.o",
        ["-I", str(bat_dir)],
    )
    sleep_o = replay_xnu_cpp(
        bat_dir / "NuwaSleep.cpp",
        work / "obj/NuwaSleep.o",
        ["-I", str(bat_dir)],
    )
    make_archive("libNuwaBattery.a", [bat_late_o, rtc_persist_o, sleep_o])

    # 10b1. NuwaAdsp (SM8550 ADSP PAS + AOP QMP + SMEM + GLINK + qcom_battmgr + ShengChargeAuth)
    audio_dir = DEVICE / "package/audio"
    adsp_o = replay_xnu_cpp(
        adsp_dir / "NuwaAdsp.cpp",
        work / "obj/NuwaAdsp.o",
        ["-I", str(adsp_dir), "-I", str(audio_dir), "-I", str(bat_dir)],
    )
    charge_auth_o = compile_obj(
        CLANG,
        bat_dir / "ShengChargeAuth.c",
        work / "obj/ShengChargeAuth.o",
        ["-std=gnu11", "-Os", "-nostdinc", "-I", str(bat_dir)],
    )
    make_archive("libNuwaAdsp.a", [adsp_o, charge_auth_o])

    # 10b1b. NuwaSpeaker (SM8550 QUPv3_2 SE0 I2C Dual CS35L41 Stage 1/2 + NuwaAudio IOService)
    spk_o = replay_xnu_cpp(
        audio_dir / "NuwaSpeaker.cpp",
        work / "obj/NuwaSpeaker.o",
        ["-I", str(audio_dir)],
    )
    aud_svc_o = replay_xnu_cpp(
        audio_dir / "NuwaAudioService.cpp",
        work / "obj/NuwaAudioService.o",
        ["-I", str(audio_dir)],
    )
    aud_svc_late_o = late_transform(
        aud_svc_o,
        work / "obj/NuwaAudioService.late.o",
        "__GLOBAL__sub_I_NuwaAudioService.cpp",
    )
    make_archive("libNuwaSpeaker.a", [spk_o, aud_svc_late_o])

    # 10b1c. NuwaWifi (SM8550 PCIe0 + WCN7850 17cb:1107 + Ath12kWifiLegacy MHI/QMI/WMI)
    wifi_dir = DEVICE / "package/wifi"
    smmu4k_dir = pinned_base("kits/ArmSmmu4K")
    wifi_o = replay_xnu_cpp(
        wifi_dir / "NuwaWifi.cpp",
        work / "obj/NuwaWifi.o",
        ["-I", str(wifi_dir)],
    )
    wifi_mhi_o = replay_xnu_cpp(
        wifi_dir / "NuwaWifiMhi.cpp",
        work / "obj/NuwaWifiMhi.o",
        ["-I", str(wifi_dir), "-I", str(smmu4k_dir)],
    )
    wifi_nw_o = replay_xnu_cpp(
        wifi_dir / "NuwaWifiNw.cpp",
        work / "obj/NuwaWifiNw.o",
        ["-I", str(wifi_dir)],
    )
    wifi_net_o = replay_xnu_cpp(
        wifi_dir / "NuwaWifiNet.cpp",
        work / "obj/NuwaWifiNet.o",
        ["-I", str(wifi_dir)],
    )
    wifi_net_late_o = late_transform(
        wifi_net_o,
        work / "obj/NuwaWifiNet.late.o",
        "__GLOBAL__sub_I_NuwaWifiNet.cpp",
    )
    wifi_objs = [wifi_o, wifi_mhi_o, wifi_nw_o, wifi_net_late_o]
    fw_cache_dir = DEVICE / ".bk-cache/wifi-firmware"
    if all((fw_cache_dir / f"{n}.zlib").is_file() for n in ("amss.bin", "m3.bin", "board-2.bin")):
        wifi_fw_store_o = replay_xnu_cpp(
            wifi_dir / "NuwaWifiFwStore.cpp",
            work / "obj/NuwaWifiFwStore.o",
            ["-I", str(wifi_dir)],
        )
        fw_s = work / "obj/NuwaWifiFirmware.S"
        fw_s.write_text(
            ".section __DATA,__data\n.p2align 4\n"
            f".globl _nuwa_wifi_amss_z_start\n_nuwa_wifi_amss_z_start:\n.incbin \"{fw_cache_dir / 'amss.bin.zlib'}\"\n"
            ".globl _nuwa_wifi_amss_z_end\n_nuwa_wifi_amss_z_end:\n.p2align 4\n"
            f".globl _nuwa_wifi_m3_z_start\n_nuwa_wifi_m3_z_start:\n.incbin \"{fw_cache_dir / 'm3.bin.zlib'}\"\n"
            ".globl _nuwa_wifi_m3_z_end\n_nuwa_wifi_m3_z_end:\n.p2align 4\n"
            f".globl _nuwa_wifi_board2_z_start\n_nuwa_wifi_board2_z_start:\n.incbin \"{fw_cache_dir / 'board-2.bin.zlib'}\"\n"
            ".globl _nuwa_wifi_board2_z_end\n_nuwa_wifi_board2_z_end:\n",
            encoding="utf-8",
        )
        fw_o = work / "obj/NuwaWifiFirmware.o"
        subprocess.run(
            ["/opt/unixnu-linux/llvm/bin/clang", "-target", "arm64-apple-ios16.0", "-c", str(fw_s), "-o", str(fw_o)],
            check=True,
        )
        wifi_objs.extend([wifi_fw_store_o, fw_o])
    # Bundle prefix-mapped Ath12kWifiLegacy arm64-apple-ios16.0 objects into libNuwaWifi.a
    ath12k_dir = (
        DEVICE / ".bk-cache/ath12k-ios16-obj"
        if os.environ.get("NUWA_WIFI_LEGACY") == "1"
        else DEVICE / ".bk-cache/ath12k-work/out-ios16"
    )
    ath12k_objs = sorted(ath12k_dir.glob("*.o")) if ath12k_dir.is_dir() else []
    make_archive("libNuwaWifi.a", wifi_objs + ath12k_objs)

    # 10b1d. NuwaCamera (SM8550 CAM_CC + CCI0/1 read-only Front/Rear Sensor Chip ID probe)
    cam_dir = DEVICE / "package/camera"
    cam_o = replay_xnu_cpp(
        cam_dir / "NuwaCamera.cpp",
        work / "obj/NuwaCamera.o",
        ["-I", str(cam_dir)],
    )
    make_archive("libNuwaCamera.a", [cam_o])

    # 10b1e. NuwaBaseband (SM8550 MPSS Stage 1 read-only firmware & SMEM 0<->1 probe)
    bb_dir = DEVICE / "package/baseband"
    bb_o = replay_xnu_cpp(
        bb_dir / "NuwaBaseband.cpp",
        work / "obj/NuwaBaseband.o",
        ["-I", str(bb_dir)],
    )
    make_archive("libNuwaBaseband.a", [bb_o])

    # 10b1f. NuwaHaptics (PM8550B HAP525_HV 130 Hz X-axis LRA linear motor)
    hap_dir = DEVICE / "package/haptics"
    hap_o = replay_xnu_cpp(
        hap_dir / "NuwaHapticsProbe.cpp",
        work / "obj/NuwaHapticsProbe.o",
        ["-I", str(hap_dir), "-I", str(DEVICE / "package/nuwa-touch")],
    )
    make_archive("libNuwaHaptics.a", [hap_o])

    # 10b1f2. NuwaFlash (PM8550 dual-LED flashlight, SPMI PPID 0x1ee)
    flash_dir = DEVICE / "package/flash"
    flash_o = replay_xnu_cpp(
        flash_dir / "NuwaFlashProbe.cpp",
        work / "obj/NuwaFlashProbe.o",
        ["-I", str(flash_dir), "-I", str(DEVICE / "package/nuwa-touch")],
    )
    make_archive("libNuwaFlash.a", [flash_o])

    # 10b1f3. NuwaVideo (SM8550 QcomIris VPU30 + VideoToolboxParavirtualization, opt-out nuwa-vpu=0)
    vid_dir = DEVICE / "package/video"
    sm8550_plat_vid = WORKSPACE / "UniXNU-sm8550-common/kits/Sm8550Platform"
    iris_inc = vid_dir / "QcomIris/include"
    iris_kern = vid_dir / "QcomIris/kernel"
    iris_src = vid_dir / "QcomIris/src"
    iris_shim = vid_dir / "QcomIris/shim"
    iris_linux = vid_dir / "QcomIris/deps/linux/drivers/media/platform/qcom/iris"
    smmu_inc_vid = pinned_base("kits/ArmSmmu4K")
    vid_cflags = [
        "-I", str(vid_dir),
        "-I", str(sm8550_plat_vid),
        "-I", str(adsp_dir),
        "-I", str(iris_inc),
        "-I", str(iris_kern),
        "-I", str(iris_shim),
        "-I", str(iris_linux),
        "-I", str(iris_src),
        "-I", str(smmu_inc_vid),
    ]
    vid_objs = [
        replay_xnu_cpp(vid_dir / "NuwaVideoProbe.cpp", work / "obj/NuwaVideoProbe.o", vid_cflags),
        replay_xnu_cpp(vid_dir / "NuwaVideoToolboxProbe.cpp", work / "obj/NuwaVideoToolboxProbe.o", vid_cflags),
        replay_xnu_bsd(vid_dir / "QcomRpmh.c", work / "obj/QcomRpmh.o", vid_cflags),
        replay_xnu_bsd(vid_dir / "QcomMdt.c", work / "obj/QcomMdt.o", vid_cflags),
        replay_xnu_bsd(iris_linux / "iris_vpu_buffer.c", work / "obj/iris/iris_vpu_buffer.o", vid_cflags),
        replay_xnu_cpp(iris_kern / "IrisMedia.cpp", work / "obj/IrisMedia.o", vid_cflags),
        replay_xnu_cpp(iris_kern / "VtHost.cpp", work / "obj/VtHost.o", vid_cflags),
    ]
    for src_c in sorted(iris_src.glob("*.c")):
        vid_objs.append(replay_xnu_bsd(src_c, work / f"obj/iris/{src_c.stem}.o", vid_cflags))
    vtpv_o = replay_xnu_cpp(iris_kern / "VtParavirt.cpp", work / "obj/VtParavirt.o", vid_cflags)
    vid_objs.append(late_transform(vtpv_o, work / "obj/VtParavirt.late.o", "__GLOBAL__sub_I_VtParavirt.cpp"))
    make_archive("libNuwaVideo.a", vid_objs)

    # 10b1g. NuwaBluetooth (SM8550 QUP2 UART14 + WCN7850 QCA HCI bring-up)
    bt_dir = DEVICE / "package/bluetooth"
    sm8550_plat_bt = WORKSPACE / "UniXNU-sm8550-common/kits/Sm8550Platform"
    bt_geni_o = replay_xnu_bsd(
        bt_dir / "qbt_geni.c",
        work / "obj/qbt_geni.o",
        ["-I", str(bt_dir)],
    )
    bt_core_o = replay_xnu_bsd(
        bt_dir / "qbt_core.c",
        work / "obj/qbt_core.o",
        ["-I", str(bt_dir)],
    )
    bt_linux_cflags = [
        "-I", str(bt_dir),
        "-I", str(bt_dir / "shim"),
        "-I", str(bt_dir / "linux"),
        "-Wno-unused-parameter",
        "-Wno-sign-conversion",
        "-Wno-implicit-int-conversion",
    ]
    bt_linux_o = replay_xnu_bsd(
        bt_dir / "qbt_linux.c",
        work / "obj/qbt_linux.o",
        bt_linux_cflags,
    )
    btqca_o = replay_xnu_bsd(
        bt_dir / "linux/btqca.c",
        work / "obj/btqca.o",
        bt_linux_cflags,
    )
    bt_trans_o = replay_xnu_bsd(
        bt_dir / "qbt_transport.c",
        work / "obj/qbt_transport.o",
        ["-I", str(bt_dir)],
    )
    bt_probe_o = replay_xnu_cpp(
        bt_dir / "NuwaBluetoothProbe.cpp",
        work / "obj/NuwaBluetoothProbe.o",
        ["-I", str(bt_dir), "-I", str(sm8550_plat_bt), "-I", str(DEVICE / "package/nuwa-touch"), "-I", str(adsp_dir)],
    )
    make_archive("libNuwaBluetooth.a", [bt_geni_o, bt_core_o, bt_linux_o, btqca_o, bt_trans_o, bt_probe_o])

    # 10b2. NuwaBacklight (SM8550 MIPI DSI0 AMOLED DCS 0x51, independent of GPU/Battery, gated by nuwa-backlight=1)
    bl_o = replay_xnu_cpp(
        bat_dir / "NuwaBacklight.cpp",
        work / "obj/NuwaBacklight.o",
        ["-I", str(bat_dir)],
    )
    bl_late_o = late_transform(
        bl_o,
        work / "obj/NuwaBacklight.late.o",
        "__GLOBAL__sub_I_NuwaBacklight.cpp",
    )
    make_archive("libNuwaBacklight.a", [bl_late_o])

    # 10c. NuwaTouch (QcomGeniSpi + FtsProtocol/FtsTouchCore + NuwaTouchProbe, gated by nuwa-touch=1..4)
    touch_dir = DEVICE / "package/nuwa-touch"
    geni_dir = BASE / "drivers/QcomGeniSpi"
    touch_c_flags = ["-std=gnu11", "-Os", "-nostdinc", "-I", str(geni_dir), "-I", str(touch_dir)]
    touch_objs = [
        compile_obj(CLANG, geni_dir / "GeniSpi.c", work / "obj/GeniSpi.o", touch_c_flags),
        compile_obj(CLANG, touch_dir / "FtsProtocol.c", work / "obj/FtsProtocol.o", touch_c_flags),
        compile_obj(CLANG, touch_dir / "FtsTouchCore.c", work / "obj/FtsTouchCore.o", touch_c_flags),
        replay_xnu_cpp(
            touch_dir / "NuwaTouchProbe.cpp",
            work / "obj/NuwaTouchProbe.o",
            ["-I", str(geni_dir), "-I", str(touch_dir)],
        ),
        replay_xnu_cpp(
            touch_dir / "NuwaButtons.cpp",
            work / "obj/NuwaButtons.o",
            ["-I", str(touch_dir)],
        ),
    ]
    make_archive("libNuwaTouch.a", touch_objs)

    # 10d. GPU Phase 3 (Adreno 740 + ArmSmmu4K + AdrenoPM4 + AdrenoFirmware + Sm8550Platform + NativeGOPPresenter + NuwaGpuProbe)
    if variant["gpu"]:
        gpu_dir = DEVICE / "package/nuwa-gpu"
        gpu_inputs_dir = gpu_dir / "include"
        smmu_kit = pinned_base("kits/ArmSmmu4K")
        pm4_kit = BASE / "kits/AdrenoPM4"
        fw_kit = BASE / "kits/AdrenoFirmware"
        sm8550_plat = WORKSPACE / "UniXNU-sm8550-common/kits/Sm8550Platform"
        adreno_drv = pinned_base("drivers/Adreno740")
        adreno_metal = BASE / "drivers/AdrenoMetal"
        gfb_dir = pinned_base("drivers/GopFramebuffer")

        compat_inc = work / "src/nuwa-gpu-compat"
        compat_inc.mkdir(parents=True, exist_ok=True)
        for sheng_name, nuwa_name in (
            ("ShengGmuSource.h", "NuwaGmuSource.h"),
            ("ShengGmuCommandDbSource.h", "NuwaGmuCommandDbSource.h"),
            ("ShengGmuVotesSource.h", "NuwaGmuVotesSource.h"),
            ("ShengGpuSmmuSource.h", "NuwaGpuSmmuSource.h"),
        ):
            guard = sheng_name.upper().replace(".", "_")
            extra_def = (
                "#define SHENG_GMU_VOTES_CHIP_ID NUWA_GMU_VOTES_CHIP_ID\n"
                if sheng_name == "ShengGmuVotesSource.h"
                else ""
            )
            (compat_inc / sheng_name).write_text(
                f"#ifndef {guard}\n#define {guard}\n"
                "#ifndef NUWA_PROVIDE_SHENG_PLATFORM_ALIASES\n"
                "#define NUWA_PROVIDE_SHENG_PLATFORM_ALIASES 1\n"
                "#endif\n"
                f'#include "{nuwa_name}"\n{extra_def}#endif\n',
                encoding="utf-8",
            )

        gpu_c_base = ["-std=gnu11", "-O2", "-mgeneral-regs-only", "-nostdinc"]
        smmu_objs = [
            compile_obj(CLANG, p, work / f"obj/gpu-smmu/{p.stem}.o", [*gpu_c_base, "-I", str(smmu_kit)])
            for p in sorted(smmu_kit.glob("ArmSmmu4K*.c"))
        ]
        make_archive("libArmSmmu4K.a", smmu_objs)

        pm4_objs = [
            compile_obj(CLANG, p, work / f"obj/gpu-pm4/{p.stem}.o", [*gpu_c_base, "-I", str(pm4_kit)])
            for p in sorted(pm4_kit.glob("Adreno*.c"))
        ]
        make_archive("libAdrenoPM4.a", pm4_objs)

        fw_objs = [
            compile_obj(CLANG, p, work / f"obj/gpu-fw/{p.stem}.o", [*gpu_c_base, "-I", str(fw_kit)])
            for p in sorted(fw_kit.glob("Adreno*.c"))
        ]
        make_archive("libAdrenoFirmware.a", fw_objs)

        plat_flags = [
            *gpu_c_base,
            "-I", str(compat_inc),
            "-I", str(gpu_inputs_dir),
            "-I", str(sm8550_plat),
            "-I", str(fw_kit),
            "-I", str(smmu_kit),
        ]
        plat_objs = [
            compile_obj(CLANG, sm8550_plat / name, work / f"obj/gpu-plat/{Path(name).stem}.o", plat_flags)
            for name in ("ShengGmu.c", "ShengGmuCommandDb.c", "ShengGpuSmmu.c", "Sm8550Gcc.c", "Sm8550GeniUart.c", "Sm8550VideoCc.c", "Sm8550AppsSmmu.c")
        ]
        plat_objs.append(
            compile_obj(CLANG, gpu_dir / "NuwaGmuVotes.c", work / "obj/gpu-plat/NuwaGmuVotes.o", plat_flags)
        )
        make_archive("libSm8550Platform.a", plat_objs)

        adreno_inc_flags = [
            "-I", str(adreno_drv),
            "-I", str(smmu_kit),
            "-I", str(pm4_kit),
            "-I", str(fw_kit),
            "-I", str(sm8550_plat),
            "-I", str(compat_inc),
            "-I", str(gpu_inputs_dir),
        ]
        adreno_objs = []
        for cpp in sorted(adreno_drv.glob("*.cpp")):
            if cpp.name.endswith("Test.cpp"):
                continue
            if cpp.name == "NativeAdrenoAccelerator.cpp":
                acc_o = replay_xnu_cpp(
                    cpp,
                    work / "obj/gpu-adreno/NativeAdrenoAccelerator.o",
                    [*adreno_inc_flags, "-I", str(adreno_metal)],
                )
                acc_late_o = late_transform(
                    acc_o,
                    work / "obj/gpu-adreno/NativeAdrenoAccelerator.late.o",
                    "__GLOBAL__sub_I_NativeAdrenoAccelerator.cpp",
                )
                adreno_objs.append(acc_late_o)
            else:
                adreno_objs.append(
                    replay_xnu_cpp(cpp, work / f"obj/gpu-adreno/{cpp.stem}.o", adreno_inc_flags)
                )
        adreno_objs.append(compile_asm(gpu_dir / "adreno-original-bindings.S", work / "obj/gpu-adreno/adreno-bindings.o"))
        adreno_objs.append(compile_asm(gpu_dir / "adreno-original-addresses.S", work / "obj/gpu-adreno/adreno-addresses.o"))
        make_archive("libAdreno740.a", adreno_objs)

        gop_pres_o = replay_xnu_cpp(
            gfb_dir / "NativeGOPPresenter.cpp",
            work / "obj/gpu-gop/NativeGOPPresenter.o",
            ["-I", str(gfb_dir)],
        )
        make_archive("libNativeGOPPresenter.a", [gop_pres_o])

        probe_o = replay_xnu_cpp(
            gpu_dir / "NuwaGpuProbe.cpp",
            work / "obj/gpu-probe/NuwaGpuProbe.o",
            [
                "-I", str(adreno_drv),
                "-I", str(sm8550_plat),
                "-I", str(compat_inc),
                "-I", str(gpu_inputs_dir),
                "-I", str(fw_kit),
                "-I", str(pm4_kit),
                "-I", str(smmu_kit),
            ],
        )
        fw_cache_dir = DEVICE / ".cache/firmware/nuwa-gpu/qcom"
        gmu_fw_path = fw_cache_dir / "gmu_gen70200.bin"
        sqe_fw_path = fw_cache_dir / "a740_sqe.fw"
        zap_fw_path = fw_cache_dir / "sm8550/nuwa/a740_zap.mbn"
        gmu_fw_bytes = gmu_fw_path.read_bytes()
        sqe_fw_bytes = sqe_fw_path.read_bytes()
        zap_fw_bytes = zap_fw_path.read_bytes()
        gmu_fw_sha = hashlib.sha256(gmu_fw_bytes).hexdigest()
        sqe_fw_sha = hashlib.sha256(sqe_fw_bytes).hexdigest()
        zap_fw_sha = hashlib.sha256(zap_fw_bytes).hexdigest()
        if len(gmu_fw_bytes) != 66844 or gmu_fw_sha != "1a2a419c39046d3141fc5fed5aa7f971de2db40cc7a1d89693c3e26fad64dd98":
            raise ValueError(f"gmu_gen70200.bin mismatch: len={len(gmu_fw_bytes)} sha256={gmu_fw_sha}")
        if len(sqe_fw_bytes) != 75380 or sqe_fw_sha != "6d38046654333a6a5a4ee77ab67abc24e3c0c5c68237513afe98e94da8fc9fcc":
            raise ValueError(f"a740_sqe.fw mismatch: len={len(sqe_fw_bytes)} sha256={sqe_fw_sha}")
        if len(zap_fw_bytes) != 12088 or zap_fw_sha != "82270518ff11be7803bf50435860d455a52ebec9516b25dee6e83cf3304dd275":
            raise ValueError(f"a740_zap.mbn mismatch: len={len(zap_fw_bytes)} sha256={zap_fw_sha}")

        def _c_byte_array(sym_name, data):
            lines = [f"const uint8_t {sym_name}[{len(data)}] = {{"]
            for off in range(0, len(data), 16):
                chunk = ",".join(f"0x{b:02x}" for b in data[off : off + 16])
                lines.append(f"  {chunk},")
            lines.append("};")
            lines.append(f"const uint64_t {sym_name}_size = {len(data)}ULL;")
            return "\n".join(lines) + "\n"

        fw_blob_c = work / "src/nuwa_adreno_fw.c"
        fw_blob_c.parent.mkdir(parents=True, exist_ok=True)
        fw_blob_c.write_text(
            "/* Generated from .cache/firmware/nuwa-gpu/qcom (not stored in Git). */\n"
            "#include <stdint.h>\n"
            + _c_byte_array("native_adreno_firmware_image", gmu_fw_bytes)
            + _c_byte_array("native_adreno_sqe_firmware_image", sqe_fw_bytes)
            + _c_byte_array("nuwa_adreno_zap_firmware_image", zap_fw_bytes),
            encoding="utf-8",
        )
        cpufreq_o = replay_xnu_cpp(
            gpu_dir / "NuwaCpuFreq.cpp",
            work / "obj/gpu-probe/NuwaCpuFreq.o",
            [],
        )
        fw_blob_o = compile_obj(CLANG, fw_blob_c, work / "obj/gpu-probe/nuwa_adreno_fw.o", gpu_c_base)
        gpu_stub_flags = ("-DNUWA_USB_DEBUG=1",) if variant["usb_debug"] else ()
        gpu_stubs_o = compile_asm(gpu_dir / "nuwa_gpu_stubs.S", work / "obj/gpu-probe/nuwa_gpu_stubs.o", gpu_stub_flags)
        gpu_probe_objs = [probe_o, cpufreq_o, fw_blob_o, gpu_stubs_o]
        if variant["usb_debug"]:
            usb_o = replay_xnu_cpp(
                DEVICE / "package/nuwa-usb-debug/NuwaUsbDebug.cpp",
                work / "obj/gpu-probe/NuwaUsbDebug.o",
                [],
            )
            gpu_probe_objs.append(usb_o)
        make_archive("libNuwaGpuProbe.a", gpu_probe_objs)

    # 10b. SoftwareAES (pure-integer -mgeneral-regs-only IOAESAccelerator for 20H392 —
    # avoids 20H392 corecrypto NEON/aese FP traps in kernel mode; unblocks AppleImage4 / wifid)
    aes_src_dir = pinned_base("drivers/SoftwareAES")
    aes_pkg_dir = DEVICE / "package/nuwa-aes"
    aes_o = replay_xnu_cpp(
        aes_pkg_dir / "NuwaNativeAES.cpp",
        work / "obj/nuwa-aes/NuwaNativeAES.o",
        ["-mgeneral-regs-only", "-I", str(aes_src_dir), "-I", str(sdk / "usr/local/include")],
    )
    aes_late_o = late_transform(
        aes_o,
        work / "obj/nuwa-aes/NuwaNativeAES.late.o",
        "__GLOBAL__sub_I_NuwaNativeAES.cpp",
    )
    aes_init_o = replay_xnu_cpp(
        aes_pkg_dir / "NuwaAesInit.cpp",
        work / "obj/nuwa-aes/NuwaAesInit.o",
        ["-I", str(sdk / "usr/local/include")],
    )
    aes_bind_o = compile_asm(
        aes_pkg_dir / "nuwa_aes_bindings_20h392.S",
        work / "obj/nuwa-aes/nuwa_aes_bindings_20h392.o",
    )
    make_archive("libNuwaSoftwareAES.a", [aes_late_o, aes_init_o, aes_bind_o])

    # 11. firehose_kernel
    ldisp = work / "src/libdispatch"
    ldisp.mkdir(parents=True)
    with tarfile.open(LIBDISPATCH_TAR, "r:") as tf:
        tf.extractall(ldisp, filter="data")
    fh_o = compile_obj(
        CLANG,
        ldisp / "src/firehose/firehose_buffer.c",
        work / "obj/firehose_buffer.o",
        ["-std=gnu11", "-Os", "-nostdinc", "-Wno-packed",
         "-DDISPATCH_USE_DTRACE=0", "-DOS_ATOMIC_CONFIG_MEMORY_ORDER_DEPENDENCY=1",
         "-DOS_ATOMIC_CONFIG_STARVATION_FREE_ONLY=0",
         "-I", str(ldisp), "-I", str(sdk / "usr/local/include/os"),
         "-I", str(sdk / "usr/local/include/firehose")],
    )
    make_archive("libfirehose_kernel.a", [fh_o])

    extra_archive_files = {}
    if variant["diag_sb"]:
        wc_src = work / "src/NuwaWaitchain.c"
        wc_src.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(DEVICE / "package/nuwa-waitchain/NuwaWaitchain.c", wc_src)
        wc_flags = [
            "-DNUWA_WAITCHAIN=1",
            "-Wno-shorten-64-to-32",
            "-Wno-sign-conversion",
            "-I", str(DEVICE / "package/nuwa-waitchain"),
        ]
        for obj_name, src_path in (
            ("mach_msg.o", xnu_src / "osfmk/ipc/mach_msg.c"),
            ("ipc_kmsg.o", xnu_src / "osfmk/ipc/ipc_kmsg.c"),
            ("ipc_mqueue.o", xnu_src / "osfmk/ipc/ipc_mqueue.c"),
            ("NuwaWaitchain.o", wc_src),
        ):
            extra_archive_files[f"waitchain/{obj_name}"] = replay_xnu_c(
                src_path, work / "obj/waitchain" / obj_name, wc_flags
            )

    with tarfile.open(output / "archives.tar", "w") as tf:
        for name, path in sorted({**built_archives, **extra_archive_files}.items()):
            info = tf.gettarinfo(str(path), arcname=name)
            info.uid = info.gid = info.mtime = 0
            info.uname = info.gname = ""
            with path.open("rb") as f:
                tf.addfile(info, f)

    manifest = {
        "scope": "nuwa-archives",
        "variant": variant,
        "seed_shngseed2": SEED_SHNGSEED2[variant["seed_profile"]],
        "archives": [{"name": name, "sha256": sha256(path)} for name, path in sorted(built_archives.items())],
        "waitchain_objects": sorted(extra_archive_files),
        "display_abi": display_abi,
        "display_original_relocations": disp_audit["original_relocations"],
        "hid_abi": hid_abi,
    }
    (output / "archives.json").write_text(json.dumps(manifest, indent=2) + "\n")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--headers", type=Path, required=True)
    parser.add_argument("--xnu", type=Path, nargs="+", required=True)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    build(args.headers.resolve(), args.xnu[0].parent.resolve(), args.output.resolve())


if __name__ == "__main__":
    main()
