"""A letter and the accent typed after it are one place of a row.

The body draws a letter with its accents in one cell.  Left, Right,
Backspace, Delete, typing, a click, the ends of a block, Undo, the word steps
and the hit of Find now step over that one place, as the assistant's input
row does, so no key or click puts the cursor between a letter and its accent,
and Backspace and Delete take the whole place.  The bytes of the file stay
what they are.

Every row runs in both key styles (Borland and Modern).  The rows use the
bytes of NFD text: a letter, then U+0301 (and U+0323, U+0302).

Run: WPE_BIN=$PWD/wpe pytest tests/test_cluster_steps.py
"""
import pytest

from wpe_driver import WpeSession

HOME, END, LEFT, RIGHT = "\033[H", "\033[F", "\033[D", "\033[C"
UP, DOWN = "\033[A", "\033[B"
DELETE, BACKSPACE = "\033[3~", "\x7f"
SHIFT_RIGHT = "\033[1;2C"
CTRL_LEFT, CTRL_RIGHT = "\033[1;5D", "\033[1;5C"
ACUTE = "\u0301"
DOT_BELOW = "\u0323"
CIRCUMFLEX = "\u0302"
ZWJ = "\u200d"
STYLES = ["borland", "modern"]
UNDO = {"borland": "\x15", "modern": "\x1a"}       # Ctrl-U, Ctrl-Z


def first_row(tmp_path, seed, keys, style, delay=0.3):
    """Open @seed, press @keys, save, and return the first row as written."""
    with WpeSession(str(tmp_path), seed, env_extra={"XWPE_KEYS": style}) as w:
        w.key(*keys, delay=delay)
        w.save()
        assert w.alive(), "\n".join(w.display())
        with open(tmp_path / "t.c", "rb") as fh:
            return fh.read().split(b"\n")[0]


def nfd(text):
    return text.encode("utf-8")


# @scenario SC-cluster-steps-01
@pytest.mark.parametrize("style", STYLES)
def test_right_over_a_letter_and_its_accent_is_one_step(tmp_path, style):
    row = first_row(tmp_path, "e" + ACUTE + "x", (HOME, RIGHT, "X"), style)
    assert row == nfd("e" + ACUTE + "Xx"), row


# @scenario SC-cluster-steps-01
@pytest.mark.parametrize("style", STYLES)
def test_left_over_a_letter_and_its_accent_is_one_step(tmp_path, style):
    row = first_row(tmp_path, "e" + ACUTE + "x", (END, LEFT, LEFT, "X"), style)
    assert row == nfd("Xe" + ACUTE + "x"), row


# @scenario SC-cluster-steps-02
@pytest.mark.parametrize("style", STYLES)
def test_backspace_takes_the_letter_with_its_accent(tmp_path, style):
    row = first_row(tmp_path, "e" + ACUTE + "x", (HOME, RIGHT, BACKSPACE), style)
    assert row == b"x", row


# @scenario SC-cluster-steps-02
@pytest.mark.parametrize("style", STYLES)
def test_delete_takes_the_letter_with_its_accent(tmp_path, style):
    row = first_row(tmp_path, "e" + ACUTE + "x", (HOME, DELETE), style)
    assert row == b"x", row


# @scenario SC-cluster-steps-03
@pytest.mark.parametrize("style", STYLES)
def test_an_accent_alone_is_one_place(tmp_path, style):
    """An accent with no letter before it (the row's start) is a place of
    its own: Delete takes it, Right steps over it."""
    deleted = first_row(tmp_path, ACUTE + "x", (HOME, DELETE), style)
    assert deleted == b"x", deleted
    typed = first_row(tmp_path, ACUTE + "x", (HOME, RIGHT, "X"), style)
    assert typed == nfd(ACUTE + "Xx"), typed


# @scenario SC-cluster-steps-04
@pytest.mark.parametrize("style", STYLES)
def test_three_accents_on_a_letter_are_one_place(tmp_path, style):
    seed = "e" + ACUTE + DOT_BELOW + CIRCUMFLEX + "x"
    stepped = first_row(tmp_path, seed, (HOME, RIGHT, "X"), style)
    assert stepped == nfd("e" + ACUTE + DOT_BELOW + CIRCUMFLEX + "Xx"), stepped
    erased = first_row(tmp_path, seed, (END, LEFT, BACKSPACE), style)
    assert erased == b"x", erased


