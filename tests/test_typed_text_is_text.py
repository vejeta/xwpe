"""A typed character is text and never one of the editor's own keys.

Rows 1 to 4 are the evidence rows of the typed-UTF-8 defect: the character
U+044F (D1 8F) typed into the terminal editor never arrived.  The cause is not
the C1 byte: U+044C..U+0479 are the numbers the editor once gave to its Ctrl+Shift
letter and Ctrl-punctuation keys, and the key table's fold turned such a number
into another key even though the reader said it had decoded a typed
character.  Characters whose continuation bytes are in 0x80-0x9F but whose
code point is outside that band (euro, a clef, A macron, the capital Be) are
the green controls of each row.

The editor's keys now live above the last code point of Unicode, so no
character a user can type has the number of a key.  The rows below read the
effect on the file on disk or on the screen, one row for every reader of a
key that used to see the collision, and the rows that keep a key a key.

The Linux console and a non-UTF-8 locale cannot be driven here.
"""
import os
import pty
import select
import time

import pytest

pytest.importorskip("pyte")

from build_config import requires  # noqa: E402
from wpe_driver import ALT, WpeSession, wait_screen  # noqa: E402

ENTER = "\r"
ESC = "\033"
CTRL_P = "\x10"
# (id, character).  The first five are in the band 1100..1145; the rest are
# the controls (a C1 continuation byte, a code point outside the band).
LOST = [
    ("ya_D1_8F", "я"),
    ("yo_D1_91", "ё"),
    ("yu_D1_8E", "ю"),
    ("soft_sign_D1_8C", "ь"),
    ("e_reverse_D1_8D", "э"),
]
KEPT = [
    ("capital_be_D0_91", "Б"),
    ("a_macron_C4_80", "Ā"),
    ("euro_E2_82_AC", "€"),
    ("grinning_F0_9F_98_80", "\U0001F600"),
]
CASES = LOST + KEPT


def _alt_letter(letter):
    return "\033" + letter


def _typed_into_buffer(tmp_path, ch):
    with WpeSession(str(tmp_path), "") as w:
        w.key("a" + ch + "b")
        w.save()
        return w.disk()


def _typed_into_find(tmp_path, ch):
    """Search > Replace: @ch in the Text to Find field, X in New Text,
    Change All; the file as saved."""
    seed = "a" + ch + "b\n"
    with WpeSession(str(tmp_path), seed) as w:
        w.key(ALT.SEARCH, "r")
        w.key(ch)
        w.key(_alt_letter("n"), "X", _alt_letter("p"), _alt_letter("a"))
        w.key(ENTER)
        w.save()
        return w.disk()


def _typed_into_dialog_field(tmp_path, ch):
    """Search > Replace: @ch in the New Text field (a plain dialog field),
    "int" replaced by it, Change All; the file as saved."""
    with WpeSession(str(tmp_path), "int\n") as w:
        w.key(ALT.SEARCH, "r")
        w.key("int", _alt_letter("n"))
        w.key("a" + ch + "b")
        w.key(_alt_letter("p"), _alt_letter("a"))
        w.key(ENTER)
        w.save()
        return w.disk()


def _typed_through_own_pty(tmp_path, ch):
    """The raw bytes of @ch through a pty opened here, not the driver's key
    helper: wpe, an Alt-F S save, the file's bytes."""
    return _bytes_through_own_pty(tmp_path, ("a" + ch + "b").encode("utf-8"))


