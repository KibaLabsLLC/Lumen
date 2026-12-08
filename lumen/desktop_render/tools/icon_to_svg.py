#!/usr/bin/env python3
"""Converts Ash vector icon sources (*.icon) into plain SVG files.

The shell does not ship the icons it paints as images: it draws them from the
vector source DSL in ash/resources/vector_icons. This script reads a copy of
that source and writes the equivalent SVG path, so the desktop render in
lumen/desktop_render draws the same art with the same coordinates.

Usage: icon_to_svg.py <input.icon> <output.svg>
"""

import re
import sys

# Commands of ui/gfx/vector_icon_types.h. Each entry is the number of
# arguments the command takes, or None for the commands handled specially.
ARG_COUNTS = {
    "MOVE_TO": 2,
    "LINE_TO": 2,
    "R_LINE_TO": 2,
    "H_LINE_TO": 1,
    "R_H_LINE_TO": 1,
    "V_LINE_TO": 1,
    "R_V_LINE_TO": 1,
    "CUBIC_TO": 6,
    "R_CUBIC_TO": 6,
    "QUADRATIC_TO": 4,
    "R_QUADRATIC_TO": 4,
    "ARC_TO": 7,
    "R_ARC_TO": 7,
    "CIRCLE": 3,
    "OVAL": 4,
    "RECT": 4,
    "ROUND_RECT": 5,
}

# The SVG command each source command maps to. Relative commands map to their
# lowercase SVG counterpart, which is exactly what the source means.
SVG_COMMAND = {
    "MOVE_TO": "M",
    "LINE_TO": "L",
    "R_LINE_TO": "l",
    "H_LINE_TO": "H",
    "R_H_LINE_TO": "h",
    "V_LINE_TO": "V",
    "R_V_LINE_TO": "v",
    "CUBIC_TO": "C",
    "R_CUBIC_TO": "c",
    "QUADRATIC_TO": "Q",
    "R_QUADRATIC_TO": "q",
    "ARC_TO": "A",
    "R_ARC_TO": "a",
}


def tokenize(source):
    """Yields the commands and arguments of an icon source."""
    # Strip the licence header, which is C++ comments before the first command.
    body = re.sub(r"//[^\n]*\n", "", source)
    # Commands are upper case words; everything else is a number, which may be
    # written without a leading zero (0.5 as .5).
    for match in re.finditer(r"[A-Z][A-Z_0-9]*|-?[0-9]*\.?[0-9]+", body):
        yield match.group(0)


def format_number(value):
    text = f"{value:.4f}".rstrip("0").rstrip(".")
    return "0" if text in ("", "-0") else text


def convert(source) -> tuple[float, list[str]]:
    tokens = list(tokenize(source))
    canvas = 20.0
    paths = []
    current = []
    index = 0

    def arguments(count):
        nonlocal index
        values = [float(token) for token in tokens[index : index + count]]
        if len(values) != count:
            raise ValueError(f"truncated command at token {index}")
        index += count
        return values

    while index < len(tokens):
        token = tokens[index]
        index += 1

        if token == "CANVAS_DIMENSIONS":
            canvas = arguments(1)[0]
            continue
        if token == "CLOSE":
            # CLOSE ends a subpath of the same path (a counter-wound subpath is
            # what makes the battery an outline); only NEW_PATH starts a path.
            current.append("Z")
            continue
        if token == "NEW_PATH":
            paths.append(" ".join(current))
            current = []
            continue

        count = ARG_COUNTS.get(token)
        if count is None:
            raise ValueError(f"unsupported icon command {token!r}")

        values = arguments(count)
        if token == "CIRCLE":
            cx, cy, r = values
            current.append(
                f"M {format_number(cx + r)} {format_number(cy)} "
                f"A {format_number(r)} {format_number(r)} 0 1 0 "
                f"{format_number(cx - r)} {format_number(cy)} "
                f"A {format_number(r)} {format_number(r)} 0 1 0 "
                f"{format_number(cx + r)} {format_number(cy)} Z"
            )
            continue
        if token == "OVAL":
            x, y, width, height = values
            rx, ry = width / 2, height / 2
            cx, cy = x + rx, y + ry
            current.append(
                f"M {format_number(cx - rx)} {format_number(cy)} "
                f"A {format_number(rx)} {format_number(ry)} 0 1 0 "
                f"{format_number(cx + rx)} {format_number(cy)} "
                f"A {format_number(rx)} {format_number(ry)} 0 1 0 "
                f"{format_number(cx - rx)} {format_number(cy)} Z"
            )
            continue
        if token == "RECT":
            x, y, width, height = values
            current.append(
                f"M {format_number(x)} {format_number(y)} "
                f"H {format_number(x + width)} V {format_number(y + height)} "
                f"H {format_number(x)} Z"
            )
            continue
        if token == "ROUND_RECT":
            x, y, width, height, radius = values
            current.append(round_rect(x, y, width, height, radius))
            continue

        current.append(
            SVG_COMMAND[token] + " " + " ".join(format_number(v) for v in values)
        )

    if current:
        paths.append(" ".join(current))
    return canvas, [path for path in paths if path.strip()]


def round_rect(x, y, width, height, radius):
    n = format_number
    r = radius
    return (
        f"M {n(x + r)} {n(y)} H {n(x + width - r)} "
        f"A {n(r)} {n(r)} 0 0 1 {n(x + width)} {n(y + r)} "
        f"V {n(y + height - r)} "
        f"A {n(r)} {n(r)} 0 0 1 {n(x + width - r)} {n(y + height)} "
        f"H {n(x + r)} "
        f"A {n(r)} {n(r)} 0 0 1 {n(x)} {n(y + height - r)} "
        f"V {n(y + r)} "
        f"A {n(r)} {n(r)} 0 0 1 {n(x + r)} {n(y)} Z"
    )


def main():
    if len(sys.argv) != 3:
        print(__doc__)
        return 1

    with open(sys.argv[1], encoding="utf-8") as source_file:
        source = source_file.read()

    canvas, paths = convert(source)
    # Each NEW_PATH of an icon is its own path, filled with the even-odd rule
    # (gfx::PaintPath starts every path with kEvenOdd). currentColor keeps the
    # icon tintable from CSS, which is how the shell tints its icons from the
    # color provider.
    path_elements = "\n".join(
        f'  <path fill="currentColor" fill-rule="evenodd" d="{path}"/>'
        for path in paths
    )
    svg = (
        f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {canvas:g} '
        f'{canvas:g}">\n{path_elements}\n</svg>\n'
    )
    with open(sys.argv[2], "w", encoding="utf-8") as svg_file:
        svg_file.write(svg)
    return 0


if __name__ == "__main__":
    sys.exit(main())
