"""The readers of tests/wpe_driver.py that make a row independent of how long
its temporary path is: the pane read back page by page, the window title read
by column and the screen width taken from the path a row waits for.

No editor runs here: each row feeds the reader the rows a screen would hold,
or drives pane_rows_with_history through a fake session that serves the pane
the way the editor does (PgUp moves a page and keeps one row of the page
below, the top of the transcript clamps, a repaint can be late).

Run: tests/.venv/bin/python -m pytest -q tests/test_wpe_driver_readers.py
"""
import pytest

import wpe_driver as drv

KEEP = 1       # the rows of the page below that a PgUp keeps in view
WIDTH = 40      # the interior width of the fake pane
FULL_ROW = "Q" * (WIDTH - 1)      # a row cut at the wrap width inside one word


def _padded(rows, width=40):
    """Pane rows as pane_rows gives them: every one as wide as the pane."""
    return [row.ljust(width) for row in rows]


def _title_row(title, fill=20, number="1", cut=False):
    """A window title row as pyte shows it: corner, the frame's line, the
    title between spaces, the line, the window number, the buttons."""
    body = title if cut else " %s " % title
    return "l" + "q" * fill + body + "q" * fill + number + "q □ ✕qk"


class FakePane:
    """The AI pane as a session shows it: a frame around WIDTH columns and
    ``height`` rows of a transcript, at the bottom of it to begin with.

    PgUp moves the view up by a page less KEEP row, never past the top (the
    editor's own rule, we_ai_ui.c).  ``lag`` makes the screen served right
    after a PgUp the one from before it, once: a repaint that is still to
    come.  ``pgups`` counts the PgUp keys the reader sent."""

    def __init__(self, transcript, height=8, lag=False):
        self.transcript = [row.ljust(WIDTH) for row in transcript]
        self.height = height
        self.top = max(0, len(self.transcript) - height)
        self.lag = lag
        self.stale = None
        self.pgups = 0

    def _screen(self):
        rows = ["l" + "qq" + " AI " + "q" * (WIDTH - 6) + "k"]
        for row in self.transcript[self.top:self.top + self.height]:
            rows.append("x" + row + "x")
        rows.append("m" + "q" * WIDTH + "j")
        return rows

    def display(self, drain=0.6):
        if self.stale is not None:
            shown, self.stale = self.stale, None
            return shown
        return self._screen()

    def key(self, *keys, delay=0.0):
        for key in keys:
            if key == drv.KEY_PGDN:
                self.top = min(max(0, len(self.transcript) - self.height),
                               self.top + self.height - KEEP)
                continue
            if key != drv.KEY_PGUP:
                continue
            self.pgups += 1
            before = self._screen()
            self.top = max(0, self.top - (self.height - KEEP))
            if self.lag:
                self.stale = before
                self.lag = False


class TracedPane(FakePane):
    """A pane whose session has a UI trace of its own: after each paging key it
    moves its view and then writes the editor's `pane view top=N bottom=M`
    line, as the editor does after the paint was asked.  ``says=False``
    leaves the line out (a pane that never says where its view is);
    ``displays`` counts the screens the reader asked for."""

    def __init__(self, transcript, trace_path, height=8, says=True):
        super().__init__(transcript, height=height)
        self.ui_trace_is_own = True
        self.ui_trace = str(trace_path)
        self.says = says
        self.bottom = self.top
        self.displays = 0
        open(self.ui_trace, "w").close()

    def display(self, drain=0.6):
        self.displays += 1
        return super().display(drain)

    def key(self, *keys, delay=0.0):
        for key in keys:
            if key not in (drv.KEY_PGUP, drv.KEY_PGDN):
                continue
            step = self.height - KEEP
            if key == drv.KEY_PGUP:
                self.pgups += 1
                self.top = max(0, self.top - step)
            else:
                self.top = min(self.bottom, self.top + step)
            if self.says:
                with open(self.ui_trace, "a") as fh:
                    fh.write("pane view top=%d bottom=%d\n" % (self.top, self.bottom))


# @scenario SC-rows-observe-c3-3
def test_a_pane_that_says_its_view_is_at_the_top_is_paged_once_and_not_read_twice(tmp_path):
    """The editor says `top=0` after the PgUp that reaches the top: the reader
    stops there, with the one key it sent, and does not send another to see
    the same page twice."""
    transcript = ["line %02d" % i for i in range(11)]
    fake = TracedPane(transcript, tmp_path / "ui.trace")
    drv.pane_text_with_history(fake, ["not in the transcript"])
    assert fake.pgups == 1, fake.pgups


# @scenario SC-rows-observe-c3-2
def test_a_needle_on_an_older_page_is_found_by_the_pane_saying_its_view(tmp_path):
    transcript = ["line %02d" % i for i in range(30)]
    transcript[12] = "the needle is here"
    fake = TracedPane(transcript, tmp_path / "ui.trace")
    lines = drv.pane_text_with_history(fake, ["the needle is here"])
    assert any("the needle is here" in line for line in lines)


# @scenario SC-rows-observe-c3-4
def test_a_pane_that_never_says_its_view_is_named_not_guessed(tmp_path, monkeypatch):
    monkeypatch.setattr(drv, "PANE_VIEW_WAIT_S", 0.3)
    fake = TracedPane(["line %02d" % i for i in range(30)], tmp_path / "ui.trace",
                      says=False)
    with pytest.raises(drv.gui_owner.OwnerTimeout) as raised:
        drv.pane_text_with_history(fake, ["not in the transcript"])
    assert "where its view is" in str(raised.value)


# @scenario SC-test-paths-01
def test_a_title_with_a_letter_q_is_read_whole():
    """The old reader took the text between two "q"s: a name with a q in it
    came back as a piece of it."""
    shown = drv.active_window_title([" menu ", _title_row("qa q.c")])
    assert shown.text == "qa q.c" and not shown.elided


