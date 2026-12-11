"""Offline automatic Xbox library scanning and C++ generation; no game hooks."""
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import sys
from tempfile import NamedTemporaryFile
from time import sleep

from xbox_tool_inputs import dependency_source


def digest(path):
    state = hashlib.sha256()
    with path.open("rb") as source:
        for block in iter(lambda: source.read(1024 * 1024), b""):
            state.update(block)
    return state.hexdigest()


def write_json(path, data):
    text = json.dumps(data, indent=2) + "\n"
    temporary = None
    try:
        with NamedTemporaryFile(mode="w", encoding="utf-8", dir=path.parent,
                                prefix=path.name + ".", suffix=".tmp", delete=False) as stream:
            temporary = Path(stream.name)
            stream.write(text)
        # A Windows reader can briefly hold the old receipt open while CMake
        # checks it. Keep the complete old copy visible until replacement.
        for delay in (0.01, 0.02, 0.04, 0.08, None):
            try:
                os.replace(temporary, path)
                break
            except PermissionError as error:
                if delay is None or getattr(error, "winerror", None) not in (5, 32):
                    raise
                sleep(delay)
    finally:
        if temporary is not None:
            temporary.unlink(missing_ok=True)


def tool(root, name, env=None):
    from xbox_tool_inputs import tool_current
    if not tool_current(root, name):
        if env is None:raise ValueError("Xbox tools are stale; run py -3 scripts/temp_recomp.py build-xbox-tools")
        build(root, env)
        if not tool_current(root, name):raise ValueError("Xbox tools still differ from their build receipt")
    path = root / "build/xbox-tools" / (name + (".exe" if os.name == "nt" else ""))
    if not path.is_file():
        raise ValueError("Xbox tools missing; run py -3 scripts/temp_recomp.py build-xbox-tools")
    return path


def forget_moved_cache(work):
    """CMake refuses a cache made in another folder, as after a game project or the SDK was moved. Only that one
    file goes: a game's build folder also holds the player's saves and settings, the tool folder its bundled tools."""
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


def build(root, env, check=False):
    from xbox_tool_inputs import source_inputs, source_fingerprint, record_build
    forget_moved_cache(root / "build/xbox-tools")
    inputs = source_inputs(root)
    fingerprint = source_fingerprint(inputs)
    env = dict(env, TEMP_XBOX_SOURCE_FINGERPRINT=fingerprint)
    if os.name == "nt":
        comspec = os.environ.get("COMSPEC", "cmd.exe")
        # Resolve the batch file from cwd so CMD never expands literal percent
        # signs in the SDK's absolute path. CMD needs its own nested quoting.
        command = f'"{comspec}"' + r' /d /s /c ""scripts\build_xbox_tools.bat"'
        env = dict(env, TEMP_XBOX_PYTHON=sys.executable)
        subprocess.run(command + '"', cwd=root, env=env, check=True)
    else:
        subprocess.run(["cmake", "-S", str(root / "tools/xbox"), "-B", str(root / "build/xbox-tools"),
                        "-G", "Ninja", "-DCMAKE_BUILD_TYPE=Release", "-DTEMP_XBOX_SCANNER_ONLY=OFF",
                        "-U", "TEMP_XBOX_ZYDIS_SOURCE", "-U", "TEMP_XBOX_TOML_INCLUDE", "-U", "ZYAN_ZYCORE_PATH",
                        "-DTEMP_XBOX_SOURCE_FINGERPRINT=" + fingerprint], cwd=root, env=env, check=True)
        subprocess.run(["cmake", "--build", str(root / "build/xbox-tools"), "--parallel", "2"],
                       cwd=root, env=env, check=True)
    record_build(root, inputs, ".exe" if os.name == "nt" else "")
    if check:
        if os.name == "nt":
            # Keep compiler/linker PATH and SDK variables supplied by vcvars64.
            # The already-current incremental build is cheap and the receipt is
            # available before the tests call scanner/generator entry points.
            subprocess.run(command + ' --check"', cwd=root, env=env, check=True)
        else:
            subprocess.run([sys.executable, "-B", str(root / "tests/test_xbox_pipeline.py")], cwd=root, env=env, check=True)


