"""The bytes of a bracketed paste are read from the terminal in blocks.

Between the two paste marks the editor reads the keyboard itself, a block at
a time.  What the user typed behind the end mark can then arrive in the same
block as the paste's last bytes, and is still keys: in order and none lost.
"""
import os
import re
import signal

import pytest

import procinfo
from wpe_driver import WpeSession, wait_screen, wait_until

ESC = "\033"
PASTE_BEG = ESC + "[200~"
PASTE_END = ESC + "[201~"

BACKSPACE = "\x7f"
UP = ESC + "OA"
HOME = ESC + "OH"
CTRL_PAGE_UP = ESC + "[5;5~"        # to the start of the file
F2_SAVE = ESC + "OQ"
LINUX_CONSOLE_F2 = ESC + "[[B"
ALT_F5 = ESC + "[15;3~"           # the user screen, which waits for a key

# Far fewer reads than one for every byte pasted: the program makes other
# reads of its own while a paste goes in, so the bound leaves them room.
PASTED_BYTES_PER_READ = 8
READ_LINES = 1500

NOTE = "Paste not finished: Esc ends it"
PROGRESS = "Pasting:"


def _rows(count):
    return "".join("row %04d\n" % i for i in range(count))


def _screen(s):
    return "\n".join(s.display())


@pytest.mark.skipif(procinfo.reads_of(os.getpid()) is None,
                    reason="the system gives no read count of a process")
def test_a_big_paste_is_not_read_a_byte_at_a_time(tmp_path):
    text = _rows(READ_LINES)
    with WpeSession(str(tmp_path), "", filename="t.txt") as s:
        before = procinfo.reads_of(s.proc.pid)
        s.key(PASTE_BEG + text + PASTE_END, delay=0.5)
        assert wait_screen(s, " %d:1 " % (READ_LINES + 1), 90), _screen(s)
        reads = procinfo.reads_of(s.proc.pid) - before
        s.save()
        disk = s.text()
    assert disk.startswith(text), "the file lacks pasted bytes"
    assert reads <= len(text) / PASTED_BYTES_PER_READ, \
        "%d reads for %d pasted bytes" % (reads, len(text))


def test_keys_typed_behind_the_end_mark_are_keys_in_their_order(tmp_path):
    """Backspace, arrows, Home, Ctrl-PgUp, a second paste and F2, all sent in
    one write with the paste: each does what it does when typed alone."""
    text = _rows(100)
    behind = BACKSPACE + UP + HOME + "Z" + CTRL_PAGE_UP + "Q" + PASTE_BEG + "zz" + PASTE_END + F2_SAVE
    want = "Qzz" + text.replace("row 0098", "Zrow 0098")
    with WpeSession(str(tmp_path), "", filename="t.txt") as s:
        s.key(PASTE_BEG + text + PASTE_END + behind, delay=1.0)
        assert wait_screen(s, "Qzzrow 0000", 60), _screen(s)
        s.save()
        disk = s.text()
    assert disk.rstrip("\n") == want.rstrip("\n"), repr(disk[:40] + " ... " + disk[-60:])


def test_a_key_only_the_terminal_description_names_works_behind_the_end_mark(tmp_path):
    """The Linux console sends F2 as bytes of its own; typed behind a paste it
    saves, as it does when typed alone."""
    text = _rows(100)
    with WpeSession(str(tmp_path), "", filename="t.txt",
                    env_extra={"TERM": "linux"}) as s:
        s.key(PASTE_BEG + text + PASTE_END + LINUX_CONSOLE_F2, delay=1.0)
        assert wait_screen(s, " 101:1 ", 60), _screen(s)
        assert wait_until(s, lambda: s.text().rstrip("\n") == text.rstrip("\n"), 30,
                          "the file as F2 writes it")


# Press and release of button 1 in the old mouse report, on column 11 of the
# screen's row 5: the bytes of the button, the column and the line.
CLICK = ESC + "[M +%" + ESC + "[M#+%"
# Where the write is cut: nowhere, inside a report's three bytes, inside the
# bytes that begin it.
CLICK_CUTS = {"whole": None, "in the report": 4, "in its beginning": 2}


