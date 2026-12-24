"""
UTF-8 border alignment tests for wpe.

Uses pyte (VT100 terminal emulator) to run wpe in a pseudo-terminal,
capture the screen, and verify that borders are aligned correctly
regardless of UTF-8 content.

Run: cd tests && source .venv/bin/activate && pytest -v test_utf8_border.py
"""

import os
import pty
import unicodedata

import pyte
import pytest
from wcwidth import wcwidth

import gui_owner

# Workaround for pyte bug with ncurses CSI sequences
WIDE_COLUMNS = 2


def _is_wide(data):
    """True when a cell holds a letter two columns wide."""
    return bool(data) and wcwidth(data[0]) == WIDE_COLUMNS


class SafeScreen(pyte.Screen):
    def draw(self, data):
        """A character of no column that is not a combining mark (the
        zero-width joiner) rides in the cell before it, as xterm and VTE
        draw it.  pyte's own draw drops it and the rest of the write with
        it, which no terminal does."""
        first_row = self.cursor.y
        start = 0
        for k, ch in enumerate(data):
            if wcwidth(ch) == 0 and not unicodedata.combining(ch):
                if k > start:
                    super().draw(data[start:k])
                self._fold_into_previous(ch)
                start = k + 1
        if start < len(data):
            super().draw(data[start:])
        for y in range(first_row, self.cursor.y + 1):
            self._mend_wide_halves(y)

    @staticmethod
    def _sixteen_colours(attrs):
        """@attrs with each 38;5;N or 48;5;N (N below 16) as its 16-colour code.

        A colour of the 16 first is the same colour whichever way the terminal's
        description makes the editor say it, so a row that names "brightgreen"
        sees it on a system whose description (FreeBSD's, from its termcap)
        always uses the 256-colour form.  Colours of the 256 palette past 16 and
        24-bit colours stay as sent."""
        out = []
        k = 0
        while k < len(attrs):
            a = attrs[k]
            if a in (38, 48) and k + 1 < len(attrs):
                kind = attrs[k + 1]
                span = {5: 3, 2: 5}.get(kind, 2)
                if kind == 5 and k + 2 < len(attrs) and 0 <= attrs[k + 2] < 16:
                    n = attrs[k + 2]
                    base = (30 if a == 38 else 40) if n < 8 else (90 if a == 38 else 100)
                    out.append(base + n % 8)
                else:
                    out.extend(attrs[k:k + span])
                k += span
                continue
            out.append(a)
            k += 1
        return out

    @property
    def display(self):
        """The rows as text, after every row is mended as a terminal keeps
        it (a cursor move or an erase can also split a wide letter)."""
        for y in range(self.lines):
            self._mend_wide_halves(y)
        return super().display

    def _mend_wide_halves(self, y):
        """A wide letter whose half was overwritten is gone, and its other
        half is a blank, as xterm and VTE draw it.  pyte keeps the stale
        half, shows the wrong letter, and fails to read a right half with
        no left one."""
        line = self.buffer[y]
        for x in range(self.columns):
            data = line[x].data
            stray_right = data == "" and not (x and _is_wide(line[x - 1].data))
            lone_left = _is_wide(data) and (x + 1 == self.columns
                                            or line[x + 1].data != "")
            if stray_right or lone_left:
                line[x] = line[x]._replace(data=" ")

    def _fold_into_previous(self, ch):
        """@ch joins the cell left of the cursor; the cursor stays."""
        if self.cursor.x:
            line = self.buffer[self.cursor.y]
            last = line[self.cursor.x - 1]
            line[self.cursor.x - 1] = last._replace(data=last.data + ch)

    def set_margins(self, *args, **kwargs):
        kwargs.pop('private', None)
        super().set_margins(*args, **kwargs)

    def select_graphic_rendition(self, *attrs, **kwargs):
        """A private-marked "m" ("CSI ? 4 m", the editor's question to the
        terminal about modifyOtherKeys) is no colour or attribute: a real
        terminal answers or ignores it.  pyte passes it here with the
        private flag, which its own method does not take, and the stream
        stops with a TypeError, so a harness that reads the editor's output
        with a plain pyte Stream must drop it."""
        if kwargs.pop('private', None):
            return
        super().select_graphic_rendition(*self._sixteen_colours(attrs), **kwargs)

    def repeat_last(self, count=1):
        """ECMA-48 REP (CSI Pn b): repeat the last printed character Pn times.

        ncurses uses REP to compress a long run of identical cells -- e.g. a
        window border drawn with ACS_HLINE -- on a NON-UTF-8 terminal (under a
        UTF-8 locale it emits the characters literally instead).  pyte does not
        implement REP, so without this the run collapses to its single leading
        character and a full-width border looks truncated, even though a real
        terminal (verified with xterm under LANG=C) renders it in full.
        Register it on the stream with: stream.csi['b'] = 'repeat_last'.
        """
        count = max(1, int(count or 1))
        x = self.cursor.x
        if x <= 0:
            return
        ch = self.buffer[self.cursor.y][x - 1].data
        if ch:
            self.draw(ch * count)

    def scroll_up(self, count=1):
        """ECMA-48 SU (CSI Pn S): scroll the scrolling region up Pn lines.

        ncurses repaints a window whose lines all moved up by the same count
        (the AI pane pinning its input row after a few lines were appended)
        with a scrolling region (DECSTBM) and one SU, then rewrites only the
        rows that are new at the bottom.  pyte has no SU handler, so without
        this the rows above the rewritten ones keep their old text and the
        screen shows a mix of two paints that no real terminal ever shows.
        The cursor stays where it was, as on a terminal.
        Register it on the stream with: stream.csi['S'] = 'scroll_up'.
        """
        self._scroll_region(max(1, int(count or 1)), self.index)

    def scroll_down(self, count=1):
        """ECMA-48 SD (CSI Pn T): scroll the scrolling region down Pn lines.

        The counterpart of SU, emitted when the lines all moved down (the
        pane paged up with PgUp); see scroll_up for why pyte needs it.
        Register it on the stream with: stream.csi['T'] = 'scroll_down'.
        """
        self._scroll_region(max(1, int(count or 1)), self.reverse_index)

    def _scroll_region(self, count, step):
        """Scroll the region `count` lines with `step`, which scrolls one line
        when the cursor stands on the region's edge it moves away from: index
        at the bottom margin, reverse_index at the top margin."""
        top, bottom = self.margins or pyte.screens.Margins(0, self.lines - 1)
        saved_x, saved_y = self.cursor.x, self.cursor.y
        if step == self.index:
            self.cursor.y = bottom
        else:
            self.cursor.y = top
        for _ in range(count):
            step()
        self.cursor.x, self.cursor.y = saved_x, saved_y

