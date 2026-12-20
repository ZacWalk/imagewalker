"""Retro 16-color four-square mark for ImageWalker 2.0, 2.2, 2.3 and 3.0, and the pictures its Setup shows."""

from __future__ import annotations

import math
import struct
import sys
from pathlib import Path
from typing import Sequence

sys.dont_write_bytecode = True
from iconlib import Canvas, Colour, generate

ROOT = Path(__file__).resolve().parents[1]
HEADER_PATH = ROOT / "Setup/installer-header.bmp"
WELCOME_PATH = ROOT / "Setup/installer-welcome.bmp"

# Classic Windows 16-color VGA palette entries used by the original icon.
BLACK: Colour = (0, 0, 0)
WHITE: Colour = (255, 255, 255)
GREEN: Colour = (0, 255, 0)
DARK_GREEN: Colour = (0, 128, 0)
CYAN: Colour = (0, 255, 255)
TEAL: Colour = (0, 128, 128)
RED: Colour = (255, 0, 0)
MAROON: Colour = (128, 0, 0)
YELLOW: Colour = (255, 255, 0)
OLIVE: Colour = (128, 128, 0)

PALETTE: frozenset[Colour] = frozenset((
    BLACK, WHITE, GREEN, DARK_GREEN, CYAN, TEAL, RED, MAROON, YELLOW, OLIVE,
))

BAYER4 = (
    (0, 8, 2, 10),
    (12, 4, 14, 6),
    (3, 11, 1, 9),
    (15, 7, 13, 5),
)


def _layout(size: int) -> tuple[int, int, int, tuple[tuple[int, int, Colour, Colour], ...]]:
    """Return (grid_dim, square_size, border_px, squares) for a target extent.

    Order is Top (Green), Right (Cyan), Bottom (Red), Left (Yellow), each with
    exact 4-fold rotational symmetry and a hollow transparent centre.
    """
    if size <= 16:
        return 16, 7, 1, (
            (5, 0, GREEN, DARK_GREEN), (9, 5, CYAN, TEAL),
            (4, 9, RED, MAROON), (0, 4, YELLOW, OLIVE),
        )
    if size <= 20:
        return 20, 9, 1, (
            (6, 0, GREEN, DARK_GREEN), (11, 6, CYAN, TEAL),
            (5, 11, RED, MAROON), (0, 5, YELLOW, OLIVE),
        )
    if size <= 24:
        return 24, 11, 1, (
            (7, 0, GREEN, DARK_GREEN), (13, 7, CYAN, TEAL),
            (6, 13, RED, MAROON), (0, 6, YELLOW, OLIVE),
        )
    if size <= 32:
        return 32, 14, 1, (
            (9, 0, GREEN, DARK_GREEN), (18, 9, CYAN, TEAL),
            (9, 18, RED, MAROON), (0, 9, YELLOW, OLIVE),
        )
    if size == 40:
        return 40, 18, 1, (
            (11, 0, GREEN, DARK_GREEN), (22, 11, CYAN, TEAL),
            (11, 22, RED, MAROON), (0, 11, YELLOW, OLIVE),
        )
    if size == 48:
        return 48, 21, 1, (
            (14, 0, GREEN, DARK_GREEN), (27, 14, CYAN, TEAL),
            (13, 27, RED, MAROON), (0, 13, YELLOW, OLIVE),
        )
    return 64, 28, 1, (
        (18, 0, GREEN, DARK_GREEN), (36, 18, CYAN, TEAL),
        (18, 36, RED, MAROON), (0, 18, YELLOW, OLIVE),
    )


def build_grid(size: int) -> tuple[int, list[list[Colour | None]]]:
    """Rasterise the retro 16-color pinwheel onto an exact pixel grid."""
    grid_dim, sq, border, squares = _layout(size)
    grid: list[list[Colour | None]] = [[None] * grid_dim for _ in range(grid_dim)]

    def shade(ix: int, iy: int, inner: int, bright: Colour, dark: Colour) -> Colour:
        max_d = 2 * (inner - 1)
        t = (ix + iy) / max_d if max_d else 0.5
        if inner <= 6:
            even = (ix + iy) % 2 == 0
            if t <= 0.32:
                return WHITE if even else bright
            if t <= 0.58:
                return bright
            return dark if even else bright
        if inner >= 16 and (ix == 0 or iy == 0) and t < 0.52:
            return WHITE
        threshold = (BAYER4[iy & 3][ix & 3] + 0.5) / 16.0
        if t < 0.43:
            return WHITE if threshold < 0.80 * (1.0 - t / 0.43) else bright
        if t < 0.55:
            return bright
        return dark if threshold < min(1.0, 0.12 + 0.88 * (t - 0.55) / 0.45) else bright

    def put_square(sx: int, sy: int, bright: Colour, dark: Colour, skip_red: bool = False) -> None:
        inner = sq - 2 * border
        rx, ry = bottom[0], bottom[1]
        for dy in range(sq):
            for dx in range(sq):
                gx, gy = sx + dx, sy + dy
                if skip_red and rx <= gx < rx + sq and ry <= gy < ry + sq:
                    continue
                if dx < border or dy < border or dx >= sq - border or dy >= sq - border:
                    grid[gy][gx] = BLACK
                else:
                    grid[gy][gx] = shade(dx - border, dy - border, inner, bright, dark)

    # Classic ImageWalker 1.0-2.2 overlap cycle: Yellow > Green > Cyan > Red > Yellow.
    top, right, bottom, left = squares
    put_square(*bottom)
    put_square(*right)
    put_square(*top)
    put_square(*left, skip_red=True)
    return grid_dim, grid


