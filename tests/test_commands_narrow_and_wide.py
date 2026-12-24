"""The commands no edit walk presses give the same file in a window that wraps the lines as in one that does not.

Each is given at some places of a text, at 40 columns and at 2000, and the saved file is compared, after the command and
after one Undo.  The places are letters counted from the start of the text, so nothing here depends on the rows.
"""
import pytest

pytest.importorskip("pyte")

from build_config import requires  # noqa: E402
from wpe_driver import ALT, WpeSession, wait_screen, wait_until  # noqa: E402

CTRL_K, CTRL_O, CTRL_U, ENTER, RIGHT = "\x0b", "\x0f", "\x15", "\r", "\x1b[C"
ALT_S, ALT_N, ALT_U, ALT_H, ALT_E, ALT_D, ALT_A, ALT_O = ("\x1b" + c for c in "snuhedao")
WORDS = "the quick brown fox jumps over the lazy dog and then it goes home to sleep, for some hours or so"
TEXT = "First one\n" + WORDS + "\n" + "x" * 90 + " the end\nLast the line\n"
MARKED = "First\n" + "the \x01quick brown\x05 fox jumps over the \x0flazy dog and then it goes\x05 home to \x02sleep\x05 a while\nend\n"
READ_IN = "a line read in\nand half a line"
# The places a block begins and ends, or the cursor stands, in letters from the start.
BLOCKS = [(12, 30), (12, 75), (45, 60), (50, 51), (30, 150), (0, 218)]
PLACES = [0, 10, 14, 49, 50, 88, 106, 146, 205]


def _go(w, n):
    w.key("\x1b\x01", delay=0.05)           # the start of the text (Ctrl-Alt-A)
    for i in range(0, n, 40):
        w.key(*[RIGHT] * min(40, n - i), delay=0.02)


def _mark(w, begin, end):
    _go(w, begin)
    w.key(CTRL_K, "b", delay=0.05)
    _go(w, end)
    w.key(CTRL_K, "k", delay=0.05)


def _after(tmp_path, columns, text, keys, name="t.txt", env=None):
    """(the file after @keys, the file after one Undo)."""
    folder = tmp_path / str(columns)
    config = folder / ".config" / "xwpe"
    config.mkdir(parents=True)
    (config / "xwperc").write_text("[General]\nMaxColumn : %d\n" % columns)
    (folder / "part.txt").write_text(READ_IN)
    with WpeSession(str(folder), text, filename=name, env_extra=env or {}) as w:
        keys(w)
        w.save()
        after = w.text()
        w.key(CTRL_U, delay=0.2)
        w.save()
        return after, w.text()


def _same(tmp_path, text, keys, name="t.txt"):
    narrow, undone = _after(tmp_path, 40, text, keys, name)
    wide, wide_undone = _after(tmp_path, 2000, text, keys, name)
    assert wide != text, "the command changes the text"
    assert narrow == wide
    assert (undone, wide_undone) == (text, text), "one Undo"


@pytest.mark.parametrize("mode", [ALT_D, ALT_U, ALT_H, ALT_E], ids=["down", "up", "headline", "first"])
@pytest.mark.parametrize("begin,end", BLOCKS, ids=["%d-%d" % b for b in BLOCKS])
def test_change_case_of_a_block(tmp_path, begin, end, mode):
    def keys(w):
        _mark(w, begin, end)
        w.key(CTRL_K, "d", delay=0.2)
        w.key(mode, ALT_O, delay=0.2)

    text = TEXT if mode != ALT_D else TEXT.upper()
    narrow, undone = _after(tmp_path, 40, text, keys)
    wide, wide_undone = _after(tmp_path, 2000, text, keys)
    assert narrow == wide
    assert (undone, wide_undone) == (text, text), "one Undo"
    part = {ALT_D: text[begin:end].lower(), ALT_U: text[begin:end].upper()}
    if mode in part:
        assert wide == text[:begin] + part[mode] + text[end:]


@pytest.mark.parametrize("columns", [12, 2000])
@pytest.mark.parametrize("mode,want", [
    (ALT_U, "ÑANDÚ ÉL ΟΔΟΣ ДОМ STRAßE ¿QUÉ? 日本 ǅ\n"), (ALT_D, "ñandú él οδος дом straße ¿qué? 日本 ǆ\n"),
    (ALT_H, "Ñandú Él Οδος Дом Straße ¿Qué? 日本 ǅ\n"), (ALT_E, "Ñandú Él οδος Дом Straße ¿Qué? 日本 ǅ\n")],
    ids=["up", "down", "headline", "first"])
def test_change_case_takes_letters_of_any_script(tmp_path, mode, want, columns):
    """ß and 日本 have no capital in one letter, ǅ is neither; the final sigma has the capital of the other one."""
    def keys(w):
        w.key(CTRL_K, "x", delay=0.1)
        w.key(CTRL_K, "d", delay=0.2)
        w.key(mode, ALT_O, delay=0.2)

    after, undone = _after(tmp_path, columns, "ñandú Él οδος Дом Straße ¿Qué? 日本 ǅ\n", keys)
    assert after == want
    assert undone == "ñandú Él οδος Дом Straße ¿Qué? 日本 ǅ\n"