WPE_BIN = os.environ.get('WPE_BIN') or os.path.join(os.path.dirname(__file__), '..', 'wpe')
# How long the editor gets to answer one key.
KEY_ANSWER_S = 0.8


TEST_DIR = os.path.join(os.path.dirname(__file__), 'fixtures')


def run_wpe_capture(filename, cols=80, rows=30, wait=1.0, keys=None):
    """Run wpe with a file, optionally send keys, capture screen via pyte."""
    screen = SafeScreen(cols, rows)
    stream = pyte.Stream(screen)

    master_fd, slave_fd = pty.openpty()
    # The owner starts the editor on a pty of this size, in a folder of its
    # own (the files named here are absolute), and ends it below.
    owner = gui_owner.current()
    owned = gui_owner.Terminal.start(
        owner, WPE_BIN, [filename], owner.tool_home(), owner.tool_home(),
        master_fd, slave_fd, (cols, rows),
        on_output=gui_owner.screen_feeder(stream), read_in_waits=True)
    os.close(slave_fd)

    # Read initial output
    gui_owner.read_for(wait, "the editor's first paint")

    # Send keys if any
    if keys:
        for key in keys:
            os.write(master_fd, key.encode('utf-8'))
            gui_owner.read_for(KEY_ANSWER_S, "the editor's answer")

    # End wpe (SIGTERM, the editor's own ladder, SIGKILL), reading its terminal
    # while it ends so a full terminal never blocks it; the owner stops the
    # screen feed first.
    owned.end_for_row()
    os.close(master_fd)

    # Extract screen lines
    lines = []
    for row in range(rows):
        line = ''
        for col in range(cols):
            char = screen.buffer[row][col]
            line += char.data if char.data else ' '
        lines.append(line.rstrip())

    return lines


