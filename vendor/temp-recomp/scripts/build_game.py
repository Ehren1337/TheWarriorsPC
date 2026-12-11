"""Build an existing retail game project with this source tree or packaged kit."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
from types import SimpleNamespace

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "src"))
from storage.xbox_formats.disc_input import read_default_xbe
from storage.xbox_formats.xiso.xdvdfs import Xiso, XisoError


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
            image = find_disc(project, None, expected)  # the user's image in ISO/
        if image is None:
            raise ValueError("Game input missing. Supply your own ISO with -Image, or put its matching default.xbe in assets/retail/.")
        content = read_default_xbe(image)
        if hashlib.sha256(content).hexdigest() != expected:
            raise ValueError("Wrong disc version for this project. No files were extracted.")
        if not check:
            xbe.parent.mkdir(parents=True, exist_ok=True)
            with xbe.open("xb") as target:
                target.write(content)
            print(f"Extracted only the matching default.xbe to {xbe}; original ISO unchanged.", flush=True)
    return project, xbe, config


MAX_XBE = 64 * 1024 * 1024
# The Xbox Live client starts these from the disc root to update the console or the title. There is no service to do it.
LIVE_UPDATERS = {"dashupdate.xbe", "update.xbe"}
# Disc paths become C strings and executable names; real discs use plain names.
DISC_PATH = re.compile(r"[A-Za-z0-9_ .$-]+(\\[A-Za-z0-9_ .$-]+)*")
MAX_DISC_PATH = 200


def find_disc(project, image, expected):
    """The user's disc image: the one given, else the first in ISO/ or the project folder whose default.xbe
    matches this project. None when there is none; the game itself builds from assets/retail."""
    if image is not None:
        return image
    for folder in (project / "ISO", project):
        for candidate in sorted(p for p in folder.glob("*") if p.suffix.lower() in (".iso", ".xiso") and p.is_file()):
            try:
                if hashlib.sha256(read_default_xbe(candidate)).hexdigest() == expected:
                    return candidate
            except (ValueError, OSError):
                continue
    return None


def copy_disc_programs(disc, retail):
    """Copy the disc's other programs (.xbe, a demo launcher for one) to assets/retail at their disc paths.
    Only .xbe files are read, the image is never changed and an unchanged copy is not rewritten.
    Dashboard and Xbox Live updates ($SystemUpdate, LIVE_UPDATERS) are not part of the game."""
    try:
        with Xiso(disc) as image:
            for folder, entry in image.walk():
                parts = [*(p for p in folder.split("/") if p), entry.name]
                if (not entry.name.lower().endswith(".xbe") or parts == ["default.xbe"] or
                        parts[0].lower() == "$systemupdate" or
                        (len(parts) == 1 and entry.name.lower() in LIVE_UPDATERS) or not 0 < entry.size <= MAX_XBE):
                    continue
                if any(p in (".", "..") for p in parts):
                    continue
                target = retail.joinpath(*parts)
                content = image.read(entry)
                if len(content) != entry.size:
                    raise ValueError(f"the disc ended before {'/'.join(parts)} was read")
                if target.is_file() and digest(target) == hashlib.sha256(content).hexdigest():
                    continue
                target.parent.mkdir(parents=True, exist_ok=True)
                temporary = target.with_name(target.name + ".tmp")
                temporary.write_bytes(content)
                os.replace(temporary, target)
                print(f"Copied {'/'.join(parts)} from the disc.", flush=True)
    except XisoError as error:
        raise ValueError(f"Cannot read the disc image: {error}") from error


def remove_build_folder(path, owner):
    """Delete a folder this build made, after checking it is a real folder inside owner."""
    path = Path(os.path.abspath(path))
    owner = Path(os.path.abspath(owner))
    if not path.exists():
        return
    junction = getattr(path, "is_junction", lambda: False)()
    if path == owner or owner not in path.parents or path.is_symlink() or junction or not path.is_dir():
        raise ValueError(f"Refusing to delete {path}")
    shutil.rmtree(path)


def disc_programs(retail):
    """The other programs copied from the disc, as (name, disc path, file). The name, unique and made of
    a-z, 0-9 and _, ends the program's executable name; a disc path the build cannot use is reported."""
    programs, names = [], set()
    for xbe in sorted(p for p in retail.rglob("*") if p.suffix.lower() == ".xbe" and p.is_file()):
        relative = xbe.relative_to(retail)
        if relative.parts == ("default.xbe",):
            continue
        disc_path = "\\".join(relative.parts)
        if not DISC_PATH.fullmatch(disc_path) or len(disc_path) > MAX_DISC_PATH:
            print(f"Warning: {disc_path} has a name the build cannot use; it is left out.", flush=True)
            continue
        name = re.sub(r"[^a-z0-9]+", "_", xbe.stem.lower()).strip("_") or "image"
        base, number = name, 2
        while name in names:
            name, number = f"{base}_{number}", number + 1
        names.add(name)
        programs.append((name, disc_path, xbe))
    return programs