# @scenario SC-test-paths-01
def test_the_mark_of_a_tool_window_is_not_part_of_its_title():
    """Messages carries a wrench just inside its corner (a locked file, a
    padlock); the title is the name."""
    row = "lq⚙" + "q" * 30 + " Messages " + "q" * 30 + "2q □ ✕qk"
    assert drv.active_window_title([row]).text == "Messages"


# @scenario SC-test-paths-01
def test_a_title_with_a_letter_l_and_spaces_is_read_whole():
    shown = drv.active_window_title([_title_row("my lib file.c")])
    assert shown.text == "my lib file.c"


# @scenario SC-test-paths-02
def test_a_title_the_editor_cut_says_so():
    """A title the editor cut to its room (a name wider than the room keeps
    its two ends with "..." between; a words title keeps its start and ends
    with "..."): the reader gives what is on screen and says it ends in the
    mark, a diagnostic only, so a row that wants the whole name can say the
    editor lost it."""
    shown = drv.active_window_title([_title_row("/var/tmp/qq/dd/ee/ff...",
                                                cut=True)])
    assert shown.text == "/var/tmp/qq/dd/ee/ff..." and shown.elided


# @scenario SC-test-paths-01
def test_the_title_is_found_on_the_row_that_has_the_buttons():
    rows = [" menu ", "x a title  with no buttons          x", _title_row("t.c")]
    assert drv.active_window_title(rows).text == "t.c"


# @scenario SC-test-paths-01
def test_no_active_window_is_said_with_the_screen():
    try:
        drv.active_window_title(["no window here"])
    except AssertionError as why:
        assert "no active window on screen" in str(why)
        assert "no window here" in str(why)
    else:
        raise AssertionError("a screen with no window gave a title")


def test_window_buttons_are_on_the_active_title_row_only():
    assert drv.window_buttons_on(_title_row("t.c"))
    assert not drv.window_buttons_on("lqqqq t.c qqqqk")


# --- the pane read back page by page -------------------------------------

def _pages(transcript, height):
    """The views a PgUp walks through over @transcript (rows), newest first:
    each older view keeps KEEP row of the one below."""
    views = [transcript[-height:]]
    top = len(transcript) - height
    while top > 0:
        top = max(0, top - (height - KEEP))
        views.append(transcript[top:top + height])
    return views


# @scenario SC-test-paths-03
def test_pages_are_merged_by_the_rows_they_share_not_stacked():
    """Every page boundary inside a long wrapped line used to repeat one row
    of it, so a path in the joined line was never the real one."""
    transcript = ["row %02d" % i for i in range(30)]
    views = _pages(transcript, 8)
    seen = list(views[0])
    for older in views[1:]:
        seen = drv.rows_above(older, seen)
    assert seen == transcript


# @scenario SC-test-paths-03
def test_a_page_stopped_by_the_top_shares_more_rows_and_adds_only_the_rest():
    transcript = ["row %02d" % i for i in range(11)]
    below = transcript[-8:]                  # rows 3..10
    top = transcript[:8]                     # PgUp clamped at the top: rows 0..7
    assert drv.pane_overlap(top, below) == 5
    assert drv.rows_above(top, below) == transcript


# @scenario SC-test-paths-03
def test_identical_rows_of_a_long_one_letter_path_are_not_an_overlap():
    """A folder name of one repeated letter fills whole rows with the same
    text; only the one row the pane keeps is shared between two pages."""
    run = "b" * 40
    older = ["head", run, run, run]
    newer = [run, run, "tail"]
    assert drv.pane_overlap(older, newer) == 1
    assert drv.rows_above(older, newer) == ["head", run, run, run, run, "tail"]


def test_blank_rows_are_not_an_overlap():
    assert drv.pane_overlap(["a", "", ""], ["", "", "b"]) == 0


# @scenario SC-test-paths-03
def test_a_wrapped_path_crossing_a_page_edge_is_joined_once():
    """The sentence of a changeset refusal quotes a folder that wraps over
    several rows; the page edge falls inside it."""
    width = 40
    path = "/very/long/" + "Q" * 100
    sentence = path + " is busy now."
    rows = []
    rest = sentence
    while rest:
        rows.append(rest[:width].ljust(width + 1))   # the pane's padding
        rest = rest[width:]
    older = rows[:3]
    newer = rows[2:]                         # one row kept, as the pane does
    seen = drv.rows_above(older, list(newer))
    assert len(seen) == len(rows)
    joined = drv.pane_logical_lines(seen)
    assert path in joined[0] and joined[0].count("Q") == 100


# @scenario SC-test-paths-03
def test_a_word_that_fills_its_row_is_found_with_and_without_the_space_after_it():
    """A row filled by one word looks the same whether the wrapper cut the word
    there or the word ends there and its space hangs past the margin: the
    phrase the reader is asked for says which it was, and only where it fits."""
    width = 24
    word = "/very/long/folder/abcdef"
    assert len(word) == width
    rows = [word.ljust(width + 1), "(PATH link tool)".ljust(width + 1)]
    named = word + " (PATH link tool)"
    assert drv.pane_logical_lines(rows, [named]) == [named]
    assert drv.pane_logical_lines(rows) == [word + "(PATH link tool)"]
    cut = ["/very/long/folder/abcdef".ljust(width + 1), "/in.txt".ljust(width + 1)]
    assert drv.pane_logical_lines(cut, ["abcdef/in.txt"]) == [word + "/in.txt"]
    assert not drv.needs_older_rows(["".ljust(width + 1)] + rows, [named])


# @scenario SC-test-paths-04
def test_a_phrase_behind_a_path_that_fills_its_row_is_said():
    """The path ends in the pane's last cell, so the blank before the bracket is not on the screen."""
    path = "/" + "Q" * (WIDTH - 2)
    rows = [row.ljust(WIDTH) for row in ("not shown to the command:", path, "(PATH link mytool). List it.")]
    pane = "\n".join(drv.pane_logical_lines(rows))
    assert drv.pane_says(pane, path + " (PATH link mytool)"), pane
    assert not drv.pane_says(pane, path + " (PATH link other)"), pane