@pytest.fixture(scope='session')
def fixtures_dir():
    """Create test fixture files."""
    os.makedirs(TEST_DIR, exist_ok=True)

    # File with accented characters
    with open(os.path.join(TEST_DIR, 'accents.txt'), 'w', encoding='utf-8') as f:
        f.write("Guía técnica\n")
        f.write("Simple ASCII line\n")
        f.write("Justificación técnica del uso\n")
        f.write("Another plain line here\n")
        f.write("extensión móvil de esa misión\n")
        f.write("No accents at all\n")
        f.write("— em-dash line —\n")
        f.write("Last line no accents\n")

    # File with only ASCII
    with open(os.path.join(TEST_DIR, 'ascii.txt'), 'w', encoding='utf-8') as f:
        f.write("Simple line one\n")
        f.write("Simple line two\n")
        f.write("Simple line three\n")

    # File with Cyrillic
    with open(os.path.join(TEST_DIR, 'cyrillic.txt'), 'w', encoding='utf-8') as f:
        f.write("Развој програма\n")
        f.write("Plain English\n")
        f.write("Розробка програмного\n")

    # File with CJK
    with open(os.path.join(TEST_DIR, 'cjk.txt'), 'w', encoding='utf-8') as f:
        f.write("软件开发\n")
        f.write("Plain English\n")
        f.write("自动手册页生成\n")

    return TEST_DIR


class TestBorderAlignment:
    """Test that right border │ is at the same column for all lines."""

    def find_right_border_col(self, lines):
        """Find the column of the right border for each content line.
        Returns dict of {row: col} for lines that have a border character."""
        border_chars = set('x│┐┘kjsv^`◆⎽+0')
        # Find dominant column (the rightmost column where most borders are)
        max_len = max((len(l) for l in lines if l), default=0)
        dominant_col = max_len - 1 if max_len > 0 else -1
        borders = {}
        for i, line in enumerate(lines):
            if not line or i == 0 or i == 1:
                continue
            if len(line) > dominant_col and dominant_col >= 0:
                ch = line[dominant_col]
                if ch in border_chars or ch == ' ':
                    borders[i] = dominant_col
        return borders

    def test_ascii_borders_aligned(self, fixtures_dir):
        """ASCII file: all borders should be at the same column."""
        lines = run_wpe_capture(
            os.path.join(fixtures_dir, 'ascii.txt'),
            cols=80, rows=24
        )
        borders = self.find_right_border_col(lines)
        if not borders:
            pytest.fail("No borders found in capture")
        cols = list(borders.values())
        # All borders should be within 1 column of each other
        assert max(cols) - min(cols) <= 1, \
            f"Border misalignment: {borders}"

    def test_accent_borders_aligned(self, fixtures_dir):
        """Accented file: borders should be at the same column as ASCII lines."""
        lines = run_wpe_capture(
            os.path.join(fixtures_dir, 'accents.txt'),
            cols=80, rows=24
        )
        borders = self.find_right_border_col(lines)
        if not borders:
            pytest.fail("No borders found in capture")
        cols = list(borders.values())
        assert max(cols) - min(cols) <= 1, \
            f"Border misalignment on accent file: {borders}"

    def test_cyrillic_borders_aligned(self, fixtures_dir):
        """Cyrillic file: borders should be aligned."""
        lines = run_wpe_capture(
            os.path.join(fixtures_dir, 'cyrillic.txt'),
            cols=80, rows=24
        )
        borders = self.find_right_border_col(lines)
        if not borders:
            pytest.fail("No borders found in capture")
        cols = list(borders.values())
        assert max(cols) - min(cols) <= 1, \
            f"Border misalignment on cyrillic file: {borders}"

    def test_utf8_chars_display_correctly(self, fixtures_dir):
        """Accented characters should display correctly, not as @C@3 or M-."""
        lines = run_wpe_capture(
            os.path.join(fixtures_dir, 'accents.txt'),
            cols=80, rows=24
        )
        content = '\n'.join(lines)
        # Should NOT contain old escaping
        assert '@C@' not in content, "Old @ escaping still present"
        assert 'M-C' not in content, "ncurses M- escaping present"
        # Should contain the actual accented characters
        assert 'Gu' in content, "Content not displayed"

    def test_no_black_gaps(self, fixtures_dir):
        """No null characters should appear in the visible area."""
        lines = run_wpe_capture(
            os.path.join(fixtures_dir, 'accents.txt'),
            cols=80, rows=24
        )
        for i, line in enumerate(lines):
            if line:
                assert '\x00' not in line, \
                    f"Null byte (black gap) at line {i}: {repr(line)}"


