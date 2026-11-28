"""Offline, lossless TCZSTD01 installs. No game or console-specific addresses.

Encoder library is used only for packing/full verification, never for launching.
An install is ready only when install.json has been published after verification.
Existing destinations and original files are never modified or removed.
"""
import argparse
from array import array
import ctypes as C
import hashlib
import json
import os
from pathlib import Path, PurePosixPath
import shutil
import struct

HEADER = struct.Struct('<8sQII')
MAGIC = b'TCZSTD01'
SCHEMA = 'temp-recomp-chunk-install-1'
CHUNK = 65536


def digest(path):
    h = hashlib.sha256()
    with path.open('rb') as stream:
        for block in iter(lambda: stream.read(1 << 20), b''):
            h.update(block)
    return h.hexdigest()


def relative(name):
    if not isinstance(name, str) or not name or any(c in name for c in ('\\', ':', '\0')):
        raise ValueError('Invalid install path')
    parts = name.split('/')
    if any(p in ('', '.', '..') or p.endswith((' ', '.')) for p in parts):
        raise ValueError('Invalid install path')
    return Path(*PurePosixPath(name).parts)


def linked(path):
    return path.is_symlink() or bool(getattr(path.lstat(), 'st_file_attributes', 0) & 0x400)


def inventory(root):
    if not root.is_dir() or linked(root):
        raise ValueError('Install/source root must be a real directory')
    files = []
    for p in root.rglob('*'):
        if linked(p):
            raise ValueError('Linked install/source entries are unsupported')
        if p.is_file():
            files.append(p)
        elif not p.is_dir():
            raise ValueError('Unsupported install/source entry')
    return sorted(files)


class Codec:
    def __init__(self, library):
        self.dll = C.CDLL(str(Path(library).resolve(strict=True)))
        defs = {
            'ZSTD_createCCtx': (C.c_void_p, []), 'ZSTD_createDCtx': (C.c_void_p, []),
            'ZSTD_freeCCtx': (C.c_size_t, [C.c_void_p]), 'ZSTD_freeDCtx': (C.c_size_t, [C.c_void_p]),
            'ZSTD_CCtx_setParameter': (C.c_size_t, [C.c_void_p, C.c_int, C.c_int]),
            'ZSTD_compressBound': (C.c_size_t, [C.c_size_t]),
            'ZSTD_compress2': (C.c_size_t, [C.c_void_p, C.c_void_p, C.c_size_t, C.c_void_p, C.c_size_t]),
            'ZSTD_decompressDCtx': (C.c_size_t, [C.c_void_p, C.c_void_p, C.c_size_t, C.c_void_p, C.c_size_t]),
            'ZSTD_isError': (C.c_uint, [C.c_size_t]), 'ZSTD_getErrorName': (C.c_char_p, [C.c_size_t]),
        }
        for name, (result, args) in defs.items():
            function = getattr(self.dll, name)
            function.restype, function.argtypes = result, args
        self.raw = C.create_string_buffer(CHUNK)
        self.bound = self.dll.ZSTD_compressBound(CHUNK)
        self.encoded = C.create_string_buffer(self.bound)

    def check(self, value):
        if self.dll.ZSTD_isError(value):
            raise ValueError(self.dll.ZSTD_getErrorName(value).decode())
        return value

    def pack(self, source, output, level):
        size = source.stat().st_size
        count = (size + CHUNK - 1) // CHUNK
        if count > 0xffffffff:
            raise ValueError('File exceeds chunk format limit')
        context = self.dll.ZSTD_createCCtx()
        if not context:
            raise MemoryError('Zstd encoder allocation failed')
        h = hashlib.sha256()
        try:
            self.check(self.dll.ZSTD_CCtx_setParameter(context, 100, level))
            self.check(self.dll.ZSTD_CCtx_setParameter(context, 201, 1))
            offsets = array('Q', [HEADER.size + 8 * (count + 1)])
            with source.open('rb') as src, output.open('xb') as dst:
                dst.seek(offsets[0])
                while n := src.readinto(self.raw):
                    h.update(memoryview(self.raw).cast('B')[:n])
                    length = self.check(self.dll.ZSTD_compress2(context, self.encoded, self.bound, self.raw, n))
                    dst.write(memoryview(self.encoded).cast('B')[:length])
                    offsets.append(dst.tell())
                if len(offsets) != count + 1:
                    raise ValueError('Source size changed while packing')
                dst.seek(0)
                dst.write(HEADER.pack(MAGIC, size, CHUNK, count))
                if os.sys.byteorder != 'little':
                    offsets.byteswap()
                dst.write(offsets.tobytes())
        finally:
            self.dll.ZSTD_freeCCtx(context)
        return h.hexdigest()

    def restored_digest(self, path, size):
        context = self.dll.ZSTD_createDCtx()
        if not context:
            raise MemoryError('Zstd decoder allocation failed')
        h = hashlib.sha256()
        try:
            with path.open('rb') as stream:
                count = check_header(stream, size, path.stat().st_size)
                previous = HEADER.size + 8 * (count + 1)
                for i in range(count):
                    stream.seek(HEADER.size + 8 * i)
                    begin, end = struct.unpack('<QQ', stream.read(16))
                    if begin != previous or not 0 < end - begin <= self.bound:
                        raise ValueError('Invalid chunk offset')
                    stream.seek(begin)
                    if stream.readinto(memoryview(self.encoded).cast('B')[:end-begin]) != end-begin:
                        raise ValueError('Truncated chunk')
                    want = min(CHUNK, size - i * CHUNK)
                    length = self.check(self.dll.ZSTD_decompressDCtx(context, self.raw, want, self.encoded, end-begin))
                    if length != want:
                        raise ValueError('Restored size mismatch')
                    h.update(memoryview(self.raw).cast('B')[:length])
                    previous = end
        finally:
            self.dll.ZSTD_freeDCtx(context)
        return h.hexdigest()


