"""File-Manager initial layout: centred, and grows with the terminal (capped).

Opening wpe/we with no file (or pressing F3) shows the File-Manager.  It used to
be a fixed ~56x21 box pinned near the top-left, wasting a big terminal.  It is
now centred and sized to ~3/4 of the screen, clamped to a sane min/max -- so on
a tall terminal the DirTree and Files list boxes get many more rows.

Geometry lives in e_fm_centered_geometry (we_fl_unix.c); every inner widget
already scales off the window box, so this one function drives it.

Run: tests/.venv/bin/python -m pytest -v tests/test_file_manager_layout.py
"""
import os
import pty

import pyte
import pytest

import gui_owner
from test_utf8_border import SafeScreen

# Honour $WPE_BIN like the rest of the suite, so this runs against the installed
# /usr/bin/wpe under autopkgtest (where there is no in-tree ../we), not only the
# build tree.  The File Manager is the same in either mode.
WE = os.environ.get("WPE_BIN") or os.path.join(os.path.dirname(__file__), "..", "we")
FM_TITLE = "File-Manager"
# Seconds the File-Manager gets to paint, then to stay quiet, before it is read.
FM_PAINT_S = 2.0
FM_QUIET_S = 0.4


def _open_fm(cols, rows):
    """Launch `we` with no file at cols x rows; return the screen display lines."""
    screen = SafeScreen(cols, rows)
    stream = pyte.Stream(screen)
    mfd, sfd = pty.openpty()
    owner = gui_owner.current()
    # The owner sizes the pty before the start and gives the editor a folder
    # of its own as HOME and working directory.
    owned = gui_owner.Terminal.start(owner, WE, [], owner.tool_home(),
                                     owner.tool_home(), mfd, sfd, (cols, rows),
                                     on_output=lambda data: stream.feed(
                                         data.decode("utf-8", "replace")),
                                     read_in_waits=True)
    os.close(sfd)
    try:
        gui_owner.read_for(FM_PAINT_S, "the File-Manager's first paint")
        gui_owner.read_for(FM_QUIET_S, "the File-Manager at rest")
        return list(screen.display)
    finally:
        owned.end_for_row()
        os.close(mfd)


def _box_metrics(lines, cols):
    """(left, right, width, height) of the File-Manager box from its frame."""
    title = next((i for i, l in enumerate(lines) if FM_TITLE in l), None)
    assert title is not None, "File-Manager did not open:\n%s" % "\n".join(lines)
    row = lines[title]
    left = len(row) - len(row.lstrip())
    right = len(row.rstrip()) - 1
    width = right - left
    # The bottom border is a second full row of the horizontal frame char (the
    # char just right of the top-left corner); interior rows have few of it.
    hchar = row[left + 1]
    border_rows = [i for i, l in enumerate(lines)
                   if l.count(hchar) >= max(8, width // 2)]
    bottom = max(border_rows)
    return left, right, width, bottom - title


def test_file_manager_centered_and_taller_on_a_big_terminal():
    small = _open_fm(80, 24)
    big = _open_fm(120, 40)

    sl, sr, sw, sh = _box_metrics(small, 80)
    bl, br, bw, bh = _box_metrics(big, 120)

    # 1. Centred at 120 cols: left margin ~= right margin.
    left_margin, right_margin = bl, 120 - 1 - br
    assert abs(left_margin - right_margin) <= 3, \
        "File-Manager is not centred at 120 cols (left=%d right=%d):\n%s" \
        % (left_margin, right_margin, "\n".join(big))

    # 2. Taller and wider on the big terminal than on 80x24...
    assert bh > sh, \
        "box did not grow taller (80x24 h=%d, 120x40 h=%d)" % (sh, bh)
    assert bw > sw, \
        "box did not grow wider (80x24 w=%d, 120x40 w=%d)" % (sw, bw)

    # 3. ...but capped, not edge-to-edge (the 'sensible height/width' bound).
    assert bh <= 30, "box height not capped (h=%d)" % bh
    assert bw <= 78, "box width not capped (w=%d)" % bw

    # 4. Small terminal stays about its historical size (centred, ~20 tall).
    assert 18 <= sh <= 22, "80x24 box height changed unexpectedly (h=%d)" % sh
