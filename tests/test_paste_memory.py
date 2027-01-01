"""A big paste costs memory in proportion to its text, not to its letters.

Each pasted letter used to keep a record of its own for Ctrl-U, with a copy
of the row it changed: a paste of 1 MB held about 430 MB, and 770 MB after
its Ctrl-U.  The paste now grows one record, so the editor holds the text and
a small multiple of it after the paste, after Ctrl-U and after Ctrl-R.

XWPE_PASTE_MEMORY_MB sets the size (default 1); the 10 MB run is made by hand
with XWPE_ROW_BUDGET_S raised, as the editor takes close to an hour for it.
"""
import os

import pytest

import procinfo
from wpe_driver import WPE_BIN, WpeSession

ESC = "\033"
PASTE_BEG = ESC + "[200~"
PASTE_END = ESC + "[201~"
CTRL_U = "\x15"
CTRL_R = "\x12"

LINE = "abcdefghij klmnopqrstuvwxyz 0123456789 xyz\n"
MEGABYTE = 1024 * 1024
# What the editor may hold over its size before the paste, in times the
# paste's size, or ten percent over what opening the same text costs,
# whichever is more: short rows cost more than their letters.  It is between
# three and four times on Linux and four and a half on FreeBSD, whose
# allocator keeps more around; a record for each letter was 400 times.
LIMIT_TIMES = 5


def held_kb(session):
    """The memory the editor holds in kB, without the pages it gave back."""
    kb = procinfo.held_kb(session.proc.pid)
    assert kb is not None, "the editor is gone"
    return kb


@pytest.mark.skipif(
    "asan" in os.path.basename(WPE_BIN),
    reason="the row weighs the editor, and the sanitizer keeps freed memory and its own notes: the plain layers run it")
@pytest.mark.wpe_row_budget(1500)
def test_a_paste_holds_a_few_times_its_size_through_undo_and_redo(tmp_path):
    megabytes = float(os.environ.get("XWPE_PASTE_MEMORY_MB", "1"))
    text = LINE * (int(megabytes * MEGABYTE) // len(LINE))
    weighed = {"env_extra": procinfo.GIVES_BACK_AT_ONCE}
    with WpeSession(str(tmp_path), "", filename="empty.txt", **weighed) as s:
        empty = held_kb(s)
    with WpeSession(str(tmp_path), text, filename="opened.txt", **weighed) as s:
        opening = held_kb(s) - empty
    with WpeSession(str(tmp_path), "", filename="t.txt", **weighed) as s:
        before = held_kb(s)
        s.paste_all(PASTE_BEG + text + PASTE_END)
        s.save()
        assert s.text().startswith(text), "the file lacks pasted bytes"
        after_paste = held_kb(s)
        s.key(CTRL_U, delay=1.0)
        s.save()
        assert s.text().strip() == "", "Ctrl-U left text behind"
        after_undo = held_kb(s)
        s.key(CTRL_R, delay=1.0)
        s.save()
        assert s.text().startswith(text), "Ctrl-R did not give the whole paste back"
        after_redo = held_kb(s)
        resident = procinfo.resident_kb(s.proc.pid)
    limit = max(LIMIT_TIMES * len(text) // 1024, opening * 11 // 10)
    print("paste %d kB, opening the same text costs %d kB: over its start after the paste %d, "
          "Ctrl-U %d, Ctrl-R %d kB (limit %d); at the end it holds %d kB, %d kB resident" % (
              len(text) // 1024, opening, after_paste - before, after_undo - before,
              after_redo - before, limit, after_redo, resident))
    for name, now in (("the paste", after_paste), ("Ctrl-U", after_undo), ("Ctrl-R", after_redo)):
        assert now - before <= limit, "after %s the editor holds %d kB over its start, limit %d kB" % (
            name, now - before, limit)
