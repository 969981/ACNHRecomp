#!/usr/bin/env python3
"""A picture as one of the game's icon files, for phone.app's icon and ui.texture.

Usage: python modkit/tools/icon.py <picture> <the game's romfs folder> <mod folder> <name>

Writes <mod folder>/romfs/Model/Layout_<name>.Nin_NX_NVN.zs: the game's file of one of its icons, with the picture (made
128x128) as BC3 in place of the ASTC one, whose blocks are as many and as large. A 512x512 picture stays that size, in
one of the game's 512x512 files. Needs Pillow 11.2+ and zstandard.
"""
import io
import os
import struct
import sys

import zstandard
from PIL import Image

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "tools", "maxwell"))
import bntx  # noqa: E402

TEMPLATES = {128: "Layout_NpcIcon_cat23.Nin_NX_NVN.zs", 512: "Layout_Audio_mjk_Ballad.Nin_NX_NVN.zs"}
BLOCK = 16
BC3_SRGB = 0x1C06


def alpha_block(values):
    """A BC3 block's alpha (its first 8 bytes) of 16 values: the closer of its two ways, 8 steps from the most to the
    least, or 6 steps between the least and most of those that are not 0 or 255, with 0 and 255"""
    def ways():
        high, low = max(values), min(values)
        yield high, low, [high, low] + [((7 - i) * high + i * low) // 7 for i in range(1, 7)]
        inner = [v for v in values if 0 < v < 255] or [0]
        low, high = min(inner), max(inner)
        yield low, high, [low, high] + [((5 - i) * low + i * high) // 5 for i in range(1, 5)] + [0, 255]

    best = None
    for first, second, palette in ways():
        picks = [min(range(8), key=lambda i: abs(palette[i] - v)) for v in values]
        error = sum(abs(palette[i] - v) for i, v in zip(picks, values))
        if best is None or error < best[0]:
            best = error, first, second, picks
    _, first, second, picks = best
    bits = sum(pick << 3 * i for i, pick in enumerate(picks))
    return bytes([first, second]) + bits.to_bytes(6, "little")


def blocks_of(picture, size):
    """The BC3 blocks of a picture, a row after another: Pillow's colors, our alpha, which Pillow's is far from at a
    soft edge"""
    picture = picture.convert("RGBA").resize((size, size), Image.LANCZOS)
    made = io.BytesIO()
    picture.save(made, "DDS", pixel_format="DXT5")
    blocks = bytearray(made.getvalue()[128:128 + size // 4 * (size // 4) * BLOCK])
    alpha = picture.getchannel("A").tobytes()
    for y in range(size // 4):
        for x in range(size // 4):
            values = [alpha[(y * 4 + j) * size + x * 4 + i] for j in range(4) for i in range(4)]
            at = (y * (size // 4) + x) * BLOCK
            blocks[at:at + 8] = alpha_block(values)
    return bytes(blocks)


def tiled(blocks, size, gobs):
    """As the GPU has them (block-linear, docs/nvn/TILING.md), `gobs` high a block: as high as the texture, in the game's files"""
    across = size // 4
    assert across == 8 * gobs
    out = bytearray(len(blocks))
    for y in range(across):
        for x in range(across):
            byte = x * BLOCK
            at = byte // 64 * gobs * 512 + y // 8 * 512
            at += (byte % 64 // 32) << 8 | (y % 8 // 2) << 6 | (byte % 32 // 16) << 5 | (y % 2) << 4
            out[at:at + BLOCK] = blocks[(y * across + x) * BLOCK:][:BLOCK]
    return out


def main():
    if len(sys.argv) != 5:
        sys.exit(__doc__)
    picture, romfs, mod, name = sys.argv[1:]
    picture = Image.open(picture)
    size = 512 if picture.size == (512, 512) else 128
    texture, = bntx.find_textures(os.path.join(romfs, "Model", TEMPLATES[size]))
    gobs = 1 << texture.block_height_log2
    if (texture.width, texture.height, texture.levels, 8 * gobs) != (size, size, 1, size // 4):
        sys.exit(f"{TEMPLATES[size]} is not the game's")
    data = bytearray(texture.data)
    start = texture.mip_offsets[0]
    data[start:start + texture.image_size] = tiled(blocks_of(picture, size), size, gobs)
    struct.pack_into("<I", data, bytes(data).index(b"BRTI") + 0x1C, BC3_SRGB)
    path = os.path.join(mod, "romfs", "Model", f"Layout_{name}.Nin_NX_NVN.zs")
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "wb") as f:
        f.write(zstandard.ZstdCompressor(level=19).compress(bytes(data)))
    print(path)


if __name__ == "__main__":
    main()