def _saved_after_a_click(tmp_path, term, writes):
    """The file after @writes, each sent once the editor had time for the one before."""
    tmp_path.mkdir()
    with WpeSession(str(tmp_path), "", filename="t.txt", env_extra={"TERM": term}) as s:
        for data in writes:
            s.key(data, delay=0.3)
        assert wait_until(s, lambda: "Q" in _screen(s), 60, "the typed letter")
        s.save()
        return s.text()


@pytest.mark.parametrize("cut", sorted(CLICK_CUTS))
@pytest.mark.parametrize("term", ["tmux-256color", "screen", "rxvt"])
def test_a_click_behind_the_end_mark_is_a_click(tmp_path, term, cut):
    """A terminal that sends the old mouse reports: a click that comes in the
    same read as the end of a paste moves the cursor, as a click alone does,
    and none of its bytes are text."""
    paste = PASTE_BEG + _rows(600) + PASTE_END
    want = _saved_after_a_click(tmp_path / "alone", term, [paste, CLICK, "Q"])
    at = CLICK_CUTS[cut]
    together = [paste + CLICK + "Q"]
    if at is not None:
        together = [paste + CLICK[:at], CLICK[at:] + "Q"]
    got = _saved_after_a_click(tmp_path / "together", term, together)
    assert "M" not in got and got == want, repr(got[-80:])


def test_a_key_cut_behind_the_end_mark_keeps_its_first_bytes(tmp_path):
    """Ctrl-PgUp behind a paste, its last bytes there while the editor is still
    busy with the end mark: the bytes read with the paste are not dropped for
    the ones that follow."""
    text = _rows(100)
    # The hold begins at the end mark's Esc, the second the reader takes.
    held = {"XWPE_TEST_FAULT": "key-busy:3000@2"}
    with WpeSession(str(tmp_path), "", filename="t.txt", env_extra=held) as s:
        s.key(PASTE_BEG + text + PASTE_END + CTRL_PAGE_UP[:3], delay=1.0)
        s.key(CTRL_PAGE_UP[3:] + "Q", delay=1.0)
        assert wait_screen(s, "Qrow 0000", 60), _screen(s)
        s.save()
        disk = s.text()
    assert disk.rstrip("\n") == "Q" + text.rstrip("\n"), repr(disk[:40] + " ... " + disk[-60:])


def test_an_esc_key_with_text_in_the_block_behind_it_is_part_of_the_paste(tmp_path):
    """After a silent spell, a colour sequence and the rest of the paste come in
    one write, so what follows the Esc is already read: it ends no paste."""
    text = _rows(600)
    with WpeSession(str(tmp_path), "", filename="t.txt") as s:
        s.key(PASTE_BEG + text, delay=0)
        assert wait_screen(s, NOTE, 60), _screen(s)
        s._read_for(0.8, 0.8)   # the silence that makes a lone Esc a key
        s.key(ESC + "[31mred text" + PASTE_END, delay=1.0)
        assert NOTE not in _screen(s), _screen(s)
        s.save()
        disk = s.text()
    assert disk.startswith(text) and "[31mred text" in disk, repr(disk[-60:])


def test_a_question_typed_behind_a_paste_opens_over_the_pasted_text(tmp_path):
    """Alt-X sent with the paste: the save question shows the window as it is
    now, with what was pasted."""
    with WpeSession(str(tmp_path), "", filename="t.txt") as s:
        s.key(PASTE_BEG + _rows(5) + PASTE_END + ESC + "x", delay=1.0)
        assert wait_screen(s, "Cancel", 60), _screen(s)
        assert "row 0004" in _screen(s), _screen(s)
        s.key("n", delay=0)
        s.ended_within(20, "the answer to the save question")


# What is typed behind a paste into a new window: the other window is chosen,
# then nothing, the File menu or the save question.
CHOOSE_ANOTHER = {"nothing": "", "the File menu": ESC + "f", "the save question": ESC + "x"}


