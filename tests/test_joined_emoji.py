"""An emoji sequence (a family, a skin tone, a heart with its style) is one picture of two cells: some terminals draw
the sequence as one picture and some as its parts, and the cursor and the text behind it stand where he types in both.
Nothing is asked of the terminal and nothing is switched.

Two stand-in terminals read what the editor writes: one joins as kitty, Konsole and tmux do, one draws the parts as
xterm, VTE and st do.  A letter with a vowel sign, a conjunct and a keycap are sent whole, and what stands behind them
is placed; a third stand-in counts their marks as GNU screen does.  The last row is of a Ctrl-Z while a program has the
terminal.

Run: WPE_BIN=$PWD/wpe tests/.venv/bin/python -m pytest -q tests/test_joined_emoji.py
"""
import os
import re
import signal
import stat
import sys

import pyte
import pytest
from wcwidth import wcwidth

import test_save_as_copy
import wpe_driver
from host_tools import needs
from wpe_driver import WpeSession, wait_until
from test_terminal_owner import (SLEEP_MARK, assert_nothing_reset_after, shell_has_the_terminal, write_sleeping_shell)

WORD = "FAMILYROW"
SEED = WORD + "\n"
WAIT_S = 8
STOPPED = b"JOBSTOPPED"

ZWJ, TEXT_STYLE, EMOJI_STYLE = "\u200d", "\ufe0e", "\ufe0f"
MAN, WOMAN, GIRL, BOY = "\U0001F468", "\U0001F469", "\U0001F467", "\U0001F466"
THUMB, TONE, LAPTOP, SMILE = "\U0001F44D", "\U0001F3FD", "\U0001F4BB", "\U0001F600"
TONES = "\U0001F3FB\U0001F3FC\U0001F3FD\U0001F3FE\U0001F3FF"
SQUARES = "\u2b1c\U0001F7E8\U0001F7E7\U0001F7EB\u2b1b"      # how the five tones are drawn
FLAG_ES, FLAG_ET = "\U0001F1EA\U0001F1F8", "\U0001F1EA\U0001F1F9"
BEHIND = "ZED"
WIDE = 2
# What stands before BEHIND on a line of its own, its first picture, and the cells the editor counts for it.
KINDS = {
    "family of three": (ZWJ.join((MAN, WOMAN, GIRL)), MAN, 2),
    "family of four": (ZWJ.join((MAN, WOMAN, GIRL, BOY)), MAN, 2),
    "four tones in a family": (ZWJ.join(a + b for a, b in zip((MAN, WOMAN, GIRL, BOY), TONES)), MAN, 2),
    "skin tone": (THUMB + TONE, THUMB, 2),
    "tone in a family": (WOMAN + TONE + ZWJ + LAPTOP, WOMAN, 2),
    "flag of a region": ("\U0001F3F4\U000E0067\U000E0062\U000E0065\U000E006E\U000E0067\U000E007F", "\U0001F3F4", 2),
    "all tones, first on the line": (TONES, SQUARES, 10),
    "tone after a letter": ("a" + TONE, "a" + SQUARES[2], 3),
    "tone after a flag": (FLAG_ES + TONE, FLAG_ES + SQUARES[2], 4),
    "heart": ("\u2764" + EMOJI_STYLE, "\u2764 ", 2),
    "smile as text": (SMILE + TEXT_STYLE, SMILE, 2),
    "flag": (FLAG_ES, FLAG_ES, 2),
    "two flags": (FLAG_ES + FLAG_ET, FLAG_ES + FLAG_ET, 4),
    "half a flag": (FLAG_ES[0], "E", 1),
    "a flag and a half": (FLAG_ES + FLAG_ET[0], FLAG_ES + "E", 3),
    "keycap": ("1" + EMOJI_STYLE + "\u20e3", "1 ", 2),
}
# What a terminal that draws the parts leaves of a sequence is its first member; one that joins shows all of it, with a
# blank behind a smile it makes narrow.
WHOLE = {kind: sequence + (" " if kind == "smile as text" else "") for kind, (sequence, drawn, _) in KINDS.items()
         if drawn.rstrip() == sequence[0] and len(sequence) > 1}
DOWN, END, PAGE_DOWN, PAGE_UP = "\x1b[B", "\x1b[F", "\x1b[6~", "\x1b[5~"


