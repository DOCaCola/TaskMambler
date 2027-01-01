"""Compares screenshots of Task Mambler's pages with the recorded ones in
tests/screenshots/<dpi>.

Every page and the compact view run the executable on the sample source with updates
paused, on a desktop of their own where no pointer or other window changes the picture.
desktop_capture takes the client area of the main window. A picture that differs from the
recorded one fails the test and is written next to the recorded one as <name>.current.png.
With --update the script records the current pictures instead. The pictures depend on the
system's DPI, theme, fonts, font smoothing and regional settings, so they are recorded per
DPI on one machine. The app theme is light, or dark with --theme dark, whose pictures carry
the suffix -dark.
"""

import argparse
import json
import struct
import subprocess
import sys
import tempfile
import zlib
from datetime import datetime, timedelta, timezone
from pathlib import Path

PAGES = ["processes", "performance", "appHistory", "startup", "users", "details", "services"]
SETTLE_MILLISECONDS = 3000
RUN_SECONDS = 10
PNG_SIGNATURE = b"\x89PNG\r\n\x1a\n"


# The stored begin of the usage history, so the App history page shows the same date every day.
HISTORY_BEGIN = (datetime(2026, 11, 1, 12, tzinfo=timezone.utc) - datetime(1601, 1, 1, tzinfo=timezone.utc)) // timedelta(microseconds=1) * 10

def read_bitmap(path):
    """Returns the width, height and top-down RGB rows of a 32-bit bottom-up bitmap."""
    data = path.read_bytes()
    offset = struct.unpack_from("<I", data, 10)[0]
    width, height = struct.unpack_from("<ii", data, 18)
    stride = width * 4
    rows = []
    for row in range(height - 1, -1, -1):
        line = data[offset + row * stride:offset + (row + 1) * stride]
        rgb = bytearray(width * 3)
        rgb[0::3], rgb[1::3], rgb[2::3] = line[2::4], line[1::4], line[0::4]
        rows.append(bytes(rgb))
    return width, height, rows


def write_png(path, width, height, rows):
    def chunk(kind, body):
        return struct.pack(">I", len(body)) + kind + body + struct.pack(">I", zlib.crc32(kind + body))

    header = struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0)
    pixels = zlib.compress(b"".join(b"\x00" + row for row in rows), 9)
    path.write_bytes(PNG_SIGNATURE + chunk(b"IHDR", header) + chunk(b"IDAT", pixels) + chunk(b"IEND", b""))


def read_png(path):
    """Reads a PNG that write_png wrote: 8-bit RGB without interlacing or row filters."""
    data = path.read_bytes()
    position = len(PNG_SIGNATURE)
    width = height = 0
    compressed = b""
    while position < len(data):
        length = struct.unpack_from(">I", data, position)[0]
        kind = data[position + 4:position + 8]
        body = data[position + 8:position + 8 + length]
        if kind == b"IHDR":
            width, height = struct.unpack_from(">II", body)
        elif kind == b"IDAT":
            compressed += body
        position += length + 12
    pixels = zlib.decompress(compressed)
    stride = width * 3 + 1
    return width, height, [pixels[row * stride + 1:(row + 1) * stride] for row in range(height)]


def differing_pixels(rows, recorded_rows):
    count = 0
    for row, recorded in zip(rows, recorded_rows):
        if row != recorded:
            count += sum(1 for index in range(0, len(row), 3) if row[index:index + 3] != recorded[index:index + 3])
    return count


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("executable", type=Path)
    parser.add_argument("--capture", type=Path, required=True, help="desktop_capture.exe")
    parser.add_argument("--pictures", type=Path, required=True, help="folder of the recorded pictures per DPI")
    parser.add_argument("--update", action="store_true", help="record the current pictures")
    parser.add_argument("--theme", choices=["light", "dark"], default="light", help="the app theme")
    arguments = parser.parse_args()

    failures = 0
    with tempfile.TemporaryDirectory() as folder:
        defaults_path = Path(folder) / "defaults.json"
        subprocess.run([str(arguments.executable), "--sample", "--settings", str(defaults_path),
                        "--measure-seconds", "1"], capture_output=True, check=True, timeout=60)
        defaults = json.loads(defaults_path.read_text(encoding="utf-8"))
        scenarios = [(page, page, False) for page in PAGES] + [("compact", "processes", True)]
        for scenario, page, compact in scenarios:
            name = scenario if arguments.theme == "light" else f"{scenario}-dark"
            settings = json.loads(json.dumps(defaults))
            settings["lastPage"] = page
            settings["defaultPage"] = None
            settings["updateSpeed"] = "paused"
            settings["compactView"] = compact
            settings["fullWindow"] = None
            settings["appHistoryBegin"] = HISTORY_BEGIN
            settings["appTheme"] = arguments.theme
            settings_path = Path(folder) / f"{name}.json"
            settings_path.write_text(json.dumps(settings, indent=2), encoding="utf-8")
            bitmap_path = Path(folder) / f"{name}.bmp"
            command = subprocess.list2cmdline([str(arguments.executable), "--sample", "--settings",
                                               str(settings_path), "--measure-seconds", str(RUN_SECONDS)])
            result = subprocess.run([str(arguments.capture), str(bitmap_path), str(SETTLE_MILLISECONDS), command],
                                    capture_output=True, text=True, timeout=RUN_SECONDS + 60)
            if result.returncode != 0:
                raise RuntimeError(f"desktop_capture ended with {result.returncode}: {result.stderr.strip()}")
            dpi = result.stdout.strip().removeprefix("dpi=")
            width, height, rows = read_bitmap(bitmap_path)
            pictures = arguments.pictures / dpi
            recorded_path = pictures / f"{name}.png"
            if arguments.update:
                pictures.mkdir(parents=True, exist_ok=True)
                write_png(recorded_path, width, height, rows)
                print(f"recorded {name} at {dpi} DPI", flush=True)
                continue
            if not recorded_path.exists():
                failures += 1
                print(f"FAIL {name}: no recorded picture at {dpi} DPI, record with --update", flush=True)
                continue
            recorded_width, recorded_height, recorded_rows = read_png(recorded_path)
            if (width, height) != (recorded_width, recorded_height):
                problem = f"{width} x {height} pixels instead of {recorded_width} x {recorded_height}"
            else:
                count = differing_pixels(rows, recorded_rows)
                if count == 0:
                    print(f"ok   {name} at {dpi} DPI", flush=True)
                    continue
                problem = f"{count} pixels differ"
            failures += 1
            current_path = pictures / f"{name}.current.png"
            write_png(current_path, width, height, rows)
            print(f"FAIL {name} at {dpi} DPI: {problem}, see {current_path}", flush=True)
    return failures


if __name__ == "__main__":
    sys.exit(main())