# @scenario SC-test-paths-04
def test_a_needle_lying_only_on_the_first_row_is_read_further_back():
    """The needle is whole on the first row's line, but that row may be the
    middle of a longer line: page back once more."""
    rows = _padded(["regular file (a pipe) was named", "next line", "last"])
    assert drv.needs_older_rows(rows, ["regular file"])
    assert not drv.needs_older_rows(
        _padded(["regular file (a pipe) was named", "next line",
                 "a regular file again"]), ["regular file"])


def test_a_missing_needle_is_read_further_back():
    assert drv.needs_older_rows(_padded(["a", "b"]), ["not here"])
    assert not drv.needs_older_rows(_padded(["a", "needle here", "b"]),
                                    ["needle"])


# @scenario SC-test-paths-04
def test_a_phrase_a_box_wrapped_is_found_whole_in_its_text():
    """"Use Save" ends one row and "As to write" starts the next: the box's
    text joins them."""
    title = "x   lqqqqqq Message qqqqqq✕qk   v"
    inner = len(title) - len("x   l") - len("k   v")
    disp = [title]
    for words in ("Cannot write", "long path.  Use Save", "As to write it."):
        disp.append("x   x" + words.center(inner) + "x   a")
    disp.append("x   m" + "q" * inner + "j   a")
    text = drv.box_text(disp, "Message")
    assert "Use Save As to write it." in text
    assert "Cannot write long path." in text


# @scenario SC-rows-observe-c2-6
def test_a_box_whose_title_is_half_painted_says_so_with_the_screen():
    """The box's title row caught before its right corner: box_text names
    the frame as not whole, with the screen, and does not stop on a bare
    ValueError of the corner search."""
    half = "x   lqqqqqq Message qq"
    disp = [half, "x   x   Cannot write   x   a"]
    with pytest.raises(drv.PaneFrameNotWhole) as raised:
        drv.box_text(disp, "Message")
    assert "Message" in str(raised.value) and half in str(raised.value)


# @scenario SC-rows-observe-c4-1
def test_a_picture_taken_whole_is_read_and_one_taken_half_painted_says_so():
    """A row that asks a picture it took earlier reads the pane, the frame
    and the box out of it through the picture readers; a picture whose frame
    was half painted when it was taken fails with that picture instead of
    giving rows cut through the neighbouring window."""
    whole = FakePane(["alpha", "beta"], height=2)._screen()
    assert [r.rstrip() for r in drv.picture_pane_rows(whole, "AI")] == ["alpha", "beta"]
    assert drv.picture_pane_frame(whole, "AI")[0] == 0
    boxed = ["lqqqq Message qqqk", "x  Cannot write  x", "mqqqqqqqqqqqqqqqqj"]
    assert "Cannot write" in drv.picture_box_text(boxed, "Message")
    half = ["lqqqq AI qqq"] + whole[1:]
    for read in (drv.picture_pane_rows, drv.picture_pane_frame):
        with pytest.raises(drv.PaneFrameNotWhole) as raised:
            read(half, "AI")
        assert half[0] in str(raised.value)
    with pytest.raises(drv.PaneFrameNotWhole):
        drv.picture_box_text(half, "AI")


# --- pane_rows_with_history driven through a fake session -----------------

def _long_path_transcript():
    """A sentence that quotes a path wrapped in full rows (cut inside the
    word), the rows of the path all alike, between lines of other text, so
    page edges fall inside the path."""
    first = ["line %02d of the run" % i for i in range(6)]
    path_rows = [FULL_ROW] * 4 + ["Q" * 20]
    last = ["line %02d after it" % i for i in range(14)]
    return first + ["could not restore"] + path_rows + last, \
        "could not restore " + "Q" * (4 * (WIDTH - 1) + 20)


def test_a_line_longer_than_a_page_is_read_from_its_start():
    q = "Q" * WIDTH
    sentence = ["the folder " + "Q" * (WIDTH - 11)] + [q] * 9 + ["QQQQ is not a regular file"]
    transcript = ["line %02d" % i for i in range(10)] + sentence + ["line %02d after" % i for i in range(7)]
    lines = drv.pane_text_with_history(FakePane(transcript), ["regular file"])
    assert "the folder QQQ" in " ".join(lines)


# @scenario SC-test-paths-03
def test_the_reader_reads_a_path_whole_across_page_edges():
    """The reader is driven through the fake pane: the sentence is above the
    view, its rows are alike, and each PgUp keeps one row.  Stacking the pages
    blind (seen = page + seen) repeats a row of the path at every edge."""
    transcript, whole = _long_path_transcript()
    fake = FakePane(transcript)
    lines = drv.pane_text_with_history(fake, [whole])
    assert whole in lines


# @scenario SC-test-paths-04
def test_the_reader_pages_back_for_a_needle_on_the_first_row():
    """The bottom view opens on the second row of a sentence; the needle is
    only the weak word that row holds.  The reader reads one page more, as
    the phrase the row asserts is cut at that row."""
    sentence = ["the engine says that it is not a",
                "regular file (a pipe) was named"]
    transcript = ["line %02d" % i for i in range(10)] + sentence \
        + ["line %02d after" % i for i in range(7)]
    fake = FakePane(transcript)
    lines = drv.pane_text_with_history(fake, ["regular file"])
    assert "it is not a regular file" in " ".join(lines)


# @scenario SC-test-paths-04
def test_a_late_repaint_is_not_taken_for_the_top():
    """The screen after the first PgUp is still the old one; the reader reads
    it again before it believes it is at the top of the transcript."""
    transcript = ["line %02d" % i for i in range(30)]
    transcript[12] = "the needle is here"
    fake = FakePane(transcript, lag=True)
    lines = drv.pane_text_with_history(fake, ["the needle is here"])
    assert any("the needle is here" in line for line in lines)