def _bytes_through_own_pty(tmp_path, data):
    """The bytes @data, whatever they spell, typed through a pty opened here:
    wpe, an Alt-F S save, the file's bytes."""
    path = os.path.join(str(tmp_path), "t.c")
    open(path, "w").close()
    env = {k: v for k, v in os.environ.items()
           if k not in ("DISPLAY", "WAYLAND_DISPLAY")}
    env.update(TERM="xterm-256color", LANG="C.UTF-8", LC_ALL="C.UTF-8",
               HOME=str(tmp_path), XDG_STATE_HOME=str(tmp_path))
    wpe = os.path.join(os.environ.get("WPE_BIN_DIR", os.getcwd()), "wpe")
    wpe = os.environ.get("WPE_BIN", wpe)
    pid, fd = pty.fork()
    if pid == 0:
        os.chdir(str(tmp_path))
        os.execve(wpe, ["wpe", "t.c"], env)
    try:
        _pump(fd, 1.5)
        os.write(fd, data)
        _pump(fd, 0.6)
        os.write(fd, b"\033f")
        _pump(fd, 0.4)
        os.write(fd, b"s")
        _pump(fd, 1.0)
        with open(path, "rb") as fh:
            return fh.read()
    finally:
        os.write(fd, b"\033x")
        _pump(fd, 0.3)
        os.close(fd)
        try:
            os.waitpid(pid, os.WNOHANG)
        except ChildProcessError:
            pass


def _pump(fd, seconds):
    """Read and drop what the editor draws for @seconds."""
    end = time.time() + seconds
    while time.time() < end:
        ready, _, _ = select.select([fd], [], [], 0.1)
        if ready:
            try:
                os.read(fd, 65536)
            except OSError:
                return


# @scenario SC-typed-text-01
@pytest.mark.parametrize("label,ch", CASES, ids=[c[0] for c in CASES])
def test_typed_utf8_with_c1_continuation_edit_buffer(tmp_path, label, ch):
    want = ("a" + ch + "b\n").encode("utf-8")
    assert _typed_into_buffer(tmp_path, ch) == want


# @scenario SC-typed-text-02
@pytest.mark.parametrize("label,ch", CASES, ids=[c[0] for c in CASES])
def test_typed_utf8_with_c1_continuation_find_field(tmp_path, label, ch):
    want = ("aXb\n").encode("utf-8")
    assert _typed_into_find(tmp_path, ch) == want


# @scenario SC-typed-text-03
@pytest.mark.parametrize("label,ch", CASES, ids=[c[0] for c in CASES])
def test_typed_utf8_with_c1_continuation_dialog_field(tmp_path, label, ch):
    want = ("a" + ch + "b\n").encode("utf-8")
    assert _typed_into_dialog_field(tmp_path, ch) == want


# @scenario SC-typed-text-04
@pytest.mark.parametrize("label,ch", CASES, ids=[c[0] for c in CASES])
def test_typed_utf8_with_c1_continuation_own_pty(tmp_path, label, ch):
    want = ("a" + ch + "b\n").encode("utf-8")
    assert _typed_through_own_pty(tmp_path, ch) == want


# One letter for each band of numbers the editor's keys once held: a wheel
# step (U+07D0 was 2000), Ctrl-[ (U+0469 was 1129, which the fold made Esc),
# a Ctrl+Alt letter (U+0489 was 1161) and an Alt letter (U+0130 was Alt-N).
BANDS = [
    ("wheel_U07D0", "\u07d0"),
    ("ctrl_bracket_U0469", "\u0469"),
    ("ctrl_alt_U0489", "\u0489"),
    ("alt_n_U0130", "\u0130"),
]


# @scenario SC-typed-text-05
@pytest.mark.parametrize("label,ch", BANDS, ids=[c[0] for c in BANDS])
def test_a_letter_with_the_number_of_a_key_is_inserted_in_the_buffer(tmp_path, label, ch):
    want = ("a" + ch + "b\n").encode("utf-8")
    assert _typed_into_buffer(tmp_path, ch) == want


MODERN = {"XWPE_KEYS": "modern"}
PALETTE_LETTERS = [
    ("ya_U044F", "я"),
    ("yat_U0469", "\u0469"),
    ("l_stroke_U0142", "ł"),
]


# @scenario SC-typed-text-06
@pytest.mark.parametrize("label,ch", PALETTE_LETTERS,
                         ids=[c[0] for c in PALETTE_LETTERS])