# @scenario SC-cluster-steps-05
@pytest.mark.parametrize("style", STYLES)
def test_a_letter_with_a_joiner_is_one_place(tmp_path, style):
    """The joiner is a mark of the letter before it.  Two emoji joined by it
    are one place with it (an emoji sequence is one place, see below)."""
    letter = first_row(tmp_path, "a" + ZWJ + "b", (HOME, DELETE), style)
    assert letter == b"b", letter
    man, laptop = "\U0001F468", "\U0001F4BB"
    emoji = first_row(tmp_path, man + ZWJ + laptop, (HOME, DELETE), style)
    assert emoji == b"", emoji


# @scenario SC-cluster-steps-06
@pytest.mark.parametrize("style", STYLES)
def test_a_word_step_stops_before_a_word_never_inside_a_place(tmp_path, style):
    seed = "re" + ACUTE + "sume" + ACUTE + " zed"
    forward = first_row(tmp_path, seed, (HOME, CTRL_RIGHT, "X"), style)
    assert forward == nfd("re" + ACUTE + "sume" + ACUTE + " Xzed"), forward
    back = first_row(tmp_path, seed, (END, CTRL_LEFT, CTRL_LEFT, "X"), style)
    assert back == nfd("X" + seed), back


# @scenario SC-cluster-steps-07
@pytest.mark.parametrize("style", STYLES)
def test_a_block_end_is_never_between_a_letter_and_its_accent(tmp_path, style):
    """Shift-Right over the letter marks the letter with its accent: the key
    that removes the block takes both."""
    row = first_row(tmp_path, "e" + ACUTE + "x", (HOME, SHIFT_RIGHT, BACKSPACE), style)
    assert row == b"x", row


# @scenario SC-cluster-steps-08
@pytest.mark.parametrize("style", STYLES)
def test_undo_gives_back_the_letter_with_its_accent(tmp_path, style):
    row = first_row(tmp_path, "e" + ACUTE + "x",
                    (HOME, RIGHT, BACKSPACE, UNDO[style]), style)
    assert row == nfd("e" + ACUTE + "x"), row


def _sgr_click(col, row):
    """An SGR 1006 left press and release at 0-based screen (col, row)."""
    return ("\x1b[<0;%d;%dM" % (col + 1, row + 1),
            "\x1b[<0;%d;%dm" % (col + 1, row + 1))


def _start_of(rows, text):
    for y, r in enumerate(rows):
        if text in r:
            return y, r.index(text)
    raise AssertionError("%r is not on the screen:\n%s" % (text, "\n".join(rows)))


# @scenario SC-cluster-steps-09
@pytest.mark.parametrize("style", STYLES)
@pytest.mark.parametrize("cell,want", [
    (0, "X" + "e" + ACUTE + "xyz"),
    (1, "e" + ACUTE + "Xxyz"),
    (2, "e" + ACUTE + "xXyz"),
])
def test_a_click_puts_the_cursor_on_a_place(tmp_path, style, cell, want):
    """The cell of the letter is the letter and its accent; the cell after it
    is the next letter."""
    with WpeSession(str(tmp_path), "e" + ACUTE + "xyz",
                    env_extra={"XWPE_KEYS": style, "TERM": "vt220"}) as w:
        rows = w.display()
        y, x = _start_of(rows, "\u00e9xyz")
        w.key(END, delay=0.3)      # a click that leaves the cursor where it is selects a word
        w.key(*_sgr_click(x + cell, y), delay=0.5)
        w.key("X", delay=0.3)
        w.save()
        with open(tmp_path / "t.c", "rb") as fh:
            row = fh.read().split(b"\n")[0]
    assert row == nfd(want), row