# @scenario SC-test-paths-04
def test_the_top_of_the_transcript_ends_the_paging():
    """A needle that is nowhere: the reader stops at the top (the same page
    twice) and not after the pages it was allowed."""
    transcript = ["line %02d" % i for i in range(11)]
    fake = FakePane(transcript)
    drv.pane_text_with_history(fake, ["not in the transcript"])
    assert fake.pgups <= 3, fake.pgups


NEEDLE_PAGES_UP = 12      # a needle this many pages above the bottom view


class EndlessPane(FakePane):
    """A pane that never reports its top: a transcript without a first row,
    so every PgUp shows rows it has not shown before (keeping the one row of
    the page below, as the editor does) and no page ever repeats."""

    def _screen(self):
        rows = ["l" + "qq" + " AI " + "q" * (WIDTH - 6) + "k"]
        for i in range(self.height):
            rows.append("x" + ("row %d" % (self.top + i)).ljust(WIDTH) + "x")
        rows.append("m" + "q" * WIDTH + "j")
        return rows

    def key(self, *keys, delay=0.0):
        for key in keys:
            if key != drv.KEY_PGUP:
                continue
            self.pgups += 1
            self.top -= self.height - KEEP


# @scenario SC-test-paths-04
def test_a_needle_many_pages_up_is_found_whatever_the_page_count():
    """The reader pages to the top of the transcript, so a needle twelve
    pages above the view is read and no page bound has to be chosen by a
    row."""
    page = FakePane([], height=8).height - KEEP
    transcript = ["line %03d" % i for i in range(NEEDLE_PAGES_UP * page + 20)]
    transcript[2] = "the needle is far up"
    fake = FakePane(transcript)
    lines = drv.pane_text_with_history(fake, ["the needle is far up"])
    assert any("the needle is far up" in line for line in lines)
    assert fake.pgups >= NEEDLE_PAGES_UP, fake.pgups


# @scenario SC-test-paths-04
def test_a_pane_that_never_reports_its_top_raises_a_named_error():
    """The ceiling guards a pane that never repeats a page: the reader says
    it gave up and which phrase is missing, and returns no partial text."""
    fake = EndlessPane(["x"])
    try:
        drv.pane_text_with_history(fake, ["a phrase that is nowhere"])
    except drv.PaneHistoryCut as cut:
        assert "a phrase that is nowhere" in str(cut), str(cut)
        assert str(drv.PANE_HISTORY_CEILING) in str(cut), str(cut)
    else:
        raise AssertionError("the reader returned without the needle and "
                             "without a word")
    assert fake.pgups == drv.PANE_HISTORY_CEILING, fake.pgups


class SkippingPane(FakePane):
    """A pane whose PgUp moves the view by more than a window, as the
    editor's page step did when the cursor stood on the view's first row: the
    rows between the two views are never on screen."""

    def key(self, *keys, delay=0.0):
        for key in keys:
            if key == drv.KEY_PGDN:
                self.top = min(max(0, len(self.transcript) - self.height),
                               self.top + self.height - KEEP)
                continue
            if key != drv.KEY_PGUP:
                continue
            self.pgups += 1
            self.top = max(0, self.top - (self.height + 1))


class TickingPane(FakePane):
    """A pane that fits in its window, with a status line the run rewrites at
    every look: the glyph and the seconds change, nothing else moves."""

    TICK_ROW = "[agent] working %s  %ds  (Esc cancels)  model reading"

    def __init__(self, transcript, height=8):
        super().__init__(transcript + ["", self.TICK_ROW % ("|", 0)], height)
        self.looks = 0

    def _screen(self):
        self.looks += 1
        glyph = "|/-\\"[self.looks % 4]
        self.transcript[-1] = (self.TICK_ROW % (glyph, self.looks)).ljust(WIDTH)
        return super()._screen()


class GrowingPane(FakePane):
    """A pane that gets ``arrive`` rows at the bottom just as the first PgUp
    is pressed, while it shows the bottom: a line the run wrote between the
    reader's two looks.  It is at rest after that."""

    def __init__(self, transcript, arrive, height=8):
        super().__init__(transcript, height)
        self.arrive = arrive

    def key(self, *keys, delay=0.0):
        for key in keys:
            if key == drv.KEY_PGUP and self.arrive:
                at_bottom = self.top == max(0, len(self.transcript) - self.height)
                first = len(self.transcript)
                self.transcript += [("arrived %03d" % n).ljust(WIDTH) for n in range(first, first + self.arrive)]
                self.arrive = 0
                if at_bottom:
                    self.top = len(self.transcript) - self.height
            super().key(key)


class KeepsGrowingPane(GrowingPane):
    """A pane that gets rows again at every PgUp: it never stands still."""

    def key(self, *keys, delay=0.0):
        for key in keys:
            self.arrive = 3 * self.height
            super().key(key)


# @scenario SC-test-paths-04
def test_a_status_line_whose_label_ends_in_a_parenthesis_is_a_tick_too():
    """The labels "[AI edit] working (selection)" and "(gathering the answer...)" end in a parenthesis: the
    seconds after them tick like the others, and a pane that fits its window is read whole."""
    class Pane(TickingPane):
        TICK_ROW = "[AI edit] working (selection) %s  %ds  (Esc cancels)"

    fake = Pane(["line %02d" % i for i in range(3)])
    lines = drv.pane_text_with_history(fake, ["a phrase that is nowhere"])
    assert any("line 00" in line for line in lines), lines


# @scenario SC-test-paths-04
def test_a_status_line_that_ticks_is_not_a_page_that_moved():
    """The pane fits its window and the run's line counts seconds: the page PgUp
    shows is the page shown before, with one line rewritten.  The reader reads
    it as the same page (the top) and does not call it a gap."""
    fake = TickingPane(["line %02d" % i for i in range(3)])
    lines = drv.pane_text_with_history(fake, ["a phrase that is nowhere"])
    assert any("line 00" in line for line in lines), lines
    assert fake.pgups >= 1, fake.pgups