def is_regional(ch):
    return "\U0001F1E6" <= ch <= "\U0001F1FF"


class EmojiScreen(wpe_driver.SafeScreen):
    """The cells of a real terminal.  With @joins, kitty's, as measured with kitty 0.48.2: what belongs to the picture
    left of the cursor joins it, also after a cursor move, and changes how wide it is; a regional letter is two cells
    wide, alone or as a flag.  Without it, xterm's: each character has its own cells, a mark has none.  @wraps counts
    how often a row that was full went on in the next one."""
    joins = True
    wraps = 0

    def _mend_wide_halves(self, y):
        """The halves are kept right by _put."""

    @property
    def display(self):
        return ["".join(self.buffer[y][x].data for x in range(self.columns)) for y in range(self.lines)]

    def draw(self, data):
        for ch in data:
            self._draw_one(ch)

    def _head(self):
        """The column of the picture left of the cursor, None at the start of a row."""
        x = self.cursor.x - 1
        if x > 0 and self.buffer[self.cursor.y][x].data == "":
            x -= 1
        return x if x >= 0 else None

    def _belongs(self, before, ch):
        """Does @ch join the picture @before?"""
        if wcwidth(ch) == 0:
            return True
        if not self.joins:
            return False
        if ch in TONES:
            return True
        if is_regional(ch):
            return len(before) == 1 and is_regional(before)
        return before.endswith(ZWJ) and before[0] >= BOY and ch >= BOY

    def _width(self, ch):
        if is_regional(ch):
            return WIDE if self.joins else 1
        if ch in TONES:
            return WIDE
        return wcwidth(ch)

    def _draw_one(self, ch):
        line, head = self.buffer[self.cursor.y], self._head()
        if head is None or not self._belongs(line[head].data, ch):
            if self._width(ch) > 0:
                self._put(ch, self._width(ch))
            return
        line[head] = line[head]._replace(data=line[head].data + ch)
        if not self.joins:
            return
        if ch == EMOJI_STYLE and line[head + 1].data != "":
            line[head + 1] = line[head]._replace(data="")
            self.cursor.x += 1
        elif ch == TEXT_STYLE and line[head + 1].data == "":
            line[head + 1] = line[head]._replace(data=" ")
            self.cursor.x -= 1

    def _put(self, ch, width):
        if self.cursor.x + width > self.columns and pyte.modes.DECAWM in self.mode:
            self.wraps += 1
            self.carriage_return()
            self.linefeed()
        line, x = self.buffer[self.cursor.y], min(self.cursor.x, self.columns - width)
        if line[x].data == "" and x:
            line[x - 1] = line[x - 1]._replace(data=" ")
        if x + width < self.columns and line[x + width].data == "":
            line[x + width] = line[x + width]._replace(data=" ")
        line[x] = self.cursor.attrs._replace(data=ch)
        for half in range(x + 1, x + width):
            line[half] = self.cursor.attrs._replace(data="")
        self.cursor.x = x + width       # behind the last column: the next letter goes on in the next row

    def column_of(self, y, word):
        """The cell where @word begins in row @y, None when the row does not show it."""
        cells = [self.buffer[y][x].data for x in range(self.columns)]
        return next((x for x in range(self.columns) if cells[x:x + len(word)] == list(word)), None)

    def rows_with(self, word):
        return [y for y in range(self.lines) if self.column_of(y, word) is not None]

    def between(self, y, left, right):
        return "".join(self.buffer[y][x].data for x in range(left, right))


class EmojiTerminal(WpeSession):
    """A session on a terminal that joins sequences, or draws their parts."""

    def __init__(self, workdir, text, joins=True, **kw):
        self.joins = joins
        super().__init__(workdir, text, **kw)

    def _make_screen(self, cols, rows):
        super()._make_screen(cols, rows)
        self.screen = EmojiScreen(cols, rows)
        self.screen.joins = self.joins
        self.stream = wpe_driver._RepStream(self.screen)
        self._paint = wpe_driver.gui_owner.screen_feeder(self.stream)

    def first_row(self):
        """The row and the column of the text's first line, once it is painted."""
        assert wait_until(self, lambda: self.screen.rows_with(WORD), WAIT_S, what="the text")
        row = self.screen.rows_with(WORD)[0]
        return row, self.screen.column_of(row, WORD)


