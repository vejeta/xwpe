"""The composed letters (we_compose.h) and the tool that writes them.

What the user gets: a letter with an accent typed after it is drawn as the
font's own accented letter.  The table behind that is made by one tool; a
committed table that differs from what the tool makes is red here.

The row needs a Python with the Unicode version the header names, and skips
with both versions on one that has another.
"""
import re
import subprocess
import sys
import unicodedata
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parent.parent


def test_the_committed_table_is_what_the_tool_writes(tmp_path):
    """Regenerated, the header is byte for byte the committed one."""
    committed = (ROOT / "we_compose.h").read_text(encoding="ascii")
    made_from = re.search(r"Unicode (\d+\.\d+\.\d+), \d+ rows", committed)
    assert made_from, "the header does not say its Unicode version"
    if made_from.group(1) != unicodedata.unidata_version:
        pytest.skip("the table is of Unicode %s, this Python has %s"
                    % (made_from.group(1), unicodedata.unidata_version))
    made = tmp_path / "we_compose.h"
    subprocess.run([sys.executable, str(ROOT / "tools" / "gen-compose-table.py"),
                    "-o", str(made)], check=True, timeout=60)
    assert made.read_text(encoding="ascii") == committed
