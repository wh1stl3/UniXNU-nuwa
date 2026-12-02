#!/usr/bin/env python3
"""Exercise the rebuilt-input gates without linking or building a kernel."""
from collections import Counter
from contextlib import redirect_stdout
import copy
import hashlib
import importlib.util
import io
import json
from pathlib import Path
import subprocess
import sys
import tempfile
from types import SimpleNamespace
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location("nuwa_display_build", ROOT / "scripts/build-nuwa-display-native.py")
build = importlib.util.module_from_spec(spec)
spec.loader.exec_module(build)
assert all(len(value) == 64 and all(c in "0123456789abcdef" for c in value)
           for value in build.REBUILT_TOOL_PINS.values())


def rejected(call, error=SystemExit):
    try:
        call()
    except error:
        return
    raise AssertionError("invalid input was accepted")


def failure_message(call):
    try:
        call()
    except SystemExit as error:
        return str(error)
    raise AssertionError("invalid input was accepted")


with tempfile.TemporaryDirectory(prefix="nuwa-rebuilt-inputs-") as tmp:
    root = Path(tmp)
    archive = root / "input.a"
    archive.write_bytes(b"rebuilt")
    original = hashlib.sha256(b"historical").hexdigest()
    changed = hashlib.sha256(b"rebuilt").hexdigest()
    entry = {"historical_sha256": original, "sha256": changed, "bytes": 7,
             "source": "fixture rebuild"}
    rejected(lambda: build.rebuilt_input(archive, entry, False))
    info = build.rebuilt_input(archive, entry, True)
    assert info == {"path": str(archive), "bytes": 7, "sha256": changed,
                    "historical_sha256": original, "source": "fixture rebuild"}
    rejected(lambda: build.rebuilt_input(root / "missing.a", entry, True), FileNotFoundError)
    archive.write_bytes(b"unknown")
    rejected(lambda: build.rebuilt_input(archive, entry, True))
    archive.write_bytes(b"historical")
    assert build.rebuilt_input(archive, entry, False) is None

    records = {str(archive): {(len(b"historical"), original)}}
    build.validate_locked_input(archive, records)
    archive.write_bytes(b"unapproved")
    rejected(lambda: build.validate_locked_input(archive, records))
    rejected(lambda: build.validate_locked_input(archive, {}))

    def fixture_file(path, data):
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(data)
        return path

    board = root / "board"
    fixture_r35 = board / "out/r35"
    startup = fixture_file(root / "nuwa-bootprogress-20261115-r1/startup.o", b"startup")
    locked = fixture_file(root / "historical/locked.o", b"locked")
    machine = fixture_file(root / "nuwa-r35l-regs-full-20261121/machine.o", b"snapshot")
    fixture_file(fixture_r35 / machine.name, machine.read_bytes())
    filelist = fixture_file(fixture_r35 / "link.filelist",
                            ("\n".join(map(str, (startup, locked, machine))) + "\n").encode())
    historical = {"inputs": [{"path": str(path), "bytes": path.stat().st_size,
                              "sha256": build.digest(path)} for path in (startup, locked)]}
    provenance = fixture_file(board / "out/nuwa-ufs-apfs-root-integration-20261114/"
                              "run-r5-visible-candidate/provenance.json", json.dumps(historical).encode())
    boot_provenance = fixture_file(startup.parent / "provenance.json", b"{}")
    r35_provenance = fixture_file(fixture_r35 / "provenance.json", b"{}")
    target = root / "UniXNU-nuwa/out/nuwa-ufs-apfs-root-integration-20261114/run-r5-visible-candidate"
    approved = {}
    for name, contents in (("libObserveNativeUfs.a", b"approved UFS"),
                           ("libNuwaPlatformPower.a", b"approved PMGR")):
        source = f"out/fixture-source/{name}"
        fixture_file(board / source, contents)
        fixture_file(target / name, contents)
        approved[name] = {"historical_sha256": original, "sha256": hashlib.sha256(contents).hexdigest(),
                          "bytes": len(contents), "source": source, "source_path": source}
    ram_old = fixture_file(root / "nuwa-r35l-regs-full-20261121/libNativeRamBlock.a", b"historical RAM")
    ram_source = "out/fixture-source/libNativeRamBlock.a"
    fixture_file(board / ram_source, b"approved RAM")
    approved[ram_old.name] = {"historical_sha256": build.digest(ram_old),
                              "sha256": hashlib.sha256(b"approved RAM").hexdigest(),
                              "bytes": len(b"approved RAM"), "source": ram_source,
                              "source_path": ram_source}
    libdir = root / "library"
    library = fixture_file(libdir / "libfirehose_kernel.a", b"library")
    control_argv = ["clang++", "-filelist", str(filelist), "-L" + str(libdir), "-lfirehose_kernel",
                    *("-Wl,-force_load," + str(target / name)
                      for name in ("libObserveNativeUfs.a", "libNuwaPlatformPower.a")),
                    "-Wl,-force_load," + str(ram_old)]
    real_require_pin = build.require_pin
    fixture_provenance_pins = {path: build.digest(path) for path in (boot_provenance, r35_provenance)}

    def fixture_require_pin(path, expected):
        real_require_pin(path, fixture_provenance_pins.get(path, expected))

    with (patch.object(build, "ROOT", board),
          patch.object(build, "R35_PROVENANCE_SHA", build.digest(provenance)),
          patch.object(build, "R35L_REBUILT_RECORDS", {machine.name: build.digest(machine)}),
          patch.object(build, "REBUILT_INPUTS", approved),
          patch.object(build, "REBUILT_EXTRA_PINS", {library.name: build.digest(library)}),
          patch.object(build, "require_pin", side_effect=fixture_require_pin)):
        def check_control():
            return build.rebuilt_control_inputs(fixture_r35, control_argv, root)

        audited, file_count, _ = check_control()
        assert file_count == 3 and set(audited) == set(approved)
        for name, item in audited.items():
            assert item["sha256"] == approved[name]["sha256"] and item["source"] == approved[name]["source"]
        assert audited[ram_old.name]["path"] == str(board / ram_source)
        assert audited[ram_old.name]["historical_path"] == str(ram_old)
        locked.write_bytes(b"changed")
        rejected(check_control)
        locked.write_bytes(b"locked")
        (target / "libObserveNativeUfs.a").write_bytes(b"unapproved")
        rejected(check_control)
        (target / "libObserveNativeUfs.a").unlink()
        rejected(check_control, FileNotFoundError)
        (target / "libObserveNativeUfs.a").write_bytes(b"approved UFS")
        (board / approved["libObserveNativeUfs.a"]["source_path"]).unlink()
        rejected(check_control, FileNotFoundError)
        fixture_file(board / approved["libObserveNativeUfs.a"]["source_path"], b"approved UFS")
        alternative = fixture_file(libdir / "libfirehose_kernel.dylib", b"unexpected")
        rejected(check_control)
        alternative.unlink()
        (board / ram_source).write_bytes(b"unapproved RAM")
        rejected(check_control)
        (board / ram_source).unlink()
        rejected(check_control, FileNotFoundError)
        fixture_file(board / ram_source, b"approved RAM")
        ram_old.write_bytes(b"changed historical RAM")
        rejected(check_control)
        ram_old.write_bytes(b"historical RAM")
        check_control()

    fixture_linker = root / "fixture-toolchain/CommandLineTools/usr/bin"
    tool_paths = {"clang++": fixture_linker / "clang++", "clang": fixture_linker / "clang",
                  "cross-clang": fixture_linker.parents[2] / "llvm/bin/clang", "llvm-nm": root / "llvm-nm"}
    for name, path in tool_paths.items():
        fixture_file(path, name.encode())
    tool_pins = {name: build.digest(path) for name, path in tool_paths.items()}
    with (patch.object(build, "REBUILT_TOOL_PINS", tool_pins),
          patch.object(build.shutil, "which", return_value=str(tool_paths["llvm-nm"])),
          patch.dict(build.os.environ, {"XNU_CLANG_DROP_FLAGS": "-mno-implicit-sme"})):
        build.validate_rebuilt_tools(fixture_linker)
        tool_paths["clang"].write_bytes(b"unapproved driver")
        rejected(lambda: build.validate_rebuilt_tools(fixture_linker))
        tool_paths["clang"].write_bytes(b"clang")
        build.os.environ["XNU_CLANG_DROP_FLAGS"] = "-nostdlib"
        rejected(lambda: build.validate_rebuilt_tools(fixture_linker))

    required = build.required_ufs_symbols(True)
    assert build.required_ufs_symbols(False) == required[:3]
    link_root = root / "link inventory"
    link_root.mkdir()

    def assembly(name, names, exported=True):
        source, obj = link_root / (name + ".s"), link_root / (name + ".o")
        source.parent.mkdir(parents=True, exist_ok=True)
        source.write_text(".text\n" + "".join(
            (f".globl {symbol}\n" if exported else "") + f"{symbol}:\n ret\n" for symbol in names))
        subprocess.run(["clang", "--target=arm64-apple-ios17.0", "-c", str(source), "-o", str(obj)],
                       check=True, capture_output=True)
        return obj

    def archive_with(name, obj):
        path = link_root / name
        subprocess.run(["llvm-ar", "rcs", str(path), str(obj)], check=True)
        return path

    provider = archive_with("libObserveNativeUfs.a", assembly("NativeUfs.late", required))
    objects = [assembly("symbol" + str(index), ["_unrelated" + str(index)]) for index in range(3)]
    selected = archive_with("libselected.a", objects[1])
    fourth = archive_with("libfourth.a", objects[2])
    fixture_list = link_root / "objects.list"
    fixture_list.write_text(str(objects[0]) + "\n")
    fixture_link = ["clang++", "-Wl,-static", "-filelist", str(fixture_list), "-L" + str(link_root),
                    "-lselected", "-Wl,-force_load," + str(provider), "-Wl,-force_load," + str(fourth)]
    inventory = build.audit_link_input_symbols(fixture_link, root, required, provider)
    assert inventory["input_count"] == 4
    assert all(inventory["definitions"][name] == [f"{provider}[NativeUfs.late.o]"] for name in required)
    inputs = build.link_symbol_inputs(fixture_link, root, required)
    assert all(path in inputs for path in (provider, objects[0], selected, fourth))
    for index, name in enumerate(required):
        partial_obj = assembly(f"partial{index}/NativeUfs.late", [s for s in required if s != name])
        partial = archive_with(f"partial{index}/libObserveNativeUfs.a", partial_obj)
        partial_link = [arg.replace(str(provider), str(partial)) for arg in fixture_link]
        message = failure_message(lambda: build.audit_link_input_symbols(partial_link, root, required, partial))
        assert name in message and "found 0: none" in message
        impostor = archive_with(f"libimpostor{index}.a", assembly(f"impostor{index}", [name]))
        message = failure_message(lambda: build.audit_link_input_symbols(
            partial_link + ["-Wl,-force_load," + str(impostor)], root, required, partial))
        assert name in message and str(impostor) in message and "actual source" in message
    other_member = archive_with("wrong-member/libObserveNativeUfs.a",
                                assembly("wrong-member/NotNativeUfs.late", required))
    other_link = [arg.replace(str(provider), str(other_member)) for arg in fixture_link]
    message = failure_message(lambda: build.audit_link_input_symbols(other_link, root, required, other_member))
    assert required[0] in message and "NotNativeUfs.late.o" in message
    duplicate = assembly("duplicate", [required[0]])
    duplicate_archive = archive_with("libduplicate.a", duplicate)
    message = failure_message(lambda: build.audit_link_input_symbols(
        fixture_link + ["-Wl,-force_load," + str(duplicate_archive)], root, required, provider))
    assert required[0] in message and "found 2:" in message
    assert str(provider) in message and str(duplicate_archive) in message
    message = failure_message(lambda: build.audit_link_input_symbols(
        fixture_link + [str(duplicate)], root, required, provider))
    assert str(provider) in message and str(duplicate) in message
    local_duplicate = assembly("local-duplicate", [required[0]], exported=False)
    message = failure_message(lambda: build.audit_link_input_symbols(
        fixture_link + [str(local_duplicate)], root, required, provider))
    assert str(provider) in message and str(local_duplicate) in message
    alias = link_root / "alias.exp"
    alias.write_text("_other " + required[0] + "\n")
    assert "alias involves" in failure_message(lambda: build.audit_link_input_symbols(
        fixture_link + ["-Wl,-alias_list," + str(alias)], root, required, provider))
    rejected(lambda: build.audit_link_input_symbols(
        fixture_link + ["-Wl,-weak_library,other"], root, required, provider))
    final = assembly("final", required)
    assert build.audit_final_ufs_symbols(final, required) == {name: 1 for name in required}
    for index, name in enumerate(required):
        missing_final = assembly("missing-final" + str(index), [s for s in required if s != name])
        message = failure_message(lambda: build.audit_final_ufs_symbols(missing_final, required))
        assert name in message and "found 0" in message
    assert build.audit_link_input_symbols(fixture_link, root, required[:3], provider)["input_count"] == 4
    source_defs = Counter({name: 1 for name in required} | {"_unchanged": 1})
    candidate_defs = source_defs.copy()
    with patch.object(build, "definitions", side_effect=[source_defs.copy(), candidate_defs.copy()]):
        build.audit_other_ufs_definitions(provider, fourth, True, False)
    candidate_defs["_unchanged"] += 1
    with patch.object(build, "definitions", side_effect=[source_defs.copy(), candidate_defs.copy()]):
        rejected(lambda: build.audit_other_ufs_definitions(provider, fourth, True, False))

    symbols = [(name, "S", "1000", "0") for name in build.REBUILT_REQUIRED_SYMBOLS]
    symbols.append(("_another_existing_symbol", "S", "1000", "0"))
    reference = {"kind": 2, "segments": [
        {"name": "__TEXT", "maxprot": 1, "initprot": 1, "va": 0x1000,
         "size": 0x100, "fileoff": 0, "filesize": 0x100,
         "sections": [{"name": "__const", "va": 0x1000, "size": 0x80},
                      {"name": "__other", "va": 0x1080, "size": 0x80}]},
        {"name": "__PRELINK_TEXT", "maxprot": 5, "initprot": 5, "va": 0x4000,
         "size": 0, "fileoff": 0x100, "filesize": 0,
         "sections": [{"name": "__text", "va": 0x4000, "size": 0}]},
    ]}
    current = copy.deepcopy(reference)
    new_symbols = symbols + [("_new_ufs_symbol", "S", "1000", "0")]
    audit = build.audit_rebuilt_structure(reference, current, symbols, new_symbols, 0x100, 0x100)
    assert not audit["byte_equivalence_checked"]
    assert audit["critical_symbol_layout"]["__start"] == {
        "type": "S", "segment": "__TEXT", "section": "__const"}
    missing = [row for row in new_symbols if row[0] != build.REBUILT_REQUIRED_SYMBOLS[0]]
    rejected(lambda: build.audit_rebuilt_structure(reference, current, symbols, missing, 0x100, 0x100))
    rejected(lambda: build.audit_rebuilt_structure(reference, current, symbols,
                                                    new_symbols + [new_symbols[0]], 0x100, 0x100))
    wrong_type = [("__start", "A", "1000", "0") if row[0] == "__start" else row for row in new_symbols]
    rejected(lambda: build.audit_rebuilt_structure(reference, current, symbols, wrong_type, 0x100, 0x100))
    wrong_section = [("__start", "S", "1080", "0") if row[0] == "__start" else row for row in new_symbols]
    rejected(lambda: build.audit_rebuilt_structure(reference, current, symbols, wrong_section, 0x100, 0x100))
    wrong_address = [("__start", "S", "2000", "0") if row[0] == "__start" else row for row in new_symbols]
    rejected(lambda: build.audit_rebuilt_structure(reference, current, symbols, wrong_address, 0x100, 0x100))
    changed_segment = copy.deepcopy(current)
    changed_segment["segments"][0]["initprot"] = 3
    rejected(lambda: build.audit_rebuilt_structure(reference, changed_segment, symbols, new_symbols, 0x100, 0x100))
    changed_segment = copy.deepcopy(current)
    changed_segment["segments"][0]["fileoff"] = 1
    rejected(lambda: build.audit_rebuilt_structure(reference, changed_segment, symbols, new_symbols, 0x100, 0x100))

    build.write_rebuilt_reports(root, {"input.a": info}, 961, 20, audit)
    report = json.loads((root / "build-report.json").read_text())
    assert report == json.loads((root / "rebuilt-inputs-audit.json").read_text())
    assert next(iter(report)) == "warning"
    assert report["warning"] == build.REBUILT_WARNING
    assert report["inputs"]["input.a"] == info
    assert report["control_structure"] == audit

    r35 = root / "r35"
    r35.mkdir()
    filelist, renderer, original_map = r35 / "link.filelist", r35 / "libBootProgress.a", r35 / "native-link.map"
    for path in (filelist, renderer, original_map):
        path.write_bytes(b"fixture")
    (r35 / "native.macho").write_bytes(b"reference".ljust(0x100, b"\0"))
    old_ram_arg = "-Wl,-force_load," + str(root / "old/libNativeRamBlock.a")
    new_ram_arg = "-Wl,-force_load," + str(root / "new/libNativeRamBlock.a")
    record = {"label": "native-link", "exit": 0, "cwd": str(root),
              "argv": ["clang++", "-filelist", str(filelist), "-Wl,-map," + str(original_map),
                       "-Wl,-force_load," + str(renderer), old_ram_arg, "-o", str(root / "original")]}
    (r35 / "commands.json").write_text(json.dumps([record]))
    display = root / "display.a"
    display.write_bytes(b"fixture")
    baseline = Counter(row[0] for row in symbols) + Counter({name: 1 for name in build.EARLY_COUNTERS})

    link_commands = []

    def fake_link(command, **kwargs):
        link_commands.append(command)
        Path(command[command.index("-o") + 1]).write_bytes(b"changed".ljust(0x100, b"\0"))
        map_arg, = (arg for arg in command if arg.startswith("-Wl,-map,"))
        Path(map_arg.removeprefix("-Wl,-map,")).write_bytes(b"map")
        return SimpleNamespace(returncode=0)

    def fake_definitions(path):
        return Counter() if path == display else baseline.copy()

    def fake_candidate(r, o, rec, argv, env, **kwargs):
        assert old_ram_arg in argv and new_ram_arg not in argv
        return argv

    def replay(out, enabled, with_data=False):
        out.mkdir()
        return build.replay_r35(r35, root / "toolchain/usr/bin", root, out, display, out / "native.macho",
                                cpu_only=True, candidate=True, keep_link_debug=True,
                                bringup_diag=True, inputs_rebuilt=enabled,
                                data_gpt=root / "gpt" if with_data else None,
                                retained_persist=with_data)

    with (patch.object(build, "require_pin"), patch.object(build, "digest", return_value="fixture"),
          patch.object(build, "validate_rebuilt_tools"),
          patch.object(build, "rebuilt_control_inputs",
                       return_value=({"input.a": info,
                                      "libNativeRamBlock.a": {"path": new_ram_arg.split(",")[-1]}}, 961, 20)),
          patch.object(build, "definitions", side_effect=fake_definitions),
          patch.object(build, "nm_rows", return_value=symbols),
          patch.object(build, "candidate_link", side_effect=fake_candidate),
          patch.object(build, "diag_archive", return_value=root / "diag.a"),
          patch.object(build, "without_uuid", side_effect=lambda data: data),
          patch.object(build.subprocess, "run", side_effect=fake_link),
          patch.dict(sys.modules, {"native_prelink": SimpleNamespace(macho=lambda data: reference)})):
        rejected(lambda: replay(root / "default", False))
        assert old_ram_arg in link_commands[-1] and new_ram_arg not in link_commands[-1]
        replay(root / "enabled", True)
        assert new_ram_arg in link_commands[-2] and old_ram_arg not in link_commands[-2]
        assert old_ram_arg in link_commands[-1] and new_ram_arg not in link_commands[-1]
        replay_report = json.loads((root / "enabled/build-report.json").read_text())
        assert replay_report["inputs"]["input.a"] == info
        assert replay_report["inputs"]["libNativeRamBlock.a"]["path"] == new_ram_arg.split(",")[-1]
        assert replay_report["control_structure"]["critical_symbols"] == list(build.REBUILT_REQUIRED_SYMBOLS)
        def missing_definition(path):
            result = symbols
            if path.name == "HOST-ONLY-r35-control.unstripped":
                result = [row for row in result if row[0] != build.REBUILT_REQUIRED_SYMBOLS[0]]
            return result
        with patch.object(build, "nm_rows", side_effect=missing_definition):
            try:
                replay(root / "missing-symbol", True)
            except SystemExit as error:
                assert build.REBUILT_REQUIRED_SYMBOLS[0] in str(error)
            else:
                raise AssertionError("replay accepted a missing critical symbol")
        failed_report = json.loads((root / "missing-symbol/build-report.json").read_text())
        assert failed_report["control_structure"] is None
        with (patch.object(build, "without_uuid", return_value=b"equal"),
              patch.object(build, "data_candidate_link", side_effect=lambda o, a, e, g, **kw: a),
              patch.object(build, "audit_link_input_symbols",
                           return_value={"input_count": 4, "definitions": {}}) as input_audit):
            replay(root / "data-default", False, with_data=True)
            replay(root / "data-rebuilt", True, with_data=True)
            assert input_audit.call_count == 2
            assert all(call.args[2] == required for call in input_audit.call_args_list)
            assert input_audit.call_args_list[0].args[0] == input_audit.call_args_list[1].args[0]
            for call, directory in zip(input_audit.call_args_list, ("data-default", "data-rebuilt")):
                assert call.args[3] == root / directory / "nuwa-retained-persist/libObserveNativeUfs.a"

    invalid_out = ROOT / "out/nuwa-rebuilt-inputs-invalid-must-not-exist"
    result = subprocess.run([sys.executable, "-B", str(ROOT / "scripts/build-nuwa-display-native.py"),
                             "--base", str(root), "--cpo", str(root), "--linker-dir", str(root),
                             "--r35-dir", str(ROOT / "out/nuwa-cfx-r35-copy-20261128"),
                             "--cpu-only", "--no-software-vsync", "--candidate", "--inputs-rebuilt",
                             "--out", str(invalid_out)], capture_output=True, text=True)
    assert result.returncode == 2 and "--inputs-rebuilt requires" in result.stderr
    assert not invalid_out.exists()
    stdout = io.StringIO()
    argv = ["build-nuwa-display-native.py", "--base", str(root), "--cpo", str(root),
            "--linker-dir", str(root), "--r35-dir", str(ROOT / "out/nuwa-cfx-r35-copy-20261128"),
            "--r35l-dir", str(ROOT / "out/nuwa-cfx-r35l-copy-20261128"),
            "--cpu-only", "--no-software-vsync", "--candidate", "--crashcap", "--pixsig",
            "--data-persist-diag", "--data-candidate-gpt", str(root / "gpt"),
            "--post-event", "--data-v1-retained", "--inputs-rebuilt", "--out", str(invalid_out)]
    with (patch.object(sys, "argv", argv),
          patch.object(Path, "mkdir", side_effect=RuntimeError("stop before build")),
          redirect_stdout(stdout)):
        try:
            build.main()
        except RuntimeError as error:
            assert str(error) == "stop before build"
        else:
            raise AssertionError("expected the pre-build stop")
    assert stdout.getvalue().startswith(build.REBUILT_WARNING)
    assert not invalid_out.exists()

print("rebuilt-input gates: opt-in, missing input, locked input, structure and reports self-checked")