@pytest.mark.parametrize("opened", sorted(CHOOSE_ANOTHER))
def test_a_paste_is_not_painted_over_the_window_chosen_behind_it(tmp_path, opened):
    """Paste into a new window, Alt-1 and more, all in one write: the first
    window shows its own text, not what was pasted into the other."""
    with WpeSession(str(tmp_path), "alpha\nbeta\n", filename="t.txt") as s:
        s.key(ESC + "f", delay=0.6)
        s.key("n", delay=0.8)
        behind = ESC + "1" + CHOOSE_ANOTHER[opened]
        s.key(PASTE_BEG + "abc\ndef\n" + PASTE_END + behind, delay=1.0)
        shown = s.display()
        # the File menu covers all but the first two letters of each line
        starts = [row[1:3] for row in shown[2:4]]
        assert starts == ["al", "be"], "\n".join(shown)


# The modifier bits of an old report's button byte, and what the editor's
# trace says it holds for them.
HELD_KEYS = {"Shift": (4, 3), "Alt": (8, 8), "Ctrl": (16, 4)}


@pytest.mark.parametrize("held", sorted(HELD_KEYS))
def test_a_click_behind_the_end_mark_keeps_the_keys_held_with_it(tmp_path, held):
    """Shift, Alt or Ctrl held for a click that comes with the end of a paste
    are held for the click the editor sees, as for one that comes alone."""
    bit, seen = HELD_KEYS[held]
    click = ESC + "[M" + chr(32 + bit) + "+%" + ESC + "[M" + chr(35 + bit) + "+%"
    trace = tmp_path / "trace"
    env = {"TERM": "tmux-256color", "XWPE_UI_TRACE": str(trace)}
    with WpeSession(str(tmp_path), "", filename="t.txt", env_extra=env) as s:
        s.key(PASTE_BEG + _rows(600) + PASTE_END + click + "Q", delay=1.0)
        assert wait_until(s, lambda: "Q" in _screen(s), 60, "the typed letter")
    said = set(re.findall(r"mouse report with modifiers (\d+)", trace.read_text()))
    assert said == {str(seen)}, said


def test_a_report_whose_rest_never_comes_keeps_no_later_key(tmp_path):
    """Half a mouse report behind a paste and nothing more: it is dropped, and
    a letter typed a while later is typed."""
    text = _rows(600)
    with WpeSession(str(tmp_path), "", filename="t.txt",
                    env_extra={"TERM": "tmux-256color"}) as s:
        s.key(PASTE_BEG + text + PASTE_END + CLICK[:4], delay=0.3)
        s._read_for(1.5, 1.5)   # longer than the editor holds a half report
        s.key("Q", delay=1.0)
        s.save()
        disk = s.text()
    assert disk.rstrip("\n") == text + "Q", repr(disk[-60:])


@pytest.mark.parametrize("held", [3, 4, 5])
def test_a_report_given_up_by_a_blocking_read_cuts_no_later_paste(tmp_path, held):
    """Half a mouse report held while the user screen waits for its key: the
    editor gives it up, and the end mark of the next paste stays whole."""
    first = _rows(300)
    second = _rows(900)
    with WpeSession(str(tmp_path), "", filename="t.txt",
                    env_extra={"TERM": "tmux-256color"}) as s:
        s.key(PASTE_BEG + first + PASTE_END + ALT_F5 + CLICK[:held], delay=1.0)
        s._read_for(1.5, 1.5)   # longer than the editor holds a half report
        s.key(" ", delay=1.0)
        s.key(PASTE_BEG + second + PASTE_END, delay=1.0)
        s.key("Q", delay=0.3)
        assert wait_until(s, lambda: "Q" in _screen(s), 60,
                          "the letter behind the paste"), _screen(s)
        s.save()
        disk = s.text()
    assert disk.rstrip("\n") == first + second + "Q", repr(disk[-80:])


