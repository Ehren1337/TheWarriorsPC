"""Format detection is separate from CPU translation and platform runtime support."""
from dataclasses import dataclass
from pathlib import Path
import struct
import sys
from typing import Protocol


@dataclass(frozen=True)
class Capabilities:
    inspect: bool = True
    analyze: bool = False
    recompile: bool = False


class SourceAdapter(Protocol):
    platform: str
    capabilities: Capabilities

    def matches(self, header: bytes) -> bool: ...
    def inspect(self, path: Path) -> dict: ...


class XboxAdapter:
    platform = "xbox"
    capabilities = Capabilities(analyze=True, recompile=True)

    def __init__(self, source: Path):
        self.source = source

    def matches(self, header):
        return header[:4] == b"XBEH"

    def inspect(self, path):
        sys.path.insert(0, str(self.source))
        from tools.xbe_parser.xbe_parser import XBEParser
        binary = XBEParser(str(path)).parse()
        return {"format": "xbe", "platform": self.platform, "cpu": "x86-32", "entry": hex(binary.header.entry_point),
                "sections": [s.name for s in binary.sections], "kernel_imports": len(binary.kernel_imports),
                "recompiler_available": True}


class PortableExecutableAdapter:
    platform = "pc"
    capabilities = Capabilities()

    def matches(self, header):
        return header[:2] == b"MZ"

    def inspect(self, path):
        with path.open("rb") as source:
            header = source.read(64)
            if len(header) < 64:
                raise ValueError("Truncated DOS/PE header")
            offset = struct.unpack_from("<I", header, 60)[0]
            source.seek(offset)
            pe = source.read(24)
            if len(pe) != 24 or pe[:4] != b"PE\0\0":
                raise ValueError("MZ file is not a valid PE executable")
            machine, sections = struct.unpack_from("<HH", pe, 4)
        cpu = {0x14c: "x86-32", 0x8664: "x86-64", 0xaa64: "arm64"}.get(machine, f"machine-{machine:04x}")
        return {"format": "pe", "platform": self.platform, "cpu": cpu, "section_count": sections, "recompiler_available": False}


class ElfAdapter:
    # ELF alone cannot distinguish a PC binary from a console executable.
    platform = "undetermined"
    capabilities = Capabilities()

    def matches(self, header):
        return header[:4] == b"\x7fELF"

    def inspect(self, path):
        with path.open("rb") as source:
            header = source.read(64)
        if len(header) < 20 or header[4] not in (1, 2) or header[5] not in (1, 2):
            raise ValueError("Invalid ELF header")
        bits = 32 if header[4] == 1 else 64
        if len(header) < (52 if bits == 32 else 64):
            raise ValueError("Truncated ELF header")
        machine = struct.unpack_from("<H" if header[5] == 1 else ">H", header, 18)[0]
        cpu = {3: "x86-32", 8: "mips", 20: "powerpc", 21: "powerpc64", 40: "arm", 62: "x86-64", 183: "arm64", 243: "riscv"}.get(machine, f"machine-{machine}")
        return {"format": "elf", "platform": self.platform, "cpu": cpu, "bits": bits, "recompiler_available": False}


def detect(path: Path, xbox_source: Path) -> SourceAdapter:
    with path.open("rb") as source:
        header = source.read(64)
    for adapter in (XboxAdapter(xbox_source), PortableExecutableAdapter(), ElfAdapter()):
        if adapter.matches(header):
            return adapter
    raise ValueError("Unsupported binary format. Disc images need their platform's extractor; a filename does not establish console support.")
