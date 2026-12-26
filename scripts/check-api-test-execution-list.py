"""Compare inventory test references against Google Test executable listings."""
import argparse
import importlib.util
import os
import pathlib
import re
import subprocess

ROOT = pathlib.Path(__file__).resolve().parent.parent
spec = importlib.util.spec_from_file_location("references", ROOT / "scripts/check-api-test-references.py")
references = importlib.util.module_from_spec(spec)
spec.loader.exec_module(references)


def parse_listing(text):
    tests = set()
    suite = None
    for line in text.splitlines():
        line = line.split("#", 1)[0].rstrip()
        if not line:
            continue
        if not line[0].isspace() and line.endswith("."):
            suite = line[:-1].split("/")[-1]
        elif suite and line[0].isspace():
            tests.add((suite, line.strip().split("/")[0]))
    return tests


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("build", type=pathlib.Path)
    parser.add_argument("--run", action="store_true", help="Run the referenced tests after checking registration")
    args = parser.parse_args()
    # CMake supplies the current targets so stale executables cannot satisfy the gate.
    suffix = ".exe" if os.name == "nt" else ""
    if args.build.is_file():
        executables = [pathlib.Path(line) for line in args.build.read_text(encoding="utf-8-sig").splitlines() if line]
    else:
        executables = sorted(path for path in args.build.glob("hermit_test_*" + suffix)
                             if path.is_file() and path.suffix == suffix
                             and path.stem not in {"hermit_test_library", "hermit_test_discovery_probe"})
    if not executables:
        parser.error("No built test executables found")
    actual = set()
    listings = {}
    for executable in executables:
        result = subprocess.run([str(executable.resolve()), "--gtest_list_tests"],
                                capture_output=True, encoding="utf-8", errors="replace", check=True, timeout=30)
        listings[executable] = parse_listing(result.stdout)
        actual.update(listings[executable])
    inventory = (ROOT / "docs/BACKEND_WEB_API_COVERAGE.md").read_text(encoding="utf-8-sig")
    expected, _ = references.missing_references(inventory, actual)
    missing = sorted((identifier, suite, name) for identifier, suite, name in expected if (suite, name) not in actual)
    for identifier, suite, name in missing:
        print(identifier, suite + "." + name)
    print(f"{len(expected)} inventory references, {len(missing)} absent from executable listings")
    if missing or not args.run:
        return bool(missing)
    wanted = {(suite, name) for _, suite, name in expected}
    executed = set()
    for executable, tests in listings.items():
        selected = (wanted & tests) - executed
        if not selected:
            continue
        test_filter = ":".join(suite + "." + name for suite, name in sorted(selected))
        workspace = executable.resolve().parent / "inventory-test-work" / executable.stem
        temporary = workspace / "tmp"
        temporary.mkdir(parents=True, exist_ok=True)
        environment = dict(os.environ, TMP=str(temporary), TEMP=str(temporary), TMPDIR=str(temporary))
        result = subprocess.run([str(executable.resolve()), "--gtest_filter=" + test_filter],
                                cwd=workspace, env=environment, capture_output=True, encoding="utf-8",
                                errors="replace", timeout=300)
        passed = set(re.findall(r"\[       OK \] ([\w/]+)\.([\w/]+)", result.stdout))
        if result.returncode or not selected.issubset(passed):
            print(executable.name, "failed or skipped referenced tests; exit", result.returncode)
            return True
        executed.update(selected)
    print(f"{len(executed)} distinct referenced tests passed")
    return executed != wanted


if __name__ == "__main__":
    raise SystemExit(main())