def run_logged(command, log, env):
    result = subprocess.run(list(map(str, command)), capture_output=True, env=env, timeout=120)
    data = result.stdout + result.stderr
    limit = 64 * 1024
    log.write_bytes(data if len(data) <= limit else data[:limit] + b"\n[log truncated at 64 KiB]\n")
    if result.returncode:
        raise ValueError(f"{Path(command[0]).name} failed ({result.returncode}); see {log}")
    return data.decode("utf-8", errors="replace")


# A native replacement's objects are released by its native partner. When an
# image's creator is recognized but its partner is not, the original partner
# releases a native object: TransWorld Surf passed a native vertex shader record
# to LocalFree on Change Level. Each name is a native replacement.
NATIVE_LIFETIME_PAIRS = (
    ("D3DDevice_CreateVertexShader", "D3DDevice_DeleteVertexShader"),
    ("D3DDevice_CreatePixelShader", "D3DDevice_DeletePixelShader"),
    ("Direct3D_CreateDevice", "D3DDevice_Release"),
    ("DirectSoundCreate", "IDirectSound_Release"),
    ("DirectSoundCreateBuffer", "IDirectSoundBuffer_Release"),
    ("IDirectSound_CreateSoundBuffer", "IDirectSoundBuffer_Release"),
    ("XInputOpen", "XInputClose"),
    ("XNetDnsLookup", "XNetDnsRelease"),
    ("socket", "closesocket"),
)


def unpaired_lifetimes(symbols):
    """Recognized native creators whose native release partner is not recognized."""
    return [{"creator": creator, "release": release} for creator, release in NATIVE_LIFETIME_PAIRS
            if symbols.get(creator) and not symbols.get(release)]


def warn_unpaired_lifetimes(pairs):
    for pair in pairs:
        print(f"warning: {pair['creator']} is replaced natively but {pair['release']} is not recognized. "
              "If the game calls it, the original releases a native object: sign it for this XDK "
              "or confirm the game does not link it.", flush=True)


def scan(root, args, env):
    import tomllib
    if not re.fullmatch(r"[A-Za-z_][A-Za-z_0-9]*", args.name):
        raise ValueError("Use a simple identifier for --name (letters, digits and underscore)")
    exe = tool(root, "xbe_symbols", env)
    xbe = args.xbe.resolve(strict=True)
    output = args.output.resolve()
    if output == xbe.parent or output in xbe.parents:
        raise ValueError("Use a separate output directory, not the executable's directory or its parents")
    output.mkdir(parents=True, exist_ok=True)
    config = output / "game.toml"
    census = output / "command-candidates.json"
    owned = [config, output / "input.json", output / "scan.json", output / "scan.log", census]
    if any(p.exists() for p in owned):
        raise ValueError("Scan output already exists; preserving configuration and evidence. Choose an empty output directory")
    identity = {"schema": 1, "platform": "xbox", "xbe_sha256": digest(xbe)}
    write_json(output / "input.json", identity)
    text = run_logged([exe, xbe, dependency_source(root) / "xdk", "--out", config,
                       "--name", args.name, "--command-census", census], output / "scan.log", env)
    if digest(xbe) != identity["xbe_sha256"]:
        raise ValueError("Input executable changed during scanning; discard this result")
    data = tomllib.loads(config.read_text(encoding="utf-8"))
    symbols, resources = data.get("symbols", {}), data.get("data", {})
    native_producers = [{"name": name, "address": address, "status": "recognized_not_bound",
                         "abi_validation_required": True}
                        for name, address in symbols.items()
                        if (name.startswith("TEMP_Inline") or name == "TEMP_ResourceDataAcquire") and address]
    report = {**identity, "status": "identified_not_runtime_validated", "config_sha256": digest(config),
              "tool_sha256": digest(exe), "xdk": data["xbe"]["xdk"],
              "functions_found": sum(bool(v) for v in symbols.values()), "functions_listed": len(symbols),
              "data_found": sum(bool(v) for v in resources.values()), "data_listed": len(resources),
              "abi_review_required": bool(data.get("abi")) or bool(native_producers),
              "native_producers": native_producers,
              "lifetime_pairs_unbound": unpaired_lifetimes(symbols),
              "command_candidates": {"path": census.name, "sha256": digest(census),
                                     "count": json.loads(census.read_text())["count"],
                                     "status": "static_candidates_not_bound"},
              "limits": "Recognition only; unresolved entries can be absent/inlined. Results are not a compatibility percentage. Inspect scan.log for matching and ABI warnings."}
    write_json(output / "scan.json", report)
    print(f"XDK {report['xdk']}: {report['functions_found']}/{report['functions_listed']} function entries, "
          f"{report['data_found']}/{report['data_listed']} data. Config: {config}")
    warn_unpaired_lifetimes(report["lifetime_pairs_unbound"])
    print("Review warnings in scan.log. This does not build or validate a playable game.")
    return report


