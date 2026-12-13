"""A typed letter is text, never one of the editor's keys, on the graphical display.

Twin of the terminal rows in tests/test_typed_text_is_text.py.  Ya (U+044F)
once had the number of Ctrl-D and the old Cyrillic yat (U+0469) the number of
Esc, so a field or the command palette read them as those keys.  Each row
types both letters where a key used to be read in place of text and reads the
effect on disk, the only state channel a graphical display has.  The Wayland
twin runs this body under its own fixture.
"""
import os

import pytest

import gui_owner

LETTERS = "яѩ"
MODERN = {"XWPE_KEYS": "modern"}
WAIT_S = 8


def _file_starts_with(path, text):
    with open(path) as fh:
        return fh.read().startswith(text)


# @scenario SC-typed-text-13
def test_the_find_field_takes_the_letters(xwpe):
    """Search > Replace: both letters typed in Text to Find find the same two
    letters in the buffer and Change All replaces them, so the field kept
    them as letters and the buffer took them as letters."""
    xwpe.type("a" + LETTERS + "b")
    xwpe.key("Home")                    # the search runs forward from the cursor
    xwpe.menu("s", "r")
    xwpe.type(LETTERS)
    xwpe.key("alt+n")
    xwpe.type("X")
    xwpe.key("alt+p")
    xwpe.key("alt+a")
    xwpe.key("Return")
    xwpe.save()
    assert xwpe.proc.poll() is None, "xwpe died in the Replace dialog"
    text = xwpe.saved_text()
    assert text.startswith("aXb"), text[:40]


# @scenario SC-typed-text-19
def test_the_letters_typed_in_the_window_list_switch_nothing(xwpe):
    """Window > List All, then Cyrillic De (once a window switch) and l with
    a stroke (once F9): the list takes neither as a command.  Esc closes it
    and the typed Z lands in the file, which holds no stray letter."""
    xwpe.menu("w", "l")
    xwpe.type("Дł")
    xwpe.key("Escape")
    xwpe.type("Z")
    xwpe.save()
    assert xwpe.proc.poll() is None, "xwpe died in the window list"
    text = xwpe.saved_text()
    assert text.startswith("Z") and "Д" not in text and "ł" not in text, text[:40]


# @scenario SC-typed-text-14
@pytest.mark.parametrize("xwpe", [MODERN], indirect=True)
def test_the_palette_input_takes_the_letters(xwpe):
    """Ctrl-P and both letters name a file by its letters: Enter opens it and
    the typed Z lands in it, so the box kept the letters in its input."""
    path = os.path.join(os.path.dirname(xwpe.srcfile), LETTERS + ".txt")
    with open(path, "w") as fh:
        fh.write("ONE\n")
    xwpe.key("ctrl+p")
    xwpe.type(LETTERS)
    xwpe.key("Return")
    xwpe.type("Z")
    xwpe.key("ctrl+s")
    gui_owner.wait_for(lambda: _file_starts_with(path, "Z"),
                       "the file named by the letters to take the typed Z", WAIT_S)
    assert xwpe.proc.poll() is None, "xwpe died in the palette"
