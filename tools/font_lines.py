"""Box drawing (U+2500-257F) and block elements (U+2580-259F), drawn from a font's line widths rather than by hand
(docs/architecture/console.md): pure geometry, the same rules for every size, so the lines of neighbouring cells meet.

A font asks for them with a header line "lines <light> <heavy> <gap>": a light line's width, a heavy one's, and the
gap between a double line's two light lines. Each line is centred in the cell.
"""

# Each box character's arms, up, right, down, left: '.' none, 'l' light, 'h' heavy, 'd' double.
ARMS = {
    0x2500: ".l.l", 0x2501: ".h.h", 0x2502: "l.l.", 0x2503: "h.h.",
    0x250C: ".ll.", 0x250D: ".hl.", 0x250E: ".lh.", 0x250F: ".hh.",
    0x2510: "..ll", 0x2511: "..lh", 0x2512: "..hl", 0x2513: "..hh",
    0x2514: "ll..", 0x2515: "lh..", 0x2516: "hl..", 0x2517: "hh..",
    0x2518: "l..l", 0x2519: "l..h", 0x251A: "h..l", 0x251B: "h..h",
    0x251C: "lll.", 0x251D: "lhl.", 0x251E: "hll.", 0x251F: "llh.",
    0x2520: "hlh.", 0x2521: "hhl.", 0x2522: "lhh.", 0x2523: "hhh.",
    0x2524: "l.ll", 0x2525: "l.lh", 0x2526: "h.ll", 0x2527: "l.hl",
    0x2528: "h.hl", 0x2529: "h.lh", 0x252A: "l.hh", 0x252B: "h.hh",
    0x252C: ".lll", 0x252D: ".llh", 0x252E: ".hll", 0x252F: ".hlh",
    0x2530: ".lhl", 0x2531: ".lhh", 0x2532: ".hhl", 0x2533: ".hhh",
    0x2534: "ll.l", 0x2535: "ll.h", 0x2536: "lh.l", 0x2537: "lh.h",
    0x2538: "hl.l", 0x2539: "hl.h", 0x253A: "hh.l", 0x253B: "hh.h",
    0x253C: "llll", 0x253D: "lllh", 0x253E: "lhll", 0x253F: "lhlh",
    0x2540: "hlll", 0x2541: "llhl", 0x2542: "hlhl", 0x2543: "hllh",
    0x2544: "hhll", 0x2545: "llhh", 0x2546: "lhhl", 0x2547: "hhlh",
    0x2548: "lhhh", 0x2549: "hlhh", 0x254A: "hhhl", 0x254B: "hhhh",
    0x2550: ".d.d", 0x2551: "d.d.", 0x2552: ".dl.", 0x2553: ".ld.",
    0x2554: ".dd.", 0x2555: "..ld", 0x2556: "..dl", 0x2557: "..dd",
    0x2558: "ld..", 0x2559: "dl..", 0x255A: "dd..", 0x255B: "l..d",
    0x255C: "d..l", 0x255D: "d..d", 0x255E: "ldl.", 0x255F: "dld.",
    0x2560: "ddd.", 0x2561: "l.ld", 0x2562: "d.dl", 0x2563: "d.dd",
    0x2564: ".dld", 0x2565: ".ldl", 0x2566: ".ddd", 0x2567: "ld.d",
    0x2568: "dl.l", 0x2569: "dd.d", 0x256A: "ldld", 0x256B: "dldl",
    0x256C: "dddd",
    0x2574: "...l", 0x2575: "l...", 0x2576: ".l..", 0x2577: "..l.",
    0x2578: "...h", 0x2579: "h...", 0x257A: ".h..", 0x257B: "..h.",
    0x257C: ".h.l", 0x257D: "l.h.", 0x257E: ".l.h", 0x257F: "h.l.",
}

# Dashed lines: (weight, horizontal, dashes).
DASHES = {
    0x2504: ("l", True, 3), 0x2505: ("h", True, 3), 0x2506: ("l", False, 3), 0x2507: ("h", False, 3),
    0x2508: ("l", True, 4), 0x2509: ("h", True, 4), 0x250A: ("l", False, 4), 0x250B: ("h", False, 4),
    0x254C: ("l", True, 2), 0x254D: ("h", True, 2), 0x254E: ("l", False, 2), 0x254F: ("h", False, 2),
}

# Rounded corners: the arms they join, right or left and down or up.
ARCS = {0x256D: (1, 1), 0x256E: (-1, 1), 0x256F: (-1, -1), 0x2570: (1, -1)}