def pair_input(path, xbe, variant):
    """A game project folder (assets/<variant>/default.xbe, config/<variant>/game.toml), or a game.toml and its executable."""
    path = path.resolve(strict=True)
    if path.is_dir():
        config, xbe = path / "config" / variant / "game.toml", xbe or path / "assets" / variant / "default.xbe"
    elif xbe is None:
        raise ValueError(f"{path}: give its executable with --reference-xbe or --target-xbe")
    else:
        config = path
    config, xbe = config.resolve(strict=True), xbe.resolve(strict=True)
    receipt = config.parent / "input.json"
    if receipt.is_file():
        expected = json.loads(receipt.read_text(encoding="utf-8")).get("xbe_sha256")
        if expected and expected != digest(xbe):
            raise ValueError(f"{xbe} is not the executable {config} was scanned from")
    return xbe, config


def pair(root, args, env):
    """Propose target addresses for reference names; writes no signature table."""
    exe = tool(root, "xbe_symbols", env)
    reference = pair_input(args.reference, args.reference_xbe, args.variant)
    target = pair_input(args.target, args.target_xbe, args.variant)
    command = [exe, "--pair", *reference, *target, "--top", str(args.top)]
    if args.names:
        command += ["--names", args.names]
    if args.diff:
        command.append("--diff")
    if args.sign_config:
        out = args.sign_config.resolve()
        tables = dependency_source(root).resolve()
        if out == tables or tables in out.parents:
            raise ValueError("Write the signing input outside vendor/xbox-dependencies; reviewed rows are added by hand")
        if out.exists():
            raise ValueError(f"{out} exists; choose a new file")
        out.parent.mkdir(parents=True, exist_ok=True)
        command += ["--sign-config", out]
    result = subprocess.run([str(part) for part in command], env=env, capture_output=True, text=True)
    if result.returncode:
        raise ValueError(f"xbe_symbols --pair failed: {result.stderr.strip() or result.returncode}")
    print(result.stdout, end="")
    return result.stdout


