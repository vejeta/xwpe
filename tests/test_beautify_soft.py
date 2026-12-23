"""Beautify works on the file's lines, never on the rows the editor wrapped.

At Max. Columns 40 a long line is shown in several rows with no line break
between them.  Beautify gave the second row an indent of its own, as if it
began a line, and the indent went into the file: a string "one two ... seven"
came back as "one two ... six<Tab> seven" and the program printed another
text.  The rule these rows hold: a row that goes on a line gets no blank of
its own, and what stands inside a string, a character constant or a raw
string changes by no byte, also when the file itself breaks a string with a
backslash at the end of a line.  The invariant any text must keep: the file
before and after, with the blanks outside strings taken out, is the same
bytes.

Run: WPE_BIN=$PWD/wpe python3 -m pytest -q tests/test_beautify_soft.py
"""
import re

import pytest

from edit_model.oracle import EditSession, alt

MAX_COLUMNS = 40
RC = "[General]\nMaxColumn : %d\nTab : 8\n" % MAX_COLUMNS
BEAUTIFY = ["\x0f", "b", alt("g"), alt("e"), alt("o")]   # Run > Beautify, whole text
SAVE = ["\033OQ"]                                          # F2

WORDS = "one two three four five six seven eight nine ten"
KANJI = "\u65e5\u672c\u8a9e" * 9

# name: the text
TEXTS = {
    "string_of_words": "f(){\ns = \"%s\";\n}\n" % WORDS,
    "string_of_kanji": "f(){\ns = \"%s\";\n}\n" % KANJI,
    "backslash_break": "f(){\ns = \"ab\\\n      cd\";\n}\n",
    "char_constant": "f(){\nc = '{';\nd = '\\'';\n}\n",
    "long_line_comment": "f(){\n// " + WORDS + " { } case 1: ; \" and more words {\nx = 1;\n}\n",
    "long_block_comment": "f(){\n/* " + WORDS + " { } case 1: \" and more\n   words */\nx = 1;\n}\n",
    "long_directive": "#define LONG \"" + WORDS + " " + WORDS + "\"\nf(){\nx = 1;\n}\n",
    "raw_string": "f(){\ns = R\"x(\n   { one\n\t two }\n   )x\";\nt = 1;\n}\n",
    "long_code": "int f(){ return " + " + ".join("alpha%d" % i for i in range(30)) + "; }\n",
    "long_close": "f(){\nx = " + " + ".join("beta%d" % i for i in range(14)) + "; }\n",
}


def squeeze(text):
    """The text with the blanks outside strings and character constants
    taken out, a comment kept as it is but for its blanks."""
    out = []
    i, n = 0, len(text)
    while i < n:
        c = text[i]
        raw = re.match(r'R"([^()\\ \t\n]{0,16})\(', text[i - 1:i + 20]) if c == '"' and i > 0 else None
        if raw:
            end = text.find(")" + raw.group(1) + '"', i)
            end = n if end < 0 else end + len(raw.group(1)) + 2
            out.append(text[i:end])
            i = end
        elif c in "\"'":
            j = i + 1
            while j < n and text[j] not in (c, "\n"):    # a line break ends it, but for a backslash
                j += 2 if text[j] == "\\" else 1
            out.append(text[i:j + 1] if j < n and text[j] == c else text[i:j])
            j = j if j < n and text[j] == c else j - 1
            i = j + 1
        elif text.startswith("//", i):
            j = text.find("\n", i)
            j = n if j < 0 else j
            out.append(re.sub(r"[ \t]", "", text[i:j]))
            i = j
        elif text.startswith("/*", i):
            j = text.find("*/", i)
            j = n if j < 0 else j + 2
            out.append(re.sub(r"[ \t]", "", text[i:j]))
            i = j
        else:
            if c not in " \t":
                out.append(c)
            i += 1
    return "".join(out)


def _beautified_at_40(workdir, text, width=MAX_COLUMNS):
    rc = "[General]\nMaxColumn : %d\nTab : 8\n" % width
    with EditSession(workdir, text, filename="t.c", xwperc=rc) as s:
        s.send(BEAUTIFY)
        s.send(SAVE)
        with open(workdir + "/t.c", encoding="utf-8") as fh:
            return fh.read()


@pytest.mark.parametrize("name", sorted(TEXTS))
def test_beautify_keeps_every_byte_but_blanks_outside_strings(tmp_path, name):
    text = TEXTS[name]
    after = _beautified_at_40(str(tmp_path), text)
    assert squeeze(after) == squeeze(text), "Beautify changed more than blanks: %r" % after


def test_the_squeeze_keeps_blanks_inside_a_string():
    assert squeeze('a = "x  y";') == 'a="x  y";'
    assert squeeze("R\"d(\n a )d\";") == "R\"d(\n a )d\";"


@pytest.mark.parametrize("name", ["string_of_words", "string_of_kanji", "backslash_break", "raw_string"])
def test_a_string_keeps_its_bytes(tmp_path, name):
    text = TEXTS[name]
    after = _beautified_at_40(str(tmp_path), text)
    strings = re.findall(r'"(?:[^"\\]|\\.)*"|R"x\(.*?\)x"', text, re.S)
    for one in strings:
        assert one in after, "the string %r is not in %r" % (one, after)


WRAPS_WHEN_INDENTED = "x = aaaaaa + bbbbbb + cccccc + ddddd;"   # 37 columns: fits, wraps once indented


@pytest.mark.parametrize("lines", [1, 3])
def test_lines_after_a_row_the_indent_wrapped_are_laid_out_too(tmp_path, lines):
    """Each such line adds a row; the lines below it are laid out all the same,
    so the file at 40 columns is the file at 2000."""
    text = "f(){\n" + (WRAPS_WHEN_INDENTED + "\n") * lines + "y = 1;\nz = 2;\n}\n"
    (tmp_path / "n").mkdir()
    (tmp_path / "w").mkdir()
    narrow = _beautified_at_40(str(tmp_path / "n"), text)
    wide = _beautified_at_40(str(tmp_path / "w"), text, width=2000)
    assert narrow == wide