def test_the_command_palette_input_takes_the_typed_letter(tmp_path, label, ch):
    """Ctrl-P and one letter whose number was a key's: the box stays open and
    shows the letter, instead of folding it to Ctrl-D, Esc or F9."""
    with WpeSession(str(tmp_path), "abc\n", filename="t.txt",
                    env_extra=MODERN) as w:
        w.key(CTRL_P, delay=0.5)
        assert wait_screen(w, "Quick open"), "\n".join(w.display())
        w.key(ch, delay=0.6)
        shown = "\n".join(w.display())
        assert "Quick open" in shown, "the box closed on %r:\n%s" % (ch, shown)
        assert ch in shown, "the box does not show %r:\n%s" % (ch, shown)


CHAT_LETTERS = [
    ("ya_U044F", "я"),
    ("yat_U0469", "\u0469"),
]


def _chat_env(tmp_path):
    return {
        "XWPE_AI_ENABLE": "1",
        "XWPE_AI_BACKEND": "mock",
        "XWPE_AI_MOCK_REPLY": "REPLYONE",
        "XWPE_AI_TRACE": str(tmp_path / "ai.trace"),
    }


# @scenario SC-typed-text-07
@requires("enable-ai")
@pytest.mark.parametrize("label,ch", CHAT_LETTERS, ids=[c[0] for c in CHAT_LETTERS])
def test_the_assistant_chat_input_takes_the_typed_letter(tmp_path, label, ch):
    """Alt-G a opens the chat input; a letter whose number was a key's lands
    in the input row, which keeps focus."""
    with WpeSession(str(tmp_path), "int main(void){return 0;}\n",
                    env_extra=_chat_env(tmp_path)) as w:
        w.key(ALT.AI)
        w.key("a", delay=0.6)
        w.key(ch, delay=0.6)
        rows = [r for r in w.display() if ch in r]
        assert rows, "the input row does not show %r:\n%s" % (ch, "\n".join(w.display()))


# ---- the keys that used to be spelled as bare numbers ----------------------

LEFT, RIGHT, HOME, END = "\033[D", "\033[C", "\033[H", "\033[F"
DOWN, UP = "\033[B", "\033[A"
ALT_T = "\033t"            # Options > Editor > Tabstops
TABSTOPS_SEED = "int main(void)\n{\n\treturn 0;\n}\n"
# (id, keys after "12" is typed in the Tabstops field, the digit, the field).
# The field has two places and the digit lands where the cursor is: at the
# right end after typing, one place left after Left, and so on.
CURSOR_KEYS = [
    ("left", [LEFT], "3", "32"),
    ("home", [HOME], "4", "42"),
    ("home_then_end", [HOME, END], "5", "25"),
    ("left_then_right", [LEFT, RIGHT], "6", "26"),
]


def _tabstops_field(w):
    for row in w.display():
        if "Tabstops:" in row:
            rest = row.split("Tabstops:", 1)[1].split()
            return rest[0] if rest else ""
    return None


# @scenario SC-typed-text-08
@pytest.mark.parametrize("label,keys,digit,want", CURSOR_KEYS,
                         ids=[c[0] for c in CURSOR_KEYS])
def test_the_cursor_keys_move_inside_a_number_field(tmp_path, label, keys, digit, want):
    """Left, Right, Home and End move the cursor of a number field: the digit
    typed next lands where the cursor went.  A key the field no longer knows
    by its number leaves the cursor at the end and the digit there."""
    with WpeSession(str(tmp_path), TABSTOPS_SEED) as w:
        w.key(ALT.OPTIONS, "e")
        w.key(ALT_T)
        w.key("12")
        for k in keys:
            w.key(k)
        w.key(digit)
        assert _tabstops_field(w) == want, "\n".join(w.display())