def test_a_report_whose_rest_came_while_the_editor_was_busy_is_a_click(tmp_path):
    """The rest of a report comes at once, but the editor is too busy to read
    it for longer than it holds half a report: it is a click all the same."""
    paste = PASTE_BEG + _rows(600) + PASTE_END
    want = _saved_after_a_click(tmp_path / "alone", "tmux-256color", [paste, CLICK, "Q"])
    where = tmp_path / "busy"
    where.mkdir()
    with WpeSession(str(where), "", filename="t.txt",
                    env_extra={"TERM": "tmux-256color"}) as s:
        s.key(paste + CLICK[:4], delay=0.3)
        assert wait_screen(s, "row 0599", 60), _screen(s)
        s._read_for(1.0, 1.0)
        os.kill(s.proc.pid, signal.SIGSTOP)
        try:
            s.key(CLICK[4:] + "Q", delay=0)
            s._read_for(1.5, 1.5)   # longer than the editor holds a half report
        finally:
            os.kill(s.proc.pid, signal.SIGCONT)
        assert wait_until(s, lambda: "Q" in _screen(s), 60, "the typed letter")
        s.save()
        got = s.text()
    assert got == want, repr(got[-80:])


def test_a_question_opens_while_half_a_mouse_report_waits(tmp_path):
    """Paste, Alt-X and the first bytes of a report in one write: the save
    question opens and takes its answer."""
    with WpeSession(str(tmp_path), "", filename="t.txt",
                    env_extra={"TERM": "tmux-256color"}) as s:
        s.key(PASTE_BEG + _rows(600) + PASTE_END + ESC + "x" + CLICK[:3], delay=0.3)
        assert wait_screen(s, "Cancel", 60), _screen(s)
        s._read_for(1.5, 1.5)
        s.key("n", delay=0)
        s.ended_within(20, "the answer to the save question")


def test_an_end_mark_that_comes_in_two_pieces_ends_the_paste(tmp_path):
    text = _rows(100)
    with WpeSession(str(tmp_path), "", filename="t.txt") as s:
        s.key(PASTE_BEG + text + PASTE_END[:3], delay=0)
        assert wait_screen(s, NOTE, 60), _screen(s)
        s.key(PASTE_END[3:] + "after", delay=1.0)
        s.save()
        disk = s.text()
    assert disk.rstrip("\n") == text + "after", repr(disk[-60:])


def test_wide_letters_and_cr_lf_stay_whole_wherever_a_block_ends(tmp_path):
    text = "".join("\u00e9\u6f22%s\r\n" % ("x" * (i % 7)) for i in range(1500))
    with WpeSession(str(tmp_path), "", filename="t.txt") as s:
        s.key(PASTE_BEG + text + PASTE_END, delay=1.0)
        assert wait_screen(s, " 1501:1 ", 90), _screen(s)
        s.save()
        disk = s.text()
    want = text.replace("\r\n", "\n")
    assert disk.rstrip("\n") == want.rstrip("\n"), "the pasted text changed"


def test_a_resize_and_a_stop_in_the_middle_of_a_paste_lose_nothing(tmp_path):
    first, rest = _rows(200), "".join("then %04d\n" % i for i in range(200))
    with WpeSession(str(tmp_path), "", filename="t.txt") as s:
        s.key(PASTE_BEG + first, delay=0)
        assert wait_screen(s, NOTE, 60), _screen(s)
        s.resize(100, 40)
        mark = len(s.raw)
        os.kill(s.proc.pid, signal.SIGTSTP)
        os.kill(s.proc.pid, signal.SIGCONT)
        assert wait_screen(s, "row 0199", 60), _screen(s)
        s.key(rest + PASTE_END, delay=1.0)
        assert wait_screen(s, " 401:1 ", 60), _screen(s)
        assert len(s.raw) > mark
        s.save()
        disk = s.text()
    assert disk.rstrip("\n") == (first + rest).rstrip("\n"), "the pasted text changed"


def test_a_paste_that_takes_long_says_how_far_it_is(tmp_path):
    """A paste older than a second shows how much has come in the bottom row,
    and the line goes when the paste ends."""
    with WpeSession(str(tmp_path), "", filename="t.txt") as s:
        s.key(PASTE_BEG + _rows(100), delay=0)
        assert PROGRESS not in _screen(s), "a young paste is not reported"
        assert wait_screen(s, NOTE, 60), _screen(s)
        s.key("more", delay=0)
        assert wait_screen(s, PROGRESS, 30), _screen(s)
        s.key(PASTE_END, delay=1.0)
        assert PROGRESS not in _screen(s) and NOTE not in _screen(s), _screen(s)
