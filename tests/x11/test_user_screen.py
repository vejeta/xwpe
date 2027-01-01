"""Alt-F5 "User Screen" tests for xwpe (X11 and Wayland) -- the embedded VT
terminal.

The console backend (wpe) hands the real terminal back to the program for the
Borland Alt-F5 User Screen.  The graphical backends (xwpe) have no terminal to
drop to, so they INTERPRET the captured program output with libvterm and paint
the resulting cell grid inside the xwpe window (e_vterm_user_screen,
we_vterm.c).  The Wayland twin (tests/wayland/test_user_screen.py) runs this
same body under its own fixture.

Flow exercised here: open a program that PAINTS its screen (paint.c -- ANSI
colour + cursor addressing), Ctrl-F9 to build+run (which captures the output),
then Alt-F5.  The painted colours (pure red AND pure green, which never appear
in the dark-blue editor chrome) must show up, proving the VT terminal rendered
the program output rather than just focusing the line-oriented Messages panel.
A keypress must then restore the editor.

Requires libvterm (HAVE_VTERM); without it Alt-F5 falls back to the Messages
panel and this test is skipped.
"""
import os
import time

import pytest

from build_config import requires_gui
from conftest import HERE, changed_pixels
from gui_owner import RUN_LOOP_ENTERED, holds_within, trace_text
from pixel_bars import BAR_MOST, vbar_share

BUILD_WAIT_S = 25.0   # the build and the first run are done by then
EXE_POLL_S = 0.25
RUN_LOOP_LEFT = "modal leave depth=0"     # the trace line: the run is over
RUN_END_S = 4.0       # a program that only paints has ended within this of its start
SAMPLE = os.path.normpath(os.path.join(HERE, "..", "inputs", "paint.c"))


def _paint_source():
    """The text of the program that paints its screen (tests/inputs/paint.c)."""
    assert os.path.exists(SAMPLE), "missing sample %s" % SAMPLE
    with open(SAMPLE, encoding="utf-8") as fh:
        return fh.read()


pytestmark = requires_gui("libvterm")


def program(source):
    """The row edits the program @source instead of the fixture's t.c."""
    return pytest.mark.parametrize(
        "xwpe", [{"XWPE_TEST_SOURCE": source, "XWPE_TEST_UI_TRACE": True}],
        indirect=True)


paints = program(_paint_source())


def _count_hue(img, hue, step=2):
    """Count strongly red/green pixels (sampled every `step` px).

    Hue-based rather than exact-match: the program's ANSI red is mapped to the
    NEAREST xwpe palette entry (Red3 = (205,0,0), not pure (255,0,0)) and the
    glyphs are anti-aliased, so we look for a dominant channel with the other
    two suppressed.  Neither hue appears in the dark-slate-blue/grey editor
    chrome, so a non-zero count proves the program's screen was painted."""
    px = img.load()
    w, h = img.size
    n = 0
    for y in range(0, h, step):
        for x in range(0, w, step):
            r, g, b = px[x, y][:3]
            if hue == "red" and r > 120 and g < 80 and b < 80:
                n += 1
            elif hue == "green" and g > 120 and r < 80 and b < 80:
                n += 1
    return n


def _run_program(sess):
    """Ctrl-F9: build + run the painting program, capturing its output.  Wait
    for the executable to land on disk and then for the editor to say the run
    is over: until then Alt-F5 has no output to show."""
    exe = os.path.splitext(sess.srcfile)[0] + ".e"
    sess.key("ctrl+F9")
    def built():
        assert sess.proc.poll() is None, "xwpe died during Ctrl-F9 Run"
        return os.path.exists(exe)

    assert holds_within(built, "Ctrl-F9 to build the program", BUILD_WAIT_S,
                        poll=EXE_POLL_S), \
        "Ctrl-F9 should build+run the program (no %s)" % exe

    def run_started():
        return RUN_LOOP_ENTERED in trace_text(sess.ui_trace)

    def run_over():
        said = trace_text(sess.ui_trace)
        return RUN_LOOP_LEFT in said[said.rfind(RUN_LOOP_ENTERED):]

    assert holds_within(run_started, "the program's run to start", BUILD_WAIT_S,
                        poll=EXE_POLL_S), \
        "the program was not run:\n" + trace_text(sess.ui_trace)[-600:]
    assert holds_within(run_over, "the program's run to end", RUN_END_S,
                        poll=EXE_POLL_S), \
        "the run did not end:\n" + trace_text(sess.ui_trace)[-600:]