# @scenario SC-test-paths-04
def test_rows_that_arrive_between_two_pages_are_read_again_from_the_bottom():
    """Ten rows arrive as the first PgUp is pressed: the page above then shares no row with the view read
    before it, only because the pane moved.  The reader goes back to the bottom, reads it again and finds
    the phrase, with the rows that arrived in the transcript."""
    transcript = ["line %02d" % i for i in range(9)] + ["Cannot write "] \
        + ["row %02d of the path" % i for i in range(8)]
    fake = GrowingPane(transcript, arrive=10)
    lines = drv.pane_text_with_history(fake, ["Cannot write", "arrived 027"])
    text = "\n".join(lines)
    assert "Cannot write" in text and "arrived 027" in text, lines


class SkippingAndGrowingPane(FakePane):
    """A pane whose first PgUp passes over a row (the editor's fault, once) and gets one row at the bottom in
    that same step: fewer rows than a page arrived, so the arrival cannot be why the pages share no row.  Read
    again from its bottom it pages as it should."""

    def key(self, *keys, delay=0.0):
        for key in keys:
            if key == drv.KEY_PGUP and not getattr(self, "grown", False):
                self.grown = True
                self.pgups += 1
                self.transcript.append("arrived".ljust(WIDTH))
                self.top = max(0, len(self.transcript) - self.height - (self.height + 1))
                continue
            super().key(key)


# @scenario SC-test-paths-04
def test_a_skip_in_the_step_that_gets_a_row_is_still_a_gap():
    """One row arrives in the very PgUp that passes over a row: the reader reads the bottom again and finds
    it changed, but a single row cannot make a page's gap, so the editor's skip is named, not read over."""
    transcript = ["line %02d" % i for i in range(9)] + ["Cannot write "] \
        + ["row %02d of the path" % i for i in range(8)]
    fake = SkippingAndGrowingPane(transcript)
    with pytest.raises(drv.PaneHistoryGap):
        drv.pane_text_with_history(fake, ["Cannot write"])


# @scenario SC-test-paths-04
def test_rows_that_look_like_a_tick_are_given_as_drawn_and_never_blanked():
    """A text of the transcript that has a number of seconds ("tests - 12s", "build | 3s") is its own text:
    it is found whole, and a long run of such rows is not taken for one page."""
    transcript = ["head"] + ["step - %ds" % i for i in range(60)] + ["tests - 12s, build | 3s"]
    fake = FakePane(transcript)
    lines = drv.pane_text_with_history(fake, ["head", "tests - 12s, build | 3s"])
    text = "\n".join(lines)
    assert "head" in text and "tests - 12s, build | 3s" in text and "step - 30s" in text, lines


# @scenario SC-test-paths-04
def test_a_pane_that_never_stands_still_is_said_so():
    """Rows arrive at every PgUp: after a bounded number of reads from the bottom the reader says the pane
    never stood still, and does not call it a gap in the editor's paging."""
    transcript = ["line %02d" % i for i in range(9)] + ["Cannot write "] \
        + ["row %02d of the path" % i for i in range(8)]
    fake = KeepsGrowingPane(transcript, arrive=0)
    with pytest.raises(drv.PaneNeverStill):
        drv.pane_text_with_history(fake, ["Cannot write"])


# @scenario SC-test-paths-04
def test_a_page_step_that_shares_no_row_is_named_not_glued():
    """The shape of the refusal that lost "Cannot write ": the row between the
    page above and the view below was never shown.  Gluing the two pages made
    the sentence read without its first words and the row failed on a phrase
    the editor had written; the reader now says the pages share no row."""
    transcript = ["line %02d" % i for i in range(9)] + ["Cannot write "] \
        + ["row %02d of the path" % i for i in range(8)]
    fake = SkippingPane(transcript)
    try:
        drv.pane_text_with_history(fake, ["Cannot write"])
    except drv.PaneHistoryGap as gap:
        assert "share no row" in str(gap), str(gap)
    else:
        raise AssertionError("two pages that share no row were joined in silence")


# @scenario SC-test-paths-04
def test_a_page_step_over_a_blank_row_is_named_not_glued():
    """The page above ends on a blank row, as a transcript does between two
    turns, and the step passed over the row below it.  The kept row would be
    blank on both sides; the view below starts with text instead, so the two
    pages share no row and the reader says so rather than read a transcript
    without the refusal's first words."""
    transcript = ["line %02d" % i for i in range(7)] + [""] + ["Cannot write "] \
        + ["row %02d of the path" % i for i in range(8)]
    fake = SkippingPane(transcript)
    try:
        drv.pane_text_with_history(fake, ["Cannot write"])
    except drv.PaneHistoryGap as gap:
        assert "share no row" in str(gap), str(gap)
    else:
        raise AssertionError("a page ending on a blank row was joined over a hole")


NARROW = 30          # the width the fake pane takes when it is laid out again


class RelayoutPane(FakePane):
    """A pane laid out again at another width by its first PgUp, as when a
    turn ends between two reads and the chat takes its narrower place: the
    rows read before are of a layout that is gone, and the step also passed
    over a row.  PgDn moves a page down, never past the bottom."""

    def __init__(self, transcript, height=8):
        super().__init__(transcript, height)
        self.lines = list(transcript)

    def _relayout(self):
        self.transcript = [row.ljust(NARROW) for row in self.lines]
        self.top = max(0, len(self.transcript) - self.height)
        self.laid_out = True

    def _screen(self):
        width = len(self.transcript[0])
        rows = ["l" + "qq" + " AI " + "q" * (width - 6) + "k"]
        for row in self.transcript[self.top:self.top + self.height]:
            rows.append("x" + row + "x")
        rows.append("m" + "q" * width + "j")
        return rows

    def key(self, *keys, delay=0.0):
        for key in keys:
            if key == drv.KEY_PGDN:
                self.top = min(max(0, len(self.transcript) - self.height),
                               self.top + self.height - KEEP)
                continue
            if key != drv.KEY_PGUP:
                continue
            self.pgups += 1
            if not getattr(self, "laid_out", False):
                self._relayout()
                self.top = max(0, self.top - (self.height + 1))
                continue
            self.top = max(0, self.top - (self.height - KEEP))


