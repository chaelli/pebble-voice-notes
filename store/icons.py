#!/usr/bin/env -S uv run --script
# /// script
# requires-python = ">=3.11"
# dependencies = ["pillow"]
# ///
"""Draws the app's icons: a microphone with a check mark."""

from pathlib import Path

from PIL import Image, ImageDraw

STORE = Path(__file__).parent
MENU_ICON = STORE.parent / "resources" / "images" / "menu_icon.png"

# The menu icon is drawn pixel by pixel: the large drawing, scaled down to 25
# pixels, turns into grey smudges, and the watch only has black and transparent.
MENU_PIXELS = """
.........................
......###................
.....#####...............
....#######..............
....#######..............
....#######..............
....#######..............
....#######..............
....#######..............
.##.#######.##...........
.##.#######.##.........##
.##..#####..##........###
.##...###...##.......###.
.##.........##......###..
..##.......##......###...
...###...###..##..###....
....#######...###.###....
......###......#####.....
......###.......###......
......###........#.......
......###................
...#########.............
...#########.............
.........................
.........................
"""

BACKGROUND = (0, 85, 170, 255)
FOREGROUND = (255, 255, 255, 255)
# The large icon is drawn on a square of this many units.
UNITS = 144
SUPERSAMPLING = 8


def menu_icon() -> Image.Image:
    rows = MENU_PIXELS.split()
    image = Image.new("RGBA", (len(rows[0]), len(rows)), (0, 0, 0, 0))
    for y, row in enumerate(rows):
        for x, pixel in enumerate(row):
            if pixel == "#":
                image.putpixel((x, y), (0, 0, 0, 255))
    return image


def store_icon(size: int) -> Image.Image:
    side = UNITS * SUPERSAMPLING
    image = Image.new("RGBA", (side, side), BACKGROUND)
    draw = ImageDraw.Draw(image)

    def scaled(*values: float) -> list[float]:
        return [value * SUPERSAMPLING for value in values]

    def stroke(points: list[tuple[float, float]], width: float) -> None:
        draw.line(
            [tuple(scaled(*point)) for point in points],
            fill=FOREGROUND,
            width=int(width * SUPERSAMPLING),
            joint="curve",
        )
        radius = width / 2
        for x, y in (points[0], points[-1]):
            draw.ellipse(scaled(x - radius, y - radius, x + radius, y + radius), fill=FOREGROUND)

    draw.rounded_rectangle(scaled(40, 22, 72, 86), radius=16 * SUPERSAMPLING, fill=FOREGROUND)
    draw.arc(scaled(26, 40, 86, 100), 0, 180, fill=FOREGROUND, width=9 * SUPERSAMPLING)
    stroke([(30.5, 60), (30.5, 70)], 9)
    stroke([(81.5, 60), (81.5, 70)], 9)
    stroke([(56, 98), (56, 118)], 9)
    stroke([(40, 118), (72, 118)], 9)
    stroke([(83, 100), (97, 114), (124, 80)], 13)

    return image.resize((size, size), Image.Resampling.LANCZOS)


if __name__ == "__main__":
    menu_icon().save(MENU_ICON)
    for size in (80, 144):
        store_icon(size).save(STORE / f"icon-{size}.png")