def draw(canvas: Canvas) -> None:
    """Four black-outlined 16-color dithered squares with cyclic pinwheel occlusion."""
    grid_dim, grid = build_grid(canvas.size)
    step = canvas.view / grid_dim
    for y, row in enumerate(grid):
        x = 0
        while x < grid_dim:
            colour = row[x]
            if colour is None:
                x += 1
                continue
            x2 = x + 1
            while x2 < grid_dim and row[x2] == colour:
                x2 += 1
            canvas.rect(x * step, y * step, (x2 - x) * step, step, colour)
            x = x2


OUTPUTS = {
    ROOT / "src2x/res/20/Res/ImageWalker.ico": 256,
    ROOT / "src2x/res/22/Res/ImageWalker.ico": 256,
    ROOT / "src2x/res/23/Res/ImageWalker.ico": 256,
    ROOT / "src30/Res/app-icon.bmp": 128,
    ROOT / "src30/Res/app-icon.png": 128,
    ROOT / "src30/Res/app-icon.icns": 512,
}

# The photographs Setup's welcome page lists above the mark, as ImageWalker's rows of thumbnails show them: each
# row's pictures, wide or tall, coloured from the mark's own squares.
PHOTO_ROWS: tuple[tuple[tuple[float, Colour, Colour], ...], ...] = (
    ((1.5, GREEN, DARK_GREEN), (0.75, CYAN, TEAL), (1.33, YELLOW, OLIVE)),
    ((1.0, RED, MAROON), (1.5, CYAN, TEAL), (0.8, GREEN, DARK_GREEN)),
    ((1.33, YELLOW, OLIVE), (1.25, RED, MAROON), (0.75, CYAN, TEAL)),
    ((0.75, GREEN, DARK_GREEN), (1.5, YELLOW, OLIVE), (1.2, RED, MAROON)),
)
SELECTED_PHOTO = 4
HIGHLIGHT: Colour = (0, 120, 215)


def _mix(a: Sequence[float], b: Sequence[float], t: float) -> list[float]:
    return [x + (y - x) * t for x, y in zip(a, b)]


def _mark(size: int) -> bytes:
    canvas = Canvas(size)
    draw(canvas)
    return canvas.rgba()


def _over(ground: list[float], rgba: bytes, offset: int) -> list[float]:
    return _mix(ground, rgba[offset:offset + 3], rgba[offset + 3] / 255.0)


def _bmp24(width: int, height: int, rgb: bytes) -> bytes:
    """An uncompressed 24-bit bitmap, stored bottom up, as NSIS's pages show one."""
    stride = (width * 3 + 3) & ~3
    pixels = bytearray()
    for y in reversed(range(height)):
        row = rgb[y * width * 3:(y + 1) * width * 3]
        bgr = bytearray(row)
        bgr[0::3], bgr[2::3] = row[2::3], row[0::3]
        pixels += bgr + bytes(stride - width * 3)
    header = struct.pack("<IiiHHIIiiII", 40, width, height, 1, 24, 0, len(pixels), 2835, 2835, 0, 0)
    return struct.pack("<2sIHHI", b"BM", 54 + len(pixels), 0, 0, 54) + header + bytes(pixels)


def installer_header() -> bytes:
    """The header of Setup's inner pages: the mark at its right, on the pages' white."""
    width, height, side = 150, 57, 48
    mark = _mark(side)
    left, top = width - side - 6, (height - side) // 2
    rgb = bytearray()
    for y in range(height):
        for x in range(width):
            pixel = [255.0, 255.0, 255.0]
            if left <= x < left + side and top <= y < top + side:
                pixel = _over(pixel, mark, ((y - top) * side + x - left) * 4)
            rgb += bytes(round(c) for c in pixel)
    return _bmp24(width, height, bytes(rgb))