# @scenario SC-test-paths-04
def test_a_pane_laid_out_again_is_read_again_from_its_bottom():
    """The first PgUp found the pane at another width and a row passed over.
    The rows of the old layout cannot be compared with the new ones, so the
    reader goes back to the bottom of the new layout and reads it whole: the
    row the step passed over is read, and no row of the old width is kept."""
    transcript = ["line %02d" % i for i in range(9)] + ["Cannot write "] \
        + ["row %02d of the path" % i for i in range(8)]
    fake = RelayoutPane(transcript)
    lines = drv.pane_rows_with_history(fake, ["Cannot write"])
    assert any("Cannot write" in line for line in lines), lines
    assert {len(line) for line in lines} == {NARROW}, lines


CLICK_SHIFT = 2      # rows the fake pane's view moves up when it is clicked


class ClickShiftPane(FakePane):
    """A pane whose view moves when the click gives it the focus, as a pane
    left showing blank rows under its last line is pulled back up: the rows
    read before the click are not the rows PgUp pages from."""

    def __init__(self, transcript, height=8):
        super().__init__(transcript, height)
        self.top = len(self.transcript) - height + CLICK_SHIFT
        self.transcript += [" " * WIDTH] * CLICK_SHIFT

    def key(self, *keys, delay=0.0):
        for key in keys:
            if key.startswith("\033[<0;") and key.endswith("M"):
                self.top = max(0, self.top - CLICK_SHIFT)
        super().key(*keys, delay=delay)


# @scenario SC-test-paths-04
def test_the_rows_are_read_again_after_the_click_that_moves_the_view():
    """The view showed the last rows and two blank ones; the click pulled it
    up two rows.  Merging the first page above with the rows read before the
    click left out the row between them, the one that held the phrase."""
    transcript = ["line %02d" % i for i in range(10)] + ["Cannot write "] \
        + ["row %02d of the path" % i for i in range(6)]
    fake = ClickShiftPane(transcript)
    lines = drv.pane_text_with_history(fake, ["Cannot write"])
    assert any("Cannot write" in line for line in lines), lines


# @scenario SC-test-paths-04
def test_a_page_of_another_width_is_not_called_a_gap():
    """A turn that ends between two reads lays the pane out again at another
    width: those rows cannot be compared with the rows below, so no gap is
    claimed from them."""
    below = _padded(["the containment header", "of the session"], 78)
    above = _padded(["done - type a follow-up", ">"], 38)
    assert not drv.pages_share_no_row(above, below)
    assert drv.pages_share_no_row(_padded(["other", "rows"], 78), below)


# @scenario SC-test-paths-04
def test_pages_sharing_only_a_blank_row_are_still_joined():
    """A blank row kept at the page edge is blank on both sides, so the two
    pages share it and no gap is claimed: the transcript is read as before.  Row 9
    is the first row of the bottom view and the last of the page above it."""
    transcript = ["head %02d" % i for i in range(9)] + [""] \
        + ["tail %02d" % i for i in range(7)]
    fake = FakePane(transcript)
    lines = drv.pane_text_with_history(fake, ["head 00"])
    assert "head 00" in lines, lines
    assert fake.pgups >= 2, fake.pgups


# @scenario SC-test-paths-04
def test_a_page_bound_cannot_be_passed_to_the_readers():
    """The page bound is gone: a row cannot tune it, positionally or by
    name."""
    fake = FakePane(["line %02d" % i for i in range(11)])
    for call in (lambda: drv.pane_text_with_history(fake, ["x"], pages=10),
                 lambda: drv.pane_rows_with_history(fake, ["x"], 10),
                 lambda: drv.pane_text_with_history(fake, ["x"], 10)):
        try:
            call()
        except TypeError:
            continue
        raise AssertionError("a page bound was accepted")


# @scenario SC-test-paths-03
@drv.incoherence("the clamped top page: only the pane's scroll position can "
                 "say that a page stopped by the top moved less (pane_overlap)")
def test_a_clamped_top_page_of_alike_rows_is_not_read_twice():
    """A 14-row transcript, a path of 7 rows all alike at its middle, a view
    of 8: the one PgUp is clamped by the top and moves 6 rows, so it shares
    two rows with the bottom view, not the one the pane keeps.  The last row
    of the page equals the first row below, the one row is taken, and a row
    of the path is read twice: 8 rows of it, one too many."""
    transcript = ["line 0", "line 1", "start"] + [FULL_ROW] * 7 \
        + ["line 10", "line 11", "line 12", "line 13"]
    fake = FakePane(transcript)
    rows = drv.pane_rows_with_history(fake, ["start"])
    alike = [row for row in rows if row.strip() == FULL_ROW]
    assert len(alike) == 7, len(alike)


# --- the width a row needs ------------------------------------------------

# @scenario SC-test-paths-05
def test_the_width_follows_the_path_the_row_waits_for():
    assert drv.cols_for("x" * 10) == drv.COLS
    long_path = "/" + "d" * 330
    width = drv.cols_for(long_path, tail=drv.COMPILER_LINE_TAIL)
    assert width >= len(long_path) + drv.COMPILER_LINE_TAIL
    assert drv.cols_for(long_path, at_least=500) == 500


# --- the pane frame, drawn whole ------------------------------------------

def test_a_pane_frame_painted_to_its_corner_is_drawn_and_a_half_painted_one_is_not():
    """A row that reads the pane right after a wait for its text can catch the
    title row with no right corner yet: pane_frame then has nothing to find."""
    whole = _title_row(drv.PANE_NAME)
    half = whole[:whole.index(" %s " % drv.PANE_NAME) + len(drv.PANE_NAME) + 4]
    assert drv.FRAME_TOP_RIGHT not in half
    assert drv.pane_frame_drawn([whole])
    assert not drv.pane_frame_drawn([half])
    assert not drv.pane_frame_drawn(["no pane on this screen"])


