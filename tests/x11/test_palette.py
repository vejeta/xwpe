"""The command palette, quick open and the key-codes view, on the graphical display.

The terminal rows (tests/test_palette.py) read the box from the screen.  A
graphical display has no text screen and these rows have no state channel but
the file on disk and the editor's own trace (XWPE_UI_TRACE), so they press the
keys on an X11 keyboard and read what the box did: the command ran (the file
was saved), the file opened (the typed letter lands in it), the box closed
without running anything, and the key-codes view named the keysym the display
reported.  The Wayland twin runs this body under its own fixture.
"""
import os
import shlex
import shutil
import sys

import pytest

import gui_owner
from conftest import launch_client
from host_tools import needs
from procinfo import descendants

DEADFS = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "deadfs.py")
dead_mount = needs("fact:fuse-mount", "unshare")

TRACE = "trace.txt"
MODERN = {"XWPE_KEYS": "modern", "XWPE_UI_TRACE": TRACE}
BETA = "BETA-ONE\nBETA-TWO\n"
WAIT_S = 8
KEY_SHOWN = "key codes: sent"             # the view's trace of a key
CLICK_SHOWN = "key codes: click of"       # and of a click, which is no key
QUICK_OPENS = 50


def _workdir(xwpe):
    return os.path.dirname(xwpe.srcfile)


def _trace(xwpe):
    path = os.path.join(_workdir(xwpe), TRACE)
    if not os.path.exists(path):
        return ""
    with open(path) as fh:
        return fh.read()


def _trace_lines(xwpe, start):
    """Every trace line that starts with @start, oldest first."""
    return [l for l in _trace(xwpe).splitlines() if l.startswith(start)]


def _trace_line(xwpe, start):
    """The newest trace line that starts with @start, or None."""
    lines = _trace_lines(xwpe, start)
    return lines[-1] if lines else None


def _beta(xwpe):
    path = os.path.join(_workdir(xwpe), "sub")
    os.makedirs(path, exist_ok=True)
    with open(os.path.join(path, "beta_notes.txt"), "w") as fh:
        fh.write(BETA)
    return os.path.join(path, "beta_notes.txt")


def _file_starts_with(path, text):
    with open(path) as fh:
        return fh.read().startswith(text)


# @scenario SC-palette-12
@pytest.mark.parametrize("xwpe", [MODERN], indirect=True)
def test_a_command_chosen_in_the_palette_runs(xwpe):
    """Ctrl-P, '>save', Enter: the typed X is on disk, written by the menu's Save."""
    xwpe.type("X")
    assert not xwpe.saved_text().startswith("X"), "the file was saved before the palette"
    xwpe.key("ctrl+p")
    xwpe.type(">save")
    xwpe.key("Return")
    gui_owner.wait_for(lambda: _file_starts_with(xwpe.srcfile, "X"),
                       "Save from the palette to write the file", WAIT_S)
    assert xwpe.proc.poll() is None, "xwpe died in the palette"


# @scenario SC-palette-13
@pytest.mark.parametrize("xwpe", [MODERN], indirect=True)
def test_quick_open_opens_a_file_by_scattered_letters(xwpe):
    """Ctrl-P and 'bnotes' open sub/beta_notes.txt: a letter typed after it
    and saved lands in that file."""
    beta = _beta(xwpe)
    xwpe.key("ctrl+p")
    xwpe.type("bnotes")
    xwpe.key("Return")
    xwpe.type("Z")
    xwpe.key("ctrl+s")
    gui_owner.wait_for(lambda: _file_starts_with(beta, "ZBETA-ONE"),
                       "the opened file to hold the typed letter", WAIT_S)


READ_BY_ALL = """n=0
while [ ! -e "$1.stop" ]; do
 xclip -selection clipboard -o | grep -q 'int main' && n=$((n + 1)) && echo $n > "$1.new" && mv "$1.new" "$1"
done
"""


def _wayland_reads_the_clipboard(xwpe):
    """Between two keys, since a reader takes the keyboard for a moment."""
    xwpe.ui_trace = os.path.join(_workdir(xwpe), TRACE)   # the rows name it as the editor sees it
    assert b"int main" in xwpe.clipboard_tool("wl-paste", "-n").stdout, "the clipboard was not served"


def _reads_told(count):
    """How often another program has read the clipboard whole by now, as its file @count tells."""
    return int(count.read_text() or 0) if count.exists() else 0