def bind_producers(root, args, env):
    """Add only supported, freshly recognized producer symbols; preserve corrections."""
    import tomllib
    from types import SimpleNamespace
    xbe=args.xbe.resolve(strict=True);config=args.config.resolve(strict=True)
    if args.config.is_symlink():raise ValueError("Linked configuration rejected")
    original=config.read_bytes();data=tomllib.loads(original.decode('utf-8'))
    receipt=config.parent/'input.json';identity=json.loads(receipt.read_text())
    fingerprint=digest(xbe)
    if identity.get('schema')!=1 or identity.get('platform')!='xbox' or identity.get('xbe_sha256')!=fingerprint:
        raise ValueError('Executable differs from the scan receipt')
    output=args.output.resolve()
    if output==config.parent or output in config.parents or output==xbe.parent or output in xbe.parents:
        raise ValueError('Use a separate binding evidence directory')
    output.mkdir(parents=True,exist_ok=True)
    if any(output.iterdir()):raise ValueError('Binding output already exists; preserve earlier evidence')
    scan(root,SimpleNamespace(xbe=xbe,name='native_producers',output=output/'scan'),env)
    discovered=tomllib.loads((output/'scan/game.toml').read_text())
    scan_report=json.loads((output/'scan/scan.json').read_text())
    if digest(xbe)!=fingerprint or config.read_bytes()!=original:
        raise ValueError('Input/config changed while identifying producers')
    supported={'TEMP_InlineVertexConstantWriter','TEMP_InlineVertexAttribute2f','TEMP_InlineVertexAttribute4f','TEMP_InlineVertexAttribute4ub','TEMP_InlineVertexAttributeColor','TEMP_ResourceDataAcquire'}
    bindings={r['name']:r['address'] for r in scan_report['native_producers'] if r['name'] in supported}
    if 'TEMP_InlineVertexConstantWriter' in bindings:
        companion=discovered.get('symbols',{}).get('TEMP_ConstantLargeReserve')
        if companion:bindings['TEMP_ConstantLargeReserve']=companion
    if 'TEMP_ResourceDataAcquire' in bindings:
        companion=discovered.get('symbols',{}).get('TEMP_ResourceDataAcquireWait')
        if not companion:raise ValueError('Resource acquire companion missing from fresh scan')
        bindings['TEMP_ResourceDataAcquireWait']=companion
    report=dict(schema=1,xbe_sha256=fingerprint,config_before_sha256=hashlib.sha256(original).hexdigest(),
                tool_sha256=scan_report['tool_sha256'],bindings=bindings,native_enabled_by_default=False,
                scope='Supported producer symbols only; separate opt-in native ABI implementation. Unknown shapes retain original. Recognition is not cross-game gameplay validation.')
    if not bindings:
        report.update(status='no_supported_producer',config_after_sha256=report['config_before_sha256'])
        write_json(output/'binding.json',report);return report
    if data.get('includes'):raise ValueError('Included symbol configurations require a resolved top-level config')
    for group,name in (('data','D3D_Device'),('symbols','D3DDevice_MakeSpace')):
        if not data.get(group,{}).get(name) or data[group][name]!=discovered[group][name]:
            raise ValueError('Producer dependency differs from current configuration: '+name)
    if any(name.startswith('TEMP_InlineVertexAttribute') for name in bindings):
        name='D3D_pDevice'
        if not data.get('data',{}).get(name) or data['data'][name]!=discovered['data'][name]:
            raise ValueError('Producer dependency differs from current configuration: '+name)
    if 'TEMP_ConstantLargeReserve' in bindings:
        for group,name in (('data','D3D_pDevice'),('symbols','D3D_MakeRequestedSpace')):
            if not data.get(group,{}).get(name) or data[group][name]!=discovered.get(group,{}).get(name):
                raise ValueError('Constant reserve dependency differs: '+name)
    if 'TEMP_ResourceDataAcquire' in bindings:
        for group,name in (('data','D3D_pDevice'),('symbols','D3D_BlockOnTime')):
            if not data.get(group,{}).get(name) or data[group][name]!=discovered.get(group,{}).get(name):
                raise ValueError('Resource acquire dependency differs: '+name)
    for name,address in bindings.items():
        if any(other!=name and value==address for other,value in data.get('symbols',{}).items()):
            raise ValueError('Producer conflicts with another configured symbol: '+name)
    text=original.decode('utf-8')
    for name,address in bindings.items():
        old=data.get('symbols',{}).get(name)
        if old not in (None,0,address):raise ValueError('Existing producer symbol differs: '+name)
        if old==address:continue
        if old==0:
            pattern=r'(?m)^'+re.escape(name)+r'\s*=\s*(?:0[xX][0-9A-Fa-f]+|[0-9]+)\s*(?:#.*)?$'
            text,count=re.subn(pattern,name+' = '+hex(address),text);assert count==1
        else:
            marker='[symbols]';assert text.count(marker)==1
            text=text.replace(marker,marker+'\n# Automatically recognized shared native producer; opt-in at runtime.\n'+name+' = '+hex(address),1)
    updated=text.encode('utf-8')
    # Preserve exactly the supplied config before one atomic file replacement.
    (output/'original-game.toml').write_bytes(original)
    parsed=tomllib.loads(text)
    assert all(parsed['symbols'][name]==address for name,address in bindings.items())
    temporary=config.with_name(config.name+'.native-producers.tmp')
    temporary_owned=False
    try:
        with temporary.open('xb') as stream:
            temporary_owned=True
            stream.write(updated);stream.flush();os.fsync(stream.fileno())
        if config.read_bytes()!=original:raise ValueError('Configuration changed before binding publication')
        os.replace(temporary,config)
    finally:
        if temporary_owned and temporary.exists():temporary.unlink()
    report.update(status='connected_reference_default',config_after_sha256=digest(config),
                  scan_config_sha256=scan_report['config_sha256'])
    write_json(output/'binding.json',report)
    print('Connected supported producer symbols; original implementation remains the default.')
    return report