# @scenario SC-typed-text-09
def test_a_typed_letter_is_dropped_by_a_number_field(tmp_path):
    """A letter whose number was once a key's does not leave the field or
    change the digits: Tabstops still reads 12."""
    with WpeSession(str(tmp_path), TABSTOPS_SEED) as w:
        w.key(ALT.OPTIONS, "e")
        w.key(ALT_T)
        w.key("12")
        w.key("я")
        assert _tabstops_field(w) == "12", "\n".join(w.display())
        w.key("3")
        assert _tabstops_field(w) == "23", "\n".join(w.display())


COLOUR_SEED = "int main(void)\n{\n\treturn 0;\n}\n"
LIST_ROW_BG = "green"       # the selected entry of the colour list
ENTRY_ROWS = 11             # Border .. Stop Brk. of the Editor Colors section


def _open_colour_editor(w):
    w.menu(ALT.OPTIONS, "a", delay=0.8)
    w.key("e", delay=0.8)


def _first_entry_row(w):
    for i, row in enumerate(w.display()):
        if "Border" in row:
            return i, row.index("Border")
    return None, None


def _selected_entries(w, first_row, column):
    """The entries of the colour list drawn with the selection colour."""
    return [r - first_row for r in range(first_row, first_row + ENTRY_ROWS)
            if w.cell_bg(r, column + 1) == LIST_ROW_BG]


COLOUR_KEYS = [
    ("down", [DOWN], [1]),
    ("down_down", [DOWN, DOWN], [2]),
    ("alt_3", ["\0333"], [2]),
    ("up_wraps", [UP], [ENTRY_ROWS - 1]),
    ("end_up", [END, UP], [ENTRY_ROWS - 2]),
    ("end", [END], [ENTRY_ROWS - 1]),
    ("end_home", [END, HOME], [0]),
]


# @scenario SC-typed-text-10
@pytest.mark.parametrize("label,keys,want", COLOUR_KEYS, ids=[c[0] for c in COLOUR_KEYS])
def test_the_keys_select_an_entry_of_the_colour_list(tmp_path, label, keys, want):
    """Down, Home, End and Alt with a digit move the selection of the colour
    editor's list: the entry drawn in the selection colour is the one the
    key names."""
    with WpeSession(str(tmp_path), COLOUR_SEED, filename="t.c", cols=100, rows=40) as w:
        _open_colour_editor(w)
        first, column = _first_entry_row(w)
        assert first is not None, "\n".join(w.display())
        for k in keys:
            w.key(k, delay=0.5)
        assert _selected_entries(w, first, column) == want, "\n".join(w.display())


PICKER_LETTERS = [
    ("a_U0430", "\u0430"),
    ("ctrl_alt_U0489", "\u0489"),
    ("ya_U044F", "я"),
]
PICKER_ROWS = range(8, 30)
PICKER_COLUMNS = range(40, 80)


def _picker_colours(w):
    return tuple(w.cell_bg(r, c) for r in PICKER_ROWS for c in PICKER_COLUMNS)


# @scenario SC-typed-text-11
@pytest.mark.parametrize("label,ch", PICKER_LETTERS, ids=[c[0] for c in PICKER_LETTERS])
def test_a_typed_letter_picks_no_cell_of_the_colour_picker(tmp_path, label, ch):
    """Enter on an entry opens the picker; a letter typed in it leaves the
    colour as it was (a click picks a cell, a letter never does), and Right
    still moves the marker, so the row can see a change."""
    with WpeSession(str(tmp_path), COLOUR_SEED, filename="t.c", cols=100, rows=40) as w:
        _open_colour_editor(w)
        w.key(ENTER, delay=0.8)
        before = _picker_colours(w)
        w.key(ch, delay=0.5)
        assert _picker_colours(w) == before, \
            "the picker moved its marker on %r:\n%s" % (ch, "\n".join(w.display()))
        w.key(RIGHT, delay=0.5)
        assert _picker_colours(w) != before, "Right did not move the picker's marker"


