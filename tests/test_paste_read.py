"""The bytes of a bracketed paste are read from the terminal in blocks.

Between the two paste marks the editor reads the keyboard itself, a block at
a time.  What the user typed behind the end mark can then arrive in the same
block as the paste's last bytes, and is still keys: in order and none lost.
"""
import os
import signal

import pytest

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

# Far fewer reads than one for every byte pasted: the program makes other
# reads of its own while a paste goes in, so the bound leaves them room.
PASTED_BYTES_PER_READ = 8
READ_LINES = 1500

NOTE = "Paste not finished: Esc ends it"
PROGRESS = "Pasting:"


def _reads_of(pid):
    """How many times the process has asked the system to read."""
    with open("/proc/%d/io" % pid) as facts:
        for line in facts:
            if line.startswith("syscr:"):
                return int(line.split()[1])
    raise AssertionError("no read count for the editor")


def _rows(count):
    return "".join("row %04d\n" % i for i in range(count))


def _screen(s):
    return "\n".join(s.display())


@pytest.mark.skipif(not os.path.exists("/proc/self/io"),
                    reason="the system gives no read count of a process")
def test_a_big_paste_is_not_read_a_byte_at_a_time(tmp_path):
    text = _rows(READ_LINES)
    with WpeSession(str(tmp_path), "", filename="t.txt") as s:
        before = _reads_of(s.proc.pid)
        s.key(PASTE_BEG + text + PASTE_END, delay=0.5)
        assert wait_screen(s, " %d:1 " % (READ_LINES + 1), 90), _screen(s)
        reads = _reads_of(s.proc.pid) - before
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