def prepare_indexed_source_sites(root, xbe, config, output, report, env, observe_source):
    from tempfile import TemporaryDirectory
    from types import SimpleNamespace
    with TemporaryDirectory(dir=output, prefix=".indexed-analysis-") as workspace:
        analysis = Path(workspace) / "report"
        recognized = analyze_indexed(root, SimpleNamespace(xbe=xbe, config=config, output=analysis), env)
        for name in ("xbe_sha256", "config_sha256", "tool_sha256"):
            if recognized[name] != report[name]:
                raise ValueError("Indexed source analysis provenance differs from generation")
        from compiler.x86_effect_frontier import indexed_source_sites
        decoded = json.loads((analysis / "decoded.json").read_text(encoding="utf-8"))
        sites = indexed_source_sites(recognized, decoded) if observe_source else []
        manifest = output / "indexed_source_sites.txt"
        manifest.write_text("".join(" ".join(map(str, row)) + "\n" for row in sites), encoding="utf-8")
        recipe = output / "indexed_call_writes.generated.h"
        recipe.write_bytes((analysis / recipe.name).read_bytes())
        packers = output / "indexed_packer_bindings.generated.h"
        packers.write_bytes((analysis / packers.name).read_bytes())
    report.update(indexed_source_sites=len(sites), indexed_source_manifest_sha256=digest(manifest),
                  indexed_source_recipe_sha256=digest(recipe), indexed_packer_recipe_sha256=digest(packers))
    return (["--native-indexed-sites", manifest] if sites else []), recognized["packer_tails"]


def emit_indexed_packer_tails(root, output, partitions, tails, report, observe_source):
    sys.path.insert(0, str(root / "src"))
    try:
        from compiler.x86_indexed_packer_tail import render_indexed_packer_tails
        originals = {part: part.read_bytes() for part in partitions} if tails else {}
        texts = {part: raw.decode("utf-8").replace("\r\n", "\n") for part, raw in originals.items()}
        header, source, count, refused, owners, acquired, writers, outer_accesses, render_bodies = (
            render_indexed_packer_tails(tails, texts, observe_source=observe_source))
    finally:
        sys.path.pop(0)
    owner_digests = {}
    for part, content in owners.items():
        if content != texts[part]:
            newline = b"\r\n" if b"\r\n" in originals[part] else b"\n"
            part.write_bytes(content.encode("utf-8").replace(b"\n", newline))
        owner_digests[part.name] = digest(part)
    header_file = output / "indexed_packer_tails.generated.h"
    source_file = output / "indexed_packer_tails.generated.cpp"
    header_file.write_text(header, encoding="utf-8", newline="\n")
    source_file.write_text(source, encoding="utf-8", newline="\n")
    report.update(indexed_packer_tail_count=count, indexed_packer_tail_refusals=refused,
                  indexed_packer_acquisition_count=acquired,
                  indexed_outer_access_count=outer_accesses,
                  indexed_render_observed_body_count=render_bodies,
                  indexed_writer_publication_count=writers,
                  indexed_packer_tail_header_sha256=digest(header_file),
                  indexed_packer_tail_source_sha256=digest(source_file),
                  indexed_packer_link_owners=owner_digests)


