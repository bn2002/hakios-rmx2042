#!/usr/bin/env python3
"""Find the Novatek NT36525B touch firmware inside the phone's own Android kernel.

The chip has no flash of its own ("tp_noflash"), so Android hands it 116 KB at every
boot from an array compiled into the kernel. The loader has to do the same before XNU.
The array is found by the header the chip's own driver parses: a little-endian header
end at 0, the overlay description at 0x28, and a version pair at 0x1A000 that sums to
0xFF. Layout from the phone vendor's nvt_drivers_nt36525b_noflash.c (read, not copied).
"""
import gzip
import struct
import subprocess
import sys
import zlib
from pathlib import Path

DEV = Path(__file__).resolve().parents[1]
PROJ = DEV.parents[1]
FW_SIZE = 118784          # FW_BIN_SIZE_116KB
VER_OFF = 0x1A000
TYPE_OFF = 0x1A00D


def boot_kernel(img: Path) -> bytes:
    data = img.read_bytes()
    if data[:8] != b'ANDROID!':
        raise SystemExit(f'{img}: not an Android boot image')
    ksize, kaddr, rsize, raddr, ssize, saddr, tags, page, hver = struct.unpack_from('<9I', data, 8)
    print(f'{img.name}: kernel {ksize} bytes, page {page}, header version {hver}')
    return data[page:page + ksize]


def decompress(kernel: bytes) -> bytes:
    if kernel[:2] == b'\x1f\x8b':
        return gzip.decompress(kernel)
    if kernel[:4] == b'\x02\x21\x4c\x18':
        out = subprocess.run(['lz4', '-d', '-c'], input=kernel, capture_output=True)
        if out.returncode == 0:
            return out.stdout
        raise SystemExit('kernel is lz4 and no lz4 decoder is available')
    # a raw arm64 Image, or a gzip stream starting after a small header
    at = kernel.find(b'\x1f\x8b')
    if 0 <= at < 0x10000:
        try:
            return gzip.decompress(kernel[at:])
        except (zlib.error, OSError, EOFError):
            pass
    return kernel


def looks_like_fw(b: bytes, at: int) -> bool:
    if at + FW_SIZE > len(b):
        return False
    end = struct.unpack_from('<I', b, at)[0]
    if end != 0x100:                       # 0x30 + 16 * 13 info sections
        return False
    if b[at + 0x28] != 0x12:               # overlay present, two overlay sections
        return False
    if b[at + TYPE_OFF] != 0x01:
        return False
    if (b[at + VER_OFF] + b[at + VER_OFF + 1]) & 0xFF != 0xFF:
        return False
    return True


def main() -> None:
    img = Path(sys.argv[1]) if len(sys.argv) > 1 else PROJ / 'backup/partitions/boot.img'
    kernel = decompress(boot_kernel(img))
    print(f'kernel decompressed: {len(kernel)} bytes')
    hits = []
    start = 0
    while True:
        at = kernel.find(b'\x00\x01\x00\x00', start)
        if at < 0:
            break
        if looks_like_fw(kernel, at):
            hits.append(at)
        start = at + 1
    if not hits:
        raise SystemExit('no firmware found in this kernel')
    for at in hits:
        fw = kernel[at:at + FW_SIZE]
        out = DEV / 'fw-touch/nt36525b_fw.bin'
        out.parent.mkdir(parents=True, exist_ok=True)
        out.write_bytes(fw)
        print(f'firmware at kernel offset {at:#x}: version {fw[VER_OFF]:#x}, '
              f'type {fw[TYPE_OFF]:#x}, {len(fw)} bytes -> {out}')
        break


if __name__ == '__main__':
    main()