# @scenario SC-term-joined-01
@pytest.mark.parametrize("joins", [True, False], ids=["joins", "parts"])
def test_the_text_behind_an_emoji_sequence_stands_where_the_editor_counts_it(tmp_path, joins):
    """Each kind on a line of its own: an emoji is one picture of two cells, what follows it and the cursor stand behind
    them, the same in both terminals, and the file keeps its bytes."""
    text = SEED + "".join(sequence + BEHIND + "\n" for sequence, _, _ in KINDS.values())
    stands, cursor = {}, {}
    with EmojiTerminal(str(tmp_path), text, joins) as w:
        first, left = w.first_row()
        for n, kind in enumerate(KINDS, 1):
            w.key(DOWN, END, delay=0.15)
            behind = w.screen.column_of(first + n, BEHIND)
            stands[kind] = None if behind is None else (w.screen.between(first + n, left, behind), behind - left)
            cursor[kind] = w.screen.cursor.x - left - len(BEHIND)
        w.key("!", delay=0.3)
        assert w.saved_text() == text[:-1] + "!\n"
    assert cursor == {kind: cells for kind, (_, _, cells) in KINDS.items()}, "the editor's own count changed"
    if not joins:                                     # the marks that stayed on the first picture take no cell
        stands = {kind: at and ("".join(ch for ch in at[0] if wcwidth(ch) > 0), at[1]) for kind, at in stands.items()}
    whole = WHOLE if joins else {}
    assert stands == {kind: (whole.get(kind, drawn), cells) for kind, (_, drawn, cells) in KINDS.items()}


# @scenario SC-term-joined-02
def test_flags_that_change_by_one_letter_are_written_whole(tmp_path):
    """The first letter stays and the second changes when the text scrolls by one: sent alone, the second would be drawn
    into the flag that stood there."""
    lines = [(FLAG_ES, FLAG_ET)[n % 2] + BEHIND for n in range(120)]
    with EmojiTerminal(str(tmp_path), SEED + "\n".join(lines) + "\n") as w:
        _, left = w.first_row()
        for keys in ((PAGE_DOWN,), (DOWN,), (DOWN,), (PAGE_DOWN, DOWN), (PAGE_UP,)):
            w.key(*keys, delay=0.3)
            rows = w.screen.rows_with(BEHIND)
            assert len(rows) > 15, "the text is not shown"
            shown = [(w.screen.between(y, left, w.screen.column_of(y, BEHIND)), w.screen.column_of(y, BEHIND) - left)
                     for y in rows]
            assert set(shown) == {(FLAG_ES, 2), (FLAG_ET, 2)}
            assert all(a != b for a, b in zip(shown, shown[1:])), "a row kept the flag of the row it showed before"


# @scenario SC-term-joined-03
def test_half_a_flag_whose_partner_is_typed_becomes_the_flag(tmp_path):
    """The letter that stood there did not change in the text, but it is drawn otherwise: the row is sent whole."""
    with EmojiTerminal(str(tmp_path), SEED + FLAG_ES[0] + "\n") as w:
        first, left = w.first_row()
        assert w.screen.between(first + 1, left, left + 1) == "E"
        w.key(DOWN, END, FLAG_ES[1], delay=0.3)
        assert w.screen.between(first + 1, left, left + 2) == FLAG_ES
        w.key("\x7f", delay=0.3)                      # the flag is one character for the keys
        assert w.screen.between(first + 1, left, left + 2) == "  "


# @scenario SC-term-joined-04
def test_the_terminal_is_asked_nothing_and_no_mode_is_switched_for_emoji(tmp_path):
    """No answer can come late into his text, and nothing is left to give back."""
    with EmojiTerminal(str(tmp_path), SEED + KINDS["family of three"][0] + "\n") as w:
        w.first_row()
        raw = bytes(w.raw)
    assert b"2027" not in raw and b"\x1b[6n" not in raw