def check_header(stream, size, stored):
    data = stream.read(HEADER.size)
    count = (size + CHUNK - 1) // CHUNK
    if len(data) != HEADER.size or HEADER.unpack(data) != (MAGIC, size, CHUNK, count):
        raise ValueError('Invalid install chunk header')
    first = stream.read(8)
    if len(first) != 8 or struct.unpack('<Q', first)[0] != HEADER.size + 8 * (count + 1):
        raise ValueError('Invalid chunk table')
    stream.seek(HEADER.size + count * 8)
    last = stream.read(8)
    if len(last) != 8 or struct.unpack('<Q', last)[0] != stored:
        raise ValueError('Invalid chunk extent')
    return count


def validate_install(root, full=False, codec=None, _manifest=None):
    root = Path(root).absolute()
    files = inventory(root)
    marker = root/'install.json'
    if _manifest is None:
        if not marker.is_file() or marker.stat().st_size > 4 << 20:
            raise ValueError('Install is incomplete: verified install.json missing')
        data = json.loads(marker.read_text(encoding='utf-8'))
    else:
        data = _manifest
    if data.get('schema') != SCHEMA or data.get('chunk_bytes') != CHUNK or not data.get('files'):
        raise ValueError('Unsupported compressed install')
    expected = {marker} if _manifest is None else set()
    seen = set()
    for entry in data['files']:
        name = relative(entry['path'])
        identity = str(name).casefold()
        if identity in seen or type(entry.get('packed')) is not bool:
            raise ValueError('Duplicate/invalid install entry')
        seen.add(identity)
        if type(entry['bytes']) is not int or entry['bytes'] < 0 or type(entry['stored_bytes']) is not int or entry['stored_bytes'] < 0:
            raise ValueError('Invalid install size')
        if any(not isinstance(entry.get(key),str) or len(entry[key]) != 64 or
               any(c not in '0123456789abcdef' for c in entry[key]) for key in ('sha256','stored_sha256')):
            raise ValueError('Invalid install digest')
        p = root/'chunks'/(str(name)+'.zc') if entry['packed'] else root/'game'/name
        expected.add(p)
        if not p.is_file() or p.stat().st_size != entry['stored_bytes']:
            raise ValueError('Missing or truncated install file: '+str(name))
        if p.stat().st_mtime_ns != entry['mtime_ns']:
            raise ValueError('Install timestamps changed: '+str(name))
        if entry['packed']:
            with p.open('rb') as stream:
                check_header(stream, entry['bytes'], entry['stored_bytes'])
        elif entry['bytes'] != entry['stored_bytes']:
            raise ValueError('Invalid raw install size')
        if full:
            if digest(p) != entry['stored_sha256']:
                raise ValueError('Stored file digest mismatch: '+str(name))
            restored = codec.restored_digest(p, entry['bytes']) if entry['packed'] else digest(p)
            if restored != entry['sha256']:
                raise ValueError('Restored file digest mismatch: '+str(name))
    if expected != set(files) or not any(e['packed'] for e in data['files']):
        raise ValueError('Unexpected files or empty compressed install')
    return {'root':root.resolve(),'assets':(root/'game').resolve(), 'packs':(root/'chunks').resolve(), 'manifest':data}


