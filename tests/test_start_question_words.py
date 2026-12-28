"""The pages of the question about a folder's command are cut between words.

On a narrow screen the sentences and the command took as many cells as a row has and went on in the next row,
in the middle of a word.  A row is cut after a blank now, where it has one; a word longer than a row is cut as
before, and every byte of the command is shown in the order it runs.

Run: WPE_BIN=$PWD/wpe tests/.venv/bin/python -m pytest -q tests/test_start_question_words.py
"""
import pytest

from test_start_question_low import BOX_ROW, _ask, _read_all, _session
from test_startcmd import Folder

LONG_WORD = "--" + "x" * 40                     # longer than a row at every width here
COMMAND = "alpha  bravo charlie delta " + LONG_WORD + " echo foxtrot golf hotel india juliett kilo"
ARGUMENTS = "[Programming]\nArguments : %s\n" % COMMAND
MARK = "\\"


def _rows(pages):
    """The rows of words of every page, in order: what stands between the frames, the padding off."""
    rows = []
    for page in pages:
        for line in page.split("\n"):
            inner = BOX_ROW.match(line)
            if inner and not any(word in line for word in ("Cancel", "Next", "Back")):
                rows.append(inner.group(1).rstrip())
    return rows


def _command_as_read(rows):
    """The command put together again from the rows it stands on, each from the column of the first."""
    # without the empty rows between, the fitted title and the folder that a low box repeats on every page
    rows = [row for row in rows if row.strip() and not row.endswith("...") and "Folder:" not in row]
    at = next(n for n, row in enumerate(rows) if "./t.e" in row)
    column = rows[at].index("./t.e")
    said = ""
    for row in rows[at:]:
        part = row[column:]
        if not part.endswith(MARK):
            return said + part
        said += part[:-len(MARK)]
    return said


@pytest.mark.parametrize("cols,rows", [(30, 8), (40, 8), (30, 24), (40, 12), (80, 24)])
def test_a_row_is_cut_after_a_blank_and_the_command_is_whole(tmp_path, cols, rows):
    folder = Folder(tmp_path, ARGUMENTS)
    with _session(folder, cols, rows) as s:
        _ask(folder, s)
        lines = _rows(_read_all(s))
        for line in lines:
            body = line.strip()
            if body.endswith(MARK) and " " in body[:-1].strip():
                assert body[:-len(MARK)].endswith(" "), "a word is split in the row %r:\n%s" % (
                    body, "\n".join(lines))
        assert _command_as_read(lines) == "./t.e " + COMMAND,"not every byte of the command:\n" + "\n".join(lines)
