"""Retro 16-color icon checks for ImageWalker 2.x/3.0 and frozen historical icon assets."""

import hashlib
import subprocess
import sys
import unittest
from pathlib import Path

sys.dont_write_bytecode = True
from generate_icon import PALETTE, draw
from iconlib import ICON_SIZES, Canvas

ROOT = Path(__file__).resolve().parents[1]
LEGACY = {
    "res-extra/ArtMate.ico": "5b7070cac0bd1506a381331f169679512d9aeb9d32183287b2bedf176a790525",
    "res-extra/Includes.ico": "ced15a06d70196e940517967fa77ff3d82eab777ba468a338bbb68a43e7fe909",
    "res-extra/ico00001.ico": "7c78323435016bbc6a17cf760f72d8aef262243d3953c37c5c8da0c160613c49",
    "res-extra/icon1.ico": "c2dae53bff95f142d0a4d3a6ad99cffa8809b3a0413c0946864db46ea1b7a430",
    "res-extra/idr_main.ico": "c4b04430a04116d17d91f6c1606c67c5ab17365482fbb8a89fd3a8f6f0097809",
    "src10/res/imagewalker.ico": "7c78323435016bbc6a17cf760f72d8aef262243d3953c37c5c8da0c160613c49",
    "src2x/res/20/Res/default_file.ico": "8a90ba49f79b8c9a555b6097dba96aecee14811ef97c54b3f0141fca405d87cb",
    "src2x/res/20/Res/folder.ico": "7679f904b1697db40248c57a66b9895912024f38efcc4db848b80d1b90cc953f",
    "src2x/res/22/Res/default_file.ico": "8a90ba49f79b8c9a555b6097dba96aecee14811ef97c54b3f0141fca405d87cb",
    "src2x/res/22/Res/folder.ico": "7679f904b1697db40248c57a66b9895912024f38efcc4db848b80d1b90cc953f",
    "src2x/res/23/Res/default_file.ico": "8a90ba49f79b8c9a555b6097dba96aecee14811ef97c54b3f0141fca405d87cb",
    "src2x/res/23/Res/folder.ico": "7679f904b1697db40248c57a66b9895912024f38efcc4db848b80d1b90cc953f",
}