def pack_tree(source, destination, packed_roots, codec, level=19, progress=None):
    source = Path(source).absolute()
    if linked(source):
        raise ValueError('Linked source root is unsupported')
    source = source.resolve()
    original = inventory(source)
    destination = Path(destination).absolute()
    resolved = destination.resolve()
    if resolved == source or source in resolved.parents or resolved in source.parents:
        raise ValueError('Output and source must be separate trees')
    roots = {relative(x).as_posix().casefold() for x in packed_roots}
    if not roots or not original or not 1 <= level <= 22:
        raise ValueError('Source and packed roots must not be empty')
    # Reserve a new destination. Failure leaves an incomplete install, never a
    # ready marker or an overwrite of somebody else's directory.
    destination.mkdir(exist_ok=False)
    (destination/'game').mkdir()
    (destination/'chunks').mkdir()
    entries, directories, seen = [], {}, set()
    for i, p in enumerate(original, 1):
        name = p.relative_to(source).as_posix()
        relative(name)
        if name.casefold() in seen:
            raise ValueError('Case-insensitive source collision')
        seen.add(name.casefold())
        before = p.stat()
        packed = any(name.casefold() == r or name.casefold().startswith(r+'/') for r in roots)
        target = destination/'chunks'/(name+'.zc') if packed else destination/'game'/name
        target.parent.mkdir(parents=True, exist_ok=True)
        if packed:
            sha = codec.pack(p, target, level)
        else:
            shutil.copy2(p, target)
            sha = digest(target)
        after = p.stat()
        if (before.st_size,before.st_mtime_ns) != (after.st_size,after.st_mtime_ns) or digest(p) != sha:
            raise ValueError('Original changed while preparing install: '+name)
        os.utime(target, ns=(before.st_atime_ns, before.st_mtime_ns))
        entries.append({'path':name,'packed':packed,'bytes':before.st_size,'sha256':sha,
                        'stored_bytes':target.stat().st_size,'stored_sha256':digest(target),'mtime_ns':before.st_mtime_ns})
        folder = Path(name).parent
        while True:
            directories[(packed,folder)] = (source/folder).stat()
            if folder == Path('.'):
                break
            folder = folder.parent
        if progress:
            progress(i, len(original), name)
    for (packed, folder), info in sorted(directories.items(), key=lambda x:len(x[0][1].parts), reverse=True):
        os.utime(destination/('chunks' if packed else 'game')/folder, ns=(info.st_atime_ns,info.st_mtime_ns))
    data = {'schema':SCHEMA,'chunk_bytes':CHUNK,'level':level,'files':entries}
    # Verify the whole inventory, stored bytes and restored SHA before publishing.
    validate_install(destination, full=True, codec=codec, _manifest=data)
    if inventory(source) != original or any(digest(source/e['path']) != e['sha256'] for e in entries):
        raise ValueError('Source tree changed before install publication')
    marker = destination/'install.json'
    temporary = destination/'install.json.new'
    temporary.write_text(json.dumps(data, indent=2)+'\n', encoding='utf-8')
    temporary.replace(marker)
    try:
        return validate_install(destination)
    except BaseException:
        marker.unlink()  # This invocation exclusively created this marker.
        raise


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    command = parser.add_subparsers(dest='mode', required=True)
    pack = command.add_parser('pack')
    pack.add_argument('source', type=Path)
    pack.add_argument('destination', type=Path)
    pack.add_argument('--pack-root', action='append', required=True)
    pack.add_argument('--level', type=int, default=19)
    pack.add_argument('--library', type=Path, required=True)
    verify = command.add_parser('verify')
    verify.add_argument('destination', type=Path)
    verify.add_argument('--library', type=Path, required=True)
    args = parser.parse_args()
    codec = Codec(args.library)
    result = pack_tree(args.source,args.destination,args.pack_root,codec,args.level,
        lambda i,n,name:print(f'{i}/{n} {name}',flush=True)) if args.mode == 'pack' else validate_install(args.destination,True,codec)
    entries = result['manifest']['files']
    print(json.dumps({'complete':True,'original_bytes':sum(e['bytes'] for e in entries),
        'stored_bytes':sum(e['stored_bytes'] for e in entries),'files':len(entries)}))


if __name__ == '__main__':
    main()