@paints
def test_user_screen_renders_program_colours(xwpe):
    """Alt-F5 paints the program's ANSI screen (red + green) via libvterm."""
    sess = xwpe
    _run_program(sess)

    before = sess.screenshot()
    sess.key("alt+F5")               # User Screen
    time.sleep(1.0)
    after = sess.screenshot()
    assert sess.proc.poll() is None, "xwpe died during Alt-F5 User Screen"

    assert changed_pixels(before, after) > 3000, \
        "Alt-F5 should replace the editor with the program's screen"
    # The editor chrome (dark slate blue + grey + black) has zero red/green
    # hue pixels, so a clear non-zero count of BOTH proves the program's own
    # coloured screen was painted.  The "red" label is only three glyphs, so
    # the floor stays low while remaining far above the chrome's zero.
    red = _count_hue(after, "red")
    green = _count_hue(after, "green")
    assert red > 5 and green > 5, \
        "User Screen should show the program's ANSI red+green " \
        "(red=%d green=%d)" % (red, green)


@paints
def test_user_screen_key_returns_to_editor(xwpe):
    """A keypress dismisses the User Screen and restores the editor."""
    sess = xwpe
    _run_program(sess)

    editor = sess.screenshot()
    sess.key("alt+F5")
    time.sleep(1.0)
    user_screen = sess.screenshot()
    assert changed_pixels(editor, user_screen) > 3000, \
        "Alt-F5 should switch away from the editor"

    sess.key("Return")               # any key returns
    time.sleep(1.0)
    restored = sess.screenshot()
    assert sess.proc.poll() is None, "xwpe died returning from User Screen"
    assert changed_pixels(user_screen, restored) > 3000, \
        "A keypress should leave the User Screen"
    assert changed_pixels(editor, restored) < changed_pixels(editor, user_screen), \
        "The restored screen should resemble the editor again"


def _nonblack_in_band(img, y0, y1, floor=90, step=2):
    """Count pixels brighter than `floor` (R+G+B) in the horizontal band
    [y0,y1) across the full width.  Used to detect chrome that bled into a
    region the User Screen leaves blank."""
    px = img.load()
    w, h = img.size
    n = 0
    for y in range(max(0, y0), min(h, y1), step):
        for x in range(0, w, step):
            r, g, b = px[x, y][:3]
            if r + g + b > floor:
                n += 1
    return n


# The editor window's vertical scrollbar above the Messages window: its cell
# column and the band of the screen's height it runs through.
EDITOR_BAR_COL = 127
EDITOR_BAR_BAND = (0.06, 0.64)


@paints
def test_user_screen_has_no_scrollbar_bleed(xwpe):
    """The User Screen owns the whole window: the editor's and Messages' fluid
    scrollbars (drawn by wpe_render_chrome on every refresh) must NOT bleed on
    top of the program's painted screen.  paint.c only draws its demo in the
    top rows, so the band below it -- and above the bottom 'press any key'
    prompt -- is blank black.  A bled scrollbar (mid-screen horizontal thumb,
    right-edge vertical tracks, bottom Messages bar) lights up that band with
    hundreds-to-thousands of non-black pixels; suppressed, it is ~zero."""
    sess = xwpe
    _run_program(sess)
    editor = sess.screenshot()
    assert vbar_share(editor, EDITOR_BAR_COL, *EDITOR_BAR_BAND) > BAR_MOST, \
        "the editor shows no scrollbar that could bleed: nothing to judge"
    sess.key("alt+F5")
    time.sleep(1.0)
    us = sess.screenshot()
    assert sess.proc.poll() is None, "xwpe died during Alt-F5 User Screen"

    w, h = us.size
    bleed = _nonblack_in_band(us, 220, h - 30)
    assert bleed < 200, \
        "scrollbar/chrome bled into the User Screen (%d non-black px in the " \
        "blank band; expected ~0)" % bleed