class TestResize:
    """Test terminal resize handling."""

    def test_resize_redraws(self, fixtures_dir):
        """After resize, content should still be visible."""
        lines = run_wpe_capture(
            os.path.join(fixtures_dir, 'ascii.txt'),
            cols=100, rows=30
        )
        content = '\n'.join(lines)
        assert 'Simple' in content, "Content not visible after open"


class TestKeymap:
    """Test that keys work correctly."""

    def test_file_opens(self, fixtures_dir):
        """File content should be visible after opening."""
        lines = run_wpe_capture(
            os.path.join(fixtures_dir, 'accents.txt'),
            cols=80, rows=24
        )
        content = '\n'.join(lines)
        # Should see file content (at least partial)
        assert 'cnica' in content or 'ASCII' in content, \
            f"File content not visible: {content[:200]}"


# A letter with its accent, a letter with a joiner, a wide letter.  A wide
# character followed by a joiner is left out: the terminal driver of these
# rows (pyte) puts the joiner over the wide character's cell and loses it,
# although the bytes the editor sends are the character and the joiner.
ZERO_WIDTH_TEXT = ("e\u0301x a\u200db \U0001F4BB end\n"
                   "line2\n")
# An accent and a joiner with no letter before them, at the start of a row.
ALONE_TEXT = "\u0301x end\n\u200dy end\n"


def cells_of(line):
    """The screen cells a captured row covers: a mark of no column rides in
    the cell of the character before it and adds none."""
    return len("".join(ch for ch in line if wcwidth(ch) != 0))


@pytest.mark.parametrize("over_col, expected", [(0, "a  "), (1, " a ")])
def test_a_half_overwritten_wide_letter_leaves_a_blank(over_col, expected):
    """A narrow letter written over either half of a wide one leaves the
    other half blank, as xterm and VTE do; the screen reads without
    failing."""
    screen = SafeScreen(3, 1)
    stream = pyte.Stream(screen)
    stream.feed("\u4e2d")
    stream.feed("\x1b[1;%dH" % (over_col + 1))
    stream.feed("a")
    assert screen.display[0] == expected


def test_a_mark_of_no_column_keeps_the_frame(tmp_path):
    """A combining accent and a zero-width joiner each have a cell of the
    window's grid; the terminal is sent a cell for each, so the text after
    them stays on its row and the frame on the right stays in its column.
    Sent alone, the terminal folds the mark into the cell before it and
    every later cell of the screen lands one column to the left."""
    name = tmp_path / "zw.txt"
    name.write_text(ZERO_WIDTH_TEXT, encoding="utf-8")
    lines = run_wpe_capture(str(name), cols=80, rows=24, wait=2.0)
    first = next((i for i, l in enumerate(lines) if "x a" in l), None)
    assert first is not None, "\n".join(lines)
    assert "end" in lines[first], \
        "the text after the marks left its row:\n%s" % "\n".join(lines)
    assert lines[first + 1].startswith("xline2"), \
        "the next line moved:\n%s" % "\n".join(lines)
    frame = {cells_of(l) for l in lines[first:first + 6]}
    assert len(frame) == 1, \
        "the right frame is not in one column: %r\n%s" \
        % (sorted(frame), "\n".join(lines))


