"""Offline automatic Xbox library scanning and C++ generation; no game hooks."""
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import sys

from xbox_tool_inputs import dependency_source


def digest(path):
    state = hashlib.sha256()
    with path.open("rb") as source:
        for block in iter(lambda: source.read(1024 * 1024), b""):
            state.update(block)
    return state.hexdigest()


def write_json(path, data):
    path.write_text(json.dumps(data, indent=2) + "\n", encoding="utf-8")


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


def build(root, env, check=False):
    from xbox_tool_inputs import source_inputs, source_fingerprint, record_build
    inputs = source_inputs(root)
    fingerprint = source_fingerprint(inputs)
    env = dict(env, TEMP_XBOX_SOURCE_FINGERPRINT=fingerprint)
    if os.name == "nt":
        # The repository path is a Windows filename, not user-supplied shell text.
        script = root / "scripts/build_xbox_tools.bat"
        comspec = os.environ.get("COMSPEC", "cmd.exe")
        # cmd.exe uses its own quote rules; list2cmdline would backslash-escape
        # the inner quotes and turn them into literal filename characters.
        command = '"' + comspec + '" /d /s /c ""' + str(script) + '""'
        env = dict(env, TEMP_XBOX_PYTHON=sys.executable)
        subprocess.run(command, cwd=root, env=env, check=True)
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
            command = '"' + comspec + '" /d /s /c ""' + str(script) + '" --check"'
            subprocess.run(command, cwd=root, env=env, check=True)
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
              "command_candidates": {"path": census.name, "sha256": digest(census),
                                     "count": json.loads(census.read_text())["count"],
                                     "status": "static_candidates_not_bound"},
              "limits": "Recognition only; unresolved entries can be absent/inlined. Results are not a compatibility percentage. Inspect scan.log for matching and ABI warnings."}
    write_json(output / "scan.json", report)
    print(f"XDK {report['xdk']}: {report['functions_found']}/{report['functions_listed']} function entries, "
          f"{report['data_found']}/{report['data_listed']} data. Config: {config}")
    print("Review warnings in scan.log. This does not build or validate a playable game.")
    return report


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
        generated = sorted(output.glob("x86_recomp.*.cpp"))
        if not generated or not (output / "image_symbols.h").is_file():
            raise ValueError("Recompiler did not produce expected source files")
        if emit_indexed:
            colocated = output / "image_native_gather_owners.inc"
            packer_owners = [*generated, colocated] if colocated.is_file() else generated
            emit_indexed_packer_tails(root, output, packer_owners, tails, report, observe_indexed)
        stats = (output / "x86_recomp_stats.txt").read_text(encoding="utf-8")
        missing = {op: int(count) for op, count in re.findall(r"^unimplemented (\S+) (\d+)$", stats, re.M)}
        functions = re.search(r"^functions (\d+)$", stats, re.M)
        report.update(status="generated_not_runtime_validated", source_partitions=len(generated),
                      functions=int(functions[1]) if functions else None,
                      unimplemented_instructions=missing)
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