# The size the window is given in the resize row, and how long each step of
# it may take on an idle machine.
RESIZE_W = 800
RESIZE_H = 560
RESIZE_WAIT_S = 10.0


# The cells of the program's screen: its first one is the window's top left.
CELL_W, CELL_H = 8, 17
COMPARED_COLS = 20
MAN, ROCKET = "\U0001F468", "\U0001F680"
MEMBERS = MAN + "\U0001F469\U0001F467\U0001F466"
FAMILY = "\u200d".join(MEMBERS)
EMOJI_COLS = 2
MEMBER_COLS = EMOJI_COLS * len(MEMBERS)
# What the program prints on each line: pieces and the columns it moves to first.
EMOJI_LINES = {
    "text": [(EMOJI_COLS, "ZED")],
    "man": [(0, MAN)],
    "counts two": [(0, FAMILY), (EMOJI_COLS, "ZED")],
    "counts two, a letter": [(0, FAMILY), (EMOJI_COLS, "Z")],
    "letter": [(EMOJI_COLS, "Z")],
    "counts members": [(0, FAMILY), (MEMBER_COLS, "ZED")],
    "text behind members": [(MEMBER_COLS, "ZED")],
    "prints on": [(0, FAMILY + "ZED")],
    "family, rocket": [(0, FAMILY), (EMOJI_COLS, ROCKET), (2 * EMOJI_COLS, "ZED")],
    "rocket": [(EMOJI_COLS, ROCKET), (2 * EMOJI_COLS, "ZED")],
    "flag of Spain": [(0, "\U0001F1EA\U0001F1F8"), (EMOJI_COLS, "ZED")],
    "flag of England": [(0, "\U0001F3F4\U000E0067\U000E0062\U000E0065\U000E006E\U000E0067\U000E007F"),
                        (EMOJI_COLS, "ZED")],
    "black flag": [(0, "\U0001F3F4"), (EMOJI_COLS, "ZED")],
}


def _emoji_source():
    """A program that prints EMOJI_LINES, each piece after a cursor move."""
    said = "\033[2J" + "".join(
        "\033[%d;%dH%s" % (row, col + 1, text)
        for row, pieces in enumerate(EMOJI_LINES.values(), 1) for col, text in pieces)
    octal = "".join("\\%03o" % byte for byte in said.encode("utf-8"))
    return '#include <stdio.h>\n\nint main(void)\n{\n%s    return 0;\n}\n' % "".join(
        '    fputs("%s", stdout);\n' % octal[at:at + 80] for at in range(0, len(octal), 80))


def _program_screen(sess):
    """Runs the program and shows its screen.  Answers a function that gives the
    picture of some cells of one of the EMOJI_LINES."""
    from conftest import wait_for
    _run_program(sess)
    editor = sess.screenshot()
    sess.key("alt+F5")
    wait_for(lambda: changed_pixels(editor, sess.screenshot()) > 3000,
             "Alt-F5 to put the program's screen up", RESIZE_WAIT_S)
    image = sess.screenshot()

    def cells(line, col, count):
        top = CELL_H * list(EMOJI_LINES).index(line)
        return image.crop((CELL_W * col, top, CELL_W * (col + count), top + CELL_H)).tobytes()

    return cells