# ---- readers that took a typed letter for a key -----------------------------

# Cyrillic De was once Alt-Shift-Q..Z's window switch (U+0414), l with a
# stroke was F9 (U+0142).
KEYLIKE_LETTERS = "Дł"
F3_FILE_MANAGER = "\033OR"      # File -> File-Manager


# @scenario SC-typed-text-15
def test_the_file_manager_takes_the_letters_and_stays_open(tmp_path):
    """Typed in the file manager's Name field, both letters appear in it and
    the manager stays: neither is a window switch or F9."""
    with WpeSession(str(tmp_path), TABSTOPS_SEED, filename="t.c") as w:
        w.key(F3_FILE_MANAGER, delay=1.0)
        assert wait_screen(w, "File-Manager"), "\n".join(w.display())
        w.key(KEYLIKE_LETTERS, delay=0.6)
        shown = "\n".join(w.display())
        assert "File-Manager" in shown, "the manager closed:\n" + shown
        assert KEYLIKE_LETTERS in shown, "the Name field lost the letters:\n" + shown


# @scenario SC-typed-text-16
def test_the_window_list_stays_open_on_the_letters(tmp_path):
    """Window > List All and both letters: the list is still there, as for
    any key it has no use for."""
    with WpeSession(str(tmp_path), TABSTOPS_SEED, filename="t.c") as w:
        w.key(ALT.WINDOW, "l", delay=0.8)
        assert wait_screen(w, "Windows"), "\n".join(w.display())
        w.key(KEYLIKE_LETTERS, delay=0.6)
        shown = "\n".join(w.display())
        assert "Windows" in shown, "the list closed on a letter:\n" + shown


ECHO_PROGRAM = (
    "#include <stdio.h>\n"
    "int main(void)\n"
    "{\n"
    " FILE *f = fopen(\"got.bin\", \"wb\");\n"
    " int c;\n"
    " if (!f) return 1;\n"
    " while ((c = getchar()) != EOF && c != '\\n') { fputc(c, f); fflush(f); }\n"
    " fclose(f);\n"
    " return 0;\n"
    "}\n")
RUN_KEY = "\033[20;5~"            # Ctrl-F9: build and run
RUN_LETTERS = "яθߒ"               # was Ctrl-D, Ctrl-Break, a resize notice


def _wait_file(path, ready, seconds=60):
    end = time.time() + seconds
    while time.time() < end:
        if os.path.exists(path) and ready(open(path, "rb").read()):
            return True
        time.sleep(0.3)
    return False


# @scenario SC-typed-text-17
def test_a_program_that_runs_gets_the_typed_letters_as_bytes(tmp_path):
    """Run a program that copies its input to a file and type three letters
    whose numbers were an end-of-input key, the debugger's pause key and the
    resize notice: the program receives their bytes."""
    got = os.path.join(str(tmp_path), "got.bin")
    with WpeSession(str(tmp_path), ECHO_PROGRAM, filename="p.c", wait=1.5) as w:
        w.key(RUN_KEY, delay=3.0)
        assert _wait_file(got, lambda data: True), "the program did not start:\n" + "\n".join(w.display())
        w.key(RUN_LETTERS, delay=0.5)
        w.key("\r", delay=0.5)
        assert _wait_file(got, lambda data: data == RUN_LETTERS.encode("utf-8"), 20), \
            "the program got %r:\n%s" % (open(got, "rb").read(), "\n".join(w.display()))


