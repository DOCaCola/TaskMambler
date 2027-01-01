# Draws Task Mambler's application and installer icons, default icons of the Processes page and
# notification area icons as multi-size .ico files.
# The application icon is written as SVG files to resources/icons/task-mambler (task-mambler.svg is
# the 256 px master, the others are drawn on the pixel grid of their size) and rendered with
# rsvg-convert from MSYS2 (package mingw-w64-ucrt-x86_64-librsvg), which must be on PATH.
# The installer icon uses the editable master in resources/icons/task-mambler-setup.svg.
# Usage: py -3 tools/make_icons.py resources/icons
import io
import math
import shutil
import subprocess
import sys
import xml.etree.ElementTree as ET
from pathlib import Path
from PIL import Image, ImageDraw

ROW_SIZES = (16, 20, 24, 32)
APPLICATION_SIZES = (16, 20, 24, 32, 40, 48, 64, 256)
CANVAS = 1024
OUTPUT = Path(sys.argv[1])
SETUP_MASTER = Path(__file__).resolve().parents[1] / "resources/icons/task-mambler-setup.svg"
RENDERER = shutil.which("rsvg-convert")
if RENDERER is None:
    sys.exit("rsvg-convert was not found on PATH.")


def render(draw_function, size):
    image = Image.new("RGBA", (CANVAS, CANVAS), (0, 0, 0, 0))
    draw_function(ImageDraw.Draw(image), CANVAS)
    return image.convert("RGBa").resize((size, size), Image.LANCZOS).convert("RGBA")


# The navy frame spans the full width and is centered vertically. Each icon size specifies its
# height, top, border width and corner radius.
APPLICATION_FRAMES = {16: (12, 2, 1, 1), 20: (14, 3, 1, 1), 24: (18, 3, 1, 1), 32: (24, 4, 2, 1.5),
                      40: (30, 5, 2, 2), 48: (36, 6, 3, 2.5), 64: (48, 8, 4, 3.5), 256: (192, 32, 16, 12)}
APPLICATION_STROKES = {16: 1, 20: 1, 24: 1, 32: 1, 40: 1.5, 48: 1.5, 64: 2, 256: 4}
# Sizes whose line runs through pixel centers, so a 1 px line covers whole pixels on flat runs.
PIXEL_GRID_SIZES = (16, 20, 24, 32)
# The graph's vertices as fractions of the screen, x to the right and y downwards.
GRAPH = [(0.0, 0.657), (0.0855, 0.646), (0.1466, 0.7335), (0.1815, 0.6635), (0.2539, 0.1494), (0.3246, 0.3338),
         (0.3621, 0.4939), (0.4642, 0.4899), (0.5079, 0.5922), (0.5358, 0.6003), (0.5724, 0.7981),
         (0.6222, 0.7402), (0.6702, 0.7174), (0.7312, 0.2665), (0.781, 0.6043), (0.8368, 0.5653),
         (0.918, 0.6541), (1.0, 0.663)]
GRAPH_BASELINE = 0.66
# The 256 px master draws a grid of square cells of this size behind the graph.
GRID_CELL = 32


def graph_points(size, left, top, width, height):
    points = [(left + x * width, top + y * height) for x, y in GRAPH]
    if size not in PIXEL_GRID_SIZES:
        return points
    baseline = top + GRAPH_BASELINE * height
    snapped = []
    for index, (x, y) in enumerate(points):
        if index == 0:
            x = left
        elif index == len(points) - 1:
            x = left + width
        else:
            x = left + min(width - 1, math.floor(x - left)) + 0.5
        y = top + min(height - 1, math.floor(y - top)) + 0.5
        if snapped and abs(snapped[-1][0] - x) < 1:
            # Two vertices in one pixel column: the one farther from the baseline carries the shape.
            if abs(y - baseline) > abs(snapped[-1][1] - baseline):
                snapped[-1] = (snapped[-1][0], y)
            continue
        snapped.append((x, y))
    return snapped