def recompile(root, args, env):
    import tomllib
    observe_indexed = getattr(args, "observe_indexed_source", False)
    canonical_indexed = getattr(args, "native_indexed_packer", False)
    if observe_indexed and canonical_indexed:
        raise ValueError("Choose either source observation or direct guest-memory packing")
    exe = tool(root, "xbe_recomp", env)
    xbe, config, output = args.xbe.resolve(strict=True), args.config.resolve(strict=True), args.output.resolve()
    identity_path = config.parent / "input.json"
    identity = json.loads(identity_path.read_text(encoding="utf-8"))
    fingerprint = digest(xbe)
    if identity.get("schema") != 1 or identity.get("platform") != "xbox" or identity.get("xbe_sha256") != fingerprint:
        raise ValueError("Executable differs from the scan receipt; scan this exact input first")
    data = tomllib.loads(config.read_text(encoding="utf-8"))
    warn_unpaired_lifetimes(unpaired_lifetimes(data.get("symbols", {})))
    if any("?" in locations for locations in data.get("abi", {}).values()):
        raise ValueError("Unresolved ABI argument locations in config; generation cannot safely bind those functions")
    if output == xbe.parent or output in xbe.parents or output == config.parent or output in config.parents:
        raise ValueError("Use a separate generation directory; preserve executable and configuration")
    receipt = output / ".temp-recomp-generation.json"
    if output.exists() and any(output.iterdir()):
        if not receipt.is_file() or json.loads(receipt.read_text()).get("xbe_sha256") != fingerprint:
            raise ValueError("Generation output is not owned by this input; refusing to overwrite files")
    output.mkdir(parents=True, exist_ok=True)
    report = {**identity, "status": "generating", "config_sha256": digest(config), "tool_sha256": digest(exe)}
    if canonical_indexed:
        report["indexed_packer_mode"] = "canonical"
    write_json(receipt, report)
    try:
        emit_indexed = observe_indexed or canonical_indexed
        indexed, tails = (prepare_indexed_source_sites(root, xbe, config, output, report, env, observe_indexed)
                          if emit_indexed else ([], []))
        run_logged([exe, config, xbe, output, "--xdk", dependency_source(root) / "xdk", *indexed],
                   output / "generation.log", env)
        if digest(xbe) != fingerprint or digest(config) != report["config_sha256"]:
            raise ValueError("Executable/config changed during generation; result is not validated")
        stats = (output / "x86_recomp_stats.txt").read_text(encoding="utf-8")
        partition_count = re.search(r"^source_partitions ([1-9][0-9]*)$", stats, re.M)
        if not partition_count:
            raise ValueError("Recompiler did not report its partition count; rebuild the Xbox tools")
        # Number only the partitions emitted by this invocation. Older output
        # directories may contain files from when the requested count was larger.
        generated = [output / f"x86_recomp.{index}.cpp" for index in range(int(partition_count[1]))]
        if any(not part.is_file() for part in generated) or not (output / "image_symbols.h").is_file():
            raise ValueError("Recompiler did not produce expected source files")
        if emit_indexed:
            colocated = output / "image_native_gather_owners.inc"
            packer_owners = sorted(generated)
            if colocated.is_file():
                packer_owners.append(colocated)
            emit_indexed_packer_tails(root, output, packer_owners, tails, report, observe_indexed)
        missing = {op: int(count) for op, count in re.findall(r"^unimplemented (\S+) (\d+)$", stats, re.M)}
        functions = re.search(r"^functions (\d+)$", stats, re.M)
        report.update(status="generated_not_runtime_validated", source_partitions=len(generated),
                      source_partition_files=[part.name for part in generated],
                      functions=int(functions[1]) if functions else None,
                      unimplemented_instructions=missing)
        if re.search(r"^split_function_mapping 1$", stats, re.M):
            report["split_function_mapping_sha256"] = digest(output / "x86_func_mapping.cpp")
        owner_source=output / "image_native_gather_owners.inc"
        if owner_source.is_file():
            header=(output / "image_native_gather.h").read_text(encoding="utf-8")
            count=re.search(r"^#define IMAGE_NATIVE_GATHER_COLOCATED_OWNER_COUNT ([0-9]+)$",header,re.M)
            if not count:raise ValueError("Missing native owner placement count")
            emitted=owner_source.read_text(encoding="utf-8")
            if len(re.findall(r"^X86_FUNC\(__imp__sub_",emitted,re.M))!=int(count[1]):
                raise ValueError("Native owner placement definition count mismatch")
            report["native_colocated_owners"]=int(count[1])
            report["native_owner_source_sha256"]=digest(owner_source)
        report["limits"] = "Generation is not execution coverage. Unimplemented instruction sites can be data or unexecuted code; do not treat them as supported."
        write_json(receipt, report)
    except Exception:
        report["status"] = "generation_failed"
        write_json(receipt, report)
        raise
    print(f"Generated {len(generated)} C++ partitions: {output}")
    if report["unimplemented_instructions"]:
        print("Unimplemented instruction sites are listed in x86_recomp_stats.txt; runtime coverage is unverified.")
    print("Originals and host overrides remain separate. Runtime integration and playtesting are still required.")
    return report