def _photo(x: int, y: int, tile: tuple[int, int, int, int, Colour, Colour, int]) -> list[float]:
    """A picture in a thumbnail: a sky lightening to its horizon over rolling ground, and a sun in every other."""
    x0, y0, x1, y1, bright, dark, index = tile
    u, v = (x - x0 + 0.5) / (x1 - x0), (y - y0 + 0.5) / (y1 - y0)
    horizon = 0.6 + 0.09 * math.sin(u * 5.0 + index * 1.7)
    if v < horizon:
        sky = _mix(_mix(bright, (255, 255, 255), 0.45), (24, 30, 44), 0.4)
        pixel = _mix(sky, _mix(bright, (255, 255, 255), 0.7), v / horizon * 0.6)
        if index % 2 == 0 and math.hypot((u - 0.72) * (x1 - x0), (v - 0.3) * (y1 - y0)) < 3.2:
            pixel = _mix(pixel, (255, 248, 214), 0.9)
        return pixel
    # Nearer ground is darker; a second ridge, further off, is lighter.
    ridge = horizon + 0.12 + 0.05 * math.sin(u * 9.0 + index)
    far = v < ridge
    return _mix(_mix(dark, (0, 0, 0), 0.05 if far else 0.3), bright, 0.3 if far else (1.0 - v) * 0.25)


def installer_welcome() -> bytes:
    """The welcome and finish pages' panel: rows of photographs as ImageWalker lists them, one selected, over the
    mark lit from behind, on the dark look's ground."""
    width, height = 164, 314
    top_colour, bottom_colour, glow_colour = (54, 56, 61), (21, 22, 25), (255, 250, 230)
    margin, gap, row_height, first_row = 12, 4, 25, 14
    tiles: list[tuple[int, int, int, int, Colour, Colour, int]] = []
    rows: list[int] = []
    for r, row in enumerate(PHOTO_ROWS):
        y0 = first_row + r * (row_height + gap)
        span = width - 2 * margin - gap * (len(row) - 1)
        total = sum(aspect for aspect, _, _ in row)
        x = float(margin)
        for aspect, bright, dark in row:
            w = span * aspect / total
            tiles.append((round(x), y0, round(x + w), y0 + row_height, bright, dark, len(tiles)))
            rows.append(r)
            x += w + gap
    side = 128
    mark = _mark(side)
    mark_left, mark_top = (width - side) // 2, height - side - 28
    glow_x, glow_y = mark_left + side / 2, mark_top + side / 2
    sx0, sy0, sx1, sy1 = tiles[SELECTED_PHOTO][:4]
    rgb = bytearray()
    for y in range(height):
        ground = _mix(top_colour, bottom_colour, y / (height - 1))
        for x in range(width):
            pixel = list(ground)
            if sx0 - 2 <= x < sx1 + 2 and sy0 - 2 <= y < sy1 + 2:
                pixel = _mix(pixel, HIGHLIGHT, 0.9)
            for tile, r in zip(tiles, rows):
                if tile[0] <= x < tile[2] and tile[1] <= y < tile[3]:
                    # A thumbnail's thin frame, and rows fading towards the mark, so it stands out under them.
                    edge = x in (tile[0], tile[2] - 1) or y in (tile[1], tile[3] - 1)
                    photo = _mix(_photo(x, y, tile), (0, 0, 0), 0.35) if edge else _photo(x, y, tile)
                    pixel = _mix(pixel, photo, 0.94 - 0.16 * r)
            glow = max(0.0, 1.0 - math.hypot(x - glow_x, y - glow_y) / 112.0)
            pixel = _mix(pixel, glow_colour, 0.5 * glow * glow)
            if mark_left <= x < mark_left + side and mark_top <= y < mark_top + side:
                pixel = _over(pixel, mark, ((y - mark_top) * side + x - mark_left) * 4)
            rgb += bytes(min(255, max(0, round(c))) for c in pixel)
    return _bmp24(width, height, bytes(rgb))


def _sync(path: Path, expected: bytes, check: bool) -> int:
    current = path.read_bytes() if path.exists() else None
    if current == expected:
        return 0
    if check:
        print(f"STALE: {path}")
        return 1
    path.write_bytes(expected)
    return 0


if __name__ == "__main__":
    # The ICOs are the Windows icons for 2.0, 2.2, 2.3 and 3.0; ICNS is 3.0's macOS bundle icon
    # and the 32-bit BMP is 3.0's title bar logo and X11 icon.
    status = generate(draw, ROOT / "src30/Res/ImageWalker.ico", OUTPUTS)
    # Setup's pictures are made with the application's resources, never in place of one asked for.
    arguments = sys.argv[1:]
    if not any(a in ("--output", "--variant") or a.startswith(("--output=", "--variant=")) for a in arguments):
        check = "--check" in arguments
        status |= _sync(HEADER_PATH, installer_header(), check)
        status |= _sync(WELCOME_PATH, installer_welcome(), check)
    raise SystemExit(status)
