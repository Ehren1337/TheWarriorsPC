#!/usr/bin/env python3
"""temp-recomp: a standalone CLI for included-source checks, Xbox analysis and SDK builds."""
import argparse
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import subprocess
import sys
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "src"))
from adapters.registry import detect

ROOT = Path(__file__).resolve().parents[1]
SUPPORT = ROOT / "vendor/xboxrecomp-support"


def environment():
    # Windows names are case-insensitive; duplicate PATH/Path entries break MSBuild.
    env = {("Path" if k.upper() == "PATH" else k): v for k, v in os.environ.items()}
    env["MSBUILDDISABLENODEREUSE"] = "1"
    return env


def run(command, cwd=ROOT):
    subprocess.run(list(map(str, command)), cwd=cwd, env=environment(), check=True)


def setup(check=False):
    """Check included source without downloading, patching or rejecting local edits."""
    manifest = json.loads((ROOT / "config/dependencies.json").read_text(encoding="utf-8"))
    if manifest.get("version") != 2 or manifest.get("storage") != "in-tree":
        raise ValueError("Expected the in-tree source manifest")
    for name, source in manifest["dependencies"].items():
        path = (ROOT / source["path"]).resolve()
        if not path.is_relative_to(ROOT):
            raise ValueError(f"Source path outside project: {path}")
        for relative in source["required_files"]:
            required = (path / relative).resolve()
            if not required.is_relative_to(path) or not required.is_file():
                raise ValueError(f"Missing included source: {required}; restore it from this repository")
        print(f"{name}: included source ready ({source['path']})", flush=True)


def require_xbe(path):
    path = path.resolve()
    adapter = detect(path, SUPPORT)
    if adapter.platform != "xbox" or not adapter.capabilities.recompile:
        raise ValueError("A recompiler/runtime adapter for this input is not implemented yet")
    return path


def digest(path):
    sha = hashlib.sha256()
    with path.open("rb") as source:
        for chunk in iter(lambda: source.read(1024 * 1024), b""):
            sha.update(chunk)
    return sha.hexdigest()


def inspect(path):
    path = path.resolve()
    metadata = detect(path, SUPPORT).inspect(path)
    metadata["sha256"] = digest(path)
    print(json.dumps(metadata, indent=2))


def pipeline(args):
    raise ValueError("The legacy C pipeline was retired. Use xbox-scan followed by xbox-recompile; existing profiles and outputs are preserved.")


def build(args):
    run(["cmake", "-S", ROOT, "-B", ROOT / "build", "-DNATIVE_RECOMP_TRACY=" + ("ON" if args.tracy else "OFF"),
         "-DPLUME_D3D11_BUILD_TESTS=" + ("ON" if args.tests else "OFF")])
    command = ["cmake", "--build", ROOT / "build", "--config", "Release", "--parallel", "1"]
    if os.name == "nt":
        command += ["--", "/nodeReuse:false"]
    run(command)
    if args.tests:
        run(["ctest", "--test-dir", ROOT / "build", "-C", "Release", "--output-on-failure", "--no-tests=error"])


def tracy(args):
    viewer = ROOT / "build/tracy-viewer/Release/tracy-profiler.exe"
    if os.name != "nt": raise ValueError("This viewer launcher currently supports Windows")
    if args.build:
        run(["cmake", "-S", ROOT / "vendor/tracy/profiler", "-B", ROOT / "build/tracy-viewer", "-A", "x64",
             "-DCMAKE_BUILD_TYPE=Release", "-DNO_LTO=ON", "-DPython3_EXECUTABLE=" + sys.executable])
        run(["cmake", "--build", ROOT / "build/tracy-viewer", "--config", "Release", "--target", "tracy-profiler",
             "--parallel", "2", "--", "/nodeReuse:false"])
    if not viewer.is_file(): raise ValueError("Tracy viewer missing. Run py -3 scripts/temp_recomp.py tracy --build")
    if args.check:
        run([viewer, "--help"])
    else:
        subprocess.Popen([str(viewer), "-a", "127.0.0.1", "-p", "8086"], cwd=viewer.parent, env=environment())
        print("Tracy viewer opened for 127.0.0.1:8086. Start a profiling-enabled game; only one viewer connects per client.")


