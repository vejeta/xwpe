"""Where the editor puts a dialog over the File Manager, computed from its
rules, for the rows of every display that assert a dialog's corner.

The File Manager window (and Save As) is placed by e_fm_centered_geometry in
we_fl_unix.c, when it opens and after every resize; a dialog over it, such as
the Message box of a refused folder, is centred on it by wpe_box_place_dialog
in we_layout.c.  A row asserts the corner these give for the screen's size
and the box's own size, never a constant that holds for one parity."""

# Three quarters of the screen as an end-minus-start offset, within these
# bounds, centred and never on column 0 or the bar row.
FM_SHARE_NUM, FM_SHARE_DEN = 3, 4
FM_MIN_W, FM_MAX_W = 55, 77
FM_MIN_H, FM_MAX_H = 20, 29
FM_FIRST = 1
FM_BELOW = 1          # the status row: a smaller screen cuts the window above it
FM_LEAST_H = 6 + 2 + 1  # never cut below: lists from row 6, two rows, a row under them


def _clamp(value, low, high):
    return max(low, min(high, value))


def file_manager_window(cols, rows):
    """(left, top, right, bottom) of the File Manager window on a screen of
    @cols x @rows: the same whether it opened at that size or was resized."""
    w = _clamp(cols * FM_SHARE_NUM // FM_SHARE_DEN, FM_MIN_W, FM_MAX_W)
    h = _clamp(rows * FM_SHARE_NUM // FM_SHARE_DEN, FM_MIN_H, FM_MAX_H)
    w = min(w, cols - 1 - FM_FIRST)
    h = max(FM_LEAST_H, min(h, rows - 1 - FM_BELOW - FM_FIRST))
    left = max(FM_FIRST, (cols - w) // 2)
    top = max(FM_FIRST, (rows - h) // 2)
    return left, top, left + w, top + h


def dialog_corner(window, width, height):
    """(top, left) of a dialog @width x @height, frame included, centred on
    @window: its end-minus-start offsets centred on the window's."""
    left, top, right, bottom = window
    return (top + (bottom - top - (height - 1)) // 2,
            left + (right - left - (width - 1)) // 2)


def dialog_corner_over_file_manager(cols, rows, width, height):
    """(top, left) of a dialog @width x @height over the File Manager on a
    screen of @cols x @rows."""
    return dialog_corner(file_manager_window(cols, rows), width, height)
