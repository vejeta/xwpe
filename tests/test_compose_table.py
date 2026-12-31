"""The composed letters (we_compose.h) and the tool that writes them.

What the user gets: a letter with an accent typed after it is drawn as the
font's own accented letter.  The table behind that is made by one tool; a
committed row that is no composition, or with the header's own Unicode version
a table that differs from what the tool makes, is red here.

Unicode never takes a composition back, so every Python can ask about the
rows whose character it knows.
"""
import importlib.util
import re
import unicodedata
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
ROW = re.compile(r"\{0x([0-9A-F]+),0x([0-9A-F]+),0x([0-9A-F]+)\},")


def _tool():
    """The generator, loaded as a module."""
    path = ROOT / "tools" / "gen-compose-table.py"
    spec = importlib.util.spec_from_file_location("gen_compose_table", path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def test_the_committed_table_is_what_the_tool_writes():
    """Every row is a composition, and the header of this Python's Unicode
    version is the tool's text byte for byte."""
    committed = (ROOT / "we_compose.h").read_text(encoding="ascii")
    rows = [tuple(int(n, 16) for n in found) for found in ROW.findall(committed)]
    header = re.search(r"Unicode (\d+\.\d+\.\d+), (\d+) rows", committed)
    assert header and len(rows) == int(header.group(2)) and rows, \
        "the header does not say its version and rows"
    tool = _tool()
    made = tool.compositions()
    known = {row for row in rows if unicodedata.category(chr(row[2])) != "Cn"}
    assert known - set(made) == set(), "rows that are no composition"
    if header.group(1) == unicodedata.unidata_version:
        assert tool.render(made) == committed
