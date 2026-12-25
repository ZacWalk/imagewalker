#!/usr/bin/env python3
# Purpose: Drives ImageWalker 3.0's agent session (-mcp), served by libdesktop's agent host, end to end over its pipes
# as an MCP client does: a command line it refuses and a tier it does not know, the handshake, the tools a session
# withholds until its client grants them, the window's state, views and selection, commands refused without write, the
# bars' controls and the mode bar, the main menu opened and chosen from, folders opened and left, the Options dialog
# cancelled, and the Convert task read and set through its panel. A second session, which may write and take pictures,
# works the controls as a user does - a breadcrumb's subfolders, the mode bar, the Options button - converts a photo,
# reads back the file it wrote, takes a screenshot and reads the log. Each session draws its window out of sight and
# starts from the settings in a profile of its own. Give the program's path: CTest runs it against the program it built.

import base64
import json
import math
import os
import queue
import shutil
import struct
import subprocess
import sys
import tempfile
import threading
import time
import wave
import zlib


def png_chunk(kind, data):
    body = kind + data
    return struct.pack(">I", len(data)) + body + struct.pack(">I", zlib.crc32(body) & 0xFFFFFFFF)


def write_png(path, width, height, colour, xmp=None, exif_xmp=None):
    """A small photograph-sized picture, made without an imaging library."""
    rows = b"".join(b"\x00" + bytes(colour) * width for _ in range(height))
    header = struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0)
    metadata = png_chunk(b"iTXt", b"XML:com.adobe.xmp\x00\x00\x00\x00\x00" + xmp.encode("utf-8")) if xmp else b""
    if exif_xmp:
        packet = exif_xmp.encode("utf-8")
        tiff = b"II" + struct.pack("<HIHHHII", 42, 8, 1, 700, 1, len(packet), 26) + struct.pack("<I", 0)
        metadata += png_chunk(b"eXIf", tiff + packet)
    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n" + png_chunk(b"IHDR", header) + metadata +
                png_chunk(b"IDAT", zlib.compress(rows)) + png_chunk(b"IEND", b""))


def picture_pixels(raw):
    from mcp_client import _unfilter, png_chunks

    chunks = png_chunks(raw)
    header = next(data for kind, data in chunks if kind == b"IHDR")
    width, height, depth, colour, _, _, interlace = struct.unpack(">IIBBBBB", header)
    if depth != 8 or colour not in (2, 6) or interlace:
        raise ValueError(f"unexpected screenshot format: {depth=}, {colour=}, {interlace=}")
    stride = 3 if colour == 2 else 4
    pixels = _unfilter(zlib.decompress(b"".join(data for kind, data in chunks if kind == b"IDAT")),
                       height, width * stride, stride)
    return width, height, stride, pixels