KA, SSA, VIRAMA, AA = "\u0915", "\u0937", "\u094d", "\u093e"
SARA_AM, TAMIL_AA = "\u0e33", "\u0bbe"
SIGNS = (AA, SARA_AM, TAMIL_AA)
CONJUNCT = KA + VIRAMA + SSA
KEYCAP = "1\u20e3"
LAST_LETTER = "e\u0302\u0301"       # two marks: in a terminal that gives each a cell, one more than the row has left
# A letter that some terminals draw in fewer cells and some in more, and the cells the editor counts for it.
LETTERS = {"vowel sign": (KA + AA, 2), "conjunct": (CONJUNCT, 2), "conjunct and vowel sign": (CONJUNCT + AA, 3),
           "thai am": ("\u0e19" + SARA_AM, 2), "tamil vowel sign": ("\u0b95" + TAMIL_AA, 2), "keycap": (KEYCAP, 1),
           "a sign after a keycap": (KEYCAP + KA + AA, 3), "a flag after a keycap": (KEYCAP + FLAG_ES, 3)}


class LetterScreen(EmojiScreen):
    """The same, for letters: kitty 0.48.2 draws a vowel sign and the second letter of a conjunct into the letter
    before them.  Without @joins each has its own cell, as in xterm."""

    def _belongs(self, before, ch):
        if ch in SIGNS or (before.endswith(VIRAMA) and ch == SSA):
            return self.joins
        return super()._belongs(before, ch)

    def _width(self, ch):
        return 1 if ch in SIGNS else super()._width(ch)


class LetterPartsScreen(LetterScreen):
    joins = False


class MarksCountScreen(EmojiScreen):
    """GNU screen 5.0.2 gives every mark a cell of its own, so a keycap takes two."""
    joins = False

    def _draw_one(self, ch):
        self._put(ch, max(1, self._width(ch)))


class LetterTerminal(EmojiTerminal):
    """A session on a terminal of the class @kind."""

    def __init__(self, workdir, text, kind, **kw):
        self.kind = kind
        super().__init__(workdir, text, joins=kind.joins, **kw)

    def _make_screen(self, cols, rows):
        super()._make_screen(cols, rows)
        self.screen = self.kind(cols, rows)
        self.screen.joins = self.joins
        self.stream = wpe_driver._RepStream(self.screen)
        self._paint = wpe_driver.gui_owner.screen_feeder(self.stream)


LETTER_TERMINALS = pytest.mark.parametrize("kind", [LetterScreen, LetterPartsScreen, MarksCountScreen],
                                           ids=["joins", "parts", "marks-count"])


# @scenario SC-term-joined-08
@LETTER_TERMINALS
def test_the_text_behind_a_joined_letter_stands_where_the_editor_counts_it(tmp_path, kind):
    """The cursor and what follows stand behind the counted cells, however wide the terminal drew the letter."""
    text = SEED + "".join(letter + BEHIND + "\n" for letter, _ in LETTERS.values())
    stands, cursor = {}, {}
    with LetterTerminal(str(tmp_path), text, kind) as w:
        first, left = w.first_row()
        for n, name in enumerate(LETTERS, 1):
            w.key(DOWN, END, delay=0.15)
            behind = w.screen.column_of(first + n, BEHIND)
            stands[name] = None if behind is None else behind - left
            cursor[name] = w.screen.cursor.x - left - len(BEHIND)
        shown = w.screen.between(first + 2, left, left + 2)
        w.key("!", delay=0.3)
        assert w.saved_text() == text[:-1] + "!\n"
        assert b"\x1b[6n" not in bytes(w.raw), "the terminal was asked for a place"
    counted = {name: cells for name, (_, cells) in LETTERS.items()}
    assert stands == counted and cursor == counted
    if kind is not MarksCountScreen:
        assert shown.rstrip() == CONJUNCT, "the terminal was not given the whole letter"


# @scenario SC-term-joined-09
@LETTER_TERMINALS
def test_typing_and_deleting_inside_a_joined_word_leaves_nothing_behind(tmp_path, kind):
    """The word grows and shrinks by a sign and by a letter; each time the row is what the text says and no more."""
    with LetterTerminal(str(tmp_path), SEED + "x" + BEHIND + "\n", kind) as w:
        first, left = w.first_row()
        w.key(DOWN, "\x1b[C", delay=0.3)
        steps = [(KA, 2), (AA, 3), ("\x7f", 2), (VIRAMA, 2), (SSA, 3), (KEYCAP, 4), ("\x7f", 3), ("\x7f", 2), ("\x7f", 1)]
        for n, (key, cells) in enumerate(steps):
            w.key(key, delay=0.3)
            behind = w.screen.column_of(first + 1, BEHIND)
            assert behind is not None and behind - left == cells, "step %d" % n
            assert w.screen.cursor.x - left == cells, "step %d" % n
        assert w.screen.between(first + 1, left, left + 1 + len(BEHIND)) == "x" + BEHIND
        assert w.saved_text() == SEED + "x" + BEHIND + "\n"