@pytest.mark.parametrize("xwpe", [MODERN], indirect=True)
def test_quick_open_fifty_times_while_the_clipboard_is_read(xwpe, tmp_path, request):
    """The editor's program has threads and serves the clipboard: each walk comes to its end all the
    same, no reader stays behind, and the fifty-first Quick Open opens its file."""
    beta = _beta(xwpe)
    xwpe.key("ctrl+a", "ctrl+c")
    count = tmp_path / "reads"
    on_wayland = hasattr(xwpe, "clipboard_tool")
    if not on_wayland:
        launch_client(request.getfixturevalue("gui_owner"), tmp_path, request,
                      ["/bin/sh", "-c", READ_BY_ALL, "sh", str(count)])
        gui_owner.wait_for(lambda: _reads_told(count) > 0, "another program to read the clipboard", WAIT_S)
    before = _reads_told(count)
    for turn in range(QUICK_OPENS):
        if on_wayland and turn % 5 == 0:
            _wayland_reads_the_clipboard(xwpe)
        xwpe.key("ctrl+p", "Escape", delay=0.02)
    gui_owner.wait_for(lambda: _trace(xwpe).count("palette closed: cancelled") == QUICK_OPENS,
                       "every Quick Open to be closed", 30)
    gui_owner.wait_for(lambda: not descendants(xwpe.proc.pid), "no reader of a folder to be left", WAIT_S)
    assert on_wayland or _reads_told(count) > before, "the clipboard was not served"
    (tmp_path / "reads.stop").touch()
    xwpe.key("ctrl+p")
    xwpe.type("bnotes")
    xwpe.key("Return")
    xwpe.type("Z")
    xwpe.key("ctrl+s")
    gui_owner.wait_for(lambda: _file_starts_with(beta, "ZBETA-ONE"),
                       "the opened file to hold the typed letter", WAIT_S)


# @scenario SC-palette-14
@pytest.mark.parametrize("xwpe", [MODERN], indirect=True)
def test_escape_closes_the_palette_and_runs_nothing(xwpe):
    xwpe.type("X")
    xwpe.key("ctrl+p")
    xwpe.type(">save")
    xwpe.key("Escape")
    gui_owner.wait_for(lambda: _trace_line(xwpe, "palette closed: cancelled"),
                       "the palette to close unchosen", WAIT_S)
    assert not xwpe.saved_text().startswith("X"), "Esc must not run Save"


# @scenario SC-palette-15
@pytest.mark.parametrize("xwpe", [MODERN], indirect=True)
def test_the_key_codes_view_names_the_keysym_and_what_it_does(xwpe):
    """Help > Show Key Codes, then Ctrl-Shift-P: the trace has the keysym the
    display reported and the action the Modern table gives it; q closes the
    view and the editor takes keys again."""
    xwpe.menu("h", "s")
    xwpe.key("ctrl+shift+p")
    line = gui_owner.wait_for(lambda: _trace_line(xwpe, "key codes:"),
                              "the view to trace the key", WAIT_S)
    assert "keysym" in line and "does [Command palette" in line, line
    xwpe.key("q")
    xwpe.type("Z")
    xwpe.key("ctrl+s")
    gui_owner.wait_for(lambda: _file_starts_with(xwpe.srcfile, "Z"),
                       "the editor to take keys after q", WAIT_S)


# @scenario SC-palette-15b
@pytest.mark.parametrize("xwpe", [MODERN], indirect=True)
def test_a_click_in_the_key_codes_view_is_not_shown_as_a_key(xwpe):
    """A click is a pointer event: the view names it as a click, once, and shows no key for it."""
    xwpe.menu("h", "s")
    xwpe.key("ctrl+shift+p")
    gui_owner.wait_for(lambda: _trace_line(xwpe, KEY_SHOWN),
                       "the view to trace the key", WAIT_S)
    before = _trace_lines(xwpe, KEY_SHOWN)
    xwpe.click(40, 100)
    gui_owner.wait_for(lambda: _trace_line(xwpe, CLICK_SHOWN),
                       "the view to name the click", WAIT_S)
    xwpe.key("ctrl+shift+p")
    gui_owner.wait_for(lambda: len(_trace_lines(xwpe, KEY_SHOWN)) > len(before),
                       "the next key to be traced", WAIT_S)
    after = _trace_lines(xwpe, KEY_SHOWN)
    assert len(after) == len(before) + 1, "the click was shown as a key:\n" + "\n".join(after)
    assert len(_trace_lines(xwpe, CLICK_SHOWN)) == 1, _trace(xwpe)[-1500:]


def _palette_command(xwpe, text):
    """Ctrl-P, the typed @text after '>', Enter."""
    xwpe.key("ctrl+p")
    xwpe.type(">" + text)
    xwpe.key("Return")


# @scenario SC-palette-37
@pytest.mark.parametrize("xwpe", [MODERN], indirect=True)
def test_a_command_with_no_menu_row_runs_by_name(xwpe):
    """Toggle Comment is in no menu: '>toggle comment' wraps the first line of
    the C file in its pair of comment marks."""
    _palette_command(xwpe, "toggle comment")
    xwpe.key("ctrl+s")
    gui_owner.wait_for(lambda: _file_starts_with(xwpe.srcfile, "/* int main(){ */\n"),
                       "the line to be commented and saved", WAIT_S)


# @scenario SC-palette-37
@pytest.mark.parametrize("xwpe", [MODERN], indirect=True)
def test_move_line_down_is_a_command_by_name(xwpe):
    _palette_command(xwpe, "move line down")
    xwpe.key("ctrl+s")
    gui_owner.wait_for(lambda: _file_starts_with(xwpe.srcfile, "  int a = 1;\nint main(){\n"),
                       "the moved line to be saved", WAIT_S)