def picture_colours(raw, x_start, x_end):
    width, height, stride, pixels = picture_pixels(raw)
    colours = set()
    for y in range(height // 12, height * 8 // 10, 4):
        for x in range(int(width * x_start), int(width * x_end), 4):
            i = (y * width + x) * stride
            r, g, b = pixels[i:i + 3]
            if r > 150 and r > g + 100 and r > b + 100:
                colours.add("red")
            elif g > 110 and g > r + 80 and g > b + 80:
                colours.add("green")
            elif b > 150 and b > r + 100 and b > g + 100:
                colours.add("blue")
    return colours


def styled_cue_in_upper_picture(raw):
    width, height, stride, pixels = picture_pixels(raw)
    red_rows, cyan_rows = set(), set()
    for y in range(height):
        for x in range(width // 4, 3 * width // 4):
            i = (y * width + x) * stride
            r, g, b = pixels[i:i + 3]
            if r > 150 and r > max(g, b) + 100:
                red_rows.add(y)
            elif min(g, b) > 125 and abs(g - b) <= 3 and min(g, b) > r + 100:
                cyan_rows.add(y)
    return bool(red_rows and cyan_rows and
                min(red_rows) <= min(cyan_rows) <= max(cyan_rows) < (min(red_rows) + max(red_rows)) / 2)


def plain_cue_in_picture(raw):
    width, height, stride, pixels = picture_pixels(raw)
    for y in range(height):
        row = pixels[y * width * stride:(y + 1) * width * stride]
        red = [x for x in range(0, len(row), stride) if row[x:x + 3] == bytes((210, 40, 40))]
        if red and any(min(row[x:x + 3]) > 185 for x in range(red[0], red[-1], stride)):
            return True
    return False


def write_video_fixture(path, seconds, change_at, final_colour):
    def chunk(kind, data):
        return kind + struct.pack("<I", len(data)) + data + b"\0" * (len(data) % 2)

    width, height, fps = 64, 48, 8
    frame_bytes = width * height * 3
    count = seconds * fps
    avih = struct.pack("<14I", 1000000 // fps, frame_bytes * fps, 0, 0x10, count, 0, 1,
                       frame_bytes, width, height, 0, 0, 0, 0)
    strh = struct.pack("<4s4sIHH8I4h", b"vids", b"DIB ", 0, 0, 0, 0, 1, fps, 0, count,
                       frame_bytes, 0xFFFFFFFF, 0, 0, 0, width, height)
    strf = struct.pack("<IiiHHIIiiII", 40, width, height, 1, 24, 0, frame_bytes, 0, 0, 0, 0)
    hdrl = chunk(b"LIST", b"hdrl" + chunk(b"avih", avih) +
                 chunk(b"LIST", b"strl" + chunk(b"strh", strh) + chunk(b"strf", strf)))
    start = chunk(b"00db", bytes((40, 40, 210)) * (width * height))
    end = chunk(b"00db", bytes(reversed(final_colour)) * (width * height))
    index = b"".join(struct.pack("<4sIII", b"00db", 0x10, 4 + i * len(start), frame_bytes)
                     for i in range(count))
    first = int(change_at * fps)
    with open(path, "wb") as f:
        f.write(chunk(b"RIFF", b"AVI " + hdrl + chunk(b"LIST", b"movi" + start * first + end * (count - first)) +
                      chunk(b"idx1", index)))


def write_picture_subtitle(path):
    def segment(time, kind, data=b""):
        return struct.pack(">2sIIBH", b"PG", time * 90000, 0, kind, len(data)) + data

    # A green rectangle on a 64x48 canvas, visible from one to three seconds.
    rle = (b"\x01" * 24 + b"\0\0") * 8
    bitmap = b"\0\0\0\xc0" + (len(rle) + 4).to_bytes(3, "big") + struct.pack(">HH", 24, 8) + rle
    start = struct.pack(">HHBHBBBB", 64, 48, 0x10, 0, 0x80, 0, 0, 1)
    clear = struct.pack(">HHBHBBBB", 64, 48, 0x10, 1, 0, 0, 0, 0)
    with open(path, "wb") as f:
        f.write(segment(1, 0x16, start + struct.pack(">HBBHH", 0, 0, 0, 16, 26)) +
                segment(1, 0x17, struct.pack(">BBHHHH", 1, 0, 0, 0, 64, 48)) +
                segment(1, 0x14, bytes((0, 0, 1, 145, 34, 54, 255))) +
                segment(1, 0x15, bitmap) + segment(1, 0x80) +
                segment(3, 0x16, clear) + segment(3, 0x80))


class Session:
    def __init__(self, arguments, stderr_path):
        self._stderr = open(stderr_path, "w", encoding="utf-8", errors="replace")
        self.process = subprocess.Popen(arguments, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=self._stderr)
        self._lines = queue.Queue()
        self._next = 1
        threading.Thread(target=self._read, daemon=True).start()

    def _read(self):
        for raw in self.process.stdout:
            self._lines.put(raw.decode("utf-8", errors="replace").rstrip("\r\n"))
        self._lines.put(None)

    def send(self, message):
        self.process.stdin.write((json.dumps(message) + "\n").encode("utf-8"))
        self.process.stdin.flush()

    def request(self, method, params=None, timeout=120):
        request_id = self._next
        self._next += 1
        self.send({"jsonrpc": "2.0", "id": request_id, "method": method, "params": params or {}})
        deadline = time.monotonic() + timeout
        while True:
            remaining = deadline - time.monotonic()
            if remaining <= 0:
                raise AssertionError(f"{method}: no answer in {timeout} s")
            line = self._lines.get(timeout=remaining)
            if line is None:
                raise AssertionError(f"{method}: the session ended without answering")
            try:
                message = json.loads(line)
            except json.JSONDecodeError:
                continue
            if message.get("id") == request_id:
                return message

    def start(self):
        answer = self.request("initialize", {"protocolVersion": "2025-06-18", "capabilities": {},
                                             "clientInfo": {"name": "iw30-mcp-test", "version": "1"}})
        self.send({"jsonrpc": "2.0", "method": "notifications/initialized"})
        return answer

    def call(self, name, arguments=None, timeout=120):
        """The tool's result: its structured content where it has some, else its text, and whether it failed."""
        answer = self.request("tools/call", {"name": name, "arguments": arguments or {}}, timeout)
        if "error" in answer:
            return {"error": answer["error"].get("message", "")}, True
        result = answer["result"]
        return result, bool(result.get("isError"))

    def idle(self, seconds=60):
        """Waits for the window to settle, then answers with what it shows."""
        self.call("wait_until_idle", {"timeout_s": seconds}, timeout=seconds + 30)
        return structured(self.call("ui_state")[0])

    def control_ids(self, scope):
        controls, _ = self.call("ui_controls", {"scope": scope})
        return [c["id"] for c in structured(controls).get("controls", [])]

    def tools(self):
        return [t["name"] for t in self.request("tools/list").get("result", {}).get("tools", [])]

    def close(self, timeout=60):
        try:
            self.process.stdin.close()
        except OSError:
            pass
        try:
            return self.process.wait(timeout=timeout)
        finally:
            self._stderr.close()


def text_of(result):
    return "\n".join(c.get("text", "") for c in result.get("content", []) if c.get("type") == "text")


def structured(result):
    return result.get("structuredContent", {})


def menu_rows(answer):
    """The rows of the open menu's first level an answer shows, and the buttons of its rows of buttons, by text."""
    menu = structured(answer).get("menu") or {}
    levels = menu.get("levels") or [{}]
    texts = []
    for row in levels[0].get("rows", []):
        if "text" in row:
            texts.append(row["text"])
        texts += [cell.get("text") for cell in row.get("buttons", [])]
    return texts


def same_path(a, b):
    return os.path.normcase(os.path.normpath(a or "")) == os.path.normcase(os.path.normpath(b or ""))


class Checks:
    def __init__(self):
        self.failures = 0
        self.total = 0

    def check(self, condition, message):
        self.total += 1
        if condition:
            print(f"  ok   {message}")
        else:
            self.failures += 1
            print(f"  FAIL {message}")
        return condition


def check_playback(exe, work, checks):
    media = os.path.join(work, "Playback")
    os.makedirs(media)
    write_video_fixture(os.path.join(media, "a-short.avi"), 4, 3.5, (40, 190, 40))
    write_video_fixture(os.path.join(media, "b-long.avi"), 8, 5, (40, 40, 210))
    with open(os.path.join(media, "b-long.en.forced.srt"), "w", encoding="utf-8") as f:
        f.write("1\n00:00:01,000 --> 00:00:03,000\nPlayback cue\n")
    write_picture_subtitle(os.path.join(media, "b-long.sup"))
    with open(os.path.join(media, "b-long.es.ass"), "w", encoding="utf-8") as f:
        f.write("[Script Info]\nScriptType: v4.00+\nPlayResX: 64\nPlayResY: 48\n"
                "[V4+ Styles]\nFormat: Name, Fontname, Fontsize, PrimaryColour, SecondaryColour, "
                "OutlineColour, BackColour, Bold, Italic, Underline, StrikeOut, ScaleX, ScaleY, "
                "Spacing, Angle, BorderStyle, Outline, Shadow, Alignment, MarginL, MarginR, MarginV, Encoding\n"
                "Style: Default,Arial,12,&H00FFFF00,&H00000000,&H00000000,&H00000000,"
                "-1,0,0,0,100,100,0,0,1,1,0,8,0,0,0,1\n"
                "[Events]\nFormat: Layer, Start, End, Style, Name, MarginL, MarginR, MarginV, Effect, Text\n"
                "Dialogue: 0,0:00:01.00,0:00:03.00,Default,,0,0,0,,{\\an8\\pos(32,7)}Cue\n")
    with wave.open(os.path.join(media, "tone.wav"), "wb") as f:
        rate = 22050
        f.setparams((2, 2, rate, 0, "NONE", "not compressed"))
        f.writeframes(b"".join(struct.pack("<hh", int(math.sin(i * math.tau * 440 / rate) * 26000),
                                           int(math.sin(i * math.tau * 880 / rate) * 26000))
                               for i in range(rate)) * 8)

    session = Session([exe, "-mcp", "-mcp-allow:write,capture", "-profile:" + os.path.join(work, "profile-playback"),
                       media], os.path.join(work, "playback.stderr.txt"))
    try:
        session.start()
        session.idle()

        def nodes():
            return structured(session.call("snapshot", {"view": "items"})[0]).get("nodes", [])

        def wait_state(predicate):
            for _ in range(24):
                state = structured(session.call("ui_state", {})[0])
                if predicate(state):
                    return state
                time.sleep(0.1)
            return state

        def seek(value):
            slider = next((n for n in nodes() if n.get("role") == "slider"), None)
            if checks.check(slider is not None, "the fullscreen transport exposes a scrubber"):
                _, failed = session.call("act", {"view": "items", "id": slider["id"], "action": "set_value",
                                                 "value": value})
                checks.check(not failed, "the fullscreen scrubber accepts a seek")
                return not failed
            return False

        def capture():
            shot, failed = session.call("screenshot", {"max_size": 512})
            if failed:
                raise AssertionError(text_of(shot))
            return next(base64.b64decode(c["data"]) for c in shot["content"] if c["type"] == "image")

        def choose_subtitle(extension):
            menu, failed = session.call("command_run", {"command": "playback_menu"})
            tracks = [row for row in menu_rows(menu) if isinstance(row, str) and extension in row]
            if checks.check(not failed and len(tracks) == 1, f"Playback Options offers {extension} ({menu_rows(menu)})"):
                _, failed = session.call("menu_respond", {"choose": tracks[0]})
                return not failed
            session.call("menu_respond", {"cancel": True})
            return False

        def wait_picture(predicate):
            for _ in range(24):
                if predicate(capture()):
                    return True
                time.sleep(0.1)
            return False

        def green_cue(raw):
            return "green" in picture_colours(raw, 0.1, 0.9)

        session.call("select", {"names": ["tone.wav"]})
        session.call("ui_input", {"keys": ["f11"]})
        before = wait_state(lambda s: s.get("media", {}).get("length") == 8)
        if not before.get("media", {}).get("playing"):
            session.call("ui_input", {"keys": ["space"]})

        menu, failed = session.call("command_run", {"command": "playback_menu"})
        rows = menu_rows(menu)
        valid_menu = checks.check(not failed and "Don't repeat" in rows, "Playback Options reports audio endpoints")
        # MCP omits headings. The single-track WAV has no track choices, so any rows after Repeat are devices.
        has_audio = valid_menu and rows.index("Don't repeat") + 1 < len(rows)
        session.call("menu_respond", {"cancel": True})

        spectrum = None
        for _ in range(20):
            spectrum = next((n.get("text") for n in nodes() if n.get("name") == "Audio spectrum"), None)
            if (isinstance(spectrum, str) and spectrum.startswith("32 bars, peak ") and
                    (not has_audio or not spectrum.endswith("peak 0"))):
                break
            time.sleep(0.1)
        checks.check(isinstance(spectrum, str) and spectrum.startswith("32 bars, peak "),
                     f"fullscreen draws the stereo spectrum ({spectrum})")
        if has_audio:
            checks.check(isinstance(spectrum, str) and not spectrum.endswith("peak 0"),
                         f"fullscreen draws the active stereo spectrum ({spectrum})")
        elif valid_menu:
            print("  (no audio endpoint: active spectrum skipped)")
        session.call("ui_input", {"keys": ["space", "f11"]})

        session.call("select", {"names": ["b-long.avi"]})
        session.call("ui_input", {"keys": ["f11"]})
        ready = wait_state(lambda s: s.get("media", {}).get("length") == 8)
        if ready.get("media", {}).get("playing"):
            session.call("ui_input", {"keys": ["space"]})
        if seek(250):
            state = wait_state(lambda s: s.get("media", {}).get("subtitle") == "Playback cue")
            playback = state.get("media", {})
            checks.check(state.get("fullscreen") and playback.get("playing") is False and
                         abs(playback.get("position", -1) - 2) < 0.15 and playback.get("subtitle") == "Playback cue",
                         f"paused fullscreen seek selects the correct sidecar cue ({playback})")
            menu, failed = session.call("command_run", {"command": "playback_menu"})
            tracks = [row for row in menu_rows(menu) if isinstance(row, str) and "forced" in row.lower()]
            if checks.check(not failed and len(tracks) == 1 and "Off" in menu_rows(menu),
                            f"Playback Options offers Off and the sidecar ({menu_rows(menu)})"):
                _, failed = session.call("menu_respond", {"choose": "Off"})
                off = wait_state(lambda s: abs(s.get("media", {}).get("position", -1) - 2) < 0.15 and
                                 not s.get("media", {}).get("subtitle"))
                playback = off.get("media", {})
                if not checks.check(not failed and playback.get("playing") is False and
                                    abs(playback.get("position", -1) - 2) < 0.15 and not playback.get("subtitle"),
                                    f"turning subtitles off keeps the paused playhead and clears the cue ({playback})"):
                    log, _ = session.call("log_read", {"lines": 30})
                    print(text_of(log))
                session.call("command_run", {"command": "playback_menu"})
                result, failed = session.call("menu_respond", {"choose": tracks[0]})
                restored = wait_state(lambda s: s.get("media", {}).get("subtitle") == "Playback cue")
                checks.check(not failed and restored.get("media", {}).get("subtitle") == "Playback cue",
                             f"Playback Options can restore the cue without seeking again ({text_of(result) if failed else ''})")
                checks.check(wait_picture(plain_cue_in_picture), "the centred SubRip cue paints over the video")
                if failed:
                    session.call("menu_respond", {"cancel": True})
            else:
                session.call("menu_respond", {"cancel": True})
            if choose_subtitle(".ass"):
                checks.check(wait_picture(styled_cue_in_upper_picture),
                             "the positioned ASS cue uses its colour in the upper part of the picture")
            if choose_subtitle(".sup"):
                checks.check(wait_picture(green_cue), "the PGS sidecar paints at the paused fullscreen playhead")
                if seek(500):
                    checks.check(wait_picture(lambda raw: not green_cue(raw)), "the PGS sidecar clears after the cue")
                if seek(250):
                    checks.check(wait_picture(green_cue), "seeking back restores the PGS sidecar picture")
        session.call("ui_input", {"keys": ["f11"]})

        session.call("select", {"names": ["a-short.avi", "b-long.avi"]})
        session.call("ui_input", {"keys": ["f11"]})
        compare = session.idle()
        checks.check(compare.get("fullscreen") and compare.get("selection") == ["a-short.avi", "b-long.avi"],
                     f"fullscreen has both selected clips ({compare.get('fullscreen')}, {compare.get('selection')})")
        if seek(750):
            colours = set()
            for _ in range(12):
                shot, failed = session.call("screenshot", {"max_size": 512})
                if failed:
                    checks.check(False, f"the comparison screenshot is available ({text_of(shot)})")
                    break
                data = next((base64.b64decode(c["data"]) for c in shot.get("content", [])
                             if c.get("type") == "image"), b"")
                if data:
                    colours = picture_colours(data, 0.1, 0.9)
                if {"green", "blue"} <= colours and "red" not in colours:
                    break
                time.sleep(0.1)
            good = {"green", "blue"} <= colours and "red" not in colours
            checks.check(good, f"the comparison uses common elapsed time and holds the short clip's last frame "
                         f"({colours}, {[n.get('value') for n in nodes() if n.get('role') == 'slider']})")
            if not good:
                log, _ = session.call("log_read", {"lines": 20})
                print(text_of(log))

        def wait_for_recording():
            # Media inspection can outlast window idleness. Save As becomes available
            # once the recording is editable; Save stays disabled until a trim is made.
            deadline = time.monotonic() + 15
            while True:
                task = structured(session.call("task_state")[0])
                enabled = {c["name"] for c in task.get("commands", []) if c["enabled"]}
                no_output = not has_audio and task.get("status", "").startswith("No usable audio output.")
                if (not task.get("busy") and "edit_save_as" in enabled and "edit_save" not in enabled and
                        (task.get("status") == "tone.wav" or no_output)):
                    return True
                if time.monotonic() >= deadline:
                    print("Recording not ready:", task.get("status"), enabled)
                    return False
                time.sleep(0.1)

        # Leave Edit's reopened audio output live until application shutdown.
        session.call("ui_input", {"keys": ["f11"]})
        session.call("select", {"names": ["tone.wav"]})
        session.call("command_run", {"command": "edit"})
        checks.check(wait_for_recording(), "Edit has inspected the recording before trimming")
        session.call("ui_input", {"keys": ["right", "o"]})
        result, failed = session.call("command_run", {"command": "edit_save"})
        if failed:
            print(text_of(result))
        checks.check(not failed and wait_for_recording(), "Edit reopens the saved recording")
        with wave.open(os.path.join(media, "tone.wav"), "rb") as saved:
            seconds = saved.getnframes() / saved.getframerate()
        checks.check(4.9 < seconds < 5.1, f"Edit saved the marked audio before exit ({seconds}s)")
    finally:
        checks.check(session.close() == 0, "the playback session closes cleanly")


def main():
    if len(sys.argv) not in (2, 3):
        print("usage: test_iw30_mcp.py <imagewalker30 executable> [libdesktop tools directory]")
        return 2
    exe = os.path.abspath(sys.argv[1])
    sys.path.insert(0, sys.argv[2] if len(sys.argv) == 3 else
                    os.path.join(os.path.dirname(__file__), "..", "..", "libdesktop", "tools"))
    checks = Checks()
    work = os.path.realpath(tempfile.mkdtemp(prefix="iw30-mcp-"))
    try:
        photos = os.path.join(work, "Photos")
        holiday = os.path.join(photos, "Holiday")
        os.makedirs(holiday)
        for name, colour in (("a.png", (200, 40, 40)), ("b.png", (40, 160, 40)), ("c.png", (40, 40, 200))):
            write_png(os.path.join(photos, name), 96, 64, colour)
        write_png(os.path.join(holiday, "beach.png"), 64, 48, (220, 200, 120))
        metadata = os.path.join(work, "Metadata")
        os.makedirs(metadata)
        xmp = ('<x:xmpmeta xmlns:x="adobe:ns:meta/"><rdf:RDF xmlns:rdf="http://www.w3.org/1999/02/22-rdf-syntax-ns#">'
               '<rdf:Description rdf:about="" xmlns:xmp="http://ns.adobe.com/xap/1.0/" '
               'xmp:CreatorTool="Panel fixture"/></rdf:RDF></x:xmpmeta>')
        write_png(os.path.join(metadata, "parsed.png"), 96, 64, (40, 160, 40), xmp,
                  xmp.replace("Panel fixture", "EXIF fixture"))
        write_png(os.path.join(metadata, "malformed.png"), 96, 64, (40, 40, 200), xmp="<incomplete")
        # Taller than the window: what zooming past fitting is seen with.
        tall = os.path.join(work, "Tall")
        os.makedirs(tall)
        write_png(os.path.join(tall, "short.png"), 96, 64, (80, 120, 180))
        write_png(os.path.join(tall, "tall.png"), 1200, 1800, (90, 140, 200))

        print("Fullscreen playback and comparison")
        check_playback(exe, work, checks)

        print("A command line the session cannot read")
        refused = subprocess.run([exe, "-mcp", "-profile:"], stdin=subprocess.DEVNULL, capture_output=True,
                                 timeout=60)
        checks.check(refused.returncode != 0 and b"profile" in refused.stderr,
                     "a profile with no folder ends the run at once, saying why on stderr")
        not_a_folder = os.path.join(work, "not-a-folder")
        with open(not_a_folder, "wb") as f:
            f.write(b"fixture")
        refused = subprocess.run([exe, "-mcp", "-profile:" + not_a_folder], stdin=subprocess.DEVNULL,
                                 capture_output=True, timeout=60)
        checks.check(refused.returncode != 0 and b"profile settings folder" in refused.stderr,
                     "an unusable private profile is refused instead of using the normal settings")
        # A fresh profile, the synthetic collection and a private working folder: the probe reads none of the user's
        # own settings or folders.
        probe_profile = os.path.join(work, "status-probe-profile")
        probe_cwd = os.path.join(work, "status-probe-cwd")
        os.makedirs(probe_profile)
        os.makedirs(probe_cwd)
        unknown = subprocess.run([exe, "-tool:status", "-mcp-allow:everything", "-profile:" + probe_profile, photos],
                                 cwd=probe_cwd, stdin=subprocess.DEVNULL, capture_output=True, timeout=60)
        try:
            status_doc = json.loads(unknown.stdout.decode("utf-8", errors="replace"))
        except json.JSONDecodeError:
            status_doc = None
        problems = status_doc.get("problems", []) if isinstance(status_doc, dict) else []
        expected = any(isinstance(p, str) and "everything" in p for p in problems)
        passed = checks.check(unknown.returncode == 0 and expected,
                              "a tier the session does not know is reported by status, not guessed at")
        if not passed:
            print(f"    status probe: returncode={unknown.returncode}, valid json={status_doc is not None}, "
                  f"expected problem present={expected}")

        print("A private profile with saved settings")
        profile = os.path.join(work, "seeded-profile")
        os.makedirs(profile)
        ini = os.path.join(profile, "imagewalker30.ini")
        seed = "[ImageWalker30]\nShowFolderTree=0\n".encode("utf-16" if sys.platform == "win32" else "utf-8")
        with open(ini, "wb") as f:
            f.write(seed)
        session = Session([exe, "-mcp", "-profile:" + profile, photos], os.path.join(work, "seeded.stderr.txt"))
        try:
            session.start()
            checks.check(session.idle().get("window", {}).get("folder_tree") is False,
                         "the window reads folder tree visibility from the private profile")
            changed, failed = session.call("command_run", {"command": "folder_tree"})
            checks.check(not failed and structured(changed).get("window", {}).get("folder_tree") is True,
                         "the session can toggle the folder tree without changing the saved setting")
        finally:
            checks.check(session.close() == 0, "the private-profile session closes cleanly")
        with open(ini, "rb") as f:
            checks.check(f.read() == seed, "the private profile's settings are unchanged after the session")

        print("The detailed metadata panel")
        session = Session([exe, "-mcp", "-mcp-allow:write", "-profile:" + os.path.join(work, "profile-metadata"),
                           metadata], os.path.join(work, "metadata.stderr.txt"))
        try:
            session.start()
            session.idle()
            session.call("select", {"names": ["parsed.png"]})
            if not session.idle().get("verbose_metadata"):
                session.call("command_run", {"command": "verbose_metadata"})
            session.idle()
            nodes = structured(session.call("snapshot", {"view": "items"})[0]).get("nodes", [])
            names = [n.get("name") for n in nodes]
            prop = "xmp:CreatorTool"
            checks.check(any(n.get("role") == "tree_item" and n.get("name") == prop and
                             n.get("text") == "Panel fixture" for n in nodes),
                         "the XMP block opens to its parsed properties")
            panel = ("Metadata", "Copy to clipboard", prop, "Hide detailed metadata")
            checks.check(all(name in names for name in panel) and sorted(panel, key=names.index) == list(panel),
                         "the metadata title and Copy precede the properties, and the Hide link follows them")
            ifd = next((n for n in nodes if n.get("role") == "tree_item" and "(IFD0)" in n["name"]), None)
            checks.check(ifd is not None, "the photo exposes its EXIF directory")
            if ifd:
                session.call("act", {"view": "items", "id": ifd["id"], "key": ifd["key"], "action": "expand"})
                nodes = structured(session.call("snapshot", {"view": "items"})[0]).get("nodes", [])
                names = {n["name"] for n in nodes if n.get("role") == "tree_item"}
                checks.check("XMLPacket" in names and any(n.get("name") == prop and n.get("text") == "EXIF fixture"
                                                         for n in nodes),
                             "the EXIF XMLPacket expands into its own properties")
            session.call("select", {"names": ["malformed.png"]})
            session.idle()
            nodes = structured(session.call("snapshot", {"view": "items"})[0]).get("nodes", [])
            raw = next((n for n in nodes if n.get("role") == "tree_item" and n.get("name") == "Raw data"), None)
            checks.check(raw is not None, "malformed XMP still offers its raw bytes")
            if raw:
                _, failed = session.call("act", {"view": "items", "id": raw["id"], "key": raw["key"], "action": "expand"})
                nodes = structured(session.call("snapshot", {"view": "items"})[0]).get("nodes", [])
                expanded = 0x0100  # UI_STATE_EXPANDED
                checks.check(not failed and any(n["id"] == raw["id"] and n.get("key") == raw["key"] and
                             n.get("text") == "11 bytes" and n["state"] & expanded for n in nodes),
                             "the raw XMP row expands inline with the fixture's byte count")
            footer = next((n for n in nodes if n.get("name") == "Hide detailed metadata"), None)
            if footer:
                session.call("act", {"view": "items", "id": footer["id"], "action": "press"})
                session.idle()
                nodes = structured(session.call("snapshot", {"view": "items"})[0]).get("nodes", [])
            checks.check(footer is not None and any(n.get("name") == "Show detailed metadata" for n in nodes) and
                         not any(n.get("role") == "tree_item" for n in nodes),
                         "the footer hides the entire metadata panel and leaves the Show link")
        finally:
            checks.check(session.close() == 0, "the metadata session closes cleanly")

        print("A session that may only read")
        session = Session([exe, "-mcp", "-profile:" + os.path.join(work, "profile-read"), photos],
                          os.path.join(work, "read.stderr.txt"))
        try:
            started = session.start()
            checks.check(started.get("result", {}).get("serverInfo", {}).get("name") == "ImageWalker 3.0",
                         "the handshake names ImageWalker 3.0")
            tools = session.tools()
            checks.check({"status", "help", "ui_state", "command_list", "command_run", "ui_controls",
                          "dialog_respond", "menu_respond", "navigate", "select", "item_info", "task_state",
                          "task_set", "wait_until_idle", "log_read"} <= set(tools),
                         "the session offers libdesktop's tools and ImageWalker's own")
            checks.check("screenshot" not in tools and "ui_act" not in tools,
                         "a session granted nothing has no screenshot and no input of its own")
            status, _ = session.call("status")
            withheld = structured(status).get("withheld", [])
            checks.check({"tool": "screenshot", "needs": "-mcp-allow:capture"} in withheld and
                         {"tool": "ui_act", "needs": "-mcp-allow:write"} in withheld,
                         "status names the tools withheld and the tier each needs")

            state = session.idle()
            checks.check(same_path(state.get("folder"), photos) and state.get("items") == 4 and
                         "Holiday" in state.get("shown", []),
                         "the folder given on the command line is shown with its photos and subfolder")

            details, _ = session.call("command_run", {"command": "view_details"})
            checks.check(structured(details).get("view") == "details", "a command runs by its name")
            session.call("command_run", {"command": "view_thumbnails"})

            selected, _ = session.call("select", {"names": ["b.png"]})
            checks.check(structured(selected).get("selection") == ["b.png"] and
                         structured(selected).get("display") == "photo" and
                         structured(selected).get("shown_picture", "").endswith("b.png"),
                         "selecting a photo shows it, as a click does")

            deleted, failed = session.call("command_run", {"command": "delete"})
            checks.check(failed and "write" in text_of(deleted) and os.path.exists(os.path.join(photos, "b.png")),
                         "a command that changes files is refused without write, and changes nothing")
            rotated, rot_failed = session.call("command_run", {"command": "rotate_left"})
            checks.check(rot_failed and "write" in text_of(rotated),
                         "rotate_left is refused without write")

            # Verbose metadata toggle + Pin + Compare 2 items + Split compare
            session.call("command_run", {"command": "verbose_metadata"})
            checks.check(session.idle().get("verbose_metadata") is True,
                         "verbose_metadata turns on verbose metadata panels")
            nodes = structured(session.call("snapshot", {"view": "items"})[0]).get("nodes", [])
            checks.check(any(n.get("role") == "tree_item" and "structure" in n.get("name", "").lower()
                             for n in nodes), "the detailed tree contains the PNG structure")
            session.call("command_run", {"command": "verbose_metadata"})
            checks.check(session.idle().get("verbose_metadata") is False,
                         "verbose_metadata toggles back off")

            session.call("select", {"names": ["a.png"]})
            session.call("command_run", {"command": "pin"})
            pinned_state = session.idle()
            checks.check(pinned_state.get("pinned", "").endswith("a.png"),
                         "pin holds the focused item for comparison")
            session.call("select", {"names": ["b.png"]})
            cmp_state = session.idle()
            checks.check(cmp_state.get("display") == "comparison",
                         "selecting a second item while one is pinned opens Compare 2 items")
            nodes = structured(session.call("snapshot", {"view": "items"})[0]).get("nodes", [])
            headers = {n.get("name") for n in nodes if n.get("role") == "column_header"}
            checks.check({"A", "B"} <= headers, "the comparison exposes separate A and B property columns")
            session.call("command_run", {"command": "split_compare"})
            checks.check(session.idle().get("split_compare") is True,
                         "split_compare toggles overlay curtain comparison on")
            session.call("command_run", {"command": "split_compare"})
            session.call("select", {"names": ["a.png"]})
            session.call("command_run", {"command": "pin"})
            checks.check(not session.idle().get("pinned"),
                         "pin toggles off to leave comparison")
            for names in (["Holiday"], ["Holiday", "a.png"], ["Holiday", "a.png", "b.png"],
                          ["a.png", "b.png", "c.png"]):
                session.call("select", {"names": names})
                session.idle()
                nodes = structured(session.call("snapshot", {"view": "items"})[0]).get("nodes", [])
                checks.check(any(n.get("name") == f"{len(names)} item{'s' if len(names) != 1 else ''} selected"
                                 for n in nodes), f"the selection shows a summary for {names}")

            title = session.control_ids("title")
            mode_ids = session.control_ids("mode")
            checks.check("title/button/Favorite" in title and "title/button/Settings and more" in title and
                         "title/crumb/Photos" in title and "title/crumb-menu/Photos" in title and
                         "title/button/Folder tree" not in title,
                         "ui_controls lists Favorite star beside the address bar along with breadcrumbs and menu")
            checks.check("mode/button/Pin" not in mode_ids,
                         "Pin button has been removed from the left mode bar")
            status_ids = session.control_ids("status")
            checks.check("mode/button/Convert" in mode_ids and
                         "status/button/Options..." in status_ids and
                         "status/button/Tools" in status_ids,
                         "ui_controls lists the mode bar's modes and the status bar's buttons (incl. Tools)")

            # Star / favorite toggle pins the current folder to the left mode bar and unpins it again
            checks.check(session.idle().get("favorite") is False, "Photos starts unstarred")
            session.call("command_run", {"command": "favorite"})
            fav_on = session.idle()
            checks.check(fav_on.get("favorite") is True and "mode/button/Photos" in session.control_ids("mode"),
                         "Favorite star adds the current folder to the left mode bar")
            session.call("command_run", {"command": "favorite"})
            fav_off = session.idle()
            checks.check(fav_off.get("favorite") is False and "mode/button/Photos" not in session.control_ids("mode"),
                         "Favorite star toggles the folder back off the left mode bar")

            menu, _ = session.call("command_run", {"command": "menu"})
            rows = menu_rows(menu)
            checks.check(all(row in rows for row in ("Open folder...", "Cut", "Copy", "Paste", "Zoom in", "Play",
                                                     "Organize", "Settings", "Help", "Exit")),
                         "\"...\" opens the main menu: the Edit and Zoom rows, playing, tools, Organize, settings, "
                         "help and Exit")
            chosen, _ = session.call("menu_respond", {"choose": "Settings > Folder tree"})
            checks.check(structured(chosen).get("window", {}).get("folder_tree") is False and
                         not structured(chosen).get("menu"),
                         "choosing from the main menu runs the row and closes the menu")
            session.call("menu_respond", {"cancel": True})
            session.call("command_run", {"command": "folder_tree"})

            opened, _ = session.call("navigate", {"path": holiday})
            checks.check(same_path(structured(opened).get("folder"), holiday) and
                         structured(opened).get("shown") == ["beach.png"], "navigate opens a folder")
            session.call("command_run", {"command": "back"})
            checks.check(same_path(session.idle().get("folder"), photos), "Back returns to the folder before")

            options, _ = session.call("command_run", {"command": "options"})
            dialogs = structured(options).get("dialogs", [])
            checks.check(len(dialogs) == 1 and dialogs[0].get("title") == "Options",
                         "Options opens its dialog, which the call answers with")
            pressed, failed = session.call("dialog_respond", {"button": "OK"})
            checks.check(failed and "write" in text_of(pressed), "accepting a dialog needs write")
            cancelled, _ = session.call("dialog_respond", {"cancel": True})
            checks.check(not structured(cancelled).get("dialogs"), "cancelling closes the dialog")

            session.call("select", {"names": ["a.png"]})
            info_res, info_failed = session.call("item_info")
            info_data = structured(info_res)
            checks.check(not info_failed and info_data.get("name") == "a.png" and info_data.get("kind") == "image" and
                         info_data.get("width", 0) > 0,
                         "item_info reads selected image dimensions and metadata")
            session.call("command_run", {"command": "convert"})
            session.idle()
            task, _ = session.call("task_state")
            panel_labels = [c.get("label", "") for c in structured(task).get("panel", [])]
            checks.check(structured(task).get("title") == "Convert or Resize" and
                         any(c.get("name") == "task_run" for c in structured(task).get("commands", [])) and
                         isinstance(structured(task).get("plan_rows"), list),
                         "Convert opens its task with Run among its commands and plan_rows")
            checks.check(all(any(lbl.startswith(pfx) for lbl in panel_labels)
                             for pfx in ("JPEG -", "PNG -", "WEBP -", "JPEG XL -", "AVIF -")) and
                         not any(lbl.startswith("TIFF -") for lbl in panel_labels),
                         "Convert offers Diffractor's exact 5 formats (JPEG, PNG, WebP, JPEG XL, AVIF) and drops TIFF")
            checks.check("task/slider/Quality" in session.control_ids("task"),
                         "ui_controls lists the task's panel by its labels")
            _, failed = session.call("task_set", {"label": "Quality", "value": "70"})
            task, _ = session.call("task_state")
            quality = [c for c in structured(task).get("panel", []) if c.get("label") == "Quality"]
            checks.check(not failed and quality and quality[0].get("value") == 70,
                         "the task's panel is set by its labels")
            run, failed = session.call("command_run", {"command": "task_run"})
            checks.check(failed and "write" in text_of(run), "running a task needs write")
            closed, _ = session.call("command_run", {"command": "task_close"})
            checks.check("task" not in structured(closed), "Close leaves the task")

            # Photo Edit save options parity (JPEG, WebP, JPEG XL, AVIF)
            session.call("command_run", {"command": "edit"})
            session.idle()
            edit_task, _ = session.call("task_state")
            edit_labels = [c.get("label", "") for c in structured(edit_task).get("panel", [])]
            checks.check(structured(edit_task).get("title") == "Edit" and
                         all(lbl in edit_labels for lbl in ("JPEG save quality", "WebP save quality",
                                                            "JPEG XL save quality", "AVIF save quality")),
                         "Edit exposes JPEG, WebP, JPEG XL and AVIF save options")
            session.call("command_run", {"command": "task_close"})
            session.idle()

            session.call("navigate", {"path": tall})
            session.call("select", {"names": ["tall.png"]})
            fitted = session.idle().get("zoom") or {}
            zooms = []
            for _ in range(3):
                session.call("command_run", {"command": "zoom_in"})
                zooms.append(session.idle().get("zoom") or {})
            percents = [fitted.get("percent", 0)] + [z.get("percent", 0) for z in zooms]
            whole_steps = all(later > earlier * 1.05 for earlier, later in zip(percents, percents[1:]))
            checks.check(fitted.get("fit") and whole_steps and percents[-1] >= percents[0] * 1.5 and
                         all(z.get("zoomed_in") for z in zooms),
                         f"Zoom in steps a tall picture up by whole steps, the window given to it ({percents})")
            for _ in range(3):
                session.call("command_run", {"command": "zoom_out"})
            unzoomed = session.idle().get("zoom") or {}
            checks.check(unzoomed.get("fit") and not unzoomed.get("zoomed_in"),
                         f"and Zoom out fits it in its pane again, the bars back ({unzoomed})")
        finally:
            checks.check(session.close() == 0, "closing the session's input ends it cleanly")

        print("A session that may write and take pictures")
        session = Session([exe, "-mcp", "-mcp-allow:write,capture,launch",
                           "-profile:" + os.path.join(work, "profile-write"),
                           photos], os.path.join(work, "write.stderr.txt"))
        try:
            session.start()
            session.idle()
            subfolders, _ = session.call("ui_act", {"id": "title/crumb-menu/Photos"})
            checks.check("Holiday" in menu_rows(subfolders), "a breadcrumb's chevron, pressed, drops down its subfolders")
            session.call("menu_respond", {"choose": "Holiday"})
            opened = session.idle()
            checks.check(same_path(opened.get("folder"), holiday) and opened.get("shown") == ["beach.png"],
                         "choosing a subfolder opens it")
            session.call("command_run", {"command": "back"})
            browse = session.idle()
            tree_visible = browse.get("window", {}).get("folder_tree", False)
            if tree_visible:
                session.call("command_run", {"command": "folder_tree"})
            session.call("select", {"names": ["a.png", "b.png"]})
            session.idle()
            prompt, failed = session.call("ui_act", {"id": "canvas/button/Delete B"})
            dialogs = structured(prompt).get("dialogs") or []
            dialog_nodes = structured(session.call("snapshot")[0]).get("nodes", [])
            checks.check(not failed and dialogs and
                         any("Move b.png" in n.get("name", "") or "Move b.png" in n.get("text", "")
                             for n in dialog_nodes),
                         "Delete B asks about the second comparison file")
            session.call("dialog_respond", {"cancel": True})
            _, failed = session.call("ui_act", {"id": "canvas/button/Unselect B"})
            unselected = session.idle()
            checks.check(not failed and unselected.get("selection") == ["a.png"] and
                         os.path.isfile(os.path.join(photos, "b.png")),
                         f"Unselect B leaves only A; cancelling Delete B keeps the file ({unselected.get('selection')})")
            session.call("select", {"names": ["a.png", "b.png"]})
            session.idle()
            _, failed = session.call("ui_act", {"id": "canvas/button/Pin B"})
            pinned = session.idle()
            checks.check(not failed and pinned.get("pinned", "").endswith("b.png") and
                         pinned.get("shown_picture", "").endswith("b.png"), "Pin B makes the second file the anchor")
            session.call("ui_act", {"id": "canvas/button/Unselect A"})
            unpinned = session.idle()
            checks.check(unpinned.get("selection") == ["a.png"] and not unpinned.get("pinned"),
                         "unselecting the anchored file clears its pin")
            snap, _ = session.call("snapshot", {"view": "items"})
            gallery_item = next((n for n in structured(snap).get("nodes", [])
                                 if n.get("role") == "list_item" and n.get("name") == "a.png"), None)
            checks.check(gallery_item is not None, "the gallery exposes its visible items")
            if gallery_item:
                _, failed = session.call("act", {"view": "items", "id": gallery_item["id"], "action": "focus"})
                checks.check(not failed, "the gallery takes keyboard focus")
                session.call("command_run", {"command": "view_details"})
                session.call("select", {"names": ["c.png"]})
                session.call("ui_input", {"keys": ["ctrl+left"]})
                moved = session.idle()
                checks.check(moved.get("selection") == ["c.png"] and moved.get("focused") == "b.png",
                             f"Ctrl+Left moves focus in details without selecting ({moved.get('focused')})")
                session.call("ui_input", {"keys": ["ctrl+space", "ctrl+space", "shift+home"]})
                ranged = session.idle()
                checks.check(set(ranged.get("selection", [])) == {"Holiday", "a.png", "b.png"}
                             and ranged.get("focused") == "Holiday",
                             "Shift+Home spans groups from the Ctrl-deselected detail row")
                session.call("ui_input", {"keys": ["ctrl+d"]})
                inverted = session.idle()
                checks.check(inverted.get("selection") == ["c.png"] and inverted.get("focused") == "Holiday",
                             "Invert keeps focus and changes selection membership")
                session.call("ui_input", {"keys": ["ctrl+u"]})
                cleared = session.idle()
                checks.check(cleared.get("selection") == [] and "focused" not in cleared,
                             "Select nothing clears selection and item focus")
                session.call("ui_input", {"keys": ["f11"]})
                temporary = session.idle()
                checks.check(temporary.get("fullscreen") and temporary.get("selection") == ["Holiday"],
                             "F11 temporarily selects the next listed item, even when it is a folder")
                session.call("ui_input", {"keys": ["ctrl+shift+space"]})
                windowed = session.idle()
                checks.check(not windowed.get("fullscreen") and windowed.get("selection") == [],
                             "Ctrl+Shift+Space leaves fullscreen and removes its unchanged temporary selection")
                session.call("select", {"names": ["a.png", "b.png"]})
                session.call("ui_act", {"id": "canvas/button/Pin B"})
                session.call("ui_input", {"keys": ["enter"]})
                comparison = session.idle()
                checks.check(comparison.get("fullscreen") and comparison.get("display") == "comparison"
                             and set(comparison.get("selection", [])) == {"a.png", "b.png"}
                             and comparison.get("pinned") == "b.png",
                             "Enter keeps both selected photos and the pin in fullscreen comparison")
                colours = set()
                failed = False
                for _ in range(20):
                    shot, failed = session.call("screenshot", {"max_size": 512})
                    pixels = next((base64.b64decode(c["data"]) for c in shot.get("content", [])
                                   if c.get("type") == "image"), b"")
                    colours = picture_colours(pixels, 0, 1) if pixels else set()
                    if failed or colours == {"red", "green"}:
                        break
                    time.sleep(0.1)
                checks.check(not failed and colours == {"red", "green"},
                             f"fullscreen draws both compared photos and not the unselected blue one ({colours})")
                session.call("ui_input", {"keys": ["escape"]})
                windowed = session.idle()
                checks.check(not windowed.get("fullscreen") and windowed.get("pinned") == "b.png",
                             "Escape restores Items without discarding the comparison pin")
                session.call("command_run", {"command": "select_nothing"})
                session.call("select", {"names": ["a.png", "b.png", "c.png"]})
                session.call("ui_input", {"keys": ["f11"]})
                group = session.idle()
                checks.check(group.get("fullscreen") and group.get("display") == "summary"
                             and set(group.get("selection", [])) == {"a.png", "b.png", "c.png"},
                             "F11 keeps a larger selection as a fullscreen summary")
                session.call("wait_until_idle", {"quiet_ms": 500})
                shot, failed = session.call("screenshot", {"max_size": 512})
                pixels = next((base64.b64decode(c["data"]) for c in shot.get("content", [])
                               if c.get("type") == "image"), b"")
                colours = picture_colours(pixels, 0, 1) if pixels else set()
                checks.check(not failed and colours >= {"red", "green", "blue"},
                             f"the fullscreen summary draws the selected photos as a collage ({colours})")
                session.call("ui_input", {"keys": ["escape"]})
                activation, failed = session.call("select", {"names": ["a.png", "b.png", "c.png"], "open": True})
                opened = session.idle()
                checks.check(not failed and opened.get("fullscreen")
                             and set(opened.get("selection", [])) == {"a.png", "b.png", "c.png"},
                             f"activating a selected photo keeps the group in fullscreen "
                             f"({text_of(activation) if failed else opened.get('selection')})")
                if opened.get("fullscreen"):
                    session.call("ui_input", {"keys": ["escape"]})
                session.call("select", {"names": ["c.png"]})
                session.call("ui_input", {"keys": ["space"]})
                still = session.idle()
                checks.check(still.get("selection") == ["c.png"] and not still.get("slideshow"),
                             "Space on a still does not change selection or start a slideshow")
                session.call("ui_input", {"keys": ["shift+space"]})
                checks.check(session.idle().get("slideshow"), "Shift+Space starts a slideshow")
                session.call("ui_input", {"keys": ["space"]})
                checks.check(not session.idle().get("slideshow"), "Space stops the slideshow")
                session.call("act", {"view": "items", "id": gallery_item["id"], "action": "focus"})
                session.call("ui_input", {"keys": ["ctrl+left", "enter"]})
                fullscreen = session.idle()
                checks.check(fullscreen.get("fullscreen") and fullscreen.get("selection") == ["c.png"],
                             f"Enter opens the selection, not the row reached with Ctrl+Left ({fullscreen.get('selection')})")
                session.call("select", {"names": ["c.png"]})
                session.call("ui_input", {"keys": ["enter"]})
                advanced = session.idle()
                checks.check(advanced.get("fullscreen") and advanced.get("selection") == ["Holiday"],
                             f"Enter in fullscreen advances and wraps at the end of the listing ({advanced.get('selection')})")
                session.call("select", {"names": ["c.png"]})
                session.call("ui_input", {"keys": ["ctrl+left"]})
                fullscreen = session.idle()
                checks.check(set(fullscreen.get("selection", [])) == {"b.png", "c.png"}
                             and fullscreen.get("focused") == "b.png",
                             "Ctrl+Left toggles the reached item in fullscreen instead of moving only focus")
                session.call("ui_input", {"keys": ["escape"]})
                checks.check(set(session.idle().get("selection", [])) == {"b.png", "c.png"},
                             "leaving fullscreen carries its changed selection back into Items")
                session.call("command_run", {"command": "view_thumbnails"})
            session.call("select", {"names": ["b.png"]})
            session.call("wait_until_idle", {"quiet_ms": 1000}, timeout=90)
            shot, failed = session.call("screenshot", {"max_size": 800})
            raw = next((base64.b64decode(c["data"]) for c in shot.get("content", []) if c.get("type") == "image"), b"")
            checks.check(not failed and raw and "green" in picture_colours(raw, 0.06, 0.34),
                         "the selected green photo is rendered in the preview pane")
            checks.check(not failed and raw and picture_colours(raw, 0.45, 0.96) & {"red", "blue"},
                         "the gallery renders unselected photo thumbnails")
            if tree_visible:
                session.call("command_run", {"command": "folder_tree"})

            options, _ = session.call("ui_act", {"id": "status/button/Options..."})
            dialogs = structured(options).get("dialogs", [])
            checks.check(len(dialogs) == 1 and dialogs[0].get("title") == "Options",
                         "the Options button, pressed, opens its dialog")
            session.call("dialog_respond", {"cancel": True})

            original = structured(session.call("list_windows")[0])["windows"][0]
            session.call("resize_window", {"width": 640, "height": 540})
            session.idle()
            compact_title = session.control_ids("title")
            checks.check("title/crumb/Photos" in compact_title and "title/button/Settings and more" in compact_title and
                         "title/button/Parent folder" in compact_title,
                         f"the compact caption retains the breadcrumb, parent and menu ({compact_title})")
            session.call("command_run", {"command": "edit"})
            session.idle()
            task_title = session.control_ids("title")
            task_status = session.control_ids("status")
            checks.check("title/button/Close" in task_title and "title/button/Close ImageWalker" not in task_title
                         and "title/button/Settings and more" not in task_title and
                         not any(control.startswith("title/crumb/") for control in task_title),
                         "an open task replaces the browsing caption and the application Close button")
            checks.check("status/button/More task actions" in task_status and task_status[-1:] == ["status/button/Save"],
                         f"compact Edit puts secondary actions in More and keeps Save last ({task_status})")
            more, _ = session.call("ui_act", {"id": "status/button/More task actions"})
            checks.check("Undo" in menu_rows(more) and "Save" not in menu_rows(more),
                         f"More opens the overflow, not the visible Save action ({menu_rows(more)})")
            session.call("menu_respond", {"cancel": True})
            _, exit_failed = session.call("command_run", {"command": "exit"})
            checks.check(exit_failed and "title/button/Close" in session.control_ids("title"),
                         "the application Exit command is unavailable from a task")
            session.call("ui_act", {"id": "title/button/Close"})
            checks.check("title/button/Close ImageWalker" in session.control_ids("title"),
                         "Close task returns to Items and restores application Close")
            session.call("resize_window", {key: original[key] for key in ("width", "height")})
            session.idle()

            session.call("select", {"names": ["c.png"]})
            session.call("ui_act", {"id": "mode/button/Convert"})
            session.idle()
            task, _ = session.call("task_state")
            checks.check(structured(task).get("title") == "Convert or Resize", "the Convert mode, pressed, opens its task")
            _, failed = session.call("command_run", {"command": "task_run"})
            session.idle(120)
            converted = os.path.join(photos, "c.jpg")
            with open(converted, "rb") if os.path.exists(converted) else open(os.devnull, "rb") as f:
                head = f.read(3)
            checks.check(not failed and head == b"\xff\xd8\xff", "Convert writes the photo as a JPEG beside it")

            # Also convert to JPEG XL and AVIF and verify both decode cleanly
            _, jxl_set_err = session.call("task_set", {"label": "JPEG XL - Smallest files for photos", "value": "true"})
            session.idle(60)
            _, jxl_run_err = session.call("command_run", {"command": "task_run"})
            session.idle(120)
            jxl_path = os.path.join(photos, "c.jxl")
            jxl_info, jxl_info_err = session.call("item_info", {"path": jxl_path})
            checks.check(not jxl_set_err and not jxl_run_err and os.path.exists(jxl_path) and not jxl_info_err and
                         structured(jxl_info).get("width") == 96,
                         "Convert writes a decodable JPEG XL (.jxl) file")

            _, avif_set_err = session.call("task_set", {"label": "AVIF - Small files, widely supported", "value": "true"})
            session.idle(60)
            _, avif_run_err = session.call("command_run", {"command": "task_run"})
            session.idle(120)
            avif_path = os.path.join(photos, "c.avif")
            avif_info, avif_info_err = session.call("item_info", {"path": avif_path})
            checks.check(not avif_set_err and not avif_run_err and os.path.exists(avif_path) and not avif_info_err and
                         structured(avif_info).get("width") == 96,
                         "Convert writes a decodable AVIF (.avif) file")
            session.call("command_run", {"command": "task_close"})
            session.idle()

            # Copy to folder search dialog: predicts Holiday subfolder, filters on typing, and copies cleanly
            session.call("select", {"names": ["b.png"]})
            session.idle()
            copy_dlg, _ = session.call("command_run", {"command": "copy_to_folder"})
            copy_dialogs = structured(copy_dlg).get("dialogs", [])
            copy_rows = [r.get("text", "") for r in (copy_dialogs[0].get("rows", []) if copy_dialogs else [])]
            checks.check(len(copy_dialogs) == 1 and copy_dialogs[0].get("title") == "Copy to" and
                         any(same_path(r, holiday) for r in copy_rows),
                         "Copy to folder opens Diffractor-style search dialog predicting the Holiday subfolder")
            filtered, _ = session.call("dialog_respond", {"fields": {"Search": "hol"}})
            filtered_dialogs = structured(filtered).get("dialogs", [])
            filtered_rows = [r.get("text", "") for r in (filtered_dialogs[0].get("rows", []) if filtered_dialogs else [])]
            checks.check(bool(filtered_rows) and same_path(filtered_rows[0], holiday),
                         "typing 'hol' in Copy to folder narrows results with Holiday ranked first")
            copied_res, _ = session.call("dialog_respond", {"choose": filtered_rows[0] if filtered_rows else holiday})
            # The copy runs as a job, and its results dialog opens once the job has finished: wait for the job, then
            # dismiss that dialog, so the next command is not answered with it.
            if structured(copied_res).get("state") == "running":
                copied_res, _ = session.call("job_wait", {"job": structured(copied_res)["job"], "wait_s": 120})
            if structured(copied_res).get("dialogs") or session.idle().get("dialogs"):
                session.call("dialog_respond", {"button": "Close"})
            session.idle()
            checks.check(os.path.exists(os.path.join(holiday, "b.png")),
                         "choosing Holiday in Copy to folder copies b.png into Holiday")

            # Move to folder remembers Holiday at the top of recent predictions and cancels cleanly
            move_dlg, _ = session.call("command_run", {"command": "move_to_folder"})
            move_dialogs = structured(move_dlg).get("dialogs", [])
            move_rows = [r.get("text", "") for r in (move_dialogs[0].get("rows", []) if move_dialogs else [])]
            checks.check(len(move_dialogs) == 1 and move_dialogs[0].get("title") == "Move to" and
                         bool(move_rows) and same_path(move_rows[0], holiday),
                         "Move to folder opens with Holiday predicted first from recent destinations")
            session.call("dialog_respond", {"cancel": True})
            session.idle()

            # Open with search dialog: lists apps & built-in tools, fuzzy-filters and invokes Convert
            open_dlg, _ = session.call("ui_act", {"id": "canvas/button/Open with"})
            open_dialogs = structured(open_dlg).get("dialogs", [])
            open_rows = [r.get("text", "") for r in (open_dialogs[0].get("rows", []) if open_dialogs else [])]
            checks.check(len(open_dialogs) == 1 and open_dialogs[0].get("title") == "Open with" and
                         "Convert or Resize" in open_rows and "Photo Edit" in open_rows,
                         "the photo's Open with button opens the search dialog listing apps and built-in tools")
            ow_filtered, _ = session.call("dialog_respond", {"fields": {"Search": "conv"}})
            ow_dialogs = structured(ow_filtered).get("dialogs", [])
            ow_rows = [r.get("text", "") for r in (ow_dialogs[0].get("rows", []) if ow_dialogs else [])]
            checks.check(bool(ow_rows) and ow_rows[0] == "Convert or Resize",
                         "typing 'conv' in Open with narrows directly to Convert or Resize")
            session.call("dialog_respond", {"choose": "Convert or Resize"})
            session.idle()
            ow_task, _ = session.call("task_state")
            checks.check(structured(ow_task).get("title") == "Convert or Resize",
                         "choosing Convert or Resize in Open with launches the Convert task")
            session.call("command_run", {"command": "task_close"})
            session.idle()

            # Verify FolderTree splitter drags smoothly via real pointer input without losing capture
            def canvas_bounds():
                all_c = structured(session.call("ui_controls")[0]).get("controls", [])
                cb, tw, sh = None, 0, 0
                for c in all_c:
                    b = c.get("bounds", [0, 0, 0, 0])
                    if c.get("scope") == "title":
                        tw = max(tw, b[0] + b[2])
                    if c.get("scope") == "status":
                        sh = max(sh, b[1] + b[3])
                    if c.get("id", "").startswith("canvas/content/"):
                        cb = b
                return max(tw, (cb[0] + cb[2]) if cb else 0), max(sh, (cb[1] + cb[3] + 40) if cb else 0), cb

            ww, wh, cb0 = canvas_bounds()
            if cb0 and ww > 0 and wh > 0:
                sx = (cb0[0] - 8.0) / ww
                sy = (cb0[1] + 50.0) / wh
                tx = (cb0[0] + 90.0) / ww
                session.call("ui_input", {"steps": f"point at {sx:.4f} {sy:.4f}\ndrag at {tx:.4f} {sy + 0.12:.4f}"})
                session.idle()
                _, _, cb1 = canvas_bounds()
                checks.check(cb1 is not None and cb1[0] > cb0[0] + 40,
                             f"FolderTree splitter drags smoothly via ui_input ({cb0[0]} -> {cb1[0] if cb1 else None})")

            # Light and Dark theme screenshots
            for cmd, expected_theme in (("appearance_light", "light"), ("appearance_dark", "dark")):
                session.call("command_run", {"command": cmd})
                st = session.idle()
                shot, shot_err = session.call("screenshot", {"max_size": 512})
                imgs = [c for c in shot.get("content", []) if c.get("type") == "image"]
                raw = base64.b64decode(imgs[0]["data"]) if imgs else b""
                checks.check(st.get("appearance") == expected_theme and not shot_err and raw.startswith(b"\x89PNG") and
                             len(raw) > 1000,
                             f"{expected_theme} theme renders and captures cleanly")

            picture, failed = session.call("screenshot", {"max_size": 800})
            images = [c for c in picture.get("content", []) if c.get("type") == "image"]
            data = base64.b64decode(images[0]["data"]) if images else b""
            checks.check(not failed and data.startswith(b"\x89PNG") and len(data) > 1000,
                         "a screenshot is a PNG of the window")
            log, _ = session.call("log_read", {"lines": 50})
            checks.check(bool(text_of(log)), "log_read answers with the run's latest lines")

            print("Another screen, where there is one")
            session.call("navigate", {"path": tall})
            session.call("select", {"names": ["tall.png"]})
            session.idle()
            session.call("command_run", {"command": "other_screen"})
            other = session.idle().get("other_screen")
            if not other:
                print("  (one screen: skipped)")
            else:
                checks.check(not other.get("zoomed_in") and not other.get("frames_window"),
                             "another screen shows the photo fitted, framing nothing while the window shows it all")
                for _ in range(3):
                    session.call("command_run", {"command": "zoom_in"})
                other = session.idle().get("other_screen") or {}
                checks.check(not other.get("zoomed_in") and other.get("frames_window"),
                             f"zooming the window leaves it fitted, framing what the window shows ({other})")
                session.call("command_run", {"command": "fit"})
                session.call("ui_input", {"steps": "point presentation 0.5 0.5\nwheel up 2"})
                state = session.idle()
                other = state.get("other_screen") or {}
                checks.check(other.get("zoomed_in") and (state.get("zoom") or {}).get("fit") and
                             other.get("framed_in_window"),
                             f"its wheel zooms it alone, and the window frames what it shows ({state.get('zoom')}, "
                             f"{other})")
                session.call("ui_input", {"steps": "point presentation 0.5 0.5\ndouble-click"})
                other = session.idle().get("other_screen") or {}
                checks.check(not other.get("zoomed_in") and not other.get("framed_in_window"),
                             f"a double-click there fits it again ({other})")
                at = other.get("close_at") or [0, 0]
                checks.check(0.5 < at[0] < 1 and 0 < at[1] < 0.5,
                             f"ui_state says where Close is, at its top right ({at})")
                session.call("ui_input",
                             {"steps": f"point presentation 0.5 0.5\npoint presentation {at[0]} {at[1]}\nclick"})
                checks.check(not session.idle().get("other_screen"), "Close, at its top right, turns it off")

            session.call("command_run", {"command": "zoom_in"})
            zoomed = (session.idle().get("zoom") or {}).get("zoomed_in")
            _, denied = session.call("ui_input", {"keys": ["pageup"]})
            stepped = session.idle().get("selection")
            checks.check(zoomed and not denied and stepped == ["short.png"],
                         f"Page Up in zoom steps to the previous media item ({stepped})")
        finally:
            checks.check(session.close() == 0, "the second session ends cleanly")
    finally:
        shutil.rmtree(work, ignore_errors=True)

    print(f"{checks.total} checks, {checks.failures} failure(s)")
    return 1 if checks.failures else 0


if __name__ == "__main__":
    sys.exit(main())