# @scenario SC-cluster-steps-19
def test_the_word_a_click_selects_has_whole_places_at_its_ends(tmp_path):
    """A click that leaves the cursor where it is selects the word under it:
    "e" with its accent and "xyz" are one word, and the key that removes the
    selection takes all of it, accent included."""
    with WpeSession(str(tmp_path), "e" + ACUTE + "xyz",
                    env_extra={"XWPE_KEYS": "modern", "TERM": "vt220"}) as w:
        rows = w.display()
        y, x = _start_of(rows, "\u00e9xyz")
        w.key(*_sgr_click(x, y), delay=0.5)
        w.key(BACKSPACE, delay=0.3)
        w.save()
        with open(tmp_path / "t.c", "rb") as fh:
            row = fh.read().split(b"\n")[0]
    assert row == b"", row


MAXCOL_KEYS = ["\033o", "e", "\033m", "\x7f\x7f\x7f", "8", "\r"]   # Max. Columns 8


# @scenario SC-cluster-steps-10
@pytest.mark.parametrize("style", STYLES)
def test_no_row_starts_with_an_accent_at_the_wrap_of_max_columns(tmp_path, style):
    """A line cut at Max. Columns where a letter fills the last cell and its
    accent is the next byte: the accent stays on the row with its letter,
    never alone on the row below, and the file keeps its bytes."""
    config = tmp_path / ".config" / "xwpe"
    config.mkdir(parents=True)
    (config / "xwperc").write_text("[General]\nMaxColumn : 8\n")
    seed = "abcdefge" + ACUTE + "xy\n"
    with WpeSession(str(tmp_path), seed,
                    env_extra={"XWPE_KEYS": style, "HOME": str(tmp_path)}) as w:
        rows = w.display()
        w.save()
        assert w.alive(), "\n".join(rows)
        with open(tmp_path / "t.c", "rb") as fh:
            data = fh.read()
    shown = [r[1:-1].rstrip() for r in rows]
    assert not any(r.startswith((" " + ACUTE, ACUTE)) for r in shown), \
        "a row begins with an accent that lost its letter:\n" + "\n".join(rows)
    assert "abcdefg\u00e9" in shown and "xy" in shown, \
        "the letter and its accent were parted, or the row is not eight cells:\n" + "\n".join(rows)
    assert data == nfd(seed), data


# Places longer than a row of eight bytes: accents without end on one letter,
# and emoji joined by joiners.
LONG_PLACES = {
    "accents": "e" + ACUTE * 10 + "xy",
    "joined": ZWJ.join(["\U0001F468"] * 4) + "xy",
}


# @scenario SC-cluster-steps-24
@pytest.mark.parametrize("name", sorted(LONG_PLACES))
def test_a_place_longer_than_the_row_is_cut_between_its_characters(tmp_path, name):
    """A letter with more accents than Max. Columns holds has to be cut, and
    is cut between two of its characters: no half of one is shown as a byte."""
    config = tmp_path / ".config" / "xwpe"
    config.mkdir(parents=True)
    (config / "xwperc").write_text("[General]\nMaxColumn : 8\n")
    with WpeSession(str(tmp_path), LONG_PLACES[name] + "\n",
                    env_extra={"HOME": str(tmp_path)}) as w:
        rows = w.display()
        w.save()
        assert w.alive(), "\n".join(rows)
    shown = [r[1:-1].rstrip() for r in rows]
    assert any(r.endswith("xy") for r in shown), "\n".join(rows)
    assert not any("\\x" in r for r in shown), \
        "a character was cut in two:\n" + "\n".join(rows)
    assert _row_of_file(tmp_path)[0] == nfd(LONG_PLACES[name])


PASTE_BEGIN, PASTE_END = "\033[200~", "\033[201~"


def pasted(text):
    return PASTE_BEGIN + text + PASTE_END


# @scenario SC-cluster-steps-17
@pytest.mark.parametrize("style", STYLES)
def test_undo_of_a_pasted_accent_takes_back_only_the_accent(tmp_path, style):
    """The ends of an Undo record are byte places: an accent pasted after
    "ab" joins the b on the screen, and Undo takes back what was pasted, not
    the b with it."""
    row = first_row(tmp_path, "ab", (END, pasted(ACUTE), UNDO[style]), style)
    assert row == b"ab", row