def analyze_indexed(root, args, env):
    """Reuse the normal recompiler decoder and emit only static evidence."""
    xbe, config = args.xbe.resolve(strict=True), args.config.resolve(strict=True)
    output = args.output.resolve()
    if output == xbe.parent or output in xbe.parents or output == config.parent or output in config.parents:
        raise ValueError("Use a separate indexed analysis directory")
    identity = json.loads((config.parent / "input.json").read_text(encoding="utf-8"))
    fingerprint = digest(xbe)
    if identity.get("schema") != 1 or identity.get("platform") != "xbox" or identity.get("xbe_sha256") != fingerprint:
        raise ValueError("Executable differs from the scan receipt")
    try:
        output.mkdir(parents=True)
    except FileExistsError as error:
        raise ValueError("Indexed analysis output already exists; choose a new directory") from error
    exe = tool(root, "xbe_recomp", env)
    tool_hash = digest(exe)
    config_hash = digest(config)
    compiler_sources = {path.relative_to(root).as_posix(): digest(path)
                        for path in sorted((root / "src/compiler").glob("*.py"))}
    decoded = output / "decoded.json"
    run_logged([exe, config, xbe, "--xdk", dependency_source(root) / "xdk",
                "--native-indexed-report", decoded], output / "indexed.log", env)
    if digest(xbe) != fingerprint or digest(config) != config_hash:
        raise ValueError("Executable/config changed during indexed analysis")
    sys.path.insert(0, str(root / "src"))
    try:
        from compiler.x86_effect_frontier import render_indexed_call_writes
        from compiler.x86_indexed_candidates import recognize_indexed_candidates, render_indexed_packer_bindings
        report = recognize_indexed_candidates(json.loads(decoded.read_text(encoding="utf-8")))
        write_recipes = render_indexed_call_writes(report, fingerprint, config_hash)
        packer_bindings = render_indexed_packer_bindings(report, fingerprint, config_hash)
    finally:
        sys.path.pop(0)
    if (digest(exe) != tool_hash or any(digest(root / name) != expected
                                       for name, expected in compiler_sources.items())):
        raise ValueError("Compiler tools changed during indexed analysis")
    report.update(schema=1, xbe_sha256=fingerprint, config_sha256=config_hash,
                  tool_sha256=tool_hash, decoded_sha256=digest(decoded),
                  compiler_sources=compiler_sources)
    recipes = output / "indexed_call_writes.generated.h"
    recipes.write_text(write_recipes, encoding="utf-8", newline="\n")
    report["call_writes_sha256"] = digest(recipes)
    packers = output / "indexed_packer_bindings.generated.h"
    packers.write_text(packer_bindings, encoding="utf-8", newline="\n")
    report["packer_bindings_sha256"] = digest(packers)
    write_json(output / "indexed.json", report)
    print(f"Indexed analysis: {report['status']}, {len(report['candidates'])} candidates")
    return report
