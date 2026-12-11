"""Content identities for the included offline Xbox scanner/recompiler tools."""
import hashlib,json
from pathlib import Path

def digest(path):return hashlib.sha256(path.read_bytes()).hexdigest()

DEPENDENCIES = "vendor/xbox-dependencies"
# Removed historical tree. Kept only as a name so older committed revisions that
# still contain it can be packaged; current checkouts never fall back to it.
HISTORICAL_VENDOR = "vendor/xbox-xbe-recomp"
LAYOUT_MODULE = "cmake/XboxSourceDependencies.cmake"


def dependency_source(root):
    return root / DEPENDENCIES


def source_paths(root):
    root = Path(root)
    names = ("tools/xbox/CMakeLists.txt", "scripts/build_xbox_tools.bat", "scripts/xbox_pipeline.py",
             "scripts/xbox_tool_inputs.py", "src/storage/atomic_file_output.h", "src/runtime/ieee_crc32.h",
             LAYOUT_MODULE)
    paths = {name: root / name for name in names}
    dependencies = dependency_source(root)
    suffixes = {".c", ".cpp", ".cc", ".h", ".hpp", ".inc", ".inl", ".cmake"}
    for directory in (root / "src/analysis", root / "src/compiler",
                      dependencies / "contrib/zydis", dependencies / "contrib/tomlplusplus"):
        for path in directory.rglob("*"):
            if not path.is_file() or ".git" in path.parts or (path.suffix not in suffixes and path.name != "CMakeLists.txt"):
                continue
            if path.is_relative_to(dependencies):
                name = DEPENDENCIES + "/" + path.relative_to(dependencies).as_posix()
            else:
                name = path.relative_to(root).as_posix()
            paths[name] = path
    return paths


def source_inputs(root):
    return {name: digest(path) for name, path in sorted(source_paths(root).items())}

def source_fingerprint(inputs):
    return hashlib.sha256(json.dumps(inputs,sort_keys=True,separators=(',',':')).encode()).hexdigest()

def receipt_path(root):return Path(root)/'build/xbox-tools/.temp-recomp-tools.json'

def tool_current(root,name,inputs=None):
    root=Path(root);inputs=source_inputs(root)if inputs is None else inputs
    try:
        doc=json.loads(receipt_path(root).read_text())
        return (doc['schema']==1 and doc['source_fingerprint']==source_fingerprint(inputs)and doc['sources']==inputs
            and doc['tools'][name]['sha256']==digest(root/doc['tools'][name]['path']))
    except (OSError,ValueError,KeyError,TypeError):return False

def record_build(root,inputs,tool_suffix):
    root=Path(root)
    if source_inputs(root)!=inputs:raise ValueError('Xbox tool sources changed while compiling; build receipt refused')
    tools={name:{'path':'build/xbox-tools/'+name+tool_suffix,'sha256':digest(root/'build/xbox-tools'/(name+tool_suffix))}for name in ('xbe_symbols','xbe_recomp')}
    doc=dict(schema=1,source_fingerprint=source_fingerprint(inputs),sources=inputs,tools=tools,
        scope='Source content and resulting tool binaries; no game/runtime compatibility claim.')
    receipt_path(root).write_text(json.dumps(doc,indent=2)+'\n')
    return doc