# @scenario SC-typed-text-18
def test_the_keys_that_are_keys_still_act_as_keys(tmp_path):
    """After the move of the key numbers, a chord report still opens the
    palette, a wheel step still scrolls, F10 still opens the menu and a
    resize still lays the screen out again."""
    seed = "".join("line%d\n" % n for n in range(1, 120))
    with WpeSession(str(tmp_path), seed, filename="t.txt", env_extra=MODERN) as w:
        w.key("\033[112;6u", delay=0.6)           # Ctrl-Shift-P, kitty report
        assert wait_screen(w, "Command palette"), "\n".join(w.display())
        w.key(ESC, delay=0.5)
        first = w.display()[2]
        w.key("\033[<65;10;10M", delay=0.4)       # wheel down, SGR report
        w.key("\033[<65;10;10M", delay=0.4)
        assert w.display()[2] != first, "the wheel did not scroll:\n" + "\n".join(w.display())
        w.key("\033[21~", delay=0.6)              # F10
        shown = "\n".join(w.display())
        assert "Save" in shown, "F10 did not open a menu:\n" + shown
        w.key(ESC, delay=0.4)
        w.resize(100, 40, delay=1.0)
        assert len(w.display()) == 40, "the screen did not take the new size"


# ---- malformed UTF-8 --------------------------------------------------------

REPLACEMENT = "�".encode("utf-8")
# (id, the bytes).  Each is a spelling that is not one character: an overlong
# form of Esc or A, the largest 4-byte number, one past Unicode, a surrogate.
MALFORMED = [
    ("overlong_esc_C0_9B", b"\xc0\x9b"),
    ("overlong_A_C1_81", b"\xc1\x81"),
    ("overlong_A_E0_81_81", b"\xe0\x81\x81"),
    ("past_4_bytes_F7_BF_BF_BF", b"\xf7\xbf\xbf\xbf"),
    ("past_unicode_F4_90_80_80", b"\xf4\x90\x80\x80"),
    ("surrogate_ED_A0_80", b"\xed\xa0\x80"),
]


# @scenario SC-typed-text-20
@pytest.mark.parametrize("label,raw", MALFORMED, ids=[c[0] for c in MALFORMED])
def test_a_malformed_sequence_is_one_replacement_character(tmp_path, label, raw):
    """The sequence is one U+FFFD in the file and the Q after it is a plain Q:
    an overlong Esc is not Esc (the next letter would run as Alt-Shift-Q), a
    number past Unicode or a surrogate is not a key."""
    got = _bytes_through_own_pty(tmp_path, b"a" + raw + b"Qb")
    assert got == b"a" + REPLACEMENT + b"Qb\n"


# @scenario SC-typed-text-21
def test_a_stray_byte_ff_is_dropped(tmp_path):
    """0xFF is no byte of UTF-8: it leaves no character and no key."""
    got = _bytes_through_own_pty(tmp_path, b"a\xffQb")
    assert got == b"aQb\n"


# @scenario SC-typed-text-22
def test_a_resize_between_the_bytes_of_a_letter_is_not_eaten_by_it(tmp_path):
    """The lead byte of a letter, then the terminal's new size, then the rest
    of the letter: the editor lays the screen out at the new size.  The
    resize used to be taken for a continuation byte and lost."""
    with WpeSession(str(tmp_path), "") as w:
        os.write(w.input_fd, b"\xd1")
        w.resize(100, 40, delay=1.0)
        os.write(w.input_fd, b"\x8f")
        w._drain(0.6)
        frame = w.display()[1].rstrip()
        assert len(frame) == 100, "the window kept its old width:\n" + "\n".join(w.display())
        w.key("Q")
        w.save()
        assert w.disk().endswith(b"Q\n")


# ---- ALT-NONASCII-SPLIT: evidence ------------------------------------------

# @scenario SC-typed-text-12
def test_alt_with_a_non_ascii_letter_is_one_key_and_types_nothing(tmp_path):
    """Alt plus a letter beyond ASCII reaches a terminal as ESC and the
    letter's UTF-8 bytes.  The editor must read it as one key it has no use
    for, not as Esc followed by half a letter: the file holds what was typed
    around it and nothing else."""
    with WpeSession(str(tmp_path), "") as w:
        w.key("a")
        w.key("\033" + "я")
        w.key("b")
        w.save()
        assert w.disk() == b"ab\n"
