#!/usr/bin/env python3
"""Build and fully verify multi-lamp MT7697N OTA release packages.

Builds pure application-only SDK-layout OTA images (never --config-override),
runs the full host test suite plus ARM runtime, OTA package, and Unicorn ELF
verification suites, and emits SHA256SUMS + per-lamp Build.json under releases/<tag>/.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import os
import shutil
import stat
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
REPO = HERE.parents[1]
UNICORN_DIR = HERE / "tests" / "unicorn"

LAMP_SPECS = {
    "ylxd01yl": {
        "dir": "Flur-Ceiling1",
        "prefix": "Flur-Ceiling1-ylxd01yl",
        "expected_hw": "YLXD01YL / MT7697N",
    },
    "ceiling4": {
        "dir": "Wohnzimmer-Ceiling4",
        "prefix": "Wohnzimmer-Ceiling4-ceiling4",
        "expected_hw": "YLXD01YL, Ceiling 4 calibration / MT7697N",
    },
    "ceiling3": {
        "dir": "Ceiling3",
        "prefix": "Ceiling3-ceiling3",
        "expected_hw": "YLXD01YL, Ceiling 3 calibration / MT7697N",
    },
}


def run_logged(cmd: list[str], cwd: Path, log_file: Path) -> None:
    print(f"$ {' '.join(cmd)}", flush=True)
    proc = subprocess.run(
        cmd,
        cwd=str(cwd),
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        text=True,
    )
    with log_file.open("a", encoding="utf-8") as fh:
        fh.write(f"$ {' '.join(cmd)}\n")
        fh.write(proc.stdout)
        if proc.stdout and not proc.stdout.endswith("\n"):
            fh.write("\n")
    if proc.returncode != 0:
        sys.stdout.write(proc.stdout[-4000:])
        raise SystemExit(f"Command failed ({proc.returncode}): {' '.join(cmd)}\nLog: {log_file}")
    for line in proc.stdout.splitlines():
        if any(tok in line for tok in ("OK", "PASS", "passed", "verified", "TCMRAM:", "V13 PBKDF2", "bytes; SHA-256")):
            print("  " + line, flush=True)


def make_host_cxx_wrapper(tmpdir: Path) -> list[str]:
    """Return --cxx argument for tests/run.py, handling macOS xcrun SDK cleanly."""
    if sys.platform != "darwin":
        return []
    sdk = subprocess.check_output(["xcrun", "--show-sdk-path"], text=True).strip()
    wrapper = tmpdir / "host-cxx.sh"
    wrapper.write_text(
        f'#!/bin/sh\nexec clang++ -isysroot "{sdk}" "$@" '
        '-Wno-unknown-pragmas -Wno-format-security -Wno-unused-const-variable '
        '-Wno-unused-parameter -ffp-contract=off\n',
        encoding="utf-8",
    )
    wrapper.chmod(wrapper.stat().st_mode | stat.S_IXUSR)
    return ["--cxx", str(wrapper)]


def sha256_file(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def git_head_info() -> dict[str, str]:
    def git(*args: str) -> str:
        return subprocess.check_output(["git", "-C", str(REPO), *args], text=True).strip()

    return {
        "commit": git("rev-parse", "HEAD"),
        "short_commit": git("rev-parse", "--short", "HEAD"),
        "branch": git("rev-parse", "--abbrev-ref", "HEAD"),
        "dirty": str(bool(git("status", "--porcelain"))),
    }


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--tag", required=True, help="Release tag/name (e.g. v20)")
    parser.add_argument(
        "--lamps",
        nargs="+",
        choices=list(LAMP_SPECS.keys()),
        default=["ylxd01yl", "ceiling4"],
        help="Lamp models to build (default: ylxd01yl ceiling4)",
    )
    parser.add_argument("--all", action="store_true", help="Build all supported models (ylxd01yl, ceiling4, ceiling3)")
    parser.add_argument("--skip-host-tests", action="store_true", help="Skip host unit tests")
    parser.add_argument("--out", type=Path, help="Output directory (default: <repo>/releases/<tag>)")
    args = parser.parse_args()

    lamps = list(LAMP_SPECS.keys()) if args.all else list(dict.fromkeys(args.lamps))
    out_dir = (args.out or (REPO / "releases" / args.tag)).resolve()
    if out_dir.exists():
        shutil.rmtree(out_dir)
    tests_dir = out_dir / "Tests"
    tests_dir.mkdir(parents=True, exist_ok=True)

    py = sys.executable
    git_info = git_head_info()
    print(f"Building release {args.tag} from {git_info['branch']} @ {git_info['short_commit']} for: {', '.join(lamps)}")

    if not args.skip_host_tests:
        host_log = tests_dir / "Host.log"
        with tempfile.TemporaryDirectory() as td:
            cxx_args = make_host_cxx_wrapper(Path(td))
            run_logged([py, str(HERE / "tests/run.py"), *cxx_args], REPO, host_log)
        print("Host tests: PASSED\n", flush=True)

    sys.path.insert(0, str(HERE))
    import package_ota  # noqa: E402

    build_dir = HERE / "build/tasmota-gcc13-sdk-runtime"
    elf = build_dir / "tasmota.elf"
    bin_path = build_dir / "tasmota.bin"

    for lamp in lamps:
        spec = LAMP_SPECS[lamp]
        lamp_dir = out_dir / spec["dir"]
        lamp_dir.mkdir(parents=True, exist_ok=True)
        ota_name = f"{spec['prefix']}-{args.tag}-SDK-OTA.bin"
        ota_path = lamp_dir / ota_name
        arm_log = tests_dir / f"{lamp}-ARM.log"

        print(f"=== [{lamp}] {spec['expected_hw']} ===", flush=True)
        run_logged(
            [py, str(HERE / "build.py"), "--application", "--compiler", "gcc13-sdk-runtime", "--lamp", lamp],
            REPO,
            arm_log,
        )
        run_logged([py, str(HERE / "package_ota.py"), str(bin_path), str(ota_path)], REPO, arm_log)

        unpacked = package_ota.validate_package(ota_path.read_bytes())
        assert unpacked == bin_path.read_bytes(), f"Unpacked OTA differs from {bin_path}"
        with arm_log.open("a", encoding="utf-8") as fh:
            fh.write(f"OTA validate_package OK: {len(unpacked)} bytes, sha256={hashlib.sha256(unpacked).hexdigest()}\n")

        run_logged([py, str(HERE / "tests/package_elf_test.py")], REPO, arm_log)
        run_logged([py, str(HERE / "tests/arm_runtime_test.py")], REPO, arm_log)

        # Full Unicorn verification suite
        for script in ("verify_wifi.py", "verify_station.py", "verify_time.py",
                       "verify_scan.py", "verify_timer.py", "verify_retry.py",
                       "verify_join.py", "verify_assoc.py"):
            run_logged([py, str(UNICORN_DIR / script), str(elf)], REPO, arm_log)
        run_logged(
            [py, str(UNICORN_DIR / "verify_pbkdf2.py"), str(elf), str(ota_path),
             "--expected-hw", spec["expected_hw"]],
            REPO,
            arm_log,
        )

        build_meta = {
            "release_tag": args.tag,
            "git": git_info,
            "compiler": "gcc13-sdk-runtime",
            "lamp": lamp,
            "expected_hardware": spec["expected_hw"],
            "config_override": False,
            "app_bytes": bin_path.stat().st_size,
            "app_sha256": sha256_file(bin_path),
            "ota_file": ota_name,
            "ota_bytes": ota_path.stat().st_size,
            "ota_sha256": sha256_file(ota_path),
            "build_result": json.loads((build_dir / "result.json").read_text(encoding="utf-8")),
        }
        (lamp_dir / "Build.json").write_text(json.dumps(build_meta, indent=2) + "\n", encoding="utf-8")
        print(f"=== [{lamp}] DONE: {ota_name} ({ota_path.stat().st_size} B, sha256={build_meta['ota_sha256'][:16]}...) ===\n", flush=True)

    # Generate & self-verify SHA256SUMS
    entries = []
    for path in sorted(p for p in out_dir.rglob("*") if p.is_file() and p.name != "SHA256SUMS"):
        rel = path.relative_to(out_dir).as_posix()
        entries.append((sha256_file(path), rel))
    sums_path = out_dir / "SHA256SUMS"
    sums_path.write_text("".join(f"{digest}  {rel}\n" for digest, rel in entries), encoding="utf-8")

    # Verify every line back
    for line in sums_path.read_text(encoding="utf-8").splitlines():
        expected, rel = line.split("  ", 1)
        assert sha256_file(out_dir / rel) == expected, f"Checksum mismatch: {rel}"

    print(f"Release ready at: {out_dir}")
    print(f"Verified {len(entries)} files in {sums_path}")


if __name__ == "__main__":
    main()
