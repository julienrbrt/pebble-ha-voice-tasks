"""Print a coarse text map of a Pebble screenshot so a non-vision reader can
check the layout. Usage: python3 tools/shotmap.py IMAGE [CELLS]

Each cell is the dominant colour of a CELLS x CELLS block, as a letter:
  . black/outside circle   W white   B PictonBlue (idle)   R red   G green
  O orange   M BlueMoon (tasks bg)   D DukeBlue (tasks header)   C CadetBlue
  ? anything else (printed with its RGB once, as a legend)
"""

import sys
from collections import Counter

from PIL import Image

PALETTE = [
    ("W", (255, 255, 255)), ("B", (105, 181, 221)), ("R", (227, 84, 98)),
    ("G", (94, 152, 96)), ("O", (255, 170, 76)), ("M", (0, 125, 206)),
    ("D", (22, 99, 141)), ("C", (110, 180, 200)), ("N", (0, 34, 71)),
]


def main():
    path = sys.argv[1]
    cells = int(sys.argv[2]) if len(sys.argv) > 2 else 26
    im = Image.open(path).convert("RGB")
    w, h = im.size
    step = w / cells
    legend = {}
    print("%s: %dx%d, %d cells" % (path, w, h, cells))
    for cy in range(cells):
        row = []
        for cx in range(cells):
            box = (int(cx * step), int(cy * step), int((cx + 1) * step), int((cy + 1) * step))
            counts = Counter(im.crop(box).getdata())
            total = sum(counts.values())
            c = counts.most_common(1)[0][0]
            if sum(c) < 40:
                ch = "."
            else:
                ch = next((k for k, v in PALETTE if sum(abs(a - b) for a, b in zip(c, v)) < 40), None)
                if ch is None:
                    ch = legend.setdefault(c, chr(ord("a") + len(legend)))
            # Thin light or dark text never dominates a cell; mark cells that
            # contain it. Dark text only counts inside the circle (corners are
            # black by nature).
            white = sum(n for col, n in counts.items() if min(col) > 200)
            if ch != "W" and white > total * 0.08:
                ch = "w"
            elif ch == "B":
                dark = sum(n for col, n in counts.items() if max(col) < 40)
                if dark > total * 0.08:
                    ch = "k"
            row.append(ch)
        print("".join(row))
    for c, ch in legend.items():
        print("  %s = %s" % (ch, c))
    print("  w = cell contains white text (minority); k = dark text on the highlight")


if __name__ == "__main__":
    main()
