"""Build an existing retail game project with this source tree or packaged kit."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
from types import SimpleNamespace

ROOT = Path(__file__).resolve().parents[1]


def digest(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def validate_project(project, image=None, check=False):
    project = Path(project).resolve()
    config = project / "config/retail/game.toml"
    receipt = config.with_name("input.json")
    for path in (config, receipt, project / "native/CMakeLists.txt"):
        if not path.is_file():
            raise ValueError(f"Select an existing game project; required file missing: {path}")
    identity = json.loads(receipt.read_text(encoding="utf-8-sig"))
    expected = identity.get("xbe_sha256", "")
    if identity.get("schema") != 1 or identity.get("platform") != "xbox" or len(expected) != 64:
        raise ValueError("The project needs a valid retail input.json scan receipt.")
    xbe = project / "assets/retail/default.xbe"
    if not xbe.resolve().is_relative_to(project):
        raise ValueError("The retail XBE path must stay inside the selected project.")
    if xbe.exists():
        if digest(xbe) != expected:
            raise ValueError(f"Wrong game version: {xbe}. Existing files were preserved.")
    else:
        if image is None:
            raise ValueError("Game input missing. Supply your own ISO with -Image, or put its matching default.xbe in assets/retail/.")
        sys.path.insert(0, str(ROOT / "vendor/xboxrecomp-support"))
        from tools.xiso.xdvdfs import Xiso, XisoError
        try:
            with Xiso(str(image)) as disc:
                entry = disc.find("default.xbe")
                if entry is None or entry.is_dir or entry.size > 64 * 1024 * 1024:
                    raise ValueError("The selected disc has no supported root default.xbe.")
                content = disc.read(entry)
        except XisoError as error:
            raise ValueError(f"Cannot read the selected Xbox ISO: {error}") from error
        if hashlib.sha256(content).hexdigest() != expected:
            raise ValueError("Wrong disc version for this project. No files were extracted.")
        if not check:
            xbe.parent.mkdir(parents=True, exist_ok=True)
            with xbe.open("xb") as target:
                target.write(content)
            print(f"Extracted only the matching default.xbe to {xbe}; original ISO unchanged.", flush=True)
    return project, xbe, config


def cmake_options(project):
    path = project / "config/retail/build-settings.json"
    if not path.exists():
        return []
    import re
    options = json.loads(path.read_text(encoding="utf-8-sig"))["cmake_cache"]
    for option in options:
        if not isinstance(option, str) or not re.fullmatch(r"[A-Za-z0-9_]+:(?:BOOL|STRING)=[A-Za-z0-9_ .:/+\\=-]*", option):
            raise ValueError("Invalid saved CMake option.")
        if option.startswith(("TEMP_RECOMP_DIR:", "CMAKE_HOME_DIRECTORY:")):
            raise ValueError("Saved options cannot select a different source tree.")
    return ["-D" + value for value in options]


def live(command, cwd):
    print("\n> " + subprocess.list2cmdline([str(x) for x in command]), flush=True)
    subprocess.run([str(x) for x in command], cwd=cwd, check=True)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("project", type=Path)
    parser.add_argument("--image", type=Path)
    parser.add_argument("--check", action="store_true", help="Validate the project/input without writing or compiling")
    args = parser.parse_args(argv)
    try:
        project, xbe, config = validate_project(args.project, args.image, args.check)
        options = cmake_options(project)
        print(f"Game project: {project}\nBuild kit: {ROOT}\nMatching retail input verified.", flush=True)
        if args.check:
            return 0
        work = project / "build/retail"
        release = work / "Release"
        marker = release / "native-runtime.json"
        info = json.loads(marker.read_text(encoding="utf-8")) if marker.is_file() else None
        if info is not None:
            info.update(state="building", native_surface_lock_validated=False)
            marker.write_text(json.dumps(info, indent=2) + "\n", encoding="utf-8")
        try:
            # Reuse the exact-input pipeline; no rescans, manual bindings or generated edits.
            import xbox_pipeline
            xbox_pipeline.recompile(ROOT, SimpleNamespace(xbe=xbe, config=config, output=work / "generated"), os.environ.copy())
            live(["cmake", "-S", project / "native", "-B", work, "-G", "Ninja",
                  "-DCMAKE_BUILD_TYPE=Release", "-DCMAKE_C_COMPILER=clang", "-DCMAKE_CXX_COMPILER=clang++",
                  "-DTEMP_RECOMP_DIR=" + str(ROOT), *options], project)
            live(["cmake", "--build", work, "--verbose", "--parallel", "2"], project)
        except BaseException:
            if info is not None:
                info["state"] = "build_failed"
                marker.write_text(json.dumps(info, indent=2) + "\n", encoding="utf-8")
            raise
        if info is not None:
            info["state"] = "built_not_playtested"
            executables = list(release.glob("*.exe"))
            info.pop("exe_sha256", None)
            if len(executables) == 1:
                info["exe_sha256"] = digest(executables[0])
            marker.write_text(json.dumps(info, indent=2) + "\n", encoding="utf-8")
        print(f"\nBuild finished: {release}\nOriginal game files and saves preserved. A successful build is not gameplay validation.", flush=True)
        return 0
    except (ValueError, KeyError, OSError, subprocess.CalledProcessError) as error:
        print(f"\nBUILD ERROR: {error}", file=sys.stderr, flush=True)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
