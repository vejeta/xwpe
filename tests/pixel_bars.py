"""Find the graphical editors' pixel scrollbars in a screen picture.

A vertical bar fills one cell column with its track colour and paints a solid
strip (groove and thumb) down the middle of it.  A frame line is one pixel
wide, the character-cell bar is a dither, and plain background has no strip,
so none of them reads as a bar.
"""

GRID_COLS = 128         # the columns of the windows these rows look at
STRIP = range(2, 6)     # the pixels of an 8-pixel cell the strip covers
BAR_MOST = 0.8          # of a band's pixel rows, for a bar that runs through it


def vbar_share(img, col, top, bottom):
    """The share of the pixel rows from @top to @bottom (fractions of the
    height) in which cell column @col holds a pixel scrollbar."""
    px = img.load()
    width, height = img.size
    cell = width // GRID_COLS
    left = col * cell
    rows = range(int(height * top), int(height * bottom))
    found = 0
    for y in rows:
        edge = px[left, y]
        strip = px[left + STRIP[0], y]
        if (px[left + cell - 1, y] == edge and strip != edge
                and all(px[left + x, y] == strip for x in STRIP)):
            found += 1
    return found / len(rows)