# @scenario SC-term-joined-10
@LETTER_TERMINALS
def test_joined_letters_scrolled_by_one_row_stand_right_and_keep_the_border(tmp_path, kind):
    """Rows with a letter, with none and with two change places; one letter ends each long row at the window's edge."""
    lines = [("", KA + AA, CONJUNCT + KA + AA)[n % 3] + BEHIND + str(n) for n in range(120)]
    long_row = "y" * 30 + (KA + AA) * 60
    lines[30::10] = [long_row] * len(lines[30::10])
    with LetterTerminal(str(tmp_path), SEED + "\n".join(lines) + "\n", kind) as w:
        first, left = w.first_row()
        edge = [w.screen.buffer[y][w.screen.columns - 1].data for y in range(first, first + 15)]
        for keys in ((PAGE_DOWN, PAGE_DOWN), (DOWN,), (DOWN,), (DOWN,), (PAGE_UP,), ("\x1b[A",)):
            w.key(*keys, delay=0.3)
            rows = w.screen.rows_with(BEHIND)
            assert len(rows) > 12, "the text is not shown"
            for y in rows:
                behind = w.screen.column_of(y, BEHIND)
                n = int("".join(w.screen.buffer[y][x].data for x in range(behind + 3, behind + 7)).split()[0])
                assert behind - left == (0, 2, 4)[n % 3], (keys, n)
            shown = [w.screen.buffer[y][w.screen.columns - 1].data for y in range(first, first + 15)]
            assert all(cell.strip() for cell in shown) == all(cell.strip() for cell in edge), "the border is torn"


class SkippingScreen(LetterPartsScreen):
    """tmux 3 on xterm.  tmux counts a family as two cells and the terminal under it draws the parts.  The cursor here is
    tmux's own: a return or a move changes only that, and the terminal below is moved when something is written
    somewhere else than where tmux believes it to stand.  @drift is how far right of that place it really stands."""
    drift = 0
    believed = None
    tail = ""

    def _draw_one(self, ch):
        if (self.cursor.y, self.cursor.x) != self.believed:
            self.drift, self.tail = 0, ""
        counted = 0 if wcwidth(ch) == 0 or self.tail == ZWJ else self._width(ch)
        x = self.cursor.x
        if self._width(ch) > 0:
            self.cursor.x = x + self.drift
            self._put(ch, self._width(ch))
            self.drift = self.cursor.x - x - counted
        self.cursor.x = x + counted
        self.believed, self.tail = (self.cursor.y, self.cursor.x), ch


# @scenario SC-term-joined-11
def test_a_terminal_that_leaves_out_moves_is_brought_back_to_a_true_column(tmp_path):
    """The row's first cell is written again behind a family, so the move to the text behind it is not one the
    terminal believes to have made."""
    with LetterTerminal(str(tmp_path), SEED + KINDS["family of three"][0] + BEHIND + "\n", SkippingScreen) as w:
        first, left = w.first_row()
        assert w.screen.column_of(first + 1, BEHIND) == left + 2, w.screen.between(first + 1, 0, 20)


# @scenario SC-term-joined-12
@LETTER_TERMINALS
def test_an_emoji_at_the_edge_of_the_window_tears_nothing(tmp_path, kind):
    """A line of emoji longer than the window: none is drawn over the border or wraps into the next row."""
    lines = ["x" * 40 + KINDS["family of four"][0] * 25, (THUMB + TONE) * 45, BEHIND]
    with LetterTerminal(str(tmp_path), SEED + "\n".join(lines) + "\n", kind) as w:
        w.first_row()
        rows = w.screen.rows_with(BEHIND)
        assert len(rows) == 1
        last = w.screen.columns - 1
        for y, first_member in ((rows[0] - 2, MAN), (rows[0] - 1, THUMB)):
            assert w.screen.buffer[y][last - 2].data[:1] == first_member, "the premise: an emoji ends at the edge"
        edge ={w.screen.buffer[y][last].data for y in range(rows[0] - 2, rows[0] + 1)}
        assert all(len(cell) == 1 and cell not in MAN + WOMAN + GIRL + BOY + THUMB + TONE for cell in edge), edge
        assert w.screen.wraps == 0, "a row went on in the next one"


