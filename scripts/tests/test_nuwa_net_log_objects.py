#!/usr/bin/env python3
"""Unit tests for profiles/nuwa-ios18/net_log_objects.py (P0 #46)."""

import importlib.util
from pathlib import Path
import unittest


ROOT = Path(__file__).resolve().parents[2]
MOD_PATH = ROOT / "profiles/nuwa-ios18/net_log_objects.py"
SPEC = importlib.util.spec_from_file_location("nuwa_net_log_objects", MOD_PATH)
MOD = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(MOD)


class TestNuwaNetLogObjects(unittest.TestCase):
    def test_stage_tcp_log_xnu11417(self):
        sample = (
            "#if (DEVELOPMENT || DEBUG)\n"
            "#define TCP_LOG_ENABLE_DEFAULT \\\n"
            "    (TLEF_CONNECTION | TLEF_DST_LOCAL | TLEF_DST_GW | \\\n"
            "    TLEF_DROP_NECP | TLEF_DROP_PCB | TLEF_DROP_PKT | \\\n"
            "    TLEF_SYN_RXMT | TLEF_LOG)\n"
            "#else /* (DEVELOPMENT || DEBUG) */\n"
            "#define TCP_LOG_ENABLE_DEFAULT \\\n"
            "    (TLEF_CONNECTION | TLEF_DST_LOCAL | TLEF_DST_GW | \\\n"
            "    TLEF_DROP_NECP)\n"
            "#endif /* (DEVELOPMENT || DEBUG) */\n"
            "uint32_t tcp_log_enable_flags = TCP_LOG_ENABLE_DEFAULT;\n"
            "SYSCTL_UINT(_net_inet_tcp_log, OID_AUTO, enable,\n"
            "    CTLFLAG_RW | CTLFLAG_LOCKED, &tcp_log_enable_flags, 0, \"\");\n"
            "#if (DEVELOPMENT || DEBUG)\n"
            "#define TCP_LOG_THFLAGS_IF_FAMILY_DEFAULT (0xfffffffe & ~BIT(IFNET_FAMILY_LOOPBACK))\n"
            "#else /* (DEVELOPMENT || DEBUG) */\n"
            "#define TCP_LOG_THFLAGS_IF_FAMILY_DEFAULT 0\n"
            "#endif /* (DEVELOPMENT || DEBUG) */\n"
        )
        out = MOD.stage_tcp_log(sample)
        self.assertIn("#define TCP_LOG_ENABLE_DEFAULT 0", out)
        self.assertIn("#define TCP_LOG_THFLAGS_IF_FAMILY_DEFAULT 0", out)
        self.assertNotIn("TLEF_LOG", out)
        self.assertNotIn("TLEF_CONNECTION", out)
        self.assertIn("tcp_log_enable_flags = TCP_LOG_ENABLE_DEFAULT;", out)
        self.assertIn("SYSCTL_UINT(_net_inet_tcp_log", out)

    def test_stage_udp_log_xnu11417(self):
        sample = (
            "#if (DEVELOPMENT || DEBUG)\n"
            "#define UDP_LOG_ENABLE_DEFAULT \\\n"
            "    (ULEF_CONNECT | ULEF_DST_LOCAL | ULEF_DST_GW)\n"
            "#else /* (DEVELOPMENT || DEBUG) */\n"
            "#define UDP_LOG_ENABLE_DEFAULT \\\n"
            "    (ULEF_CONNECT | ULEF_DST_LOCAL | ULEF_DST_GW)\n"
            "#endif /* (DEVELOPMENT || DEBUG) */\n"
            "uint32_t udp_log_enable_flags = UDP_LOG_ENABLE_DEFAULT;\n"
            "SYSCTL_UINT(_net_inet_udp_log, OID_AUTO, enable,\n"
            "    CTLFLAG_RW | CTLFLAG_LOCKED, &udp_log_enable_flags, 0, \"\");\n"
        )
        out = MOD.stage_udp_log(sample)
        self.assertIn("#define UDP_LOG_ENABLE_DEFAULT 0", out)
        self.assertNotIn("ULEF_CONNECT", out)
        self.assertIn("udp_log_enable_flags = UDP_LOG_ENABLE_DEFAULT;", out)
        self.assertIn("SYSCTL_UINT(_net_inet_udp_log", out)

    def test_rewrite_compile_args_strips_mj(self):
        args = ["clang-24", "-xc", "/a/tcp_log.c", "-o", "tcp_log.o", "-MJ", "tcp_log.o.json", "-O2"]
        out = MOD._rewrite_compile_args(args, "/a/tcp_log.c", "/b/tcp_log.c")
        self.assertEqual(out, ["clang-24", "-xc", "/b/tcp_log.c", "-o", "tcp_log.o", "-O2"])

    def test_no_extra_wno_flags(self):
        self.assertNotIn("-Wno-", MOD_PATH.read_text(encoding="utf-8"))

    def test_real_xnu11417_sources_if_present(self):
        xnu = ROOT.parent / "offline-sources/xnu-11417.140.69"
        tcp = xnu / "bsd/netinet/tcp_log.c"
        udp = xnu / "bsd/netinet/udp_log.c"
        if tcp.is_file():
            out = MOD.stage_tcp_log(tcp.read_text(encoding="utf-8"))
            self.assertIn("#define TCP_LOG_ENABLE_DEFAULT 0", out)
            self.assertIn("#define TCP_LOG_THFLAGS_IF_FAMILY_DEFAULT 0", out)
            self.assertIn("uint32_t tcp_log_enable_flags = TCP_LOG_ENABLE_DEFAULT;", out)
        if udp.is_file():
            out = MOD.stage_udp_log(udp.read_text(encoding="utf-8"))
            self.assertIn("#define UDP_LOG_ENABLE_DEFAULT 0", out)
            self.assertIn("uint32_t udp_log_enable_flags = UDP_LOG_ENABLE_DEFAULT;", out)


if __name__ == "__main__":
    unittest.main()