def _strip_title(pane_corner):
    """The title row of the bottom strip, Messages on the left and the AI
    pane on the right, with @pane_corner where the pane's left corner is."""
    return ("l" + "q" * 4 + " Messages " + "q" * 4 + "k"
            + pane_corner + "q" * 4 + " %s " % drv.PANE_NAME + "q" * 4 + "k")


# @scenario SC-test-paths-04
def test_a_title_row_whose_nearest_corner_closes_the_window_beside_is_not_whole():
    """The pane's left corner is not on its title row (a cell moved right
    painted the corner of Messages over it): the nearest corner left of the
    title is Messages' own.  Columns taken from it read the pane through
    Messages; the frame is not whole and pane_frame says so with the screen."""
    whole = _strip_title("l")
    damaged = _strip_title("q")
    disp = [damaged, "x" + " " * (len(damaged) - 2) + "x"]
    assert drv.pane_frame_drawn([whole])
    assert drv.pane_frame([whole])[1] == whole.index("k") + 1
    assert not drv.pane_frame_drawn([damaged])
    try:
        drv.pane_frame(disp)
    except drv.PaneFrameNotWhole as broken:
        assert damaged in str(broken), str(broken)
    else:
        raise AssertionError("the pane was read through the window beside it")


HALF_DRAWN_LINE = 5      # cells of the frame's line drawn after the title


class HalfDrawnPane(FakePane):
    """A pane whose title row is drawn only up to its title when the reader
    first looks, as a read that came between two writes of one repaint finds
    it; the rest of the repaint comes with the next read of the terminal,
    unless ``never`` keeps the frame half drawn for good."""

    def __init__(self, transcript, never=False):
        super().__init__(transcript)
        self.half = True
        self.never = never
        self.reads = 0

    def _screen(self):
        rows = super()._screen()
        if self.half:
            rows[0] = rows[0][:rows[0].index(" %s " % drv.PANE_NAME)
                              + len(drv.PANE_NAME) + 2 + HALF_DRAWN_LINE]
        return rows

    def _read_for(self, seconds, settle):
        self.reads += 1
        if not self.never:
            self.half = False


# @scenario SC-test-paths-04
def test_the_reader_reads_on_until_a_half_drawn_frame_is_whole():
    """The first look finds the pane's title row without its right corner;
    the reader reads the terminal on until the frame is whole and then reads
    the pane, instead of failing on a corner the next write brings."""
    transcript = ["line %02d" % i for i in range(5)] + ["the needle is here"]
    fake = HalfDrawnPane(transcript)
    lines = drv.pane_text_with_history(fake, ["the needle is here"])
    assert "the needle is here" in lines
    assert fake.reads >= 1, "the reader never read the rest of the repaint"


# @scenario SC-test-paths-04
def test_a_frame_that_never_becomes_whole_fails_with_the_screen(monkeypatch):
    """A frame the editor never finishes is not waited for in silence and
    not read through: the reader fails naming the frame and showing the
    screen, as a broken paint is the editor's defect."""
    monkeypatch.setattr(drv, "PANE_FRAME_WAIT_S", 0.5)
    fake = HalfDrawnPane(["the needle is here"], never=True)
    try:
        drv.pane_text_with_history(fake, ["the needle is here"])
    except drv.PaneFrameNotWhole as broken:
        assert "has no corner of its own" in str(broken), str(broken)
    else:
        raise AssertionError("a frame never drawn whole was read")
    assert fake.reads >= 1


class ReadPane(FakePane):
    """A pane a wait can read: nothing arrives while it does."""

    def _read_for(self, turn, settle):
        pass


# One line the pane wrapped behind a path, then a line of its own that ends where the next begins.
WRAPPED = ["[agent] left alone: /tmp/a/old.txt", "| changed since the run", "a line that ends with not", "saved is the next line"]


def test_words_the_pane_wrapped_are_found_by_the_panes_reader_alone(capsys):
    """"old.txt changed" stands over two rows of one line: wait_screen does not find it and says which reader does."""
    s = ReadPane(WRAPPED)
    assert drv.wait_pane_words(s, "old.txt changed since", 1)
    assert not drv.wait_screen(s, "old.txt changed since", 1)
    assert "wait_pane_words" in capsys.readouterr().out


def test_words_of_two_lines_are_no_words_of_the_pane(capsys):
    """A line's end and the next line's start are not joined, so words that are broken by the editor stay unfound."""
    s = ReadPane(WRAPPED)
    assert not drv.wait_pane_words(s, "not saved", 1)
    assert not drv.wait_screen(s, "not saved", 1)
    assert "wait_pane_words" not in capsys.readouterr().out


def test_the_panes_reader_waits_while_no_pane_is_open():
    s = ReadPane(WRAPPED)
    s.display = lambda drain=0: ["x" + " " * WIDTH + "x"] * 5
    assert not drv.wait_pane_words(s, "changed since", 1)
    assert not drv.wait_screen(s, "changed since", 1)


# The title row of the review's Messages window and the assistant's pane side by side, as the editor draws it
# (the gear icon follows the corner; the title row of both windows is one line of the screen).
MESSAGES_ROW = "lq⚙qqqqqqqqqqqqqqqq Messages qqqqqqqqqqqq3q □ ✕qk"
PANE_ROW = "lq⚙qqqqqqqqqqqqqqqq Messages qqqqqqqqqqqq3q □ ✕qklq⚙qqqqqqqqqqqqqqqqq AI qqqqqqqqqqqqqqq2qqqqqqk"


def test_the_pane_beside_messages_takes_its_own_corner_not_the_neighbours():
    left, right = drv.pane_corners(PANE_ROW, "AI")
    assert PANE_ROW[left:left + 3] == "lq⚙", PANE_ROW[left:left + 3]
    assert left == PANE_ROW.index("klq") + 1
    assert right == len(PANE_ROW) - 1


def test_messages_keeps_the_first_corner():
    left, right = drv.pane_corners(PANE_ROW, "Messages")
    assert left == 0
    assert right == PANE_ROW.index("k")
    assert drv.pane_corners(MESSAGES_ROW, "Messages") == (0, len(MESSAGES_ROW) - 1)