# @scenario SC-term-joined-13
@needs("gcc")
@LETTER_TERMINALS
def test_a_letter_in_the_last_columns_keeps_its_accents_and_nothing_wraps(tmp_path, kind):
    """A status line cut to the screen ends in the last cell it may use, on the last row.  Its accents are shown there,
    and a terminal that gives each accent a cell of its own does not scroll."""
    name = "n" * 90 + LAST_LETTER
    with LetterTerminal(str(tmp_path), test_save_as_copy.BROKEN, kind) as w:
        test_save_as_copy._failed_build(w)
        w.key(test_save_as_copy.ALT_F, delay=0.5)
        w.key("a", delay=0.8)
        test_save_as_copy._names_the_file(w, name)
        bottom = w.screen.buffer[w.screen.lines - 1]
        last = w.screen.columns - 2
        assert wait_until(w, lambda: bottom[last - 1].data == "n", WAIT_S, what="the status line"), \
            w.screen.between(w.screen.lines - 1, 0, w.screen.columns)
        if kind is not MarksCountScreen:
            assert bottom[last].data == LAST_LETTER
        assert w.screen.wraps == 0, "the screen scrolled"


JOB = '''#!%s
"""A shell with one job: the editor in a group of its own, stopped at each SIGUSR1 and continued."""
import os, signal, sys
signal.signal(signal.SIGTTOU, signal.SIG_IGN)
job = os.fork()
if job == 0:
    os.setpgid(0, 0)
    os.tcsetpgrp(0, os.getpid())
    signal.signal(signal.SIGTTOU, signal.SIG_DFL)
    os.execv(%r, ["wpe"] + sys.argv[1:])
signal.signal(signal.SIGUSR1, lambda *_: os.kill(job, signal.SIGTSTP))
while True:
    _, state = os.waitpid(job, os.WUNTRACED)
    if not os.WIFSTOPPED(state):
        os._exit(0)
    os.tcsetpgrp(0, os.getpid())
    os.write(1, b"JOBSTOPPED")
    os.tcsetpgrp(0, job)
    os.kill(job, signal.SIGCONT)
'''


@pytest.fixture
def stop_the_job(tmp_path, monkeypatch):
    """Start the editor as a job of a shell; calling the fixture stops it, and the shell brings it back at once."""
    job = tmp_path / "job" / "wpe"
    job.parent.mkdir()
    job.write_text(JOB % (sys.executable, os.path.abspath(wpe_driver.WPE_BIN)))
    job.chmod(job.stat().st_mode | stat.S_IXUSR)
    monkeypatch.setattr(wpe_driver, "WPE_BIN", str(job))
    return lambda session: os.kill(session.proc.pid, signal.SIGUSR1)


# @scenario SC-term-joined-07
def test_a_stop_while_a_program_has_the_terminal_writes_nothing(tmp_path, stop_the_job):
    """Ctrl-Z reaches the editor too when it waits for a program: it stops, twice too, and paints nothing over the
    program when both go on."""
    shell = write_sleeping_shell(str(tmp_path))
    with WpeSession(str(tmp_path), SEED, env_extra={"SHELL": shell}) as w:
        mark = shell_has_the_terminal(w)
        after = mark
        for _ in range(2):
            stop_the_job(w)
            assert wait_until(w, lambda: bytes(w.raw).find(STOPPED, after) >= 0, WAIT_S, what="the stop"), \
                "the editor did not stop:\n%r" % bytes(w.raw)[after:][-400:]
            after = bytes(w.raw).find(STOPPED, after) + len(STOPPED)
            w._drain(1.0)
        raw = bytes(w.raw)
        assert w.alive(), "the editor died on SIGTSTP"
    assert SLEEP_MARK in raw[:mark], "the shell did not run"
    assert_nothing_reset_after(raw, mark, "SIGTSTP in a shell")
    assert not re.search(rb"\x1b\[\?\d+h|\x1b\[>", raw[mark:]), "a mode went on under the program:\n%r" % raw[mark:]