@program(_emoji_source())
def test_text_behind_a_family_stands_where_the_program_put_it(xwpe):
    """A program that counts two cells for a family and one that counts each
    member both get one picture of two cells, and their text where they moved
    to, with nothing of the members around it."""
    cells = _program_screen(xwpe)
    emoji, man = cells("counts members", 0, EMOJI_COLS), cells("man", 0, EMOJI_COLS)
    assert cells("text", 0, COMPARED_COLS) != cells("letter", 0, COMPARED_COLS), "no text to compare"
    assert emoji != man and man != cells("text", 0, EMOJI_COLS), "no picture of a family"
    for line, same in (("counts two", "text"), ("counts two, a letter", "letter"),
                       ("counts members", "text behind members"),
                       ("prints on", "text behind members")):
        assert cells(line, 0, EMOJI_COLS) == emoji, line
        assert cells(line, EMOJI_COLS, COMPARED_COLS) == cells(same, EMOJI_COLS, COMPARED_COLS), line


@program(_emoji_source())
def test_a_flag_a_program_prints_is_one_picture_of_two_cells(xwpe):
    """Two letters, or a flag with a region behind it in seven marks: a
    picture in both cells, and the text where the program put it."""
    cells = _program_screen(xwpe)
    for flag in ("flag of Spain", "flag of England"):
        for half in range(EMOJI_COLS):
            assert cells(flag, half, 1) != cells("text", half, 1), "%s: nothing in cell %d" % (flag, half)
        assert cells(flag, EMOJI_COLS, COMPARED_COLS) == cells("text", EMOJI_COLS, COMPARED_COLS), flag
    assert cells("flag of England", 0, EMOJI_COLS) != cells("black flag", 0, EMOJI_COLS)


@program(_emoji_source())
def test_an_emoji_printed_behind_a_family_after_a_move_is_seen(xwpe):
    """The move ends the sequence: the rocket is a picture of its own behind
    the family, not one more member of it."""
    cells = _program_screen(xwpe)
    assert cells("rocket", EMOJI_COLS, EMOJI_COLS) != cells("text", 0, EMOJI_COLS), "no rocket to compare"
    assert cells("family, rocket", EMOJI_COLS, COMPARED_COLS) == cells("rocket", EMOJI_COLS, COMPARED_COLS)
    assert cells("family, rocket", 0, EMOJI_COLS) == cells("counts members", 0, EMOJI_COLS)


@paints
def test_a_resize_on_the_user_screen_keeps_the_next_key(xwpe):
    """A window resize while the User Screen is up must not eat a key.  The
    resize ends the screen and the editor is laid out again; the two keys
    typed afterwards both reach the text, so the saved file starts `zq`.  A
    reader that waits on past the resize spends the `z` on closing the
    screen and the file starts `q`."""
    from conftest import wait_for
    sess = xwpe
    win = getattr(sess, "win", None) or getattr(sess, "wid", None)
    door = sess.door
    if getattr(sess, "win", None) is not None:
        # The X11 harness's window manager puts any size but full-screen
        # back at once; a window it does not manage keeps the size it is
        # given, as the user's would.
        door.tool("set_window", "--overrideredirect", "1", win)
        door.tool("windowunmap", "--sync", win)
        door.tool("windowmap", "--sync", win)
        wait_for(lambda: door.geometry(win) is not None,
                 "the unmanaged window to be mapped again", RESIZE_WAIT_S)
        sess.focus()
    _run_program(sess)
    editor = sess.screenshot()
    sess.key("alt+F5")
    wait_for(lambda: changed_pixels(editor, sess.screenshot()) > 3000,
             "Alt-F5 to put the program's screen up", RESIZE_WAIT_S)
    door.resize(win, RESIZE_W, RESIZE_H)       # and waits for the size
    assert sess.proc.poll() is None, "xwpe died on a resize in the User Screen"
    sess.key("z")
    sess.key("q")
    sess.save()
    assert sess.saved_text().startswith("zq"), \
        "both keys after the resize should reach the editor, got %r" \
        % sess.saved_text()[:8]
