"""Read the build executable from an Xbox disc without unpacking game assets."""
from .xiso.xdvdfs import Xiso, XisoError


def read_default_xbe(image):
    try:
        with Xiso(image) as disc:
            entry = disc.find("default.xbe")
            if entry is None or entry.is_dir or not 0 < entry.size <= 64 * 1024 * 1024:
                raise ValueError("The selected disc has no supported root default.xbe.")
            data = disc.read(entry)
            if len(data) != entry.size:
                raise ValueError("The selected disc ended before default.xbe was fully read.")
            return data
    except XisoError as error:
        raise ValueError(f"Cannot read the selected Xbox ISO: {error}") from error
