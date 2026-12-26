#!/usr/bin/env -S uv run --script
# /// script
# requires-python = ">=3.11"
# dependencies = ["pillow"]
# ///
"""Makes the app's icons: a voice note held by a pin."""

from pathlib import Path

from PIL import Image

STORE = Path(__file__).parent
MENU_ICON = STORE.parent / "resources" / "images" / "menu_icon.png"

# The menu icon is drawn pixel by pixel: the store artwork, scaled down to 25
# pixels, turns into smudges, and this icon must be only black and transparent.
MENU_PIXELS = """
.........................
..........#####..........
.........#######.........
.........#######.........
.........#######.........
.#######.#######.#######.
.#######..#####..#######.
.##.........#.........##.
.##.........#.........##.
.##...................##.
.##........##.........##.
.##.....##.##.##......##.
.##.....##.##.##......##.
.##..##.##.##.##.##...##.
.##..##.##.##.##.##...##.
.##..##.##.##.##.##...##.
.##.....##.##.##......##.
.##.....##.##.##.#######.
.##........##....#######.
.##..............##..##..
.##..............##.##...
.##..............####....
.##..............###.....
.##################......
.#################.......
"""

SOURCE = STORE / "icon-source.png"


def menu_icon() -> Image.Image:
    rows = MENU_PIXELS.split()
    image = Image.new("RGBA", (len(rows[0]), len(rows)), (0, 0, 0, 0))
    for y, row in enumerate(rows):
        for x, pixel in enumerate(row):
            if pixel == "#":
                image.putpixel((x, y), (0, 0, 0, 255))
    return image


if __name__ == "__main__":
    menu_icon().save(MENU_ICON)
    source = Image.open(SOURCE)
    for size in (80, 144):
        source.resize((size, size), Image.Resampling.LANCZOS).save(STORE / f"icon-{size}.png")
