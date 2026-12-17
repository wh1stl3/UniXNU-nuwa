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

    def test_build_rejects_9p_cache_root(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            mounts = root / "mounts"
            mounts.write_text(
                "/dev/sdc / ext4 rw 0 0\n"
                "D:\\ /mnt/d 9p rw 0 0\n"
                "/dev/sdd /mnt/d/Code/PortingiOS/nuwa/UniXNU-nuwa/.bk-cache ext4 rw 0 0\n",
                encoding="utf-8",
            )
            self.assertEqual(
                self.build_mod.fstype_for_path("/mnt/d/Code/PortingiOS/nuwa/.bk-cache", mounts),
                "9p",
            )
            self.assertEqual(
                self.build_mod.fstype_for_path("/mnt/d/Code/PortingiOS/nuwa/UniXNU-nuwa/.bk-cache", mounts),
                "ext4",
            )
            with mock.patch.object(self.build_mod, "fstype_for_path", return_value="9p"):
                with self.assertRaises(SystemExit) as ctx:
                    self.build_mod.check_fast_fs("--cache-root", root / "cache")
                self.assertIn("9p", str(ctx.exception))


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
            "patches/xnu/8796-nuwa-waitchain.patch",
        ):
            self.assertIn(patch, hdr_paths)
        arch_paths = {item.get("path") for item in profile["nodes"]["archives"]["inputs"]}
        self.assertIn("../../UniXNU/kits/XnuPrelink", arch_paths)
        self.assertIn("package/boot-progress-r13", arch_paths)
        self.assertIn("package/power", arch_paths)
        self.assertIn("package/nuwa-waitchain", arch_paths)
        self.assertIn("patches/xnu/8796-nuwa-waitchain.patch", arch_paths)
        self.assertIn("profiles/nuwa/variant.json", arch_paths)
        self.assertIn("../.cache/device-evidence/20261107-recovery/gpt-sda.bin", arch_paths)
        payload_paths = {item.get("path") for item in profile["nodes"]["payload"]["inputs"]}
        self.assertIn("profiles/nuwa/variant.json", payload_paths)
        self.assertIn("out/apple-inputs/scratch-data.img", payload_paths)
        self.assertIn("out/apple-inputs/scratch-data-skip-setup-20h392.img", payload_paths)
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
            "sheng-data-persist=2",
            "nuwa-lite=1",
            "sheng-smp=1",
            "armcpu-spi-ipi=1",
            "cpus=8",
            "nuwa-battery=1",
            "nuwa-gpu-probe=5",
            "nuwa-gpu-addon=1",
            "nuwa-no-lc=1",
            "sheng-fb-gpu=1",
            "sheng-dpu-scanout=2",
            "sheng-vsync=120",
        ):
            self.assertIn(token, self.payload.BOOT_ARGS)
        self.assertNotIn("boot-progress-scale=3", self.payload.BOOT_ARGS.split())
        self.assertNotIn("nuwa-backlight=1", self.payload.BOOT_ARGS.split())
        self.assertNotIn("banner-compact=0", self.payload.BOOT_ARGS.split())
        self.assertNotIn("armcpu-self-ipi=1", self.payload.BOOT_ARGS.split())
        self.assertNotIn("disable-jobs=com.apple.iconservices.iconservicesagent", self.payload.BOOT_ARGS.split())
        self.assertNotIn("sheng-data-reset=1", self.payload.BOOT_ARGS.split())
        self.assertLess(len(self.payload.BOOT_ARGS.encode("ascii")), 608)
        payload_src = (PROFILES_DIR / "payload.py").read_text(encoding="utf-8")
        for line in ('"version = 1\\n"', '\'type = "xnu"\\n\'', '\'path = "Payloads/kernel.macho"\\n\'', 'timeout = 3', '\'id = "tools"\\n\''):
            self.assertIn(line, payload_src)
        self.assertNotIn('\'id = "install"\\n\'', payload_src)
        xnu_obj_src = (PROFILES_DIR / "xnu-objects.py").read_text(encoding="utf-8")
        self.assertIn('"start.o_SFLAGS_ADD=-DXNU_NATIVE_ARCH_TIMER=1"', xnu_obj_src)
        archives_src = (PROFILES_DIR / "archives.py").read_text(encoding="utf-8")
        self.assertIn('package/boot-progress-r12', archives_src)
        self.assertIn('"_nuwa_original_pmgr_nub_create": 0xfffffff0046832d4', archives_src)
        import re
        for drv in ("ArmDTPlatform.cpp", "ArmCpu.o", "NativeRamBlock.cpp", "NativeKeyStoreEvents.cpp", "nuwa_aks_wrap.cpp", "NuwaHaltRestart.o", "NuwaHaltInstall.o", "NuwaBattery.cpp"):
            self.assertRegex(archives_src, rf'replay_xnu_cpp\([^\)]*{re.escape(drv)}')

    def test_variant_defaults_and_toggles(self):
        archives_mod = load_module("nuwa_archives_variant", PROFILES_DIR / "archives.py")
        default_variant = self.payload.load_variant()
        self.assertEqual(default_variant, {
            "battery": True,
            "data_layer": "retained",
            "data_persist": True,
            "data_reset": False,
            "diag_banner": False,
            "diag_sb": False,
            "gpu": True,
            "halt_hold": False,
            "hid_kf": True,
            "hid_rpt": False,
            "ls_fixup": True,
            "madgate_fixup": True,
            "sb_fixup": True,
            "seed_profile": "skip_setup",
            "smp_cpus": 8,
            "touch_stage": 4,
            "usb_debug": True,
        })
        self.assertEqual(archives_mod.load_variant(), default_variant)

        # Boot args toggles
        daily_args = self.payload.build_boot_args(default_variant).split()
        self.assertIn("sheng-data-persist=2", daily_args)
        self.assertIn("nuwa-battery=1", daily_args)
        self.assertIn("nuwa-gpu-probe=5", daily_args)
        self.assertIn("nuwa-gpu-addon=1", daily_args)
        self.assertIn("nuwa-no-lc=1", daily_args)
        self.assertIn("nuwa-lite=1", daily_args)
        self.assertNotIn("disable-jobs=com.apple.iconservices.iconservicesagent", daily_args)
        self.assertNotIn("sheng-data-reset=1", daily_args)
        self.assertNotIn("nuwa-waitchain=1", daily_args)
        self.assertNotIn("banner-compact=0", daily_args)
        self.assertIn("nuwa-hid-kf=1", daily_args)
        self.assertNotIn("nuwa-hid-rpt=1", daily_args)
        self.assertIn("nuwa-touch=4", daily_args)
        self.assertIn("sheng-smp=1", daily_args)
        self.assertIn("armcpu-spi-ipi=1", daily_args)
        self.assertIn("cpus=8", daily_args)
        self.assertNotIn("armcpu-self-ipi=1", daily_args)

        nogpu_args = self.payload.build_boot_args({**default_variant, "diag_sb": True, "gpu": False}).split()
        self.assertNotIn("nuwa-gpu-probe=5", nogpu_args)
        self.assertNotIn("sheng-dpu-scanout=2", nogpu_args)
        self.assertNotIn("sheng-vsync=120", nogpu_args)
        self.assertIn("nuwa-waitchain=1", nogpu_args)
        self.assertIn("nuwa-lite=2", nogpu_args)

        banner_args = self.payload.build_boot_args({**default_variant, "diag_banner": True}).split()
        self.assertIn("boot-progress-scale=3", banner_args)
        self.assertNotIn("sheng-dpu-scanout=2", banner_args)

        for diag_banner in (False, True):
            for gpu in (False, True):
                for data_reset in (False, True):
                    for hid_rpt in (False, True):
                        combo = {**default_variant, "diag_banner": diag_banner, "gpu": gpu, "data_reset": data_reset, "hid_rpt": hid_rpt}
                        combo_args = self.payload.build_boot_args(combo)
                        self.assertLess(len(combo_args.encode("ascii")), 608, f"overflow for {combo}")

        nohid_args = self.payload.build_boot_args({**default_variant, "hid_kf": False, "hid_rpt": False, "touch_stage": 0, "smp_cpus": 0}).split()
        self.assertNotIn("nuwa-hid-kf=1", nohid_args)
        self.assertNotIn("nuwa-hid-rpt=1", nohid_args)
        self.assertNotIn("nuwa-touch=4", nohid_args)
        self.assertNotIn("sheng-smp=1", nohid_args)

        diag_args_str = self.payload.build_boot_args({**default_variant, "diag_sb": True, "gpu": False, "smp_cpus": 0})
        self.assertIn("nuwa-waitchain=1", diag_args_str.split())
        self.assertLess(len(diag_args_str.encode("ascii")), 608)
        quiet_args = self.payload.build_boot_args({**default_variant, "diag_sb": False}).split()
        self.assertNotIn("nuwa-waitchain=1", quiet_args)

        nobat_args = self.payload.build_boot_args({**default_variant, "battery": False}).split()
        self.assertNotIn("nuwa-battery=1", nobat_args)

        reset_args_str = self.payload.build_boot_args({**default_variant, "battery": True, "data_reset": True, "diag_sb": True, "gpu": False, "hid_kf": False, "hid_rpt": False, "touch_stage": 0, "smp_cpus": 0, "seed_profile": "skip_setup"})
        self.assertLess(len(reset_args_str.encode("ascii")), 608)
        self.assertIn("sheng-data-reset=1", reset_args_str.split())
        self.assertIn("sheng-data-persist=2", reset_args_str.split())
        self.assertIn("nuwa-battery=1", reset_args_str.split())
        self.assertIn("nuwa-waitchain=1", reset_args_str.split())

        nopersist_args = self.payload.build_boot_args({**default_variant, "data_persist": False}).split()
        self.assertFalse(any(t.startswith("sheng-data-persist=") for t in nopersist_args))

        # Seed profile selection and validation
        self.assertEqual(self.payload.SEED_PROFILES["default"]["path"].name, "scratch-data.img")
        self.assertEqual(self.payload.SEED_PROFILES["skip_setup"]["path"].name, "scratch-data-skip-setup-20h392.img")
        self.assertEqual(self.payload.SEED_PROFILES["default"]["sha256"],
                         "2744980ab4627f18539e10996500788132e2345134fcb99c64bd4c6286415cb3")
        self.assertEqual(self.payload.SEED_PROFILES["skip_setup"]["sha256"],
                         "364f8cdc3f23fd3c4069d7d27cd7dff21b90b6580e359d82c726e3c206388877")
        self.assertEqual(archives_mod.SEED_SHNGSEED2,
                         {"default": "f42781b4fc9871dd35854090761b4f0f67a4f862f97b4f266836f7e74ceb8cd4",
                          "skip_setup": "a826f6c7744e1e1bc0a77a56956a07bb4f4ce516fbe04e8e74a140f6be2f7434"})
        with tempfile.TemporaryDirectory() as tmp:
            bad_var = Path(tmp) / "variant.json"
            for bad_cfg in (
                {**default_variant, "seed_profile": "unknown"},
                {**default_variant, "battery": 1},
                {**default_variant, "diag_sb": 1},
                {**default_variant, "sb_fixup": 1},
            ):
                bad_var.write_text(json.dumps(bad_cfg), encoding="utf-8")
                with self.assertRaises(ValueError):
                    self.payload.load_variant(bad_var)
                with self.assertRaises(ValueError):
                    archives_mod.load_variant(bad_var)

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

        # Retained ShengUfs splice invariants (default + skip_setup DisposableData.h SHNGSEED2)
        if archives_mod.SHENGUFS_TAR.is_file() and archives_mod.GPT_SDA.is_file():
            import tarfile
            for sp, expected_prefix in (("default", "0xf4, 0x27, 0x81, 0xb4"), ("skip_setup", "0xa8, 0x26, 0xf6, 0xc7")):
                with tempfile.TemporaryDirectory() as tmp:
                    ufs_src = Path(tmp) / "ShengUfs"
                    ufs_src.mkdir()
                    with tarfile.open(archives_mod.SHENGUFS_TAR, "r:") as tf:
                        tf.extractall(ufs_src, filter="data")
                    archives_mod.splice_smmu_takeover(ufs_src)
                    archives_mod.splice_retained_shengufs(ufs_src, DEVICE / "package/nuwa-data-write", seed_profile=sp)
                    ufs_cpp = (ufs_src / "NativeUfs.cpp").read_text(encoding="utf-8")
                    cmd_h = (ufs_src / "RootCommands.h").read_text(encoding="utf-8")
                    poll_h = (ufs_src / "TransferPoll.h").read_text(encoding="utf-8")
                    resp_inc = (ufs_src / "RetainedResponse.inc").read_text(encoding="utf-8")
                    disp_h = (ufs_src / "DisposableData.h").read_text(encoding="utf-8")
                    self.assertTrue((ufs_src / "RetainedPersist.inc").is_file())
                    self.assertIn(expected_prefix, disp_h)
                    self.assertIn("inline bool seedMatches(const uint8_t *seed) { return !memcmp(Seed, seed, sizeof Seed); }", disp_h)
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

    def test_diag_sb_hooks_and_waitchain_sampler(self):
        import shutil
        import subprocess
        archives_mod = load_module("nuwa_archives_diag_sb", PROFILES_DIR / "archives.py")
        bp_raw = (DEVICE / "package/boot-progress-r12/BootProgress.c").read_text(encoding="utf-8")
        bp_default = archives_mod.inject_boot_progress_hooks(bp_raw, diag_sb=False)
        self.assertNotIn("nuwa_diag_sb_worker", bp_default)
        self.assertNotIn("bp_dsb_select", bp_default)

        bp_diag = archives_mod.inject_boot_progress_hooks(bp_raw, diag_sb=True)
        for marker in (
            "nuwa_madf_worker",
            "nuwa_sbu_worker",
            "nuwa_diag_sb_worker",
            "nuwa_diag_sb_rows",
            "nuwa_waitchain_rows",
            "nuwa_crash_rows",
            "nuwa_ark_row",
            "nuwa_wc_banner_visible",
            "bp_dsb_append_proc",
            "bp_dsb_select",
            "SHOT",
            "PROC  n=%d SB=%s",
            "SB    %s bbd=%s",
            "GPU1",
            "GPU2",
        ):
            self.assertIn(marker, bp_diag)

        cc = os.environ.get("CC") or shutil.which("cc") or shutil.which("clang") or shutil.which("gcc")
        if not cc:
            self.skipTest("host C compiler not found")

        host_c = r"""
#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <errno.h>

#define KERN_SUCCESS 0
#define TASK_NULL ((task_t)0)
#define THREAD_NULL ((thread_t)0)
#define PROC_NULL ((proc_t)0)
#define VM_MAP_NULL ((vm_map_t)0)
#define THREAD_TAG_MAINTHREAD 1
#define TASK_DYLD_INFO 17
#define TASK_DYLD_ALL_IMAGE_INFO_64 1
typedef int kern_return_t;
typedef int boolean_t;
typedef uint32_t mach_msg_type_number_t;
typedef uint64_t vm_size_t;
typedef uint64_t vm_offset_t;
typedef uint64_t user64_addr_t;
typedef uint64_t user64_size_t;

struct nuwa_wc_thread_sample {
    uint64_t pc, lr, fp, sp, wait_event, continuation;
    uint32_t state, c_switch;
    unsigned state_valid, pc_valid, waiting, running, receiving, sending;
    uint64_t x0;
};
enum { WC_THREADS = 64 };

struct mock_thread {
    uint64_t tid;
    unsigned is_main;
    struct nuwa_wc_thread_sample samp;
};
struct mock_task {
    uint64_t uid, dyld_addr, dyld_size;
    unsigned refs, map_refs, thread_count;
    struct mock_thread threads[8];
};
struct mock_proc {
    int pid;
    uint64_t uid;
    char p_comm[17];
    struct mock_task *task;
    unsigned refs;
};
typedef struct mock_proc *proc_t;
typedef struct mock_task *task_t;
typedef struct mock_task *vm_map_t;
typedef struct mock_thread *thread_t;

static vm_offset_t vm_kernel_slide = 0x1a00000ULL;
volatile uint64_t nuwa_sb_public, nuwa_bbd_public, nuwa_lsd_public;
static struct mock_proc sb_proc, bbd_proc;
static struct mock_task sb_task, bbd_task;

struct user64_dyld_image_info {
    user64_addr_t imageLoadAddress;
    user64_addr_t imageFilePath;
    uint64_t imageFileModDate;
};
struct user64_dyld_all_image_infos {
    uint32_t version;
    uint32_t infoArrayCount;
    user64_addr_t infoArray;
    user64_addr_t notification;
    uint64_t sharedCacheSlide;
    uint8_t sharedCacheUUID[16];
};
typedef struct {
    uint64_t all_image_info_addr;
    uint64_t all_image_info_size;
    uint32_t all_image_info_format;
} task_dyld_info_data_t;
#define TASK_DYLD_INFO_COUNT (sizeof(task_dyld_info_data_t) / sizeof(uint32_t))
typedef void *task_info_t;

struct { uint64_t prev, lr; } fake_frames[6];
static struct user64_dyld_all_image_infos fake_infos;
static struct user64_dyld_image_info fake_image;

static kern_return_t vm_map_read_user(vm_map_t m, uint64_t addr, void *out, vm_size_t sz) {
    (void)m;
    if (addr == 0x200000ULL && sz <= sizeof(fake_infos)) { memcpy(out, &fake_infos, sz); return KERN_SUCCESS; }
    if (addr == 0x200000ULL + offsetof(struct user64_dyld_all_image_infos, sharedCacheSlide) && sz == 8) {
        memcpy(out, &fake_infos.sharedCacheSlide, 8); return KERN_SUCCESS;
    }
    if (addr == 0x210000ULL && sz == sizeof(fake_image)) { memcpy(out, &fake_image, sz); return KERN_SUCCESS; }
    if (addr == 0x300000ULL && sz == 16) { memcpy(out, &fake_frames[0], 16); return KERN_SUCCESS; }
    if (addr == 0x300040ULL && sz == 16) { memcpy(out, &fake_frames[1], 16); return KERN_SUCCESS; }
    if (addr == 0x300080ULL && sz == 16) { memcpy(out, &fake_frames[2], 16); return KERN_SUCCESS; }
    if (addr == 0x3000c0ULL && sz == 16) { memcpy(out, &fake_frames[3], 16); return KERN_SUCCESS; }
    if (addr == 0x300100ULL && sz == 16) { memcpy(out, &fake_frames[4], 16); return KERN_SUCCESS; }
    if (addr == 0x300140ULL && sz == 16) { memcpy(out, &fake_frames[5], 16); return KERN_SUCCESS; }
    return 1;
}
static kern_return_t task_info(task_t t, int flavor, task_info_t info, mach_msg_type_number_t *count) {
    (void)flavor;
    task_dyld_info_data_t *d = (task_dyld_info_data_t *)info;
    d->all_image_info_addr = t->dyld_addr;
    d->all_image_info_size = t->dyld_size;
    d->all_image_info_format = TASK_DYLD_ALL_IMAGE_INFO_64;
    *count = TASK_DYLD_INFO_COUNT;
    return KERN_SUCCESS;
}
static proc_t proc_find(int pid) {
    if (pid == sb_proc.pid) { ++sb_proc.refs; return &sb_proc; }
    if (pid == bbd_proc.pid) { ++bbd_proc.refs; return &bbd_proc; }
    return NULL;
}
static void proc_rele(proc_t p) { assert(p->refs > 0); --p->refs; }
static uint64_t proc_uniqueid(proc_t p) { return p->uid; }
static task_t proc_task(proc_t p) { return p->task; }
static void task_reference(task_t t) { ++t->refs; }
static void task_deallocate(task_t t) { assert(t->refs > 0); --t->refs; }
static uint64_t get_task_uniqueid(task_t t) { return t->uid; }
static uint64_t nuwa_wc_task_id(task_t t) { return t->uid; }
static vm_map_t get_task_map_reference(task_t t) { ++t->map_refs; return t; }
static void vm_map_deallocate(vm_map_t m) { assert(m->map_refs > 0); --m->map_refs; }
static uint64_t get_map_min(vm_map_t m) { (void)m; return 0x100000ULL; }
static uint64_t get_map_max(vm_map_t m) { (void)m; return 0x800000ULL; }
static int fill_taskthreadlist(task_t t, uint64_t *ids, int cap, boolean_t uniq) {
    (void)uniq;
    int n = (int)t->thread_count < cap ? (int)t->thread_count : cap;
    for (int i = 0; i < n; ++i) ids[i] = t->threads[i].tid;
    return n * (int)sizeof(ids[0]);
}
static thread_t task_findtid(task_t t, uint64_t tid) {
    for (unsigned i = 0; i < t->thread_count; ++i) {
        if (t->threads[i].tid == tid) return &t->threads[i];
    }
    return NULL;
}
static void nuwa_wc_thread_sample(void *opaque, struct nuwa_wc_thread_sample *out) {
    *out = ((thread_t)opaque)->samp;
}
static unsigned thread_get_tag(thread_t th) { return th->is_main ? THREAD_TAG_MAINTHREAD : 0; }
static void thread_deallocate(thread_t th) { (void)th; }
#define strlcpy(d, s, n) snprintf((d), (n), "%s", (s))

#include "NuwaDiagSb.h"

int main(void) {
    fake_infos.version = 15;
    fake_infos.infoArrayCount = 1;
    fake_infos.infoArray = 0x210000ULL;
    fake_infos.sharedCacheSlide = 0x1c240000ULL;
    fake_image.imageLoadAddress = 0x104210000ULL;
    fake_frames[0].prev = 0x300040ULL; fake_frames[0].lr = 0x1111ULL;
    fake_frames[1].prev = 0x300080ULL; fake_frames[1].lr = 0x2222ULL;
    fake_frames[2].prev = 0x3000c0ULL; fake_frames[2].lr = 0x3333ULL;
    fake_frames[3].prev = 0x300100ULL; fake_frames[3].lr = 0x4444ULL;
    fake_frames[4].prev = 0x300140ULL; fake_frames[4].lr = 0x5555ULL;
    fake_frames[5].prev = 0; fake_frames[5].lr = 0x6666ULL;

    bbd_proc = (struct mock_proc){ .pid = 51, .uid = 5001, .p_comm = "backboardd", .task = &bbd_task };
    bbd_task = (struct mock_task){ .uid = 5001, .dyld_addr = 0x200000ULL, .dyld_size = sizeof(fake_infos), .thread_count = 1 };
    bbd_task.threads[0] = (struct mock_thread){ .tid = 91, .is_main = 1, .samp = {
        .pc = 0x110001ULL, .lr = 0x110002ULL, .fp = 0x300000ULL, .sp = 0x2fff00ULL,
        .continuation = 0xfffffff007123456ULL, .state_valid = 1, .waiting = 1, .x0 = 0x11112222ULL
    }};

    nuwa_bbd_public = (1ULL << 63) | (1ULL << 62) | (51ULL << 32) | 3ULL;
    nuwa_diag_sb_worker();
    assert(bbd_proc.refs == 0 && bbd_task.refs == 0 && bbd_task.map_refs == 0);
    char rows[6][120];
    unsigned n = nuwa_diag_sb_rows(rows, 6, 80);
    assert(n == 5);
    assert(strstr(rows[0], "SHOT backboardd n=1 w=1 r=0 ks=1a00000 sc=1c240000 sb=104210000"));
    assert(strstr(rows[1], "T0 C=fffffff007123456 U=110001,110002,300000,2fff00 f=6"));
    assert(strstr(rows[2], "F0 1111 2222 3333"));
    assert(strstr(rows[3], "F1 4444 5555 6666"));
    assert(strstr(rows[4], "X0 11112222 0 0 0"));
    assert(strlen(rows[0]) <= 80 && strlen(rows[1]) <= 80);

    sb_proc = (struct mock_proc){ .pid = 112, .uid = 6001, .p_comm = "SpringBoard", .task = &sb_task };
    sb_task = (struct mock_task){ .uid = 6001, .dyld_addr = 0x200000ULL, .dyld_size = sizeof(fake_infos), .thread_count = 2 };
    sb_task.threads[0] = (struct mock_thread){ .tid = 10, .is_main = 0, .samp = { .state_valid = 1, .running = 1 } };
    sb_task.threads[1] = (struct mock_thread){ .tid = 11, .is_main = 1, .samp = {
        .pc = 0x120001ULL, .lr = 0x120002ULL, .fp = 0x300040ULL, .sp = 0x2ff000ULL,
        .state_valid = 1, .waiting = 1, .x0 = 0x22223333ULL
    }};
    nuwa_sb_public = (1ULL << 63) | (1ULL << 62) | (112ULL << 32) | 3ULL;
    nuwa_diag_sb_worker();
    assert(sb_proc.refs == 0 && sb_task.refs == 0 && sb_task.map_refs == 0);
    n = nuwa_diag_sb_rows(rows, 6, 80);
    assert(n == 6);
    assert(strstr(rows[0], "SHOT SpringBoard n=2 w=1 r=1"));
    assert(strstr(rows[1], "T0 C=0 U=120001,120002,300040,2ff000 f=5"));
    assert(strstr(rows[3], "F0 2222 3333 4444"));
    assert(strstr(rows[4], "F1 5555 6666 0"));
    assert(strstr(rows[5], "X0 22223333 0 0 0"));

    /* The first SpringBoard instance that disappears is retained verbatim. */
    nuwa_sb_public = 0;
    nuwa_diag_sb_worker();
    n = nuwa_diag_sb_rows(rows, 6, 80);
    assert(n == 6);
    assert(strstr(rows[0], "SHOT backboardd"));
    assert(strstr(rows[1], "DEAD p112 SpringBoard"));
    assert(strstr(rows[2], "DT0 C=0 U=120001,120002 x0=22223333 f=5"));
    assert(strstr(rows[3], "DF0 2222 3333 4444"));
    assert(strstr(rows[4], "DF1 5555 6666 0"));
    assert(strstr(rows[5], "DX0 22223333 0 0 0"));
    return 0;
}
"""
        with tempfile.TemporaryDirectory(prefix="nuwa-diag-sb-") as tmp:
            inc_dir = Path(tmp) / "inc"
            (inc_dir / "mach").mkdir(parents=True)
            (inc_dir / "mach/vm_param.h").write_text("/* mock */\n", encoding="utf-8")
            src = Path(tmp) / "test_diag_sb.c"
            exe = Path(tmp) / "test_diag_sb"
            src.write_text(host_c, encoding="utf-8")
            subprocess.run(
                [cc, "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror",
                 "-I", str(inc_dir), "-I", str(DEVICE / "package/nuwa-systemos"),
                 str(src), "-o", str(exe)],
                check=True,
            )
            subprocess.run([str(exe)], check=True)

    def test_dsb_compact_tier_and_budget(self):
        import shutil
        import subprocess
        archives_mod = load_module("nuwa_archives_compact", PROFILES_DIR / "archives.py")
        bp_raw = (DEVICE / "package/boot-progress-r12/BootProgress.c").read_text(encoding="utf-8")
        bp_diag = archives_mod.inject_boot_progress_hooks(bp_raw, diag_sb=True)

        def function(signature):
            start = bp_diag.index(signature)
            stop = bp_diag.index("\n}\n", start) + 3
            return bp_diag[start:stop]

        tier = function("static unsigned bp_dsb_tier(")
        compact = function("static void bp_dsb_compact(")
        select = function("static void bp_dsb_select(")
        self.assertIn("if (r[0] == ' ') return 0u;", tier)
        # Verify bp_dsb_compact runs after LOAD/UFS/SCHED/GPU rows and before TOUCH/bp_dsb_select.
        crash_body = bp_diag[bp_diag.index("static void crash_banner("):]
        self.assertLess(crash_body.index('"SCHED '), crash_body.index("bp_dsb_compact(rows,&n);"))
        self.assertLess(crash_body.index('"GPU%u'), crash_body.index("bp_dsb_compact(rows,&n);"))
        self.assertLess(crash_body.index("bp_dsb_compact(rows,&n);"), crash_body.index('"TOUCH st='))
        self.assertLess(crash_body.index('"TOUCH st='), crash_body.index("bp_dsb_select(rows,&n,"))

        cc = os.environ.get("CC") or shutil.which("cc") or shutil.which("clang") or shutil.which("gcc")
        if not cc:
            self.skipTest("host C compiler not found")
        host_c = r"""
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
extern volatile uint32_t nuwa_wc_banner_visible __attribute__((weak));
""" + tier + compact + select + r"""
#define ROW(text) do { strncpy(rows[n], (text), 119); rows[n][119] = 0; ++n; } while (0)
static unsigned count_prefix(char rows[48][120], unsigned n, const char *prefix) {
	unsigned total = 0, len = (unsigned)strlen(prefix);
	for (unsigned i = 0; i < n; ++i)
		if (!strncmp(rows[i], prefix, len)) ++total;
	return total;
}
int main(void) {
	char rows[48][120] = {{0}};
	unsigned n = 0;
	ROW("CRASH  p1 sig6 PC=..."); ROW("      0 +...");
	ROW("CRASH  p2 sig6 PC=..."); ROW("      0 +...");
	ROW("REASON uncaught exception ..."); ROW("       reason: ...");
	ROW("EXIT  p1 ..."); ROW("EXIT  p2 ...");
	ROW("SB    25:RUN ..."); ROW("PROC  n=1 ..."); ROW("SHOT  SpringBoard ...");
	ROW("T0  C=..."); ROW("T1  C=..."); ROW("T2  C=..."); ROW("T3  C=...");
	ROW("F0  1 2 3"); ROW("F1  1 2 3"); ROW("F2  1 2 3"); ROW("F3  1 2 3");
	ROW("U1  1 2 3"); ROW("U2  1 2 3"); ROW("U3  1 2 3"); ROW("X0  1 2 3");
	ROW("SBU0 n=1"); ROW("SBU1 n=1");
	ROW("SBW  25 RECV ..."); ROW("SBW1 >48"); ROW("SBW2 >51");
	ROW("CR n=1 ..."); ROW("CR p1/6 ..."); ROW("ARK  act=exists ...");
	for (unsigned i = 0; i < 6; ++i) ROW("LSD  row");
	ROW("LOAD  user=1%"); ROW("UFS   since last ..."); ROW("SCHED 30ms ...");
	ROW("GPU1  DATA st=2"); ROW("GPU2  pres=1"); ROW("TOUCH t=1"); ROW("TOUCH2 t=2");
	assert(n == 44);
	bp_dsb_compact(rows, &n);
	assert(n == 13);
	assert(!strcmp(rows[0], "CRASH  p1 sig6 PC=..."));
	assert(rows[1][0] == ' ');
	assert(!strcmp(rows[2], "CRASH  p2 sig6 PC=..."));
	assert(rows[3][0] == ' ');
	assert(!strcmp(rows[4], "REASON uncaught exception ..."));
	assert(rows[5][0] == ' ');
	assert(count_prefix(rows, n, "EXIT") == 0);
	assert(count_prefix(rows, n, "SB    ") == 1 && count_prefix(rows, n, "PROC  ") == 1 &&
	       count_prefix(rows, n, "SHOT  ") == 1 && count_prefix(rows, n, "T0  ") == 1);
	assert(count_prefix(rows, n, "T1  ") == 0 && count_prefix(rows, n, "T2  ") == 0 &&
	       count_prefix(rows, n, "T3  ") == 0);
	assert(count_prefix(rows, n, "F0  ") == 0 && count_prefix(rows, n, "F1  ") == 0 &&
	       count_prefix(rows, n, "F2  ") == 0 && count_prefix(rows, n, "F3  ") == 0);
	assert(count_prefix(rows, n, "U1  ") == 0 && count_prefix(rows, n, "U2  ") == 0 &&
	       count_prefix(rows, n, "U3  ") == 0 && count_prefix(rows, n, "X0  ") == 0);
	assert(count_prefix(rows, n, "SBU") == 0 && count_prefix(rows, n, "SBW") == 0);
	assert(count_prefix(rows, n, "CR ") == 0 && count_prefix(rows, n, "ARK") == 0 &&
	       count_prefix(rows, n, "LSD") == 0);
	assert(count_prefix(rows, n, "LOAD") == 1 && count_prefix(rows, n, "UFS") == 0 &&
	       count_prefix(rows, n, "SCHED") == 0);
	assert(count_prefix(rows, n, "GPU1") == 0 && count_prefix(rows, n, "GPU2") == 0);
	assert(count_prefix(rows, n, "TOUCH") == 2);
	/* A tight budget must keep CRASH/REASON continuation rows ahead of filler. */
	n = 0;
	ROW("CRASH  p1 ..."); ROW("      0 +...");
	ROW("REASON uncaught ..."); ROW("       reason: ...");
	ROW("LOAD  user=1%"); ROW("UFS   ...");
	bp_dsb_select(rows, &n, 6);
	assert(n == 4);
	assert(!strncmp(rows[0], "CRASH", 5) && rows[1][0] == ' ');
	assert(!strncmp(rows[2], "REASON", 6) && rows[3][0] == ' ');
	return 0;
}
"""
        with tempfile.TemporaryDirectory(prefix="nuwa-dsb-compact-") as tmp:
            src = Path(tmp) / "test_dsb_compact.c"
            exe = Path(tmp) / "test_dsb_compact"
            src.write_text(host_c, encoding="utf-8")
            subprocess.run([cc, "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror",
                            str(src), "-o", str(exe)], check=True)
            subprocess.run([str(exe)], check=True)


if __name__ == "__main__":
    unittest.main()