# @scenario SC-cluster-steps-17
@pytest.mark.parametrize("style", STYLES)
def test_undo_of_a_clipboard_paste_of_an_accent_takes_back_only_the_accent(tmp_path, style):
    """The accent is copied from a row of its own (a block of one place) and
    pasted at the end of "ab"; Undo gives "ab" back, and Undo again the
    accent's row."""
    seed = "ab\n" + ACUTE + "\n"
    keys = (DOWN, HOME, SHIFT_RIGHT, "\x03", UP, END, "\x16", UNDO[style])
    row = first_row(tmp_path, seed, keys, style)
    assert row == b"ab", row


# @scenario SC-cluster-steps-18
@pytest.mark.parametrize("style", STYLES)
def test_typing_before_an_accent_alone_writes_the_letters_in_order(tmp_path, style):
    """The cursor stands behind the place the letters made: "hello" typed at
    the start of a row that begins with an accent alone is not written in
    the reverse order."""
    row = first_row(tmp_path, ACUTE + "end", (HOME, "h", "e", "l", "l", "o"), style)
    assert row == nfd("h" + ACUTE + "elloend"), row


# @scenario SC-cluster-steps-18
@pytest.mark.parametrize("style", STYLES)
def test_the_cursor_stands_behind_the_place_a_paste_made(tmp_path, style):
    """The paste goes in whole, as it was copied: the accent that stood alone
    joins its last letter, and the X is written behind that place."""
    row = first_row(tmp_path, ACUTE + "end", (HOME, pasted("hello"), "X"), style)
    assert row == nfd("hello" + ACUTE + "Xend"), row


# @scenario SC-cluster-steps-18
@pytest.mark.parametrize("style", STYLES)
def test_the_cursor_stands_behind_the_place_a_join_made(tmp_path, style):
    """Delete at the end of "ab" joins the line that starts with an accent
    alone: the accent joins the b, and the cursor is behind that place."""
    row = first_row(tmp_path, "ab\n" + ACUTE + "x\n", (HOME, END, DELETE, "X"), style)
    assert row == nfd("ab" + ACUTE + "Xx"), row


# ---- a sequence of emoji is one place ----
# The cells stay what each piece takes; only the steps take it whole.
MAN, LAPTOP, GIRL, BOY = "\U0001F468", "\U0001F4BB", "\U0001F469", "\U0001F467"
RI_E, RI_S, RI_F, RI_R = "\U0001F1EA", "\U0001F1F8", "\U0001F1EB", "\U0001F1F7"
SEQUENCES = {
    "joined": MAN + ZWJ + LAPTOP,
    "family": MAN + ZWJ + GIRL + ZWJ + BOY,
    "flag": RI_E + RI_S,
    "skin_tone": "\U0001F44D\U0001F3FD",
    "tone_and_joiner": "\U0001F469\U0001F3FD" + ZWJ + LAPTOP,
    "heart_selector": "\u2764\ufe0f",
    "region_flag": "\U0001F3F4" + "".join(chr(0xE0000 + c) for c in
                                        (0x67, 0x62, 0x65, 0x6E, 0x67, 0x7F)),
}
SEQUENCE_NAMES = sorted(SEQUENCES)


# @scenario SC-cluster-steps-11
@pytest.mark.parametrize("style", STYLES)
@pytest.mark.parametrize("name", SEQUENCE_NAMES)
def test_right_over_a_sequence_is_one_step(tmp_path, style, name):
    seq = SEQUENCES[name]
    row = first_row(tmp_path, seq + "x", (HOME, RIGHT, "X"), style)
    assert row == nfd(seq + "Xx"), row


# @scenario SC-cluster-steps-11
@pytest.mark.parametrize("style", STYLES)
@pytest.mark.parametrize("name", SEQUENCE_NAMES)
def test_left_over_a_sequence_is_one_step(tmp_path, style, name):
    seq = SEQUENCES[name]
    row = first_row(tmp_path, seq + "x", (END, LEFT, LEFT, "X"), style)
    assert row == nfd("X" + seq + "x"), row


# @scenario SC-cluster-steps-12
@pytest.mark.parametrize("style", STYLES)
@pytest.mark.parametrize("name", SEQUENCE_NAMES)
def test_backspace_and_delete_take_the_whole_sequence(tmp_path, style, name):
    seq = SEQUENCES[name]
    assert first_row(tmp_path, seq + "x", (HOME, RIGHT, BACKSPACE), style) == b"x"
    assert first_row(tmp_path, seq + "x", (HOME, DELETE), style) == b"x"