def prepare_disc_images(project, work, env):
    """Scan and translate every other program copied from the disc; returns the CMake image list.
    A program that cannot be translated is reported and left out, the game itself still builds."""
    import xbox_pipeline
    images = []
    folder = work / "images"
    # A program is scanned again when it, the scanner or the reviewed SDK tables change.
    tables = hashlib.sha256()
    xdk = xbox_pipeline.dependency_source(ROOT) / "xdk"
    for table in sorted(p for p in xdk.rglob("*") if p.is_file()):
        tables.update(table.relative_to(xdk).as_posix().encode() + b"\0" + bytes.fromhex(digest(table)))
    for name, disc_path, xbe in disc_programs(project / "assets/retail"):
        config = folder / name / "config"
        generated = folder / name / "generated"
        try:
            inputs = {"xbe_sha256": digest(xbe), "tool_sha256": digest(xbox_pipeline.tool(ROOT, "xbe_symbols", env)),
                      "xdk_sha256": tables.hexdigest()}
            stamp = folder / name / "scan-inputs.json"
            scanned = json.loads(stamp.read_text(encoding="utf-8")) if stamp.is_file() else {}
            if scanned != inputs or not (config / "game.toml").is_file():
                remove_build_folder(config, folder)
                stamp.unlink(missing_ok=True)
                xbox_pipeline.scan(ROOT, SimpleNamespace(xbe=xbe, output=config, name="disc_" + name), env)
                stamp.write_text(json.dumps(inputs, indent=2) + "\n", encoding="utf-8")
            arguments = SimpleNamespace(xbe=xbe, config=config / "game.toml", output=generated)
            try:
                xbox_pipeline.recompile(ROOT, arguments, env)
            except ValueError as error:
                if "not owned" not in str(error):
                    raise
                remove_build_folder(generated, folder)
                xbox_pipeline.recompile(ROOT, arguments, env)
        except (ValueError, OSError, subprocess.CalledProcessError) as error:
            print(f"Warning: {disc_path} cannot be translated ({error}); it is left out.", flush=True)
            continue
        images.append({"name": name, "disc_path": disc_path, "xbe": xbe.as_posix(),
                       "config": (config / "game.toml").as_posix(), "generated": generated.as_posix()})
    return images


def write_if_changed(path, text):
    if not path.is_file() or path.read_text(encoding="utf-8") != text:
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding="utf-8")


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


GIB = 1 << 30
# Measured 2026-12-01 on Project Gotham Racing: the largest compile (the D3D12 renderer) peaks at 1.26 GiB, most
# stay under 0.5 GiB. Each job gets 1.5 GiB of the memory free when the build starts and 2 GiB stay for the system.
JOB_MEMORY, KEPT_FREE, MIN_JOBS = 1.5 * GIB, 2 * GIB, 2


def free_memory():
    """Physical memory available now, in bytes; None where it cannot be read."""
    if os.name != "nt":
        return None
    import ctypes

    class MemoryStatus(ctypes.Structure):
        _fields_ = [("length", ctypes.c_uint32), ("load", ctypes.c_uint32), ("total_physical", ctypes.c_uint64),
                    ("available_physical", ctypes.c_uint64), ("total_page_file", ctypes.c_uint64),
                    ("available_page_file", ctypes.c_uint64), ("total_virtual", ctypes.c_uint64),
                    ("available_virtual", ctypes.c_uint64), ("available_extended", ctypes.c_uint64)]

    status = MemoryStatus(length=ctypes.sizeof(MemoryStatus))
    return status.available_physical if ctypes.windll.kernel32.GlobalMemoryStatusEx(ctypes.byref(status)) else None