# Block elements: rectangles as eighths of the cell, (left, top, right, bottom); the shades are patterns.
EIGHTHS = {
    0x2580: (0, 0, 8, 4), 0x2581: (0, 7, 8, 8), 0x2582: (0, 6, 8, 8), 0x2583: (0, 5, 8, 8),
    0x2584: (0, 4, 8, 8), 0x2585: (0, 3, 8, 8), 0x2586: (0, 2, 8, 8), 0x2587: (0, 1, 8, 8),
    0x2588: (0, 0, 8, 8), 0x2589: (0, 0, 7, 8), 0x258A: (0, 0, 6, 8), 0x258B: (0, 0, 5, 8),
    0x258C: (0, 0, 4, 8), 0x258D: (0, 0, 3, 8), 0x258E: (0, 0, 2, 8), 0x258F: (0, 0, 1, 8),
    0x2590: (4, 0, 8, 8), 0x2594: (0, 0, 8, 1), 0x2595: (7, 0, 8, 8),
}
# Quadrants: upper left, upper right, lower left, lower right.
QUADRANTS = {
    0x2596: "..x.", 0x2597: "...x", 0x2598: "x...", 0x2599: "x.xx", 0x259A: "x..x",
    0x259B: "xxx.", 0x259C: "xx.x", 0x259D: ".x..", 0x259E: ".xx.", 0x259F: ".xxx",
}
# 25%, 50% and 75% of the pixels, spread evenly.
SHADES = {
    0x2591: lambda x, y: x % 2 == 0 and y % 2 == 0,
    0x2592: lambda x, y: (x + y) % 2 == 0,
    0x2593: lambda x, y: not (x % 2 == 1 and y % 2 == 1),
}

FIRST, LAST = 0x2500, 0x259F


class Lines:
    def __init__(self, width, height, light, heavy, gap):
        self.width, self.height = width, height
        self.light, self.heavy, self.gap = light, heavy, gap

    # A line of the weight across an axis of the size: its first pixel and its width. A double line is its outer edge
    # and the whole width of both lines with their gap.
    def band(self, weight, size):
        span = {"l": self.light, "h": self.heavy, "d": 2 * self.light + self.gap}[weight]
        return (size - span) // 2, span


def blank(width, height):
    return [[False] * width for _ in range(height)]


def fill(pixels, left, top, right, bottom, value=True):
    for y in range(max(top, 0), min(bottom, len(pixels))):
        for x in range(max(left, 0), min(right, len(pixels[0]))):
            pixels[y][x] = value


# The arm's span along its own axis, from the cell's edge to where it meets the others. size: the cell along the
# arm (its width for left and right), which is where the perpendicular lines lie; across: the perpendicular arms'
# weights, both sides; opposite: the arm across the centre; forward: True for right and down.
def arm_span(lines, weight, size, across, opposite, forward):
    light_start, light_width = lines.band("l", size)
    if weight != "d" and opposite not in (".", "d"):
        start, end = light_start, light_start + light_width
    elif "d" in across:
        outer, span = lines.band("d", size)
        through = across[0] == "d" and across[1] == "d" and weight != "d"
        if weight == "d":
            start, end = outer, outer + span
        elif through:
            start, end = outer + span - lines.light, outer + lines.light
        else:
            start, end = outer, outer + span
    else:
        present = [lines.band(arm, size) for arm in across if arm != "."] or [lines.band(weight if weight != "d"
                                                                                        else "l", size)]
        start, end = min(band[0] for band in present), max(band[0] + band[1] for band in present)
    return (start, size) if forward else (0, end)


def box(lines, arms):
    width, height = lines.width, lines.height
    pixels = blank(width, height)
    up, right, down, left = arms
    vertical, horizontal = (up, down), (right, left)
    # The arms as (weight, horizontal, forward, opposite, across).
    every = [(up, False, False, down, horizontal), (right, True, True, left, vertical),
             (down, False, True, up, horizontal), (left, True, False, right, vertical)]
    for weight, is_horizontal, forward, opposite, across in every:
        if weight != "d":
            continue
        own_size, across_size = (width, height) if is_horizontal else (height, width)
        outer, span = lines.band("d", across_size)
        start, end = arm_span(lines, weight, own_size, across, opposite, forward)
        gap_start, gap_end = (start + lines.light, end) if forward else (start, end - lines.light)
        if "d" not in across:
            gap_start, gap_end = start, end
        if is_horizontal:
            fill(pixels, start, outer, end, outer + span)
            fill(pixels, gap_start, outer + lines.light, gap_end, outer + span - lines.light, False)
        else:
            fill(pixels, outer, start, outer + span, end)
            fill(pixels, outer + lines.light, gap_start, outer + span - lines.light, gap_end, False)
    if "d" in vertical and "d" in horizontal:
        open_double_centre(lines, pixels, arms)
    for weight, is_horizontal, forward, opposite, across in every:
        if weight in ".d":
            continue
        own_size, across_size = (width, height) if is_horizontal else (height, width)
        line_start, line_width = lines.band(weight, across_size)
        start, end = arm_span(lines, weight, own_size, across, opposite, forward)
        if is_horizontal:
            fill(pixels, start, line_start, end, line_start + line_width)
        else:
            fill(pixels, line_start, start, line_start + line_width, end)
    return pixels