def application_svg(size):
    frame_height, frame_top, border, radius = APPLICATION_FRAMES[size]
    left, top = border, frame_top + border
    width, height = size - 2 * border, frame_height - 2 * border
    bottom = top + height
    line = " ".join(f"{x:g},{y:g}" for x, y in graph_points(size, left, top, width, height))
    grid = ""
    if size == 256:
        columns = "".join(f'<rect x="{x}" y="{top}" width="1" height="{height}"/>'
                          for x in range(left + GRID_CELL, left + width, GRID_CELL))
        rows = "".join(f'<rect x="{left}" y="{y}" width="{width}" height="1"/>'
                       for y in range(top + GRID_CELL, bottom, GRID_CELL))
        grid = f'\n    <g fill="#0C4D6B">{columns}{rows}</g>'
    return f'''<svg xmlns="http://www.w3.org/2000/svg" width="{size}" height="{size}" viewBox="0 0 {size} {size}">
  <defs>
    <linearGradient id="border" x1="0" y1="{frame_top}" x2="0" y2="{frame_top + frame_height}" gradientUnits="userSpaceOnUse">
      <stop offset="0" stop-color="#11679A"/>
      <stop offset="1" stop-color="#064C73"/>
    </linearGradient>
    <linearGradient id="fill" x1="0" y1="{top + 0.2 * height:g}" x2="0" y2="{bottom}" gradientUnits="userSpaceOnUse">
      <stop offset="0" stop-color="#36A6AB"/>
      <stop offset="1" stop-color="#1F8397"/>
    </linearGradient>
    <clipPath id="screen">
      <rect x="{left}" y="{top}" width="{width}" height="{height}"/>
    </clipPath>
  </defs>
  <rect x="0" y="{frame_top}" width="{size}" height="{frame_height}" rx="{radius:g}" fill="url(#border)"/>
  <rect x="{left}" y="{top}" width="{width}" height="{height}" fill="#07425E"/>
  <g clip-path="url(#screen)">{grid}
    <polygon points="{left},{bottom} {line} {left + width},{bottom}" fill="url(#fill)"/>
    <polyline points="{line}" fill="none" stroke="#8BFAE4" stroke-width="{APPLICATION_STROKES[size]:g}" stroke-linejoin="round" stroke-linecap="round"/>
  </g>
</svg>
'''


def render_svg(svg, size):
    png = subprocess.run([RENDERER, "--width", str(size)], input=svg, check=True, capture_output=True).stdout
    return Image.open(io.BytesIO(png)).convert("RGBA")


def application_icon(folder):
    # Writes the SVG files and returns their renders, smallest first.
    folder.mkdir(parents=True, exist_ok=True)
    images = []
    for size in APPLICATION_SIZES:
        path = folder / ("task-mambler.svg" if size == 256 else f"task-mambler-{size}.svg")
        svg = application_svg(size)
        path.write_text(svg, encoding="utf-8")
        images.append(render_svg(svg.encode("utf-8"), size))
    return images


def setup_svg(size):
    master = SETUP_MASTER.read_bytes()
    if size == 256:
        return master

    # The print occupies half the icon width. Keep its strokes about one pixel
    # wide, simplify the peaks and omit the shipping marks when they blur.
    svg = ET.fromstring(master)
    if size < 64:
        svg.remove(svg.find("*[@id='shipping-marks']"))
    logo = svg.find("*[@id='task-mambler']")
    frame = logo.find("{*}rect")
    trace = logo.find("{*}polyline")
    stroke = max(10, 480 / size)
    logo.set("stroke-width", f"{stroke:g}")
    frame.attrib.update(x=f"{stroke / 2:g}", y=f"{32 + stroke / 2:g}",
                        width=f"{256 - stroke:g}", height=f"{192 - stroke:g}")
    trace.set("stroke-width", f"{max(8, 430 / size):g}")
    if size < 48:
        trace.set("points", "16,143 49,143 77,81 96,127 124,127 147,161 179,99 199,143 240,143")
    else:
        trace.set("points", "16,153 48,162 73,76 97,127 120,127 145,172 166,161 180,91 194,145 204,140 224,153 240,153")
    return ET.tostring(svg)


def window(draw, s):
    # A white pane with a slate outline and a teal title strip.
    u = s / 16
    draw.rounded_rectangle((1 * u, 2 * u, 15 * u, 14 * u), radius=1.5 * u, fill=(77, 91, 106, 255))
    draw.rounded_rectangle((2 * u, 3 * u, 14 * u, 13 * u), radius=0.8 * u, fill=(250, 252, 253, 255))
    draw.rounded_rectangle((2 * u, 3 * u, 14 * u, 6 * u), radius=0.8 * u, fill=(46, 160, 170, 255))
    draw.rectangle((2 * u, 5 * u, 14 * u, 6 * u), fill=(46, 160, 170, 255))


