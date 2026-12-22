"""The File Manager lists a folder in the order the user chose.

The list is ordered once, after it is collected, and not by moving every new
name past the others.  The order did not change: by name, by time or by size
with the largest first, backwards or not, and entries with equal times or
sizes stay in the order of their names.  The folder holds 200 files whose
times and sizes come from a few values, so most rows tie.

Options1 of the options file carries the order (the File Manager's options
shifted by 9 bits: bit 0 the time, bit 1 the size, bit 2 backwards).
"""
import os
import re

import pytest

from wpe_driver import WpeSession

SEED = "int main(void){return 0;}\n"
F3 = "\033OR"
ESC = "\033"
COLS, ROWS = 120, 70
PREFIXES = "abcde"
PER_PREFIX = 40
BASE_TIME = 1700000000
TIMES = (0, 1, 86400, 7)
SIZES = (3, 9, 3, 120, 9)
SORT_SHIFT = 9
NAME_ROW = re.compile(r"\b([a-e]\d{3}\.c)\b")
# Rows the list must show for the comparison to mean something.
MIN_VISIBLE = 15


def _make_folder(folder):
    """200 files a000.c ... e039.c; returns {name: (when, bytes)}."""
    made = {}
    index = 0
    for prefix in PREFIXES:
        for number in range(PER_PREFIX):
            name = "%s%03d.c" % (prefix, number)
            when = BASE_TIME + TIMES[(index * 7 + number) % len(TIMES)]
            size = SIZES[(index + number * 3) % len(SIZES)]
            path = os.path.join(str(folder), name)
            with open(path, "w") as out:
                out.write("x" * size)
            os.utime(path, (when, when))
            made[name] = (when, size)
            index += 1
    return made


def _expected(names, facts, mode):
    """The order the list had before it was ordered once: by name, then (time
    or size) the largest first with equal keys in name order, then backwards."""
    ordered = sorted(names)
    if mode & 1:
        ordered.sort(key=lambda n: -facts[n][0])
    elif mode & 2:
        ordered.sort(key=lambda n: -facts[n][1])
    if mode & 4:
        ordered.reverse()
    return ordered


def _listed(display):
    """The names the File Manager shows, in the order of its rows."""
    seen = []
    for row in display:
        for name in NAME_ROW.findall(row):
            if name not in seen:
                seen.append(name)
    return seen


@pytest.mark.parametrize("mode", range(8))
def test_the_list_is_in_the_chosen_order(tmp_path, mode):
    """F3 and a pattern for each group of 40 files: the rows come in the order
    of name, time or size, backwards or not, ties in name order."""
    folder = tmp_path / "work"
    folder.mkdir()
    facts = _make_folder(folder)
    (folder / ".config" / "xwpe").mkdir(parents=True)
    (folder / ".config" / "xwpe" / "xwperc").write_text(
        "[General]\nOptions1 : %d\n" % (mode << SORT_SHIFT))
    with WpeSession(str(folder), SEED, cols=COLS, rows=ROWS) as w:
        for prefix in PREFIXES:
            w.key(F3, delay=1.5)
            w.key("%s*.c\r" % prefix, delay=1.5)
            shown = _listed(w.display())
            names = [n for n in facts if n[0] == prefix]
            want = _expected(names, facts, mode)[:len(shown)]
            assert len(shown) >= MIN_VISIBLE, "\n".join(w.display())
            assert shown == want, "mode %d, %s*.c:\n got %s\nwant %s" % (
                mode, prefix, shown, want)
            w.key(ESC, delay=0.5)
