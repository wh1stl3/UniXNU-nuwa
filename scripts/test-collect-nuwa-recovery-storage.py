import importlib.util
import pathlib
import struct
import subprocess
import unittest
from unittest.mock import Mock

spec = importlib.util.spec_from_file_location(
    "gpt", pathlib.Path(__file__).with_name("collect-nuwa-recovery-storage.py"))
g = importlib.util.module_from_spec(spec)
spec.loader.exec_module(g)


def fixture(primary=True):
    raw = bytearray(4096)
    raw[:8] = b"EFI PART"
    struct.pack_into("<IIII", raw, 8, 0x10000, 92, 0, 0)
    struct.pack_into("<QQQQ", raw, 24, *( (1, 999, 34, 966) if primary else (999, 1, 34, 966)))
    raw[56:72] = bytes(range(16))
    data = bytearray(4096)
    data[:16] = b"\1" * 16
    struct.pack_into("<QQQ", data, 32, 34, 100, 0)
    struct.pack_into("<QIII", raw, 72, 2 if primary else 998, 32, 128, g.crc(data))
    return fix(raw), bytes(data)


def fix(raw):
    raw = bytearray(raw)
    raw[16:20] = bytes(4)
    size = struct.unpack_from("<I", raw, 12)[0]
    struct.pack_into("<I", raw, 16, g.crc(raw[:size]))
    return bytes(raw)


class TestGPT(unittest.TestCase):
    def test_valid(self):
        p, e = fixture()
        b, _ = fixture(False)
        ph, bh = g.header(p, 1000, True), g.header(b, 1000, False)
        g.pair(ph, bh)
        self.assertEqual(g.entries(e, ph)[0]["first"], 34)

    def test_geometry(self):
        self.assertEqual(g.geometry(8000, 4096), 1000)
        for a, b in [(0, 4096), (8001, 4096), (8000, 512), (1, 4096)]:
            with self.assertRaises(ValueError):
                g.geometry(a, b)

    def test_bad_headers(self):
        base, _ = fixture()
        variants = []
        variants.append(base[:-1])
        x = bytearray(base); x[20] = 1; variants.append(bytes(x))
        for off, fmt, val in [(12, "<I", 91), (72, "<Q", 34), (72, "<Q", 1000),
                              (80, "<I", 1000000), (84, "<I", 129),
                              (24, "<Q", 2), (40, "<Q", 999), (48, "<Q", 1000)]:
            x = bytearray(base); struct.pack_into(fmt, x, off, val); variants.append(fix(x))
        for v in variants:
            with self.subTest(v=v[:92].hex()), self.assertRaises(ValueError):
                g.header(v, 1000, True)

    def test_backup_outside_metadata(self):
        b, _ = fixture(False)
        for position in [966, 999, 1000]:
            x = bytearray(b); struct.pack_into("<Q", x, 72, position)
            with self.assertRaises(ValueError):
                g.header(fix(x), 1000, False)

    def test_mismatch_and_bad_entries(self):
        p, e = fixture(); b, _ = fixture(False)
        ph = g.header(p, 1000, True)
        bh = g.header(b, 1000, False)
        bh["guid"] = "different"
        with self.assertRaises(ValueError): g.pair(ph, bh)
        with self.assertRaises(ValueError): g.entries(e[:-1], ph)
        x = bytearray(e); x[0] ^= 1
        with self.assertRaises(ValueError): g.entries(x, ph)
        for first, last in [(1, 40), (40, 967), (60, 50)]:
            x = bytearray(e); struct.pack_into("<QQ", x, 32, first, last)
            h = dict(ph, ecrc=g.crc(x))
            with self.assertRaises(ValueError): g.entries(x, h)
        x = bytearray(e); x[128:144] = b"\2"*16; struct.pack_into("<QQ", x, 160, 100, 110)
        with self.assertRaises(ValueError): g.entries(x, dict(ph, ecrc=g.crc(x)))

    def test_transport_rejects_before_adb(self):
        recovery = Mock()
        for disk, lba, count, size in [("sda", 0, 1, 1000), ("sdg", 1, 1, 1000),
                                      ("sda", 999, 2, 1000), ("sda", 1, 257, 1000),
                                      ("sda", 1, 0, 1000), ("sda; id", 1, 1, 1000)]:
            with self.assertRaises(ValueError): g.read(recovery, disk, lba, count, size)
        recovery.read.assert_not_called()

    def test_transport_status_length_and_diagnostics(self):
        recovery = g.Recovery.__new__(g.Recovery)
        recovery.audit = []
        recovery.serial = "private-serial"
        cmd = "dd if=/dev/block/sda bs=4096 skip=1 count=1"
        data = b"a\r\nb\0" + bytes(4091)
        recovery.host = Mock(return_value=subprocess.CompletedProcess([], 0, data, b"1+0 records in"))
        self.assertEqual(g.read(recovery, "sda", 1, 1, 1000), data)
        recovery.host.assert_called_once_with("-s", "private-serial", "shell", "-T", "-n", cmd)
        for rc, payload in ((23, data), (0, data[:-1]), (0, data + b"diagnostic")):
            recovery.host.return_value = subprocess.CompletedProcess([], rc, payload, b"failure private-serial")
            with self.assertRaisesRegex(g.TransportError, f"rc': {rc}, 'bytes': {len(payload)}"):
                g.read(recovery, "sda", 1, 1, 1000)
            self.assertEqual(recovery.audit[-1]["stderr"], "failure [redacted]")

    def test_fdt_header(self):
        fdt = struct.pack(">10I", 0xd00dfeed, 64, 56, 64, 40, 17, 16, 0, 0, 8) + bytes(24)
        self.assertEqual(g.fdt_header(fdt)["totalsize"], 64)
        for invalid in (fdt[:-1], bytes(4) + fdt[4:], fdt + b"\n"):
            with self.assertRaises(ValueError):
                g.fdt_header(invalid)


if __name__ == "__main__":
    unittest.main(verbosity=2)
