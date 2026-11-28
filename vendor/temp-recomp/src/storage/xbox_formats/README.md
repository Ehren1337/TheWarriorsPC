# Xbox format readers

temp-recomp uses these MIT-licensed XBE and XDVDFS readers for executable
inspection, ISO input, and extraction. They were imported from
[XboxRecomp](https://github.com/sp00nznet/xboxrecomp) and retain their license.

The imported files under tools/xiso and tools/xbe_parser now live under xiso
and xbe_parser here. The render helpers moved from src/render in the import to
src/render/support in temp-recomp. source.json records the original paths
and import hashes for both components. The XDVDFS reader also includes local
checks for truncated descriptors and directories.

NOTICE records the original attribution. The xemu audio and register files
listed there are outside the retained source.