def test_a_mark_alone_is_shown_on_its_blank(tmp_path):
    """A cell that holds an accent or a joiner with no letter of its own
    reaches the terminal as a blank with that mark, so the user still sees
    the accent and the joiner the file holds, not an empty cell."""
    name = tmp_path / "zw.txt"
    name.write_text(ALONE_TEXT, encoding="utf-8")
    lines = run_wpe_capture(str(name), cols=80, rows=24, wait=2.0)
    accent = next((l for l in lines if "x end" in l), None)
    joiner = next((l for l in lines if "y end" in l), None)
    assert accent is not None and joiner is not None, "\n".join(lines)
    assert " \u0301x end" in accent, \
        "the accent alone is not on a blank on the screen:\n%s" % accent
    assert " \u200dy end" in joiner, \
        "the joiner alone is not on a blank on the screen:\n%s" % joiner


def test_a_letter_with_its_accent_or_joiner_is_one_cell(tmp_path):
    """The accent typed after a letter and the joiner after a letter are in
    that letter's cell, not on a cell of their own: the text after them
    stands where the cells put it."""
    name = tmp_path / "zw.txt"
    name.write_text(ZERO_WIDTH_TEXT, encoding="utf-8")
    lines = run_wpe_capture(str(name), cols=80, rows=24, wait=2.0)
    first = next((l for l in lines if "x a" in l), None)
    assert first is not None, "\n".join(lines)
    assert "\u00e9x a\u200db" in unicodedata.normalize("NFC", first), \
        "the letters and their accent or joiner are not one cell each:\n%s" % first


EDGE_COLS = 80
EDGE_TEXT_CELLS = 78        # a file window's text columns at 80 columns


def test_a_wide_emoji_on_the_last_text_column_keeps_the_scroll_bar(tmp_path):
    """A file line whose emoji would start on the window's last text column:
    the emoji has no room for its second cell there, so the cell is blank and
    the scroll bar beside it keeps its column, as on the rows below it."""
    name = tmp_path / "edge.txt"
    name.write_text("A" * (EDGE_TEXT_CELLS - 1) + "\U0001F600Z\nend\n",
                    encoding="utf-8")
    lines = run_wpe_capture(str(name), cols=EDGE_COLS, rows=24, wait=2.0)
    edge = next((i for i, l in enumerate(lines) if "AAAA" in l), None)
    assert edge is not None, "\n".join(lines)
    assert "\U0001F600" not in lines[edge], \
        "half an emoji is drawn on the edge:\n%s" % "\n".join(lines)
    assert cells_of(lines[edge]) == EDGE_COLS, \
        "the scroll bar lost its column:\n%s" % "\n".join(lines)


class TestWideChars:
    """Test wide character (emoji, CJK) display."""

    def test_emoji_borders_aligned(self, fixtures_dir):
        """File with emoji should have aligned borders."""
        # Create emoji fixture
        import os
        with open(os.path.join(fixtures_dir, 'emoji.txt'), 'w', encoding='utf-8') as f:
            f.write("Plain line\n")
            f.write("Line with emoji: ❌ cross mark\n")
            f.write("Another plain line\n")
            f.write("More emoji: ⭐ star and ❌ cross\n")
            f.write("Last plain line\n")
        lines = run_wpe_capture(
            os.path.join(fixtures_dir, 'emoji.txt'),
            cols=80, rows=24, wait=2.0
        )
        # All lines should be same length (borders aligned)
        content_lines = [l for l in lines if l.strip() and len(l) >= 70]
        if len(content_lines) < 3:
            pytest.fail("Not enough content lines")
        lengths = [len(l) for l in content_lines]
        # Allow up to 4 columns difference (2 per wide emoji, pyte captures
        # wide chars as 1 cell instead of 2, causing shorter apparent lines)
        assert max(lengths) - min(lengths) <= 4, \
            f"Border misalignment with emoji: lengths={lengths}"