# @scenario SC-cluster-steps-13
@pytest.mark.parametrize("style", STYLES)
@pytest.mark.parametrize("name", SEQUENCE_NAMES)
def test_undo_gives_back_the_whole_sequence(tmp_path, style, name):
    seq = SEQUENCES[name]
    row = first_row(tmp_path, seq + "x",
                    (HOME, RIGHT, BACKSPACE, UNDO[style]), style)
    assert row == nfd(seq + "x"), row


# @scenario SC-cluster-steps-14
@pytest.mark.parametrize("style", STYLES)
def test_regional_letters_pair_from_the_start_of_the_run(tmp_path, style):
    """Four letters are two flags, three are a flag and a letter."""
    two = first_row(tmp_path, RI_E + RI_S + RI_F + RI_R, (HOME, RIGHT, "X"), style)
    assert two == nfd(RI_E + RI_S + "X" + RI_F + RI_R), two
    back = first_row(tmp_path, RI_E + RI_S + RI_F + RI_R, (END, LEFT, "X"), style)
    assert back == nfd(RI_E + RI_S + "X" + RI_F + RI_R), back
    three = first_row(tmp_path, RI_E + RI_S + RI_F, (HOME, RIGHT, "X"), style)
    assert three == nfd(RI_E + RI_S + "X" + RI_F), three


# @scenario SC-cluster-steps-15
@pytest.mark.parametrize("style", STYLES)
def test_a_broken_sequence_is_the_pieces_it_is(tmp_path, style):
    """A joiner at the row's end stays with its emoji, a lone regional letter
    is a place of its own, and a joiner before no emoji joins nothing."""
    joiner_end = first_row(tmp_path, "x" + MAN + ZWJ, (END, BACKSPACE), style)
    assert joiner_end == b"x", joiner_end
    lone = first_row(tmp_path, "a" + RI_E + "z", (HOME, RIGHT, RIGHT, BACKSPACE), style)
    assert lone == b"az", lone
    plain = first_row(tmp_path, MAN + "x" + LAPTOP, (HOME, RIGHT, RIGHT, BACKSPACE), style)
    assert plain == nfd(MAN + LAPTOP), plain


# @scenario SC-cluster-steps-16
@pytest.mark.parametrize("style", STYLES)
def test_a_cut_at_max_columns_never_falls_inside_a_flag(tmp_path, style):
    """"abcdefg" and a flag are nine cells: the cut at Max. Columns 8 falls
    between the two letters of the flag.  The row ends before the flag and
    the flag is whole on the row below."""
    config = tmp_path / ".config" / "xwpe"
    config.mkdir(parents=True)
    (config / "xwperc").write_text("[General]\nMaxColumn : 8\n")
    seed = "abcdefg" + RI_E + RI_S + "xy\n"
    with WpeSession(str(tmp_path), seed,
                    env_extra={"XWPE_KEYS": style, "HOME": str(tmp_path)}) as w:
        rows = w.display()
        w.save()
        with open(tmp_path / "t.c", "rb") as fh:
            data = fh.read()
    shown = [r[1:-1].rstrip() for r in rows]
    assert any(r.startswith(RI_E + RI_S) for r in shown), \
        "the flag was cut or does not start its row:\n" + "\n".join(rows)
    assert data == nfd(seed), data


def _row_of_file(tmp_path):
    with open(tmp_path / "t.c", "rb") as fh:
        return fh.read().split(b"\n")


# @scenario SC-cluster-steps-20
@pytest.mark.parametrize("style", STYLES)
@pytest.mark.parametrize("name,cell", [("wide", 1), ("flag", 1), ("skin_tone", 1), ("flag", 2), ("skin_tone", 2)])
def test_a_click_on_an_emoji_sequence_lands_at_its_edge(tmp_path, style, name, cell):
    """Its second cell puts the cursor before the whole sequence, as that of
    a Chinese letter does, and the cell after it behind the sequence."""
    seq = "\u4e2d" if name == "wide" else SEQUENCES[name]
    with WpeSession(str(tmp_path), "ab" + seq + "y",
                    env_extra={"XWPE_KEYS": style, "TERM": "vt220"}) as w:
        rows = w.display()
        y, x = _start_of(rows, "ab")
        w.key(END, delay=0.3)
        w.key(*_sgr_click(x + 2 + cell, y), delay=0.5)
        w.key("X", delay=0.3)
        w.save()
        row = _row_of_file(tmp_path)[0]
    assert row == nfd("ab" + (seq + "X" if cell == 2 else "X" + seq) + "y"), row