# Where double lines cross, each line's piece between the other two is cut where an arm leaves on that side, so the
# corners stay open: the top line where an arm goes up, and so on.
def open_double_centre(lines, pixels, arms):
    up, right, down, left = arms
    column, span = lines.band("d", lines.width)
    row, _ = lines.band("d", lines.height)
    inner_left, inner_right = column + lines.light, column + span - lines.light
    inner_top, inner_bottom = row + lines.light, row + span - lines.light
    if up != ".":
        fill(pixels, inner_left, row, inner_right, inner_top, False)
    if down != ".":
        fill(pixels, inner_left, inner_bottom, inner_right, row + span, False)
    if left != ".":
        fill(pixels, column, inner_top, inner_left, inner_bottom, False)
    if right != ".":
        fill(pixels, inner_right, inner_top, column + span, inner_bottom, False)


def dashed(lines, weight, is_horizontal, dashes):
    width, height = lines.width, lines.height
    pixels = blank(width, height)
    length = width if is_horizontal else height
    line_start, line_width = lines.band(weight, height if is_horizontal else width)
    for dash in range(dashes):
        start, end = round(dash * length / dashes), round((dash + 1) * length / dashes)
        gap = max(1, (length // dashes) // 2)
        start, end = start + gap // 2, end - (gap - gap // 2)
        if is_horizontal:
            fill(pixels, start, line_start, end, line_start + line_width)
        else:
            fill(pixels, line_start, start, line_start + line_width, end)
    return pixels


# A quarter circle joining the light lines' centres, then straight on to the edges.
def arc(lines, toward_x, toward_y):
    width, height = lines.width, lines.height
    pixels = blank(width, height)
    column, line_width = lines.band("l", width)
    row, _ = lines.band("l", height)
    centre_x, centre_y = column + line_width / 2, row + line_width / 2
    radius = (width - line_width) // 2
    arc_x, arc_y = centre_x + toward_x * radius, centre_y + toward_y * radius
    for y in range(height):
        for x in range(width):
            px, py = x + 0.5, y + 0.5
            if (px - arc_x) * toward_x <= 0 and (py - arc_y) * toward_y <= 0:
                distance = ((px - arc_x) ** 2 + (py - arc_y) ** 2) ** 0.5
                pixels[y][x] = abs(distance - radius) < line_width / 2 + 0.2
            elif (px - arc_x) * toward_x > 0 and row <= y < row + line_width:
                pixels[y][x] = True
            elif (py - arc_y) * toward_y > 0 and column <= x < column + line_width:
                pixels[y][x] = True
    return pixels


# Corner to corner: each row's pixels within half a line of the diagonal, measured across the row.
def diagonal(lines, rising):
    width, height = lines.width, lines.height
    pixels = blank(width, height)
    half = lines.light / 2 * (1 + (width / height) ** 2) ** 0.5
    for y in range(height):
        along = (y + 0.5) / height * width
        centre = width - along if rising else along
        for x in range(width):
            pixels[y][x] = abs(x + 0.5 - centre) <= half
    return pixels


def block(lines, character):
    width, height = lines.width, lines.height
    pixels = blank(width, height)
    if character in EIGHTHS:
        left, top, right, bottom = EIGHTHS[character]
        fill(pixels, left * width // 8, top * height // 8, right * width // 8, bottom * height // 8)
    elif character in QUADRANTS:
        for index, mark in enumerate(QUADRANTS[character]):
            if mark == "x":
                left, top = index % 2 * width // 2, index // 2 * height // 2
                fill(pixels, left, top, left + width // 2, top + height // 2)
    else:
        for y in range(height):
            for x in range(width):
                pixels[y][x] = SHADES[character](x, y)
    return pixels


def glyph(lines, character):
    if character in ARMS:
        return box(lines, ARMS[character])
    if character in DASHES:
        return dashed(lines, *DASHES[character])
    if character in ARCS:
        return arc(lines, *ARCS[character])
    if character in (0x2571, 0x2572):
        return diagonal(lines, character == 0x2571)
    if character == 0x2573:
        rising, falling = diagonal(lines, True), diagonal(lines, False)
        return [[a or b for a, b in zip(top, bottom)] for top, bottom in zip(rising, falling)]
    return block(lines, character)


# Every box and block character as rows of '#' and '.', by code point.
def draw_all(width, height, light, heavy, gap):
    lines = Lines(width, height, light, heavy, gap)
    return {character: ["".join("#" if lit else "." for lit in row) for row in glyph(lines, character)]
            for character in range(FIRST, LAST + 1)}