ASK_NO_SANDBOX = drv.NO_SANDBOX_ASK
OPEN = "approve question open"
SETTLED = drv.gui_owner.QUESTION_SETTLED
ASKED_AND_SETTLED = "\n".join([ASK_NO_SANDBOX, OPEN, SETTLED]) + "\n"


class FakeAsked:
    """A session that only counts the keys a wait sends and lets the wait's turns pass."""

    def __init__(self):
        self.keys = []

    def key(self, key, delay=0):
        self.keys.append(key)

    def _read_for(self, turn, settle):
        pass


@pytest.fixture
def no_sandbox(monkeypatch):
    """A host that gives the editor no sandbox, as macOS."""
    monkeypatch.delenv(drv.CONTAIN_FORCE_VARIABLE, raising=False)
    monkeypatch.setattr(drv.host_tools, "fact_holds", lambda name: name != "namespaces")


def _answering(tmp_path, trace, predicate=lambda: True):
    path = tmp_path / "ai.trace"
    path.write_text(trace)
    s = FakeAsked()
    return s, lambda: drv.wait_answering_asks(s, path, predicate, 5)


def test_each_question_is_told_apart_by_the_editors_line_before_it():
    trace = "\n".join(["x", ASK_NO_SANDBOX, OPEN, "y", OPEN, ASK_NO_SANDBOX, "z", OPEN])
    assert drv.questions_opened(trace) == [True, False, True]


def test_a_question_of_a_system_with_no_sandbox_is_answered_once_each(tmp_path, no_sandbox):
    s, wait = _answering(tmp_path, ASKED_AND_SETTLED * 2)
    assert wait()
    assert s.keys == ["y", "y"]


def test_the_words_of_no_sandbox_are_not_answered_where_the_host_gives_one(tmp_path, monkeypatch):
    """An editor that does not find the sandbox of a host that has one must turn the row red, unless the run took it."""
    monkeypatch.delenv(drv.CONTAIN_FORCE_VARIABLE, raising=False)
    monkeypatch.setattr(drv.host_tools, "fact_holds", lambda name: True)
    s, wait = _answering(tmp_path, ASKED_AND_SETTLED)
    with pytest.raises(AssertionError) as why:
        wait()
    assert s.keys == [] and "this host gives it one" in str(why.value), str(why.value)
    monkeypatch.setenv(drv.CONTAIN_FORCE_VARIABLE, "none")
    assert wait()
    assert s.keys == ["y"]


def test_a_question_that_has_not_settled_is_not_answered_yet(tmp_path, no_sandbox):
    """A key sent as the question opens is dropped by the editor, and the row would wait for its answer for ever."""
    s, _wait = _answering(tmp_path, ASK_NO_SANDBOX + "\n" + OPEN + "\n")
    with pytest.raises(AssertionError):
        drv.wait_answering_asks(s, tmp_path / "ai.trace", lambda: False, 0.2)
    assert s.keys == []


def test_a_question_that_sleeps_is_opened_first_and_then_answered(tmp_path, no_sandbox):
    """It opened while the user was in their file: the wait goes to it, and only then does a key answer it."""
    trace = "\n".join([ASK_NO_SANDBOX, drv.QUESTION_SLEEPS + " (events 2, acted 2)", OPEN, SETTLED]) + "\n"
    s, wait = _answering(tmp_path, trace)

    def goes_to_it():
        s.keys.append("goes")
        (tmp_path / "ai.trace").write_text(trace + drv.gui_owner.QUESTION_ARMED + "\n")
    s.open_question_by_key = goes_to_it
    assert wait()
    assert s.keys == ["goes", "y"]


def test_a_second_wait_answers_only_the_questions_that_came_after_the_first(tmp_path, no_sandbox):
    s, wait = _answering(tmp_path, ASKED_AND_SETTLED)
    assert wait() and wait()
    assert s.keys == ["y"], "the first wait's question was answered again: %r" % s.keys
    with open(str(tmp_path / "ai.trace"), "a") as fh:
        fh.write(ASKED_AND_SETTLED)
    assert wait()
    assert s.keys == ["y", "y"]


def test_any_other_question_fails_the_row_with_the_trace_and_is_not_answered(tmp_path):
    s, wait = _answering(tmp_path, "agent started\n" + OPEN + "\n")
    with pytest.raises(AssertionError) as why:
        wait()
    assert s.keys == [] and OPEN in str(why.value), str(why.value)


def test_a_wait_that_runs_out_raises_with_the_trace_and_does_not_return_false(tmp_path):
    path = tmp_path / "ai.trace"
    path.write_text("agent started\n")
    with pytest.raises(AssertionError) as why:
        drv.wait_answering_asks(FakeAsked(), path, lambda: False, 0.2, what="the turn to end")
    assert "the turn to end" in str(why.value) and "agent started" in str(why.value), str(why.value)


def test_where_a_sandbox_holds_the_command_no_question_is_waited_for(tmp_path):
    s, wait = _answering(tmp_path, "agent started\nagent end reason=done\n")
    assert wait()
    assert s.keys == []


@pytest.mark.parametrize("faults,slowed", [
    ("save-slow:300", True), ("no-passwd-home:1,frame-slow:1500", True), ("key-slow", True),
    ("callback-says:1@1", False), ("", False), (None, False)])
def test_an_editor_slowed_on_purpose_is_known_by_its_seam(faults, slowed):
    """The quiet of such an editor ends no read (WpeSession._read_for)."""
    assert drv.slowed_on_purpose({"XWPE_TEST_FAULT": faults}) == slowed


def test_a_pane_whose_own_corner_is_missing_has_no_left_edge():
    cut = PANE_ROW[PANE_ROW.index("klq") + 1:]       # the pane's own corner is gone: only the neighbour's k stays before it
    left, _right = drv.pane_corners("k" + cut[1:], "AI")
    assert left == -1