# @scenario SC-cluster-steps-20
@pytest.mark.parametrize("style", STYLES)
def test_down_into_an_emoji_sequence_lands_behind_it(tmp_path, style):
    """Down to a column that falls inside a flag puts the cursor behind it."""
    seed = "abcd\nab" + RI_E + RI_S + "y\n"
    row = _row_of_file_after(tmp_path, seed, (HOME, RIGHT, RIGHT, RIGHT, DOWN, "X"), style)
    assert row[1] == nfd("ab" + RI_E + RI_S + "Xy"), row


def _row_of_file_after(tmp_path, seed, keys, style):
    with WpeSession(str(tmp_path), seed, env_extra={"XWPE_KEYS": style}) as w:
        w.key(*keys, delay=0.3)
        w.save()
    return _row_of_file(tmp_path)


# @scenario SC-cluster-steps-21
@pytest.mark.parametrize("style", STYLES)
def test_a_dash_with_an_accent_is_not_parted_at_max_columns(tmp_path, style):
    """A long word that begins with a dash and an accent: the row is cut
    after the place the dash makes, not between the dash and its accent."""
    config = tmp_path / ".config" / "xwpe"
    config.mkdir(parents=True)
    (config / "xwperc").write_text("[General]\nMaxColumn : 8\n")
    seed = "-" + ACUTE + "abcdefghij\n"
    with WpeSession(str(tmp_path), seed,
                    env_extra={"XWPE_KEYS": style, "HOME": str(tmp_path)}) as w:
        rows = w.display()
    shown = [r[1:-1].rstrip() for r in rows]
    assert not any(r.startswith((" " + ACUTE, ACUTE)) for r in shown), \
        "a row begins with an accent that lost its dash:\n" + "\n".join(rows)


# @scenario SC-cluster-steps-23
@pytest.mark.parametrize("style", STYLES)
def test_left_and_right_cut_a_chain_of_more_than_32_joined_emoji_alike(tmp_path, style):
    """Forty emoji joined by joiners: a place holds the first thirty-two, and
    Right from the start and Left from the end stop between the same two."""
    chain = MAN + (ZWJ + LAPTOP) * 39
    # 32 clusters, the first place: a joiner is a mark of the emoji before it
    first = MAN + (ZWJ + LAPTOP) * 31 + ZWJ
    rest = chain[len(first):]
    # The chain is wider than the 120 cells a row holds by default.
    config = tmp_path / ".config" / "xwpe"
    config.mkdir(parents=True)
    (config / "xwperc").write_text("[General]\nMaxColumn : 400\n")
    env = {"XWPE_KEYS": style, "HOME": str(tmp_path)}
    for keys, name in (((HOME, RIGHT, "X"), "Right"), ((END, LEFT, LEFT, "X"), "Left")):
        with WpeSession(str(tmp_path), chain + "x", env_extra=env) as w:
            w.key(*keys, delay=0.3)
            w.save()
        row = _row_of_file(tmp_path)[0]
        assert row == nfd(first + "X" + rest + "x"), \
            "%s put the X at byte %d, not at %d" % (name, row.find(b"X"), len(first.encode()))


# @scenario SC-cluster-steps-23
@pytest.mark.parametrize("style", STYLES)
def test_an_accent_on_the_letter_of_a_flag_leaves_it_one_place(tmp_path, style):
    flag = RI_E + ACUTE + RI_S
    right = first_row(tmp_path, flag + "x", (HOME, RIGHT, "X"), style)
    assert right == nfd(flag + "Xx"), right
    left = first_row(tmp_path, flag + "x", (END, LEFT, LEFT, "X"), style)
    assert left == nfd("X" + flag + "x"), left


