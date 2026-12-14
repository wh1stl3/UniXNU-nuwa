#!/usr/bin/env python3
"""Unit tests for nuwa buildkit profile scripts, staging, and packaging."""

import importlib.util
import json
import os
from pathlib import Path
import struct
import sys
import tempfile
import unittest
from unittest import mock


DEVICE = Path(__file__).resolve().parents[1]
BASE = DEVICE.parent.parent / "UniXNU"
PROFILES_DIR = DEVICE / "profiles/nuwa"


def load_module(name, path):
    spec = importlib.util.spec_from_file_location(name, path)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


class TestBuildWrapper(unittest.TestCase):
    def setUp(self):
        self.build_mod = load_module("nuwa_build", PROFILES_DIR / "build.py")

    def test_build_success_cleans_new_work_dirs_only(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            cache_root = root / "cache"
            work_root = root / "work"
            out_dir = root / "out"
            work_root.mkdir()
            preexisting = work_root / "build-existing"
            preexisting.mkdir()
            unrelated = work_root / "keep-me"
            unrelated.mkdir()

            seen = {}

            def fake_run(cmd, cwd=None, env=None, check=False):
                seen["cmd"] = cmd
                seen["cwd"] = cwd
                seen["env"] = env
                (work_root / "build-new-123").mkdir()
                return mock.Mock(returncode=0)

            argv = [
                "build.py",
                "--to", "firmware",
                "--cache-root", str(cache_root),
                "--work-root", str(work_root),
                "--out", str(out_dir),
                "--json",
            ]
            with mock.patch.object(sys, "argv", argv), \
                 mock.patch.object(self.build_mod.subprocess, "run", side_effect=fake_run):
                rc = self.build_mod.main()

            self.assertEqual(rc, 0)
            self.assertIn("--cache-root", seen["cmd"])
            self.assertIn(str(cache_root.resolve()), seen["cmd"])
            self.assertIn("--work-root", seen["cmd"])
            self.assertIn(str(work_root.resolve()), seen["cmd"])
            self.assertIn("--json", seen["cmd"])
            self.assertNotIn("--why-rebuild", seen["cmd"])
            self.assertTrue(preexisting.is_dir())
            self.assertTrue(unrelated.is_dir())
            self.assertFalse((work_root / "build-new-123").exists())

    def test_build_forwards_why_rebuild(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            seen = {}

            def fake_run(cmd, cwd=None, env=None, check=False):
                seen["cmd"] = cmd
                return mock.Mock(returncode=0)

            argv = [
                "build.py",
                "--to", "headers",
                "--cache-root", str(root / "cache"),
                "--work-root", str(root / "work"),
                "--out", str(root / "out"),
                "--why-rebuild",
            ]
            with mock.patch.object(sys, "argv", argv), \
                 mock.patch.object(self.build_mod.subprocess, "run", side_effect=fake_run):
                rc = self.build_mod.main()

            self.assertEqual(rc, 0)
            self.assertIn("--why-rebuild", seen["cmd"])

    def test_build_failure_preserves_new_work_dirs(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            cache_root = root / "cache"
            work_root = root / "work"
            out_dir = root / "out"

            def fake_run(cmd, cwd=None, env=None, check=False):
                (work_root / "build-failed-456").mkdir()
                return mock.Mock(returncode=2)

            argv = [
                "build.py",
                "--to", "firmware",
                "--cache-root", str(cache_root),
                "--work-root", str(work_root),
                "--out", str(out_dir),
            ]
            with mock.patch.object(sys, "argv", argv), \
                 mock.patch.object(self.build_mod.subprocess, "run", side_effect=fake_run):
                rc = self.build_mod.main()

            self.assertEqual(rc, 2)
            self.assertTrue((work_root / "build-failed-456").is_dir())


class TestKernelLinkNoTempPaths(unittest.TestCase):
    def setUp(self):
        self.klink = load_module("nuwa_kernel_link", PROFILES_DIR / "kernel-link.py")
        self.prelink = load_module("nuwa_prelink", PROFILES_DIR / "prelink.py")

    def test_stage_external_hardlinks_and_copy_fallback(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            src_dir = root / "src"
            src_dir.mkdir()
            a_path = src_dir / "libTest.a"
            o_path = src_dir / "obj.o"
            a_path.write_bytes(b"archive-bytes")
            o_path.write_bytes(b"object-bytes")

            inputs_root = root / "work/inputs"
            staged = self.klink.stage_external({"plain": [a_path], "force_load": [o_path]}, inputs_root)
            self.assertEqual(staged["plain"][0], inputs_root / "external/plain/libTest.a")
            self.assertEqual(staged["force_load"][0], inputs_root / "external/force_load/obj.o")
            self.assertEqual(a_path.stat().st_ino, staged["plain"][0].stat().st_ino)

            inputs_root_copy = root / "work/inputs_copy"
            with mock.patch.object(self.klink.os, "link", side_effect=OSError("EXDEV")):
                staged_copy = self.klink.stage_external({"plain": [a_path]}, inputs_root_copy)
            self.assertEqual(staged_copy["plain"][0].read_bytes(), b"archive-bytes")

    def test_verify_no_temp_paths_positive_and_negative(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            image = root / "native.macho"
            image.write_bytes(b"\xcf\xfa\xed\xfeclean-macho-content")

            clean_nm = "0000000000000000 - 00 0000    OSO xnu/objects/osfmk/startup.o\n"
            with mock.patch.object(self.klink.subprocess, "check_output", return_value=clean_nm):
                self.klink.verify_no_temp_paths(image, ("/tmp/work/inputs",))

            image.write_bytes(b"\xcf\xfa\xed\xfeNetwork-Root network-type xnu-work")
            with mock.patch.object(self.klink.subprocess, "check_output", return_value=clean_nm):
                self.klink.verify_no_temp_paths(image, ())
            self.prelink.verify_no_temp_paths(image)

            work_nm = "0000000000000000 - 00 0000    OSO /tmp/work-123/vm_tests.c\n"
            image.write_bytes(b"\xcf\xfa\xed\xfeclean")
            with mock.patch.object(self.klink.subprocess, "check_output", return_value=work_nm):
                with self.assertRaises(ValueError):
                    self.klink.verify_no_temp_paths(image, ())

            leaky_nm = "0000000000000000 - 00 0000    OSO /mnt/d/Code/PortingiOS/nuwa/.bk-work/build-abc/xnu/startup.o\n"
            with mock.patch.object(self.klink.subprocess, "check_output", return_value=leaky_nm):
                with self.assertRaises(ValueError):
                    self.klink.verify_no_temp_paths(image, ("/tmp/work/inputs",))

            image.write_bytes(b"\xcf\xfa\xed\xfe/mnt/d/Code/PortingiOS/nuwa/.bk-work/build-abc/foo.o")
            with mock.patch.object(self.klink.subprocess, "check_output", return_value=clean_nm):
                with self.assertRaises(ValueError):
                    self.klink.verify_no_temp_paths(image, ())

            with self.assertRaises(ValueError):
                self.prelink.verify_no_temp_paths(image)

            for token in (
                b".bk-cache/incremental/xnu-objects/abc/work-123/vm_tests.c",
                b"/mnt/d/Code/PortingiOS/nuwa/.bk-cache/foo",
                b"/tmp/work-xyz/foo.o",
            ):
                image.write_bytes(b"\xcf\xfa\xed\xfe" + token)
                with mock.patch.object(self.klink.subprocess, "check_output", return_value=clean_nm):
                    with self.assertRaises(ValueError):
                        self.klink.verify_no_temp_paths(image, ())
                with self.assertRaises(ValueError):
                    self.prelink.verify_no_temp_paths(image)

    def test_kernel_link_passes_oso_prefix(self):
        src = (PROFILES_DIR / "kernel-link.py").read_text(encoding="utf-8")
        self.assertIn("-Wl,-oso_prefix,", src)

    def test_archives_no_data_stubs_for_weak_functions(self):
        src = (PROFILES_DIR / "archives.py").read_text(encoding="utf-8")
        self.assertNotIn("volatile uint32_t native_adreno_fences", src)
        self.assertNotIn("volatile uint32_t native_adreno_fences_detail", src)
        self.assertNotIn("volatile uint32_t native_gpu_trace_enabled", src)
        self.assertIn("bool native_legacy_set_refresh_properties(void *display)", src)
        self.assertIn("void boot_progress_exit_parent(int pid, int ppid)", src)
        self.assertIn('XNU_NUWA_DATA_VOLUME_UUID="B0E0F71F-A265-4038-8F5C-6D3632859DEF"', src)
        self.assertIn("-DNUWA_DISPLAY_HOST_CPU_ONLY=1", src)
        self.assertIn("-DNUWA_DISPLAY_HOST_NO_SOFTWARE_VSYNC=1", src)
        hdr_src = (PROFILES_DIR / "headers.py").read_text(encoding="utf-8")
        self.assertIn("nuwa_halt_install(this);", hdr_src)

    def _build_min_macho_object(self, symbols, nlocalsym, iextdefsym, mod_init_relocs):
        """Construct a minimal 64-bit Mach-O MH_OBJECT with LC_SYMTAB, LC_DYSYMTAB, and __mod_init_func."""
        # Header (32) + LC_SEGMENT_64 (72 + 80 = 152) + LC_SYMTAB (24) + LC_DYSYMTAB (80) = 288
        hdr_size = 32
        seg_cmd_size = 72 + 80
        sym_cmd_size = 24
        dysym_cmd_size = 80
        sizeofcmds = seg_cmd_size + sym_cmd_size + dysym_cmd_size
        data_off = hdr_size + sizeofcmds

        sec_size = 8
        reloff = data_off + sec_size
        nrel = len(mod_init_relocs)
        symoff = reloff + nrel * 8

        strtab = bytearray(b"\x00")
        nlist_bytes = bytearray()
        for name, n_type in symbols:
            strx = len(strtab)
            strtab.extend(name.encode("ascii") + b"\x00")
            nlist_bytes.extend(struct.pack("<IBBHQ", strx, n_type, 1, 0, 0))
        stroff = symoff + len(nlist_bytes)

        blob = bytearray()
        # mach_header_64
        blob.extend(struct.pack("<8I", 0xfeedfacf, 0x0100000c, 0, 1, 3, sizeofcmds, 0, 0))
        # LC_SEGMENT_64 (cmd=0x19)
        blob.extend(struct.pack("<2I16s4Q4I", 0x19, seg_cmd_size, b"", 0, sec_size, data_off, sec_size, 7, 7, 1, 0))
        # section_64: __mod_init_func (command_offset = hdr_size + 72)
        blob.extend(struct.pack("<16s16s2Q8I", b"__mod_init_func", b"__DATA", 0, sec_size, data_off, 3, reloff, nrel, 0x9, 0, 0, 0))
        # LC_SYMTAB (cmd=2)
        blob.extend(struct.pack("<6I", 2, sym_cmd_size, symoff, len(symbols), stroff, len(strtab)))
        # LC_DYSYMTAB (cmd=0x0b)
        blob.extend(struct.pack("<20I", 0x0b, dysym_cmd_size, 0, nlocalsym, iextdefsym, len(symbols) - iextdefsym,
                                0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0))
        # section bytes
        blob.extend(b"\x00" * sec_size)
        # relocations
        for r_addr, r_sym in mod_init_relocs:
            blob.extend(struct.pack("<II", r_addr, (1 << 27) | (0x0e << 24) | r_sym))
        blob.extend(nlist_bytes)
        blob.extend(strtab)
        return bytes(blob)

    def test_late_transform_errors_without_zeroing_mod_init_func(self):
        archives_mod = load_module("nuwa_archives", PROFILES_DIR / "archives.py")
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            # Case 1: missing initializer symbol
            obj1 = root / "missing.o"
            obj1.write_bytes(self._build_min_macho_object([("_other", 0x0e)], 1, 1, [(0, 0)]))
            with self.assertRaises(ValueError):
                archives_mod.late_transform(obj1, root / "missing.late.o", "__GLOBAL__sub_I_Test.cpp")
            self.assertFalse((root / "missing.late.o").exists())

            # Case 2: non-1 relocation in __mod_init_func
            obj2 = root / "badrel.o"
            obj2.write_bytes(self._build_min_macho_object([("__GLOBAL__sub_I_Test.cpp", 0x0e)], 1, 1, []))
            with self.assertRaises(ValueError):
                archives_mod.late_transform(obj2, root / "badrel.late.o", "__GLOBAL__sub_I_Test.cpp")
            self.assertFalse((root / "badrel.late.o").exists())

    def test_prelink_overwrites_existing_report_and_preserves_board_roots(self):
        import tomllib
        board_cfg = tomllib.loads((DEVICE / "board.toml").read_text(encoding="utf-8"))
        roots = self.prelink.select_roots(board_cfg)
        self.assertIn("com.apple.filesystems.apfs", roots)
        self.assertIn("com.apple.iokit.IOMobileGraphicsFamily", roots)
        self.assertNotIn("com.apple.kec.Libm", roots)
        self.assertNotIn("com.apple.iokit.IOAVFamily", roots)
        src = (PROFILES_DIR / "prelink.py").read_text(encoding="utf-8")
        self.assertNotIn("if not report_out.is_file():", src)


class TestPackagingAndAdt(unittest.TestCase):
    def setUp(self):
        self.payload = load_module("nuwa_payload", PROFILES_DIR / "payload.py")
        sys.path.insert(0, str(DEVICE / "scripts"))
        sys.path.insert(0, str(BASE / "scripts"))
        self.launch_ctx = load_module("nuwa_launch_context", DEVICE / "scripts/nuwa_launch_context.py")
        from unixnu import devicetree as dt
        from unixnu import vendor_boot as vb
        self.dt = dt
        self.vb = vb

    def test_payload_size_and_chmh_adt_roundtrip(self):
        self.assertEqual(self.payload.PAYLOAD_MIB, 64)
        chosen = self.dt.node(
            "chosen",
            [
                ("osenvironment", b"main\0"),
                ("crypto-hash-method", b"sha2-384\0"),
                ("chip-id", struct.pack("<I", 0x8015)),
                ("mix-n-match-prevention-status", struct.pack("<I", 0)),
            ],
            [self.dt.node("manifest-properties", [("BNCH", bytes(48))])],
        )
        parent_adt = self.dt.node("device-tree", [("model", b"D22AP\0")], [chosen])
        digest = self.payload.chmh_digest(b"kernel", b"loader", b"trust", b"-v serial=3", parent_adt)
        self.assertEqual(len(digest), 48)

        final_adt = self.payload.embed_chmh(parent_adt, digest)
        tree = self.launch_ctx.parse(final_adt)
        chosen_node = self.launch_ctx.find(tree, "/chosen")
        props = {k: v for k, _flags, v in chosen_node["properties"]}
        self.assertEqual(props["osenvironment"], b"main\0")
        self.assertEqual(props["crypto-hash-method"], b"sha2-384\0")
        self.assertEqual(props["boot-manifest-hash"], digest)

    def test_vendor_boot_96mib_pack_and_layout(self):
        total = 96 * 1024 * 1024
        page = 4096
        stock = bytearray(total)
        stock[:8] = b"VNDRBOOT"
        struct.pack_into("<2I", stock, 8, 4, page)
        struct.pack_into("<I", stock, 20, 0x01000000)
        struct.pack_into("<I", stock, 24, page)
        struct.pack_into("<I", stock, 2100, page)
        table_off = 28 + 2048 + 4 + 16 + 8 + 8
        struct.pack_into("<4I", stock, table_off, 16, 1, 16, 0)
        dtb_start = 2 * page
        table_start = 3 * page
        struct.pack_into("<2I", stock, table_start, page, 0)
        vbmeta_start = 4 * page
        stock[vbmeta_start:vbmeta_start + 4] = b"AVB0"
        footer = bytearray(64)
        footer[:4] = b"AVBf"
        struct.pack_into("<2I", footer, 4, 1, 0)
        struct.pack_into(">3Q", footer, 12, total, vbmeta_start, 64)
        stock[-64:] = footer

        parts = self.vb.parse(bytes(stock))
        payload_bytes = b"\xeb\x58\x90" + b"\x00" * (64 * 1024 * 1024 - 3)
        packed, layout = self.vb.pack(parts, payload_bytes, ramdisk_address=0x01000000)
        self.assertEqual(len(packed), total)
        self.assertEqual(packed[:8], b"VNDRBOOT")
        self.assertEqual(packed[-64:-60], b"AVBf")
        self.assertEqual(layout["ramdisk_bytes"], 64 * 1024 * 1024)
        self.assertEqual(layout["ramdisk_address"], 0x01000000)

    def test_profile_json_outputs_declared(self):
        raw = (PROFILES_DIR / "profile.json").read_text(encoding="utf-8")
        self.assertNotIn("/home/wh1stl3/", raw)
        self.assertNotIn("/mnt/d/", raw)
        profile = json.loads(raw)
        self.assertEqual(profile["capabilities"]["images"], ["vendor_boot"])
        self.assertIn("{out}/result/payload.img", profile["nodes"]["payload"]["outputs"])
        self.assertIn("{out}/result/vendor_boot.img", profile["nodes"]["vendor-boot"]["outputs"])
        hdr_paths = {item.get("path") for item in profile["nodes"]["headers"]["inputs"]}
        for patch in (
            "patches/xnu/8796-nuwa-boot-progress.patch",
            "patches/xnu/8796-nuwa-systemos-mount.patch",
            "patches/xnu/8796-nuwa-r14-data-mount.patch",
            "patches/xnu/8796-nuwa-pmgr-root-publication.patch",
            "patches/xnu/8796-nuwa-ufs-handoff-observe.patch",
            "patches/xnu/8796-nuwa-r13-ram-block-init.patch",
        ):
            self.assertIn(patch, hdr_paths)
        arch_paths = {item.get("path") for item in profile["nodes"]["archives"]["inputs"]}
        self.assertIn("../../UniXNU/kits/XnuPrelink", arch_paths)
        self.assertIn("package/boot-progress-r13", arch_paths)
        self.assertIn("profiles/nuwa/variant.json", arch_paths)
        self.assertIn("../.cache/device-evidence/20261107-recovery/gpt-sda.bin", arch_paths)
        payload_paths = {item.get("path") for item in profile["nodes"]["payload"]["inputs"]}
        self.assertIn("profiles/nuwa/variant.json", payload_paths)
        for node_name in ("xnu-objects", "archives"):
            self.assertTrue(profile["nodes"][node_name].get("relocatable"))
            self.assertTrue(profile["nodes"][node_name].get("object_cache"))

    def test_xnu_objects_make_environment_object_cache_and_path(self):
        xnu_obj = load_module("nuwa_xnu_objects", PROFILES_DIR / "xnu-objects.py")
        with tempfile.TemporaryDirectory() as tmp:
            tree = Path(tmp)
            shim = "/tmp/bk-ccache-shim"
            with mock.patch.dict(os.environ, {"PATH": f"{shim}:/usr/bin:/bin"}, clear=False):
                os.environ.pop("BK_OBJECT_CACHE_WRAPPER", None)
                env_plain = xnu_obj.make_environment(tree)
            self.assertTrue(env_plain["PATH"].startswith(f"{shim}:"))
            self.assertEqual(env_plain["CROSS_CLANG"], "/opt/unixnu-linux/llvm/bin/clang")
            self.assertEqual(env_plain["HOST_CC"], "/opt/unixnu-linux/CommandLineTools/usr/bin/xnu-host-cc")
            self.assertEqual(
                env_plain["CCC_OVERRIDE_OPTIONS"],
                "# +-Wno-missing-designated-field-initializers +-Wno-unused-but-set-global",
            )

            with mock.patch.dict(
                os.environ,
                {"PATH": f"{shim}:/usr/bin:/bin", "BK_OBJECT_CACHE_WRAPPER": "/usr/bin/ccache"},
                clear=False,
            ):
                env_cached = xnu_obj.make_environment(tree)
            self.assertTrue(env_cached["PATH"].startswith(f"{shim}:"))
            self.assertNotEqual(env_cached["CROSS_CLANG"], "/opt/unixnu-linux/llvm/bin/clang")
            wrapper_path = Path(env_cached["CROSS_CLANG"])
            self.assertTrue(wrapper_path.is_file())
            self.assertIn("/usr/bin/ccache", wrapper_path.read_text(encoding="utf-8"))
            self.assertIn("/opt/unixnu-linux/llvm/bin/clang", wrapper_path.read_text(encoding="utf-8"))
            self.assertEqual(env_cached["HOST_CC"], "/opt/unixnu-linux/CommandLineTools/usr/bin/xnu-host-cc")
            self.assertEqual(env_cached["CCC_OVERRIDE_OPTIONS"], env_plain["CCC_OVERRIDE_OPTIONS"])

    def test_payload_boot_args_complete(self):
        for token in (
            "boot-progress=2",
            "aks=1",
            "disable-watchdogd=1",
            "boot-progress-scale=3",
            "sheng-data-persist=2",
            "nuwa-hid-standin=1",
            "disable-jobs=com.apple.iconservices.iconservicesagent",
        ):
            self.assertIn(token, self.payload.BOOT_ARGS)
        self.assertNotIn("sheng-data-reset=1", self.payload.BOOT_ARGS.split())
        self.assertLess(len(self.payload.BOOT_ARGS.encode("ascii")), 608)
        payload_src = (PROFILES_DIR / "payload.py").read_text(encoding="utf-8")
        for line in ('"version = 1\\n"', '\'type = "xnu"\\n\'', '\'path = "Payloads/kernel.macho"\\n\'', '\'id = "tools"\\n\''):
            self.assertIn(line, payload_src)
        xnu_obj_src = (PROFILES_DIR / "xnu-objects.py").read_text(encoding="utf-8")
        self.assertIn('"start.o_SFLAGS_ADD=-DXNU_NATIVE_ARCH_TIMER=1"', xnu_obj_src)
        archives_src = (PROFILES_DIR / "archives.py").read_text(encoding="utf-8")
        self.assertIn('package/boot-progress-r12', archives_src)
        self.assertIn('"_nuwa_original_pmgr_nub_create": 0xfffffff0046832d4', archives_src)
        import re
        for drv in ("ArmDTPlatform.cpp", "ArmCpu.o", "NativeRamBlock.cpp", "NativeKeyStoreEvents.cpp", "nuwa_aks_wrap.cpp", "NuwaHaltRestart.o", "NuwaHaltInstall.o"):
            self.assertRegex(archives_src, rf'replay_xnu_cpp\([^\)]*{re.escape(drv)}')

    def test_variant_defaults_and_toggles(self):
        archives_mod = load_module("nuwa_archives_variant", PROFILES_DIR / "archives.py")
        default_variant = self.payload.load_variant()
        self.assertEqual(default_variant, {
            "data_layer": "retained",
            "data_persist": True,
            "data_reset": False,
            "halt_hold": False,
        })
        self.assertEqual(archives_mod.load_variant(), default_variant)

        # Boot args toggles
        daily_args = self.payload.build_boot_args(default_variant).split()
        self.assertIn("sheng-data-persist=2", daily_args)
        self.assertIn("disable-jobs=com.apple.iconservices.iconservicesagent", daily_args)
        self.assertNotIn("sheng-data-reset=1", daily_args)

        reset_args_str = self.payload.build_boot_args({**default_variant, "data_reset": True})
        self.assertLess(len(reset_args_str.encode("ascii")), 608)
        self.assertIn("sheng-data-reset=1", reset_args_str.split())
        self.assertIn("sheng-data-persist=2", reset_args_str.split())

        nopersist_args = self.payload.build_boot_args({**default_variant, "data_persist": False}).split()
        self.assertFalse(any(t.startswith("sheng-data-persist=") for t in nopersist_args))

        # NativeRamBlock and halt_hold compile flags
        self.assertEqual(archives_mod.native_ram_block_flags(default_variant), ["-DNUWA_V1_NODUR=1"])
        self.assertEqual(
            archives_mod.native_ram_block_flags({**default_variant, "data_layer": "candidate"}),
            ["-DNUWA_DATA_CANDIDATE=1"],
        )
        self.assertNotIn("-DNUWA_HALT_HOLD=1", archives_mod.halt_restart_flags(default_variant))
        self.assertIn("-DNUWA_HALT_HOLD=1", archives_mod.halt_restart_flags({**default_variant, "halt_hold": True}))

        halt_policy = (DEVICE / "package/nuwa-halt-restart/NuwaHaltPolicy.h").read_text(encoding="utf-8")
        self.assertIn("NUWA_HALT_HOLD", halt_policy)
        self.assertIn("NuwaPsciSystemReset", halt_policy)

        # Retained ShengUfs splice invariants
        if archives_mod.SHENGUFS_TAR.is_file() and archives_mod.GPT_SDA.is_file():
            import tarfile
            with tempfile.TemporaryDirectory() as tmp:
                ufs_src = Path(tmp) / "ShengUfs"
                ufs_src.mkdir()
                with tarfile.open(archives_mod.SHENGUFS_TAR, "r:") as tf:
                    tf.extractall(ufs_src, filter="data")
                archives_mod.splice_smmu_takeover(ufs_src)
                archives_mod.splice_retained_shengufs(ufs_src, DEVICE / "package/nuwa-data-write")
                ufs_cpp = (ufs_src / "NativeUfs.cpp").read_text(encoding="utf-8")
                cmd_h = (ufs_src / "RootCommands.h").read_text(encoding="utf-8")
                poll_h = (ufs_src / "TransferPoll.h").read_text(encoding="utf-8")
                resp_inc = (ufs_src / "RetainedResponse.inc").read_text(encoding="utf-8")
                self.assertIn('#include "RetainedPersist.inc"', ufs_cpp)
                self.assertIn('#include "RetainedRead.inc"', ufs_cpp)
                self.assertIn("nuwaDataIdentity", ufs_cpp)
                self.assertIn("WriteVolatile", ufs_cpp)
                self.assertIn("cdb[1] = 0;", ufs_cpp)
                self.assertIn("doorbellSeen & ~1U", poll_h)
                self.assertIn("length(s.command, s.block, s.readBlocks);", resp_inc)
                for forbidden in ("WriteFua", "SyncCache", "hostWrite4k", "hostSyncCache"):
                    self.assertNotIn(forbidden, ufs_cpp)
                    self.assertNotIn(forbidden, cmd_h)
                self.assertNotIn("0x35", cmd_h)

    def test_adt_merges_hardware_fdt_nodes(self):
        adt_mod = load_module("nuwa_adt", PROFILES_DIR / "adt.py")
        with tempfile.TemporaryDirectory() as tmp:
            out = Path(tmp)
            adt_mod.build(out)
            tree = self.launch_ctx.parse((out / "parent.adt").read_bytes())
            child_names = {c["properties"][0][2].rstrip(b"\0").decode() for c in tree["children"]}
            for required in ("chosen", "cpus", "psci", "arm-io", "product", "defaults", "options"):
                self.assertIn(required, child_names)
            cpus = self.launch_ctx.find(tree, "/cpus")
            self.assertGreaterEqual(len(cpus["children"]), 1)
            chosen = self.launch_ctx.find(tree, "/chosen")
            chosen_props = {k: v for k, _flags, v in chosen["properties"]}
            for key in ("dram-base", "dram-size", "darwinboot-memory-size", "display-scale", "chip-id", "unique-chip-id"):
                self.assertIn(key, chosen_props)
            self.assertEqual(chosen_props["display-scale"], struct.pack("<I", 3))
            defaults = self.launch_ctx.find(tree, "/defaults")
            defaults_props = {k: v for k, _flags, v in defaults["properties"]}
            self.assertEqual(defaults_props.get("no-effaceable-storage"), struct.pack("<I", 1))
            self.assertEqual(defaults_props.get("sleep-disabled"), struct.pack("<I", 1))
            self.assertIn("DADD93F8-DBBF-4B17-A1DF-0F11E64172F7", chosen_props.get("root-matching", b"").decode(errors="ignore"))
            mmap = self.launch_ctx.find(tree, "/chosen/memory-map")
            self.assertIsNotNone(mmap)
            mmap_props = {k: v for k, _flags, v in mmap["properties"]}
            self.assertEqual(mmap_props.get("PackedRAMDisk"), bytes(16))
            self.assertNotIn("RAMDisk", mmap_props)


if __name__ == "__main__":
    unittest.main()