class IconTests(unittest.TestCase):
    def test_legacy_icons_are_unchanged(self) -> None:
        for name, expected in LEGACY.items():
            with self.subTest(asset=name):
                self.assertEqual(expected, hashlib.sha256((ROOT / name).read_bytes()).hexdigest())

    def test_generated_icons_are_up_to_date(self) -> None:
        result = subprocess.run(
            [sys.executable, str(ROOT / "tools/generate_icon.py"), "--check"],
            capture_output=True, text=True, check=False,
        )
        self.assertEqual(0, result.returncode, result.stdout + result.stderr)

    def test_setup_shows_the_mark_on_its_pages(self) -> None:
        import struct
        from generate_icon import HEADER_PATH, WELCOME_PATH

        for path, size in ((HEADER_PATH, (150, 57)), (WELCOME_PATH, (164, 314))):
            data = path.read_bytes()
            with self.subTest(picture=path.name):
                self.assertEqual(size, struct.unpack_from("<ii", data, 18))
                self.assertEqual(24, struct.unpack_from("<H", data, 28)[0])
        header = HEADER_PATH.read_bytes()
        stride = (150 * 3 + 3) & ~3

        def colour(x: int, y: int) -> tuple[int, ...]:
            offset = 54 + (56 - y) * stride + x * 3
            return tuple(reversed(header[offset:offset + 3]))

        self.assertEqual((255, 255, 255), colour(10, 28), "the header's left is the pages' white")
        self.assertIn(colour(150 - 6 - 24, 4 + 10), PALETTE, "the mark sits at its right")
        script = (ROOT / "Setup/ImageWalker.nsi").read_text(encoding="utf-8")
        for name in ("installer-header.bmp", "installer-welcome.bmp", r"..\src30\Res\ImageWalker.ico"):
            self.assertIn(name, script)

    def test_all_four_overlaps_form_classic_cycle_at_desktop_sizes(self) -> None:
        # Classic cycle: Yellow covers Green (TL), Green covers Cyan (TR),
        # Cyan covers Red (BR), Red covers Yellow (BL).
        yellow = {(255, 255, 0), (128, 128, 0)}
        green = {(0, 255, 0), (0, 128, 0)}
        cyan = {(0, 255, 255), (0, 128, 128)}
        red = {(255, 0, 0), (128, 0, 0)}
        from generate_icon import _layout

        for size in ICON_SIZES:
            canvas = Canvas(size)
            draw(canvas)
            pixels = canvas.rgba()
            grid_dim, sq, _, squares = _layout(size)
            top, right, bottom, left = squares

            def overlap_colours(a: tuple[int, int, tuple[int, int, int], tuple[int, int, int]],
                                b: tuple[int, int, tuple[int, int, int], tuple[int, int, int]]) -> set[tuple[int, int, int]]:
                gx0, gy0 = max(a[0], b[0]), max(a[1], b[1])
                gx1, gy1 = min(a[0] + sq, b[0] + sq), min(a[1] + sq, b[1] + sq)
                x0, y0 = gx0 * size // grid_dim, gy0 * size // grid_dim
                x1, y1 = gx1 * size // grid_dim, gy1 * size // grid_dim
                found = set()
                for y in range(y0, y1):
                    for x in range(x0, x1):
                        o = (y * size + x) * 4
                        if pixels[o + 3] == 255:
                            found.add(tuple(pixels[o:o + 3]))
                return found

            with self.subTest(size=size):
                for corner, a, b, winner, loser in (
                    ("TL", left, top, yellow, green),
                    ("TR", top, right, green, cyan),
                    ("BR", right, bottom, cyan, red),
                    ("BL", bottom, left, red, yellow),
                ):
                    seen = overlap_colours(a, b)
                    self.assertTrue(seen & winner, f"{corner} missing winner colours, got {seen}")
                    self.assertFalse(seen & loser, f"{corner} leaked loser colours, got {seen}")

    def test_all_ico_sizes_use_only_vga_palette_with_crisp_alpha(self) -> None:
        for size in ICON_SIZES:
            canvas = Canvas(size)
            draw(canvas)
            pixels = canvas.rgba()
            with self.subTest(size=size):
                for offset in range(0, len(pixels), 4):
                    alpha = pixels[offset + 3]
                    self.assertIn(alpha, (0, 255))
                    if alpha == 255:
                        self.assertIn(tuple(pixels[offset:offset + 3]), PALETTE)

    def test_centre_and_corners_remain_transparent(self) -> None:
        for size in ICON_SIZES:
            canvas = Canvas(size)
            draw(canvas)
            pixels = canvas.rgba()
            mid = size // 2
            with self.subTest(size=size):
                for x, y in ((0, 0), (size - 1, 0), (0, size - 1), (size - 1, size - 1), (mid, mid), (mid - 1, mid - 1)):
                    self.assertEqual(0, pixels[(y * size + x) * 4 + 3])

    def test_resources_equal_ignores_zlib_stream_differences_only(self) -> None:
        import struct
        import zlib
        from iconlib import ico, icns, png, resources_equal

        canvas = Canvas(256)
        draw(canvas)
        rgba = canvas.rgba()
        rows = b"".join(b"\0" + rgba[y * 256 * 4:(y + 1) * 256 * 4] for y in range(256))

        def png_with_level(level: int) -> bytes:
            def chunk(kind: bytes, data: bytes) -> bytes:
                return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))
            return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">2I5B", 256, 256, 8, 6, 0, 0, 0))
                    + chunk(b"IDAT", zlib.compress(rows, level)) + chunk(b"IEND", b""))

        p1, p9 = png_with_level(1), png_with_level(9)
        self.assertNotEqual(p1, p9)
        self.assertTrue(resources_equal(".png", p1, p9))

        mutated = bytearray(rgba)
        mutated[0] ^= 0xFF
        self.assertFalse(resources_equal(".png", png(256, bytes(mutated)), p9))
        self.assertFalse(resources_equal(".ico", ico({256: bytes(mutated)}), ico({256: rgba})))
        self.assertFalse(resources_equal(".icns", icns({256: bytes(mutated)}), icns({256: rgba})))


if __name__ == "__main__":
    unittest.main()
