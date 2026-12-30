#!/usr/bin/env python3
"""Buildkit stage: upstream-archives."""
import argparse
import json
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent))
from stage_common import (  # noqa: E402
    BOARD_ROOT, UPSTREAM_ROOT, apply_patch_in_private_dir, assemble_tree,
    build_env, make_ctx, run_archive_entry, sha256_file, sync_private_copy,
)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--xnu-headers', nargs='+', required=False)
    parser.add_argument('--xnu-objects', nargs='+', required=False)
    parser.add_argument('--output', required=True)
    args = parser.parse_args()
    if not args.xnu_headers and not args.xnu_objects:
        parser.error('one of --xnu-headers or --xnu-objects is required')

    ctx = make_ctx()
    import shutil
    a740_dir = ctx.tree / 'drivers/Adreno740'
    if a740_dir.exists() and not a740_dir.is_symlink():
        shutil.rmtree(a740_dir)
    modules = assemble_tree(ctx)
    env = build_env(ctx, modules)
    env['UNIXNU_PATCH_LIST'] = str(ctx.work / 'xnu-patches.list')
    specs = {spec['id']: spec for spec in ctx.component_specs}

    sync_private_copy(UPSTREAM_ROOT / 'drivers/RamBlock', ctx.tree / 'drivers/RamBlock')
    apply_patch_in_private_dir(
        ctx.tree / 'drivers/RamBlock',
        BOARD_ROOT / 'patches/components/RamBlock-nuwa-auto-init.patch',
        'NativeRamBlock.cpp',
        'kept foreign/non-blank store',
    )
    apply_patch_in_private_dir(
        ctx.tree / 'drivers/RamBlock',
        BOARD_ROOT / 'patches/components/RamBlock-nuwa-readv8.patch',
        'NativeRamBlock.cpp',
        'kReadExtra = 7',
    )
    shutil.copy2(
        BOARD_ROOT / 'package/nuwa-ramblock/NuwaDataDelta.h',
        ctx.tree / 'drivers/RamBlock/NuwaDataDelta.h',
    )
    apply_patch_in_private_dir(
        ctx.tree / 'drivers/RamBlock',
        BOARD_ROOT / 'patches/components/RamBlock-nuwa-data-deltas.patch',
        'NativeRamBlock.cpp',
        'nuwa_data_deltas_blob',
    )
    sync_private_copy(UPSTREAM_ROOT / 'drivers/Adreno740', ctx.tree / 'drivers/Adreno740')
    am_link = ctx.tree / 'drivers/AdrenoMetal'
    if not am_link.exists() and not am_link.is_symlink():
        am_link.symlink_to(UPSTREAM_ROOT / 'drivers/AdrenoMetal')
    apply_patch_in_private_dir(
        ctx.tree / 'drivers/Adreno740',
        BOARD_ROOT / 'patches/components/Adreno740-nuwa-ubwc-mode.patch',
        'NativeAdrenoUserClient.cpp',
        'native_dpu9_ubwc_mode',
    )
    shutil.copy2(
        BOARD_ROOT / 'package/common/NuwaGpuLedgerPolicy.h',
        ctx.tree / 'drivers/Adreno740/NuwaGpuLedgerPolicy.h',
    )
    apply_patch_in_private_dir(
        ctx.tree / 'drivers/Adreno740',
        BOARD_ROOT / 'patches/components/Adreno740-nuwa-gpu-ledger.patch',
        'NativeAdrenoMemory.cpp',
        'native_adreno_ledger_diag',
    )

    # Align with iOS 16 commit 1fa0f36: enable ARMv8 Crypto Extensions HW SHA-256 strictly for
    # ccsha256_di.c / ccsha256_vng_arm_di.c + the two leaf assembly files (BUILDKERNEL=1 saves NEON regs).
    cc_script = ctx.tree / 'scripts/build-corecrypto-14.py'
    if cc_script.is_file():
        cc_text = cc_script.read_text(encoding='utf-8')
        if 'sha256_compress_arm64.s' not in cc_text:
            old_sources = (
                "sources = [resolve(objects[key]['fileRef']) for key in phase['files']\n"
                "           if objects[objects[key]['fileRef']].get('path', '').endswith('.c')]"
            )
            new_sources = (
                "sources = [resolve(objects[key]['fileRef']) for key in phase['files']\n"
                "           if objects[objects[key]['fileRef']].get('path', '').endswith('.c')]\n"
                "cc_sha256_hw_names = {'ccsha256_di.c', 'ccsha256_vng_arm_di.c'}\n"
                "cc_sha256_asm = [\n"
                "    SOURCE / 'acceleratecrypto/Source/sha256/arm64/sha256_compress_arm64.s',\n"
                "    SOURCE / 'acceleratecrypto/Source/sha256/arm64/sha256_compress_arm64neon.s',\n"
                "]\n"
                "for asm_src in cc_sha256_asm:\n"
                "    if not asm_src.is_file():\n"
                "        raise SystemExit(f'Missing corecrypto ARM64 SHA-256 asm: {asm_src}')\n"
                "sources.extend(cc_sha256_asm)"
            )
            old_compile = (
                "    result = subprocess.run([*command, '-c', source, '-o', destination], stdout=subprocess.PIPE,\n"
                "                            stderr=subprocess.STDOUT, text=True)"
            )
            new_compile = (
                "    if source.suffix == '.s':\n"
                "        inc_flags = []\n"
                "        for _i, _a in enumerate(command):\n"
                "            if _a == '-I' and _i + 1 < len(command):\n"
                "                inc_flags.extend(['-I', command[_i + 1]])\n"
                "            elif _a.startswith('-I') and len(_a) > 2:\n"
                "                inc_flags.append(_a)\n"
                "        per_cmd = ['xcrun', '--sdk', 'iphoneos', 'clang', '-target', TRIPLE, '-march=armv8-a+crypto',\n"
                "                   '-isysroot', sdk, '-x', 'assembler-with-cpp',\n"
                "                   '-DKERNEL=1', '-DKERNEL_PRIVATE=1', '-DBUILDKERNEL=1',\n"
                "                   '-D__apple_build_version__=14000000', *inc_flags]\n"
                "    elif source.name in cc_sha256_hw_names:\n"
                "        per_cmd = [*command, '-UCC_USE_ASM', '-DCC_USE_ASM=1', '-DCCSHA2_VNG_ARM=1']\n"
                "    else:\n"
                "        per_cmd = command\n"
                "    result = subprocess.run([*per_cmd, '-c', source, '-o', destination], stdout=subprocess.PIPE,\n"
                "                            stderr=subprocess.STDOUT, text=True)"
            )
            if old_sources not in cc_text or old_compile not in cc_text:
                raise RuntimeError('Unexpected build-corecrypto-14.py layout; refusing blind HW SHA-256 patch')
            cc_text = cc_text.replace(old_sources, new_sources, 1).replace(old_compile, new_compile, 1)
            cc_text = cc_text.replace("'assembly_enabled': False", "'assembly_enabled': True", 1)
            cc_script.write_text(cc_text, encoding='utf-8')

    # Ensure 22G100 IOAcceleratorES base ABI is used instead of hardcoded 24A446.
    ioacc_src = BOARD_ROOT / 'scripts/data/ioaccelerator-base-abi-22G100.json'
    if ioacc_src.is_file():
        ioacc_dst = ctx.tree / 'scripts/data/ioaccelerator-base-abi-22G100.json'
        ioacc_dst.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(ioacc_src, ioacc_dst)
    accel_script = ctx.tree / 'scripts/build-adreno740-accelerator.py'
    if accel_script.is_file() and not accel_script.is_symlink():
        atxt = accel_script.read_text(encoding='utf-8')
        atxt2 = atxt.replace(
            "FILESET = ARCH == 'arm64e' and IOS_VERSION.split('.')[0] == '27'",
            "FILESET = ARCH == 'arm64e' and IOS_VERSION.split('.')[0] in ('18', '27')",
            1,
        ).replace(
            "if os.environ.get('UNIXNU_XNU_TARGET') != 'macosx':",
            "if os.environ.get('UNIXNU_XNU_TARGET') != 'macosx' and not os.environ.get('UNIXNU_IPSW_BUILD'):",
            1,
        )
        if atxt2 != atxt:
            accel_script.write_text(atxt2, encoding='utf-8')

    # Heap-allocate the 4 KiB zero-fill buffer in AppleKeyStoreState's private copy to prevent 4K kernel stack overflow (#21).
    sync_private_copy(UPSTREAM_ROOT / 'drivers/AppleKeyStoreState', ctx.tree / 'drivers/AppleKeyStoreState')
    kb_file = ctx.tree / 'drivers/AppleKeyStoreState/NativeKeyStoreKeybagFile.h'
    if kb_file.is_file():
        kb_txt = kb_file.read_text(encoding='utf-8')
        old_zeros = (
            "        uint8_t zeros[unixnu::aks_keybag::kSlotSize];\n"
            "        memset(zeros, 0, sizeof zeros);\n"
            "        int resid = 0;\n"
            "        for (uint32_t s = 0; s < 2u && !err; ++s) {\n"
            "            err = vn_rdwr(UIO_WRITE, vp, reinterpret_cast<char *>(zeros),\n"
            "                          static_cast<int>(sizeof zeros),\n"
            "                          static_cast<off_t>(s) * static_cast<off_t>(sizeof zeros),\n"
            "                          UIO_SYSSPACE, IO_UNIT, vfs_context_ucred(ctx), &resid, vfs_context_proc(ctx));\n"
            "            if (!err && resid != 0) err = EIO;\n"
            "        }"
        )
        new_zeros = (
            "        constexpr size_t kZeroSz = unixnu::aks_keybag::kSlotSize;\n"
            "        uint8_t *zeros = static_cast<uint8_t *>(IOMallocData(kZeroSz));\n"
            "        if (!zeros) {\n"
            "            err = ENOMEM;\n"
            "        } else {\n"
            "            memset(zeros, 0, kZeroSz);\n"
            "            int resid = 0;\n"
            "            for (uint32_t s = 0; s < 2u && !err; ++s) {\n"
            "                err = vn_rdwr(UIO_WRITE, vp, reinterpret_cast<char *>(zeros),\n"
            "                              static_cast<int>(kZeroSz),\n"
            "                              static_cast<off_t>(s) * static_cast<off_t>(kZeroSz),\n"
            "                              UIO_SYSSPACE, IO_UNIT, vfs_context_ucred(ctx), &resid, vfs_context_proc(ctx));\n"
            "                if (!err && resid != 0) err = EIO;\n"
            "            }\n"
            "            IOFreeData(zeros, kZeroSz);\n"
            "        }"
        )
        if old_zeros in kb_txt:
            kb_file.write_text(kb_txt.replace(old_zeros, new_zeros, 1), encoding='utf-8')

    # Heap-allocate remaining large AKS stack buffers in private copy (#21).
    aks_ev = ctx.tree / 'drivers/AppleKeyStoreState/NativeKeyStoreEvents.cpp'
    if aks_ev.is_file():
        ev_txt = aks_ev.read_text(encoding='utf-8')
        old_out = (
            "    uint8_t outRaw[3584];\n"
            "    unixnu::aks_refkey::DerBuf outBuf{outRaw, sizeof outRaw};\n"
            "    int32_t bag = static_cast<int32_t>(static_cast<uint32_t>(args->scalarInput[0]));\n"
            "    int32_t rc = unixnu::aks_refkey::handleRefKeyMethod(\n"
            "        crypto, bag, static_cast<const uint8_t *>(args->structureInput), args->structureInputSize, outBuf);\n"
            "    if (rc != unixnu::aks_refkey::kReturnSuccess) {\n"
            "        unixnu::aks_refkey::wipeBytes(outRaw, sizeof outRaw);\n"
            "        return static_cast<IOReturn>(rc);\n"
            "    }\n"
            "    IOReturn writeRc = kIOReturnSuccess;\n"
            "    if (outBuf.len > 0) {\n"
            "        writeRc = writeOutput(args, outBuf.data, outBuf.len);\n"
            "    } else if (args->structureOutputDescriptor) {\n"
            "        args->structureOutputDescriptorSize = 0;\n"
            "    } else {\n"
            "        args->structureOutputSize = 0;\n"
            "    }\n"
            "    unixnu::aks_refkey::wipeBytes(outRaw, sizeof outRaw);\n"
            "    return writeRc;"
        )
        new_out = (
            "    constexpr size_t kOutRawSz = 3584u;\n"
            "    uint8_t *outRaw = static_cast<uint8_t *>(IOMallocData(kOutRawSz));\n"
            "    if (!outRaw) return kIOReturnNoMemory;\n"
            "    unixnu::aks_refkey::DerBuf outBuf{outRaw, kOutRawSz};\n"
            "    int32_t bag = static_cast<int32_t>(static_cast<uint32_t>(args->scalarInput[0]));\n"
            "    int32_t rc = unixnu::aks_refkey::handleRefKeyMethod(\n"
            "        crypto, bag, static_cast<const uint8_t *>(args->structureInput), args->structureInputSize, outBuf);\n"
            "    if (rc != unixnu::aks_refkey::kReturnSuccess) {\n"
            "        unixnu::aks_refkey::wipeBytes(outRaw, kOutRawSz);\n"
            "        IOFreeData(outRaw, kOutRawSz);\n"
            "        return static_cast<IOReturn>(rc);\n"
            "    }\n"
            "    IOReturn writeRc = kIOReturnSuccess;\n"
            "    if (outBuf.len > 0) {\n"
            "        writeRc = writeOutput(args, outBuf.data, outBuf.len);\n"
            "    } else if (args->structureOutputDescriptor) {\n"
            "        args->structureOutputDescriptorSize = 0;\n"
            "    } else {\n"
            "        args->structureOutputSize = 0;\n"
            "    }\n"
            "    unixnu::aks_refkey::wipeBytes(outRaw, kOutRawSz);\n"
            "    IOFreeData(outRaw, kOutRawSz);\n"
            "    return writeRc;"
        )
        if old_out in ev_txt:
            aks_ev.write_text(ev_txt.replace(old_out, new_out, 1), encoding='utf-8')

    aks_rk = ctx.tree / 'drivers/AppleKeyStoreState/NativeKeyStoreRefKey.h'
    if aks_rk.is_file():
        rk_txt = aks_rk.read_text(encoding='utf-8')
        old_scratch = (
            "    uint8_t outerScratch[1024];\n"
            "    DictEntrySpec outerSpecs[2];\n"
            "    size_t outerCount = 0;\n"
            "    outerSpecs[outerCount++] = {\"rk\", innerRk.view()};\n"
            "    if (ed.data) outerSpecs[outerCount++] = {\"ed\", ed};\n"
            "    blobOut.reset();\n"
            "    if (!writeSortedDict(blobOut, outerSpecs, outerCount, outerScratch, sizeof outerScratch)) {\n"
            "        return kReturnNoSpace;\n"
            "    }\n"
            "    return kReturnSuccess;"
        )
        new_scratch = (
            "#ifdef KERNEL\n"
            "    constexpr size_t kOuterScratchSz = 1024u;\n"
            "    uint8_t *outerScratch = static_cast<uint8_t *>(IOMallocData(kOuterScratchSz));\n"
            "    if (!outerScratch) return kReturnNoSpace;\n"
            "#else\n"
            "    constexpr size_t kOuterScratchSz = 1024u;\n"
            "    uint8_t outerScratch[kOuterScratchSz];\n"
            "#endif\n"
            "    DictEntrySpec outerSpecs[2];\n"
            "    size_t outerCount = 0;\n"
            "    outerSpecs[outerCount++] = {\"rk\", innerRk.view()};\n"
            "    if (ed.data) outerSpecs[outerCount++] = {\"ed\", ed};\n"
            "    blobOut.reset();\n"
            "    const bool outerOk = writeSortedDict(blobOut, outerSpecs, outerCount, outerScratch, kOuterScratchSz);\n"
            "#ifdef KERNEL\n"
            "    wipeBytes(outerScratch, kOuterScratchSz);\n"
            "    IOFreeData(outerScratch, kOuterScratchSz);\n"
            "#endif\n"
            "    if (!outerOk) {\n"
            "        return kReturnNoSpace;\n"
            "    }\n"
            "    return kReturnSuccess;"
        )
        old_blob = (
            "        uint8_t blobRaw[1024];\n"
            "        uint8_t cipherRaw[kMaxPlaintextSize + 64];\n"
            "        DerBuf blobDer{blobRaw, sizeof blobRaw};\n"
            "        DerBuf cipherDer{cipherRaw, sizeof cipherRaw};\n"
            "        int32_t r = buildRefKeyBlob(crypto, keyClass, keyType, edDer, keyId, blobDer);\n"
            "        if (!r) r = sealPayload(crypto, keyClass, keyId, plain, cipherDer);\n"
            "        wipeBytes(keyId, sizeof keyId);\n"
            "        if (r) return r;"
        )
        new_blob = (
            "#ifdef KERNEL\n"
            "        constexpr size_t kBlobRawSz = 1024u;\n"
            "        uint8_t *blobRaw = static_cast<uint8_t *>(IOMallocData(kBlobRawSz));\n"
            "        if (!blobRaw) return kReturnNoSpace;\n"
            "#else\n"
            "        constexpr size_t kBlobRawSz = 1024u;\n"
            "        uint8_t blobRaw[kBlobRawSz];\n"
            "#endif\n"
            "        uint8_t cipherRaw[kMaxPlaintextSize + 64];\n"
            "        DerBuf blobDer{blobRaw, kBlobRawSz};\n"
            "        DerBuf cipherDer{cipherRaw, sizeof cipherRaw};\n"
            "        int32_t r = buildRefKeyBlob(crypto, keyClass, keyType, edDer, keyId, blobDer);\n"
            "        if (!r) r = sealPayload(crypto, keyClass, keyId, plain, cipherDer);\n"
            "        wipeBytes(keyId, sizeof keyId);\n"
            "        if (r) {\n"
            "#ifdef KERNEL\n"
            "            wipeBytes(blobRaw, kBlobRawSz);\n"
            "            IOFreeData(blobRaw, kBlobRawSz);\n"
            "#endif\n"
            "            return r;\n"
            "        }"
        )
        old_blob_ret = (
            "        writeOctet(out, cipherDer.data, cipherDer.len);\n"
            "        writeOctet(out, blobDer.data, blobDer.len);\n"
            "        return out.ok ? kReturnSuccess : kReturnNoSpace;"
        )
        new_blob_ret = (
            "        writeOctet(out, cipherDer.data, cipherDer.len);\n"
            "        writeOctet(out, blobDer.data, blobDer.len);\n"
            "#ifdef KERNEL\n"
            "        wipeBytes(blobRaw, kBlobRawSz);\n"
            "        IOFreeData(blobRaw, kBlobRawSz);\n"
            "#endif\n"
            "        return out.ok ? kReturnSuccess : kReturnNoSpace;"
        )
        if old_scratch in rk_txt:
            rk_txt = rk_txt.replace(old_scratch, new_scratch, 1)
        if old_blob in rk_txt and old_blob_ret in rk_txt:
            rk_txt = rk_txt.replace(old_blob, new_blob, 1).replace(old_blob_ret, new_blob_ret, 1)
        aks_rk.write_text(rk_txt, encoding='utf-8')

    # Clean the full 16 KiB page around const_boot_args (covers _cpu_ttep and tcr_el1_boot),
    # ResetHandlerData, and bootstrap_pagetables to PoC before PSCI CPU_ON on 16K kernels.
    sync_private_copy(UPSTREAM_ROOT / 'drivers/ArmCpu', ctx.tree / 'drivers/ArmCpu')
    armcpu_cpp = ctx.tree / 'drivers/ArmCpu/ArmCpu.cpp'
    if armcpu_cpp.is_file():
        ac_txt = armcpu_cpp.read_text(encoding='utf-8')
        old_clean = (
            "  cleanToMemory (LowResetVectorBase, 0x10000);   // reset vector, start_cpu and the code up to the MMU enable\n"
            "  cleanToMemory (ResetHandlerData, 0x1000);\n"
            "  cleanToMemory (const_boot_args, 0x1000);"
        )
        new_clean = (
            "  cleanToMemory (LowResetVectorBase, 0x10000);   // reset vector, start_cpu and the code up to the MMU enable\n"
            "  cleanToMemory (reinterpret_cast<const void *>(reinterpret_cast<uintptr_t>(ResetHandlerData) & ~0x3FFFULL), 0x4000);\n"
            "  cleanToMemory (reinterpret_cast<const void *>(reinterpret_cast<uintptr_t>(const_boot_args) & ~0x3FFFULL), 0x4000);\n"
            "  cleanToMemory (nuwa_bootstrap_pagetables, 34u * 16384u);\n"
            "  cleanToMemory (nuwa_native_pac_keys, 128u);"
        )
        old_sleep_clean = (
            "    cleanToMemory (LowResetVectorBase, 0x10000);\n"
            "    cleanToMemory (ResetHandlerData, 0x1000);\n"
            "    cleanToMemory (const_boot_args, 0x1000);"
        )
        new_sleep_clean = (
            "    cleanToMemory (LowResetVectorBase, 0x10000);\n"
            "    cleanToMemory (reinterpret_cast<const void *>(reinterpret_cast<uintptr_t>(ResetHandlerData) & ~0x3FFFULL), 0x4000);\n"
            "    cleanToMemory (reinterpret_cast<const void *>(reinterpret_cast<uintptr_t>(const_boot_args) & ~0x3FFFULL), 0x4000);\n"
            "    cleanToMemory (nuwa_bootstrap_pagetables, 34u * 16384u);\n"
            "    cleanToMemory (nuwa_native_pac_keys, 128u);"
        )
        if old_clean in ac_txt:
            ac_txt = ac_txt.replace(
                "static void cleanToMemory",
                'extern "C" uint8_t nuwa_bootstrap_pagetables[] __asm__("_bootstrap_pagetables");\n'
                'extern "C" uint64_t nuwa_native_pac_keys[] __asm__("_native_pac_keys");\n'
                'static void cleanToMemory',
                1,
            )
            ac_txt = ac_txt.replace(old_clean, new_clean, 1)
            if old_sleep_clean in ac_txt:
                ac_txt = ac_txt.replace(old_sleep_clean, new_sleep_clean, 1)
            armcpu_cpp.write_text(ac_txt, encoding='utf-8')

    # Ensure libpthread's private build script carries board/16K defines even if falling back off startup.o.json.
    pthread_script = ctx.tree / 'scripts/build-libpthread-kernel.py'
    if pthread_script.is_file():
        pt_txt = pthread_script.read_text(encoding='utf-8')
        defcfg = (BOARD_ROOT / 'configs/nuwa_ios18_defconfig').read_text(encoding='utf-8')
        extra_pt = "'-DARM64_BOARD_CONFIG_BCM2837', "
        if 'CONFIG_XNU_ARM64_16K_PAGES=y' in defcfg:
            extra_pt += "'-DXNU_ARM64_16K_PAGES=1', "
        needle_pt = "'-DKERNEL=1', '-DKERNEL_PRIVATE=1', '-DXNU_KERNEL_PRIVATE=1',"
        if needle_pt in pt_txt and 'XNU_ARM64_16K_PAGES=1' not in pt_txt:
            pthread_script.write_text(pt_txt.replace(needle_pt, f"{extra_pt}{needle_pt}", 1), encoding='utf-8')

    plan = [
        ('script', 'build-corecrypto-14.py', 'bk-up-01-corecrypto'),
        ('script', 'build-corecrypto-14.py --namespace', 'bk-up-02-corecrypto-ns'),
        ('component', specs['ArmDTPlatform'], 'bk-up-03-ArmDTPlatform'),
        ('component', specs['ArmCpu'], 'bk-up-04-ArmCpu'),
        ('script', 'build-libpthread-kernel.py', 'bk-up-05-libpthread'),
        ('component', specs['RamBlock'], 'bk-up-06-RamBlock'),
        ('component', specs['Adreno740'], 'bk-up-07-Adreno740'),
        ('script', 'fetch-sheng-dts.py', 'bk-up-08-sheng-dts'),
        ('script', 'fetch-adreno-inputs.py', 'bk-up-09-adreno-inputs'),
        ('script', 'prepare-sheng-gmu.py', 'bk-up-10-sheng-gmu'),
        ('script', 'prepare-sheng-gpu-smmu.py', 'bk-up-11-sheng-gpu-smmu'),
        ('script', 'prepare-sheng-gmu-votes.py', 'bk-up-12-sheng-gmu-votes'),
        ('script', 'build-adreno740-kits.py', 'bk-up-13-adreno740-kits'),
        ('script', 'build-adreno740-accelerator.py', 'bk-up-14-adreno740-accel'),
        ('component', specs['AppleKeyStoreState'], 'bk-up-15-AppleKeyStoreState'),
    ]
    for kind, entry, label in plan:
        run_archive_entry(ctx, modules, env, kind, entry, label)

    archives = {
        'corecrypto': ctx.tree / 'build/corecrypto-2023/libcorecrypto_kernel_noasm-namespaced.a',
        'armdt': ctx.tree / 'build/armdt-platform/libArmDTPlatform.a',
        'armcpu': ctx.tree / 'build/armcpu/libArmCpu.a',
        'libpthread': ctx.tree / 'build/libpthread-kernel/libpthread_kernel.a',
        'ramblock': ctx.tree / 'build/ram-block/libRamBlock.a',
        'adreno740': ctx.tree / 'build/adreno740/libAdreno740.a',
        'aks': ctx.tree / 'build/apple-key-store-state/libAppleKeyStoreState.a',
    }
    missing = [f'{k}={p}' for k, p in archives.items() if not p.is_file()]
    if missing:
        raise RuntimeError('Missing upstream archive outputs: ' + ', '.join(missing))

    manifest = {
        'tree': str(ctx.tree),
        'archives': {k: {'path': str(p), 'sha256': sha256_file(p)} for k, p in archives.items()},
    }
    out_path = Path(args.output)
    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_text(json.dumps(manifest, indent=2, sort_keys=True) + '\n', encoding='utf-8')
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