# @scenario SC-palette-40
@pytest.mark.parametrize("xwpe", [MODERN], indirect=True)
def test_colon_and_a_number_goes_to_that_line(xwpe):
    """Ctrl-P, ':2', Enter and a typed letter lands on the second line."""
    xwpe.key("ctrl+p")
    xwpe.type(":2")
    xwpe.key("Return")
    xwpe.type("X")
    xwpe.key("ctrl+s")
    gui_owner.wait_for(lambda: _file_starts_with(xwpe.srcfile, "int main(){\nX  int a = 1;\n"),
                       "the letter to land on line 2", WAIT_S)


# @scenario SC-palette-40
@pytest.mark.parametrize("xwpe", [MODERN], indirect=True)
def test_set_marker_by_name_asks_which_marker_and_sets_it(xwpe):
    """'>set marker', 3, Enter on line 3; after Ctrl-Home, ':m3' goes back."""
    xwpe.key("Down", "Down")
    _palette_command(xwpe, "set marker")
    xwpe.key("BackSpace", "BackSpace", "BackSpace")
    xwpe.type("3")
    xwpe.key("Return")
    xwpe.key("ctrl+Home")
    xwpe.key("ctrl+p")
    xwpe.type(":m3")
    xwpe.key("Return")
    xwpe.type("X")
    xwpe.key("ctrl+s")
    gui_owner.wait_for(lambda: "X  int b = 2;\n" in open(xwpe.srcfile).read(),
                       "the letter to land on line 3", WAIT_S)


# @scenario SC-palette-40
@pytest.mark.parametrize("xwpe", [MODERN], indirect=True)
def test_cancelling_set_marker_sets_no_marker(xwpe):
    """'>set marker' on line 3, then Esc: marker 0 was never set, so after
    Ctrl-Home ':m0' leaves the cursor on line 1 and the letter lands there."""
    xwpe.key("Down", "Down")
    _palette_command(xwpe, "set marker")
    xwpe.key("Escape")
    xwpe.key("ctrl+Home")
    xwpe.key("ctrl+p")
    xwpe.type(":m0")
    xwpe.key("Return")
    xwpe.type("X")
    xwpe.key("ctrl+s")
    gui_owner.wait_for(lambda: _file_starts_with(xwpe.srcfile, "Xint main(){\n"),
                       "the letter to land on line 1", WAIT_S)


# @scenario SC-palette-40
@pytest.mark.parametrize("xwpe", [MODERN], indirect=True)
def test_colon_m_and_a_digit_goes_to_the_marker(xwpe):
    """Ctrl-K 3 sets marker 3 on line 3; after Ctrl-Home, ':m3' goes back."""
    xwpe.key("Down", "Down", "ctrl+k")
    xwpe.type("3")
    xwpe.key("ctrl+Home")
    xwpe.key("ctrl+p")
    xwpe.type(":m3")
    xwpe.key("Return")
    xwpe.type("X")
    xwpe.key("ctrl+s")
    gui_owner.wait_for(lambda: "X  int b = 2;\n" in open(xwpe.srcfile).read(),
                       "the letter to land on line 3", WAIT_S)


SLOW_LIFE_S = 90
TYPED_WITHIN_S = 5                    # a walk that holds the keys takes longer over a slow folder


@pytest.fixture
def over_a_mount(tmp_path, monkeypatch):
    """Start the editor of this row in a project with a mount at mnt: the flag that makes it slow.
    A row names this fixture before `xwpe`."""
    import conftest
    flag = tmp_path / "slow"
    (tmp_path / "mnt").mkdir()
    (tmp_path / "starter").mkdir()
    words = ["exec", shutil.which("unshare"), "-Urm", sys.executable, "-I", DEADFS, str(tmp_path / "mnt"),
             str(flag), str(int(gui_owner.scaled(SLOW_LIFE_S))), "--", os.path.abspath(conftest.XWPE_BIN)]
    starter = tmp_path / "starter" / os.path.basename(conftest.XWPE_BIN)
    starter.write_text("#!/bin/sh\n%s \"$@\"\n" % " ".join(shlex.quote(word) for word in words))
    starter.chmod(0o755)
    monkeypatch.setattr(conftest, "XWPE_BIN", str(starter))
    return flag


@dead_mount
@pytest.mark.parametrize("xwpe", [MODERN], indirect=True)
def test_typing_and_esc_over_a_slow_folder(over_a_mount, xwpe):
    """A folder that answers slowly: Esc closes Quick Open and the next letter is saved, without waiting for it."""
    over_a_mount.write_text("slow 1.5")
    since = gui_owner.Stopwatch()
    xwpe.key("ctrl+p")
    xwpe.type("want")
    xwpe.key("Escape")
    xwpe.type("X")
    xwpe.key("ctrl+s")
    gui_owner.wait_for(lambda: _file_starts_with(xwpe.srcfile, "Xint main(){\n"),
                       "the letter to be saved", 30)
    assert since.took() < gui_owner.scaled(TYPED_WITHIN_S), "%.1f s" % since.took()
