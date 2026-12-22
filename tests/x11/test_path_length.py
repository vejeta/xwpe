"""A file name, a folder or a typed entry longer than the buffer that held it
no longer ends the graphical editor.

Twin of tests/test_path_length.py: the file manager, Show Definition and the
Find dialogs are shared code, but the graphical editor reads its keys and
draws its lists by another road, so the rows that crashed the terminal
editor are run here too.  A row asserts that the editor is alive afterwards
(an overflow caught by the sanitizer build aborts the process, and some
kill the plain build), and where the row can read an effect from a file it
does: the Replace row reads the saved text.

The wayland twin runs this same body.
"""
import pytest

from conftest import changed_pixels, wait_for

PAINT_WAIT_S = 20           # a key's effect, or a frame that has stopped changing
SAVE_WAIT_S = 20            # the saved file holding the replaced text
NAME_BYTES = 200            # a name over the 127 the old buffers held
NAME_MAX_BYTES = 255        # the longest name the system allows
ENTRY_BYTES = 120           # typed into a field that is 128 wide
WIDE_TEXT_BYTES = 110       # over the 80 bytes of the Find buffers
LONG_WINDOW_NAME = "b" * (NAME_BYTES - 2) + ".c"
SHDEF_SOURCE = "#define ZZ 1\nint x = ZZ;\n"
SHDEF_SESSION = {"XWPE_TEST_FILE": LONG_WINDOW_NAME, "XWPE_TEST_SOURCE": SHDEF_SOURCE}
WIDE_SESSION = {"XWPE_TEST_SOURCE": "a" * WIDE_TEXT_BYTES + "\n"}
TREE_NAME = "a" * 250
TREE_SESSION = {"XWPE_TEST_FILE": TREE_NAME + "/s1/s2/s3/s4/t.c",
                "XWPE_TEST_SOURCE": "int x;\n"}


def _alive(xwpe, what):
    assert xwpe.proc.poll() is None, "xwpe died: " + what


def _frame_is_still(xwpe):
    """An event for wait_for: the screen, once two looks in a row are equal.

    The editor draws a dialog or a list over more than one frame; a row that
    types into it as soon as the first pixel changed types into a half-drawn
    dialog.  Returns the still frame (true) or None while it moves."""
    seen = []

    def look():
        frame = xwpe.screenshot()
        if seen and changed_pixels(seen[-1], frame) == 0:
            return frame
        seen.append(frame)
        return None
    return look


def _settled(xwpe, what):
    """Wait until the editor has painted and stopped changing; return the frame."""
    return wait_for(_frame_is_still(xwpe), what + ": a still frame", PAINT_WAIT_S)


def _after(xwpe, what, send):
    """Run send(), which presses the keys, then wait for the screen to change
    because of them and to stop changing; return the still frame.

    The row goes on as soon as the editor has drawn the effect of the key, at
    any speed of the machine, instead of after a delay chosen for one."""
    before = xwpe.screenshot()
    send()
    wait_for(lambda: changed_pixels(before, xwpe.screenshot()) > 0 or None,
             what + ": the screen changing", PAINT_WAIT_S)
    return _settled(xwpe, what)


def _read_saved(xwpe):
    """The saved text, or "" while the file is not there yet."""
    try:
        return xwpe.saved_text()
    except OSError:
        return ""


@pytest.fixture
def long_named_file(tmp_path):
    """A second file in the editor's folder whose name is the 255 bytes the
    system allows; made before the file manager lists the folder."""
    name = "a" * (NAME_MAX_BYTES - 2) + ".c"
    (tmp_path / name).write_text("int picked_from_the_manager;\n")
    return name


@pytest.fixture
def tree_folder(tmp_path):
    """A folder four levels under a 250-byte name, where the file is."""
    folder = tmp_path / TREE_NAME / "s1" / "s2" / "s3" / "s4"
    folder.mkdir(parents=True)
    return folder


# @scenario SC-path-buffers-01x
def test_x11_file_manager_opens_a_file_with_a_long_name(long_named_file, xwpe):
    """F3, Enter, Enter on a file whose name is 255 bytes opens it."""
    _settled(xwpe, "start")
    _after(xwpe, "F3 opens the file manager", lambda: xwpe.key("F3"))
    _after(xwpe, "Return in the file manager", lambda: xwpe.key("Return"))
    _after(xwpe, "Return opens the file", lambda: xwpe.key("Return"))
    _alive(xwpe, "F3, Enter, Enter on a 255-byte name")