def service_host(draw, s):
    # A slate gear with eight teeth and a round hub.
    u = s / 16
    center = 8 * u
    outer, inner, hub = 7.2 * u, 5.4 * u, 2.2 * u
    points = []
    teeth = 8
    for tooth in range(teeth):
        base = tooth * 2 * math.pi / teeth
        for offset, radius in ((-0.30, inner), (-0.18, outer), (0.18, outer), (0.30, inner)):
            angle = base + offset
            points.append((center + radius * math.cos(angle), center + radius * math.sin(angle)))
    draw.polygon(points, fill=(93, 108, 124, 255))
    draw.ellipse((center - inner, center - inner, center + inner, center + inner), fill=(93, 108, 124, 255))
    draw.ellipse((center - hub, center - hub, center + hub, center + hub), fill=(0, 0, 0, 0))


def user(draw, s):
    # A slate head and shoulders on a pale blue disc.
    u = s / 16
    draw.ellipse((0.5 * u, 0.5 * u, 15.5 * u, 15.5 * u), fill=(214, 228, 240, 255))
    draw.ellipse((5.2 * u, 2.8 * u, 10.8 * u, 8.4 * u), fill=(70, 96, 122, 255))
    draw.chord((2.6 * u, 9.2 * u, 13.4 * u, 19.5 * u), 180, 360, fill=(70, 96, 122, 255))
    # Clips the shoulders to the disc.
    mask = Image.new("L", (s, s), 0)
    ImageDraw.Draw(mask).ellipse((0.5 * u, 0.5 * u, 15.5 * u, 15.5 * u), fill=255)
    draw.bitmap((0, 0), Image.eval(mask, lambda value: 255 - value), fill=(0, 0, 0, 0))


def service(draw, s):
    # A white six-tooth gear on a rounded teal tile.
    u = s / 16
    draw.rounded_rectangle((1 * u, 1 * u, 15 * u, 15 * u), radius=3 * u, fill=(38, 124, 150, 255))
    center = 8 * u
    outer, inner, hub = 5.6 * u, 4.0 * u, 1.7 * u
    points = []
    teeth = 6
    for tooth in range(teeth):
        base = tooth * 2 * math.pi / teeth
        for offset, radius in ((-0.38, inner), (-0.22, outer), (0.22, outer), (0.38, inner)):
            angle = base + offset
            points.append((center + radius * math.cos(angle), center + radius * math.sin(angle)))
    draw.polygon(points, fill=(255, 255, 255, 255))
    draw.ellipse((center - inner, center - inner, center + inner, center + inner), fill=(255, 255, 255, 255))
    draw.ellipse((center - hub, center - hub, center + hub, center + hub), fill=(38, 124, 150, 255))


TRAY_LEVELS = 12


def tray(level, s):
    # A teal frame around a dark well that fills with mint from the bottom, one level of
    # twelve per CPU load step. Drawn at each size on whole pixels, so the fill stays sharp.
    image = Image.new("RGBA", (s, s), (0, 0, 0, 0))
    draw = ImageDraw.Draw(image)
    border = max(1, round(s / 16))
    draw.rectangle((0, 0, s - 1, s - 1), fill=(20, 80, 110, 255))
    for x, y in ((0, 0), (s - 1, 0), (0, s - 1), (s - 1, s - 1)):
        image.putpixel((x, y), (0, 0, 0, 0))
    top, bottom = border, s - 1 - border
    draw.rectangle((border, top, s - 1 - border, bottom), fill=(12, 42, 58, 255))
    height = round((bottom - top + 1) * level / (TRAY_LEVELS - 1))
    if height:
        draw.rectangle((border, bottom - height + 1, s - 1 - border, bottom), fill=(120, 240, 215, 255))
    return image


OUTPUT.mkdir(parents=True, exist_ok=True)
images = application_icon(OUTPUT / "task-mambler")
images[-1].save(OUTPUT / "task-mambler.ico", format="ICO", sizes=[(size, size) for size in APPLICATION_SIZES],
                append_images=images[:-1])
images = [render_svg(setup_svg(size), size) for size in APPLICATION_SIZES]
images[-1].save(OUTPUT / "task-mambler-setup.ico", format="ICO", sizes=[(size, size) for size in APPLICATION_SIZES],
                append_images=images[:-1])
for name, function, sizes in (("window", window, ROW_SIZES), ("service-host", service_host, ROW_SIZES),
                              ("user", user, ROW_SIZES), ("service", service, ROW_SIZES)):
    images = [render(function, size) for size in sizes]
    images[-1].save(OUTPUT / f"{name}.ico", format="ICO", sizes=[(size, size) for size in sizes],
                    append_images=images[:-1])
for level in range(TRAY_LEVELS):
    images = [tray(level, size) for size in ROW_SIZES]
    images[-1].save(OUTPUT / f"tray-{level:02}.ico", format="ICO", sizes=[(size, size) for size in ROW_SIZES],
                    append_images=images[:-1])