MAN, WOMAN, GIRL, LAPTOP = "\U0001F468", "\U0001F469", "\U0001F467", "\U0001F4BB"
CODER = WOMAN + ZWJ + LAPTOP
FAMILY = MAN + ZWJ + WOMAN + ZWJ + GIRL
SPAIN, FRANCE = "\U0001F1EA\U0001F1F8", "\U0001F1EB\U0001F1F7"

# name: (the row, the keys, the row after)
TYPED_BEFORE = {
    "a coder before a man": (MAN, (HOME, CODER, "x"), CODER + "x" + MAN),
    "a family before a girl": (GIRL, (HOME, FAMILY, "x"), FAMILY + "x" + GIRL),
    "a letter a key": (GIRL, (HOME, MAN, ZWJ, WOMAN, "x"), MAN + ZWJ + WOMAN + "x" + GIRL),
    "between two emoji": (MAN + GIRL, (HOME, RIGHT, CODER, "x"), MAN + CODER + "x" + GIRL),
    "a flag before a flag": (FRANCE, (HOME, SPAIN, "x"), SPAIN + "x" + FRANCE),
    "two flags before a flag": (FRANCE, (HOME, SPAIN + SPAIN, "x"), SPAIN * 2 + "x" + FRANCE),
    # a key in between: the cursor is where it is seen, behind the place
    "a move in between": (GIRL + "z", (HOME, MAN, ZWJ, RIGHT, LEFT, "x"), MAN + ZWJ + GIRL + "xz"),
    # what does not go on from the first half goes in at the cursor
    "a letter after a joiner": (GIRL + "z", (HOME, MAN + ZWJ, "x"), MAN + ZWJ + GIRL + "xz"),
    "a letter after half a flag": (FRANCE + "z", (HOME, SPAIN[0], "x"), SPAIN[0] + FRANCE[0] + "x" + FRANCE[1] + "z"),
    "a paste of letters after a joiner": (GIRL + "z", (HOME, MAN + ZWJ, PASTE_BEGIN + "pq" + PASTE_END),
                                          MAN + ZWJ + GIRL + "pqz"),
    "a paste of the second half": (GIRL + "z", (HOME, MAN + ZWJ, PASTE_BEGIN + WOMAN + "pq" + PASTE_END),
                                   MAN + ZWJ + WOMAN + "pq" + GIRL + "z"),
}


# @scenario SC-cluster-steps-25
@pytest.mark.parametrize("name", sorted(TYPED_BEFORE))
def test_an_emoji_sequence_typed_before_an_emoji_keeps_its_order(tmp_path, name):
    seed, keys, want = TYPED_BEFORE[name]
    row = first_row(tmp_path, seed, keys, "borland")
    assert row == nfd(want), row.decode("utf-8", "replace")


# @scenario SC-cluster-steps-25
def test_undo_and_redo_of_a_sequence_typed_before_an_emoji(tmp_path):
    """Each character typed is one Undo; all of them give the row back, and as many Redos the row typed."""
    with WpeSession(str(tmp_path), "a" + MAN + "\n") as w:
        w.key(HOME, RIGHT, CODER, delay=0.3)
        w.save()
        assert _row_of_file(tmp_path)[0] == nfd("a" + CODER + MAN)
        w.key(*[UNDO["borland"]] * 3, delay=0.3)
        w.save()
        assert _row_of_file(tmp_path)[0] == nfd("a" + MAN)
        w.key(*["\x12"] * 3, delay=0.3)
        w.save()
        assert _row_of_file(tmp_path)[0] == nfd("a" + CODER + MAN)


# @scenario SC-cluster-steps-22
def test_a_click_on_the_last_letter_of_the_word_selects_the_word_whole(tmp_path):
    """Two clicks on the last letter select the word under it: the letter
    with its accent at the start, "xyz" behind it; the key that removes the
    selection takes all of it."""
    with WpeSession(str(tmp_path), "e" + ACUTE + "xyz",
                    env_extra={"XWPE_KEYS": "modern", "TERM": "vt220"}) as w:
        rows = w.display()
        y, x = _start_of(rows, "\u00e9xyz")
        w.key(*_sgr_click(x + 3, y), delay=0.5)
        w.key(*_sgr_click(x + 3, y), delay=0.5)
        w.key(BACKSPACE, delay=0.3)
        w.save()
        row = _row_of_file(tmp_path)[0]
    assert row == b"", row