def main(argv=None):
    parser = argparse.ArgumentParser(prog="temp-recomp", description=__doc__)
    sub = parser.add_subparsers(dest="command", required=True)
    p = sub.add_parser("setup", help="Check included source; no downloads or patch application")
    p.add_argument("--check", action="store_true")
    sub.add_parser("doctor", help="Verify source pins and Python/compiler prerequisites")
    p = sub.add_parser("inspect", help="Identify XBE, PE or ELF; inspection does not imply recompilation support")
    p.add_argument("xbe", type=Path)
    p = sub.add_parser("profile", help="Create a profile tied to the exact executable")
    p.add_argument("xbe", type=Path); p.add_argument("--name", required=True); p.add_argument("--output", required=True, type=Path)
    for command in ("analyze", "recompile"):
        p = sub.add_parser(command, help="Retired legacy C pipeline; use xbox-scan and xbox-recompile")
        p.add_argument("xbe", type=Path); p.add_argument("--profile", type=Path, required=True); p.add_argument("--output", type=Path, required=True)
    p = sub.add_parser("build-xbox-tools", help="Build included automatic Xbox scanner/recompiler offline")
    p.add_argument("--check", action="store_true", help="Run real scanner/generator and native override checks")
    p = sub.add_parser("xbox-scan", help="Automatically identify XDK functions; no manual game profile required")
    p.add_argument("xbe", type=Path); p.add_argument("--name", default="game"); p.add_argument("--output", required=True, type=Path)
    p = sub.add_parser("xbox-recompile", help="Generate C++ using an exact-input scan receipt and separate native overrides")
    p.add_argument("xbe", type=Path); p.add_argument("--config", required=True, type=Path); p.add_argument("--output", required=True, type=Path)
    indexed_mode = p.add_mutually_exclusive_group()
    indexed_mode.add_argument("--observe-indexed-source", action="store_true",
                              help="Emit opt-in source-call observation for automatically recognized indexed producers")
    indexed_mode.add_argument("--native-indexed-packer", action="store_true",
                              help="Emit the recognized packer that writes directly to guest memory")
    p = sub.add_parser("xbox-bind-producers", help="Connect strictly recognized shared native producer symbols; runtime remains opt-in")
    p.add_argument("xbe", type=Path); p.add_argument("--config", required=True, type=Path); p.add_argument("--output", required=True, type=Path)
    p = sub.add_parser("xbox-analyze-indexed", help="Identify structurally recognized indexed producers and SDK boundaries")
    p.add_argument("xbe", type=Path); p.add_argument("--config", required=True, type=Path); p.add_argument("--output", required=True, type=Path)
    p = sub.add_parser("extract", help="Extract an Xbox disc image using the read-only XDVDFS reader")
    p.add_argument("image", type=Path); p.add_argument("--output", type=Path, required=True)
    p = sub.add_parser("recover", help="Automatically recover and validate bounded x86 leaf candidates; no game hooks/profile required")
    p.add_argument("xbe", type=Path); p.add_argument("--output", type=Path, required=True)
    p.add_argument("--max-functions", type=int, default=16); p.add_argument("--cases", type=int, default=256)
    p = sub.add_parser("build", help="Build shared runtime/graphics libraries; this does not produce a game executable")
    p.add_argument("--tracy", action="store_true"); p.add_argument("--tests", action="store_true")
    p = sub.add_parser("tracy", help="Open the matching local Tracy viewer; --build compiles it from included source")
    p.add_argument("--build", action="store_true"); p.add_argument("--check", action="store_true")
    args = parser.parse_args(argv)
    try:
        if args.command == "setup": setup(args.check)
        elif args.command == "doctor":
            setup(True)
            print(f"Python {sys.version.split()[0]}; capstone: {'installed' if importlib.util.find_spec('capstone') else 'missing (pip install -r config/requirements.txt)'}")
            run(["cmake", "--version"])
        elif args.command == "inspect": inspect(args.xbe)
        elif args.command == "profile":
            xbe = require_xbe(args.xbe)
            profile = {"version": 1, "platform": "xbox", "name": args.name, "xbe_sha256": digest(xbe), "code_sections": [], "seed_functions": None}
            args.output.parent.mkdir(parents=True, exist_ok=True)
            with args.output.open("x", encoding="utf-8") as output: output.write(json.dumps(profile, indent=2) + "\n")
            print(args.output)
        elif args.command in ("analyze", "recompile"): pipeline(args)
        elif args.command in ("build-xbox-tools", "xbox-scan", "xbox-recompile", "xbox-bind-producers", "xbox-analyze-indexed"):
            import xbox_pipeline
            if args.command == "build-xbox-tools": xbox_pipeline.build(ROOT, environment(), args.check)
            else:
                args.xbe = require_xbe(args.xbe)
                if args.command == "xbox-scan": xbox_pipeline.scan(ROOT, args, environment())
                elif args.command == "xbox-bind-producers": xbox_pipeline.bind_producers(ROOT, args, environment())
                elif args.command == "xbox-analyze-indexed": xbox_pipeline.analyze_indexed(ROOT, args, environment())
                else: xbox_pipeline.recompile(ROOT, args, environment())
        elif args.command == "extract": run([sys.executable, "-m", "tools.xiso", "unpack", args.image.resolve(), "-o", args.output.resolve()], cwd=SUPPORT)
        elif args.command == "recover":
            if not 1 <= args.max_functions <= 128 or not 32 <= args.cases <= 4096:
                raise ValueError("Recovery bounds: max-functions 1..128; cases 32..4096")
            if any(importlib.util.find_spec(name) is None for name in ("unicorn", "z3")):
                raise ValueError("Recovery needs development dependencies: pip install -r config/requirements.txt")
            from recovery.recover import recover
            report = recover(require_xbe(args.xbe), SUPPORT, args.output, environment(), args.max_functions, args.cases)
            print(f"Recovery: {report['status']}; {len(report['functions'])} validated candidates. Report: {args.output / 'report.json'}")
            if report['status'] != 'validated_candidates': return 1
        elif args.command == "build": build(args)
        elif args.command == "tracy": tracy(args)
    except (ValueError, OSError, subprocess.CalledProcessError, subprocess.TimeoutExpired) as error:
        print(f"temp-recomp: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
