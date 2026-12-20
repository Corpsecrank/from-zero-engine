"""Bakes font.sdf, the engine's text: printable ASCII from Noto Sans as a signed distance field
(Green, "Improved Alpha-Tested Magnification for Vector Textures and Special Effects", Valve 2007).
Each atlas byte is the distance to the glyph's edge, 128 on it, so one small atlas draws sharp
text at any size. A development tool, run once; the engine only reads its output.

    python3 font_bake.py /usr/share/fonts/truetype/noto/NotoSans-Regular.ttf

font.sdf, all little-endian:
    u32 'SDF1', atlas width, atlas height, glyph count, first character
    f32 size (pixels the metrics are in), line height, ascent, spread (pixels of distance from 0 to 255)
    per glyph: f32 advance, x and y of the quad's top-left from the pen on the baseline, width, height;
               u32 atlas x, atlas y
    the atlas, one byte a texel, rows top first
"""
import struct
import sys

import numpy as np
from PIL import Image, ImageDraw, ImageFont

SIZE = 48          # pixels an em, the size the atlas is drawn at
SPREAD = 6         # pixels of distance the field covers either side of the edge
OVERSAMPLE = 4     # glyphs are drawn this much larger, then measured
FIRST, LAST = 32, 126
COLUMNS = 16


def distance_field(path):
    small = ImageFont.truetype(path, SIZE)
    large = ImageFont.truetype(path, SIZE * OVERSAMPLE)
    ascent, descent = small.getmetrics()
    glyphs = []
    for code in range(FIRST, LAST + 1):
        character = chr(code)
        left, top, right, bottom = small.getbbox(character, anchor="ls")
        if right <= left:   # the space: nothing to draw
            left = top = right = bottom = 0
        width, height = right - left + 2 * SPREAD, bottom - top + 2 * SPREAD
        # Inside or outside at each oversampled texel, then each output texel's distance to the
        # nearest edge texel: brute force, a few seconds for 95 glyphs.
        image = Image.new("L", (width * OVERSAMPLE, height * OVERSAMPLE), 0)
        ImageDraw.Draw(image).text(((SPREAD - left) * OVERSAMPLE, (SPREAD - top) * OVERSAMPLE), character, font=large, fill=255, anchor="ls")
        inside = np.asarray(image) >= 128
        edge = inside & ~(np.roll(inside, 1, 0) & np.roll(inside, -1, 0) & np.roll(inside, 1, 1) & np.roll(inside, -1, 1))
        edge_y, edge_x = np.nonzero(edge)
        centres = (np.arange(width) + 0.5) * OVERSAMPLE, (np.arange(height) + 0.5) * OVERSAMPLE
        field = np.zeros((height, width), np.uint8)
        if len(edge_x):
            grid_x, grid_y = np.meshgrid(*centres)
            distance = np.full(grid_x.shape, 1e9)
            for start in range(0, len(edge_x), 4096):   # in batches, to bound memory
                dx = grid_x[..., None] - edge_x[start:start + 4096]
                dy = grid_y[..., None] - edge_y[start:start + 4096]
                distance = np.minimum(distance, np.sqrt(dx * dx + dy * dy).min(axis=2))
            distance /= OVERSAMPLE
            sample = inside[(centres[1].astype(int))[:, None], (centres[0].astype(int))[None, :]]
            signed = np.where(sample, distance, -distance)
            field = np.clip(128 + signed * (127 / SPREAD), 0, 255).astype(np.uint8)
        glyphs.append((small.getlength(character), left - SPREAD, top - SPREAD, width, height, field))
    return glyphs, ascent + descent, ascent


def main():
    glyphs, line_height, ascent = distance_field(sys.argv[1])
    cell_width = max(g[3] for g in glyphs)
    cell_height = max(g[4] for g in glyphs)
    rows = (len(glyphs) + COLUMNS - 1) // COLUMNS
    atlas = np.zeros((rows * cell_height, COLUMNS * cell_width), np.uint8)
    records = b""
    for i, (advance, x, y, width, height, field) in enumerate(glyphs):
        atlas_x, atlas_y = (i % COLUMNS) * cell_width, (i // COLUMNS) * cell_height
        atlas[atlas_y:atlas_y + height, atlas_x:atlas_x + width] = field
        records += struct.pack("<5f2I", advance, x, y, width, height, atlas_x, atlas_y)
    header = struct.pack("<4s4I4f", b"SDF1", atlas.shape[1], atlas.shape[0], len(glyphs), FIRST,
                         SIZE, line_height, ascent, SPREAD)
    with open("font.sdf", "wb") as out:
        out.write(header + records + atlas.tobytes())
    print(f"font.sdf: {len(glyphs)} glyphs, atlas {atlas.shape[1]}x{atlas.shape[0]}, {len(header + records) + atlas.size} bytes")


main()
