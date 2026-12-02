#!/usr/bin/env python3
"""Exercise the seed builder's guard on synthetic mounted Data trees."""
import contextlib
import io
from pathlib import Path
import runpy
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))
from linux_data_inputs import legacy_systemgroup_guard  # noqa: E402


def main():
    builder = runpy.run_path(str(ROOT / "scripts/build-linux-data-candidate.py"))
    parser = builder["make_parser"]()
    base_args = ["--work", "/tmp/work", "--mount", "/var/tmp/mount", "--output", "/tmp/report"]
    assert parser.parse_args(base_args).forbid_legacy_systemgroup == "0"
    assert parser.parse_args(base_args + ["--forbid-legacy-systemgroup=0"]).forbid_legacy_systemgroup == "0"
    assert parser.parse_args(base_args + ["--forbid-legacy-systemgroup=1"]).forbid_legacy_systemgroup == "1"
    with contextlib.redirect_stderr(io.StringIO()):
        try:
            parser.parse_args(base_args + ["--forbid-legacy-systemgroup=2"])
        except SystemExit as exc:
            assert exc.code == 2
        else:
            raise AssertionError("accepted invalid guard option")

    with tempfile.TemporaryDirectory(prefix="nuwa-seed-guard-") as tmp:
        root = Path(tmp)
        output = io.StringIO()
        assert legacy_systemgroup_guard(root, forbid=True, stream=output) == []
        assert output.getvalue() == ""
        parent = root / "containers/Shared/SystemGroup"
        parent.mkdir(parents=True)
        (parent / "12345678-1234-1234-1234-123456789abc").mkdir()
        (parent / "systemgroup.com.apple.not-a-directory").write_text("not a directory")
        (parent / "systemgroup.com.other.example").mkdir()
        assert legacy_systemgroup_guard(root, stream=output) == []
        assert output.getvalue() == ""

        first = "systemgroup.com.apple.mobileactivationd"
        second = "systemgroup.com.apple.geod"
        (parent / first).mkdir()
        (parent / second).mkdir()
        (parent / "systemgroup.com.apple.symlink").symlink_to(parent / first, target_is_directory=True)
        found = legacy_systemgroup_guard(root, stream=output)
        assert found == [second, first]
        assert "WARNING:" in output.getvalue() and first in output.getvalue()
        assert "无 metadata" in output.getvalue() and "MCM 当孤儿删除" in output.getvalue()
        assert "未验证 metadata 或实际删除" in output.getvalue()

        output = io.StringIO()
        args = parser.parse_args(base_args + ["--forbid-legacy-systemgroup=0"])
        assert legacy_systemgroup_guard(
            root, forbid=args.forbid_legacy_systemgroup == "1", stream=output) == [second, first]
        assert "WARNING:" in output.getvalue()

        output = io.StringIO()
        args = parser.parse_args(base_args + ["--forbid-legacy-systemgroup=1"])
        try:
            legacy_systemgroup_guard(root, forbid=args.forbid_legacy_systemgroup == "1", stream=output)
        except ValueError as exc:
            assert "forbidden" in str(exc)
        else:
            raise AssertionError("strict mode accepted legacy leaf")
        assert "ERROR:" in output.getvalue() and first in output.getvalue()

        # A broken or linked ancestor must not masquerade as a clean seed.
        other = root / "other"
        other.mkdir()
        (other / "containers").symlink_to(root / "containers", target_is_directory=True)
        try:
            legacy_systemgroup_guard(other)
        except ValueError as exc:
            assert "not a directory" in str(exc)
        else:
            raise AssertionError("followed a SystemGroup ancestor symlink")

    source = (ROOT / "scripts/build-linux-data-candidate.py").read_text()
    mount = source.index("run([APFS,'-o','ro',raw,mount]")
    guard = source.index("legacy_systemgroup_guard(root, forbid=a.forbid_legacy_systemgroup=='1')")
    unmount = source.index("run(['fusermount','-u',mount]", guard)
    assert mount < guard < unmount
    print("seed guard: actual mounted-tree scan, warning, strict flag and negative cases self-checked")


if __name__ == "__main__":
    main()
