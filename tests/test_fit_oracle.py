"""The fit oracle of tests/wpe_driver.py gives what the C owner gives.

The rows that read the screen compare a title or a row with the oracle; the
oracle is only worth that if it is the same rule as we_fit.c.  One case table,
tests/data/path-fit-cases.tsv, is read here and by tests/test_fit.c, so a
change to one copy alone turns one of the two red.
"""
import ctypes
import locale
import os
import re

import wpe_driver

CASES = os.path.join(os.path.dirname(os.path.abspath(__file__)),
                     "data", "path-fit-cases.tsv")
COLUMNS = 7
MIN_ROWS = 30
# The code points whose width the measure row compares: the Latin, CJK and
# emoji planes, where the C library and other width tables disagree most
# (regional indicators, new emoji, unassigned compatibility ideographs).
MEASURE_FIRST = 0xA0
MEASURE_END = 0x30000
SURROGATES = range(0xD800, 0xE000)
UTF8_LOCALES = ("C.UTF-8", "en_US.UTF-8")
WIDE_PROBE = 0x65E5
ESCAPE = re.compile(rb"\\(x[0-9a-fA-F]{2}|t|n|\\)")


def _unescape_one(match):
    code = match.group(1)
    if code == b"t":
        return b"\t"
    if code == b"n":
        return b"\n"
    if code == b"\\":
        return b"\\"
    return bytes([int(code[1:], 16)])


def unescape(raw):
    """The bytes of a table column: \\\\, \\t, \\n and \\xNN decoded."""
    return ESCAPE.sub(_unescape_one, raw)


def read_cases():
    """Every row of the table: (line number, columns as raw bytes)."""
    rows = []
    with open(CASES, "rb") as table:
        for number, line in enumerate(table, 1):
            line = line.rstrip(b"\r\n")
            if not line or line.startswith(b"#"):
                continue
            columns = line.split(b"\t")
            assert len(columns) == COLUMNS, "line %d has %d columns" % (
                number, len(columns))
            rows.append((number, columns))
    return rows


def _line_parts(raw_input):
    parts = []
    for piece in raw_input.split(b"|"):
        parts.append((piece[:1].decode(), unescape(piece[2:]), 0))
    return parts


def run_case(columns):
    """The oracle's answer for one row of the table."""
    function, cells, keep, home, raw_input = columns[:5]
    cells, keep = int(cells), int(keep)
    wpe_driver.fit_set_home(None if home == b"-" else unescape(home))
    try:
        if function == b"line":
            return wpe_driver.fit_line(cells, _line_parts(raw_input))
        if function == b"around":
            sentence, _bar, path = raw_input.partition(b"|")
            return wpe_driver.fit_around(cells, unescape(sentence), unescape(path))
        text = unescape(raw_input)
        if function == b"path":
            return wpe_driver.fit_path(text, cells, keep)
        if function == b"start":
            return wpe_driver.fit_start(text, cells)
        assert function == b"end", "unknown function %r" % function
        return wpe_driver.fit_end(text, cells)
    finally:
        wpe_driver.fit_set_home(None)


def _editor_width():
    """wcwidth of the C library under a UTF-8 character type: the measure the
    editor's glyph reader asks, at least one cell for any shown character."""
    width = ctypes.CDLL(None).wcwidth
    width.argtypes = [ctypes.c_int32]
    width.restype = ctypes.c_int
    for name in (None,) + UTF8_LOCALES:
        if width(WIDE_PROBE) == 2:
            break
        try:
            locale.setlocale(locale.LC_CTYPE, name)
        except locale.Error:
            continue
    assert width(WIDE_PROBE) == 2, "no UTF-8 character type"
    return lambda cp: max(1, width(cp))


def test_oracle_measures_a_character_as_the_editor_does():
    """A character the editor draws in one cell is one cell for the oracle
    too, whatever width table Python carries: the screen rows compare titles
    with the oracle, so the two must count every character alike."""
    width = _editor_width()
    wrong = []
    for cp in range(MEASURE_FIRST, MEASURE_END):
        if cp in SURROGATES:
            continue
        text = chr(cp).encode("utf-8")
        if wpe_driver.fit_start(text, 8).text != chr(cp):
            continue
        if wpe_driver.fit_start(text, 8).cells != width(cp):
            wrong.append(hex(cp))
    assert not wrong, "%d code points measured unlike the editor: %s" % (
        len(wrong), ", ".join(wrong[:20]))


def test_oracle_matches_the_case_table():
    rows = read_cases()
    assert len(rows) >= MIN_ROWS
    for number, columns in rows:
        got = run_case(columns)
        want = unescape(columns[5])
        assert got.text.encode("utf-8") == want, "table line %d: got %r want %r" % (
            number, got.text, want)
        assert got.cut == int(columns[6]), "table line %d: cut %d" % (
            number, got.cut)