@pytest.mark.parametrize("answers", ["yyyyy", "nynyn", "nnnyy"])
def test_replace_with_its_question_at_each_hit(tmp_path, answers):
    def keys(w):
        w.key("\x1b\x01", delay=0.1)
        w.key(ALT_S, "r", "the", ALT_N, "those words", ALT_A, delay=0.2)
        for c in answers:
            w.key(c, delay=0.2)
        w.key(ENTER, delay=0.3)             # the box that says how many

    narrow, _u = _after(tmp_path, 40, TEXT, keys)
    wide, _u = _after(tmp_path, 2000, TEXT, keys)
    assert wide.count("those words") == answers.count("y")      # five hits, "then" is one of them
    assert narrow == wide


@pytest.mark.parametrize("place", PLACES)
def test_a_file_read_in(tmp_path, place):
    def keys(w):
        _go(w, place)
        w.key(CTRL_K, "r", delay=0.8)
        w.key("part.txt", delay=0.3)
        w.key(ENTER, delay=0.8)

    _same(tmp_path, TEXT, keys)


@pytest.mark.parametrize("place", [5, 12, 30, 44, 60, 75])
def test_the_help_marks_taken_off(tmp_path, place):
    def keys(w):
        _go(w, place)
        w.key(CTRL_O, "l", delay=0.3)

    narrow, undone = _after(tmp_path, 40, MARKED, keys)
    wide, _u = _after(tmp_path, 2000, MARKED, keys)
    assert narrow == wide
    assert wide == (MARKED if place < 6 else "".join(c for c in MARKED if c not in "\x01\x02\x05\x0f"))
    assert undone == MARKED, "one Undo"


CODE = {
    "braces": 'int %s(int a) { if (a) { a = 1; } else { a  =  2; } do { a++; } while (a < 9); return a; }\nint b;\n',
    "labels": 'int %s(int c) { switch (c) { case 1: c = 2; break; default: return "a  }"[0]; } other: return 0; }\n',
    "strings": 'int %s(void) { printf("a  b  }  { ; case 1:  /* c  */ d"); g(\'}\', \' \', \'{\'); return 1; /* x  }  y */ }\n',
    "two-lines": 'int %s(int a) {\nif (a > 1 && a < 100 && a != 50) { a = a + 1; }\nwhile (a < 10) { a++; }\nreturn a;\n}\n',
}


@pytest.mark.parametrize("scope", ["all", "a-part"])
@pytest.mark.parametrize("letters", [1, 8, 17, 26])
@pytest.mark.parametrize("name", sorted(CODE))
def test_beautify(tmp_path, name, letters, scope):
    """Ctrl-K F over all of the text, and over a block that begins and ends inside it.  The name of the function has
    @letters letters, so the line wraps at another place of the code each time."""
    text = CODE[name] % ("f" * letters)

    def keys(w):
        if scope == "all":
            w.key(CTRL_K, "x", delay=0.05)
        else:
            _mark(w, 5, len(text) - 12)
        w.key(CTRL_K, "f", delay=0.5)

    narrow, undone = _after(tmp_path, 40, text, keys, name="t.c")
    wide, wide_undone = _after(tmp_path, 2000, text, keys, name="t.c")
    assert narrow == wide
    assert (undone, wide_undone) == (text, text), "one Undo"
    if scope == "all":
        assert wide != text


@requires("enable-ai")
@pytest.mark.parametrize("name", ["a-word", "a-line-more", "two-places"])
def test_a_change_of_the_assistant(tmp_path, name):
    """An Edit accepted in its review: a word far behind the wrap, a line put in, one line changed in two places."""
    reply = {"a-word": TEXT.replace("sleep", "sleep well and long"),
             "a-line-more": TEXT.replace("Last the line", "one more line, longer than forty columns are wide\nLast the line"),
             "two-places": TEXT.replace("quick", "very quick").replace("some hours", "a while")}[name]
    trace = tmp_path / "trace"
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock", "XWPE_AI_MOCK_REPLY": reply, "XWPE_AI_TRACE": str(trace)}

    def keys(w):
        w.key(ALT.AI, delay=0.1)
        w.key("e", delay=0.4)
        w.key("do it", delay=0.1)
        w.key(ENTER, delay=0.8)
        assert wait_screen(w, "Proposed change"), "no review"
        w.key("a", delay=0.5)
        assert wait_until(w, lambda: "edit applied" in trace.read_text(), 8, what="the review to say what it did")

    narrow, undone = _after(tmp_path, 40, TEXT, keys, env=env)
    trace.unlink()
    wide, wide_undone = _after(tmp_path, 2000, TEXT, keys, env=env)
    assert narrow == wide == reply
    assert (undone, wide_undone) == (TEXT, TEXT), "one Undo"


@pytest.mark.parametrize("place", PLACES)
def test_a_paste_of_the_terminal(tmp_path, place):
    def keys(w):
        _go(w, place)
        w.key("\x1b[200~pasted words and a break\rwith a second line of it \x1b[201~", delay=0.6)

    _same(tmp_path, TEXT, keys)