def build_jobs(environ=os.environ, threads=None, memory=None):
    """Compiles run at once: TEMP_RECOMP_BUILD_JOBS when set, else as many as free memory and CPU threads allow
    (one thread left for the desktop), never fewer than the 2 every build used before, so a small PC builds as
    it did and only a PC with memory to spare runs more."""
    chosen = environ.get("TEMP_RECOMP_BUILD_JOBS", "").strip()
    if chosen:
        if not chosen.isdigit() or int(chosen) < 1:
            raise ValueError("TEMP_RECOMP_BUILD_JOBS must be a whole number of 1 or more")
        return int(chosen)
    threads = threads if threads is not None else (os.cpu_count() or MIN_JOBS)
    memory = memory if memory is not None else free_memory()
    by_memory = int((memory - KEPT_FREE) // JOB_MEMORY) if memory is not None else MIN_JOBS
    return max(MIN_JOBS, min(threads - 1, by_memory))


def forget_moved_cache(work):
    """CMake refuses a cache made in another folder, as after the game project was moved. Only that one file goes:
    the build folder also holds the player's saves and settings."""
    cache = work / "CMakeCache.txt"
    if not cache.is_file():
        return False
    for line in cache.read_text(encoding="utf-8", errors="replace").splitlines():
        if line.startswith("CMAKE_CACHEFILE_DIR:"):
            made_in = Path(line.split("=", 1)[1])
            if made_in.is_dir() and made_in.resolve() == work.resolve():
                return False
            print(f"This build folder was set up at {made_in}; setting it up again here (a full build).", flush=True)
            cache.unlink()
            return True
    return False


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
        identity = json.loads(config.with_name("input.json").read_text(encoding="utf-8-sig"))
        disc = find_disc(project, args.image, identity["xbe_sha256"])
        if disc is not None:
            try:
                copy_disc_programs(disc, project / "assets/retail")
            except (ValueError, OSError) as error:
                print(f"Warning: the disc's other programs were not copied ({error}).", flush=True)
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
            images = prepare_disc_images(project, work, os.environ.copy())
            manifest = work / "disc-images.json"
            write_if_changed(manifest, json.dumps({"schema": 1, "images": images}, indent=2) + "\n")
            if images:
                print("Other programs on the disc: " + ", ".join(i["disc_path"] for i in images), flush=True)
            forget_moved_cache(work)
            live(["cmake", "-S", project / "native", "-B", work, "-G", "Ninja",
                  "-DCMAKE_BUILD_TYPE=Release", "-DCMAKE_C_COMPILER=clang", "-DCMAKE_CXX_COMPILER=clang++",
                  "-DTEMP_RECOMP_DIR=" + str(ROOT), "-DTEMP_RECOMP_DISC_IMAGES=" + manifest.as_posix(), *options],
                 project)
            jobs = build_jobs()
            print(f"Compiling {jobs} files at a time (set TEMP_RECOMP_BUILD_JOBS to choose).", flush=True)
            live(["cmake", "--build", work, "--verbose", "--parallel", str(jobs)], project)
            if images:
                # The game is built; another program that fails to compile must not take it down.
                try:
                    live(["cmake", "--build", work, "--verbose", "--parallel", str(jobs),
                          "--target", "temp_recomp_disc_images"], project)
                except subprocess.CalledProcessError:
                    print("\nWarning: the disc's other programs did not build. The game itself is built; "
                          "starting one of them from its menu does nothing.", flush=True)
        except BaseException:
            if info is not None:
                info["state"] = "build_failed"
                marker.write_text(json.dumps(info, indent=2) + "\n", encoding="utf-8")
            raise
        if info is not None:
            info["state"] = "built_not_playtested"
            executables = [p for p in release.glob("*.exe")
                           if not any(p.stem.endswith("_" + i["name"]) for i in images)]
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