# @scenario SC-path-buffers-02x
@pytest.mark.parametrize("xwpe", [TREE_SESSION], indirect=True)
def test_x11_file_manager_draws_a_tree_with_a_long_folder_name(tree_folder, xwpe):
    """F3 in a folder four levels under a 250-byte name draws its tree."""
    _settled(xwpe, "start")
    _after(xwpe, "F3 draws the tree", lambda: xwpe.key("F3"))
    _alive(xwpe, "F3 under a 250-byte folder name")


# @scenario SC-path-buffers-03x
@pytest.mark.parametrize("xwpe", [SHDEF_SESSION], indirect=True)
def test_x11_show_definition_in_a_window_with_a_long_name(xwpe):
    """Ctrl-O S on a symbol in a window whose name is 200 bytes."""
    _settled(xwpe, "start")
    # Ctrl-O is a prefix: nothing is drawn until the letter after it.
    _after(xwpe, "Ctrl-O s opens Show Definition",
           lambda: xwpe.key("ctrl+o", "s"))
    _after(xwpe, "ZZ typed", lambda: xwpe.type("ZZ"))
    _after(xwpe, "Return shows the definition", lambda: xwpe.key("Return"))
    _alive(xwpe, "Show Definition in a 200-byte window")


# @scenario SC-path-buffers-07x
def test_x11_find_file_field_takes_what_was_typed(xwpe):
    """File > Find with 120 bytes in File:, then the dialog again."""
    _settled(xwpe, "start")
    _after(xwpe, "File > Find opens", lambda: xwpe.menu("f", "f"))
    _after(xwpe, "the long entry typed", lambda: xwpe.type("q" * ENTRY_BYTES))
    _after(xwpe, "Return runs the find", lambda: xwpe.key("Return"))
    _alive(xwpe, "File > Find with %d bytes in File:" % ENTRY_BYTES)
    # The run's dialog has closed by itself, so Escape has nothing to change:
    # it only has to leave the editor with no dialog and a still screen.
    xwpe.key("Escape")
    _settled(xwpe, "Escape")
    # The find's result window is on screen and keeps it as it is: the menu
    # draws nothing new, so the row asks only that the screen is still.
    xwpe.menu("f", "f")
    _settled(xwpe, "File > Find again")
    _alive(xwpe, "File > Find opened again")


# @scenario SC-path-buffers-09x
@pytest.mark.parametrize("xwpe", [WIDE_SESSION], indirect=True)
def test_x11_replace_changes_all_of_a_wide_search_text(xwpe):
    """Replace with 110 bytes in Text to Find and a short New Text, Change
    All: the search text read as 80 bytes plus the New Text before."""
    target = "a" * WIDE_TEXT_BYTES
    _settled(xwpe, "start")
    _after(xwpe, "Replace opens", lambda: xwpe.menu("s", "r"))
    _after(xwpe, "the search text typed", lambda: xwpe.type(target))
    _after(xwpe, "alt+n moves to New Text", lambda: xwpe.key("alt+n"))
    _after(xwpe, "NEW typed", lambda: xwpe.type("NEW"))
    _after(xwpe, "alt+p moves to Change All", lambda: xwpe.key("alt+p"))
    _after(xwpe, "alt+a changes all", lambda: xwpe.key("alt+a"))
    _after(xwpe, "Return closes the report", lambda: xwpe.key("Return"))
    xwpe.save()
    wait_for(lambda: _read_saved(xwpe).startswith("NEW"),
             "the saved file holding the replaced text", SAVE_WAIT_S,
             state_fn=lambda: _read_saved(xwpe)[:200])
    _alive(xwpe, "Replace with %d bytes" % WIDE_TEXT_BYTES)
    saved = xwpe.saved_text().strip()
    # All of the search text matched, so nothing of it is left behind the New
    # Text.  A letter left over is one the Text to Find never took: the key
    # was lost between the typist (xdotool or the compositor's keyboard) and
    # the field, and the editor's own read of its input is the owner to look
    # at first, since a typed key is never to be dropped there.
    assert saved == "NEW", "%d of the %d typed letters did not match: %r" % (
        len(saved) - len("NEW"), WIDE_TEXT_BYTES, saved[:200])
