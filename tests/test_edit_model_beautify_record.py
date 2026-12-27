"""Beautify of a text with a long run of wide letters that wraps: the record of
its changes is kept, Undo is not emptied, and Ctrl-U gives the text back."""
import pytest

pytest.importorskip("pyte")

import procinfo  # noqa: E402
from build_config import skip_on_a_sanitizer_build  # noqa: E402
from edit_model import keymap  # noqa: E402
from edit_model.oracle import DOWN, RIGHT, EditSession, alt  # noqa: E402

WIDE = "\u65e5\u672c\u8a9e"
RC = "[General]\nMaxColumn : 40\nTab : 8\n"
BODY = "for(;;){\ns = \"" + WIDE * 4 + WIDE[:2] + "\";\nint a;\n"
BEAUTIFY = ["\x0f", "b", alt("g"), alt("e"), alt("o")]


def _window(s):
    return [w for w in s.last.windows.values() if w.name == "t.c"][0]


# @scenario SC-edit-model-26
@pytest.mark.parametrize("typed", [[], [DOWN, DOWN] + [RIGHT] * 3 + ["q"]],
                         ids=["as opened", "a letter typed inside"])
def test_beautify_of_wrapped_wide_letters_keeps_its_record(tmp_path, typed):
    """Max. Columns 40, a string of wide letters that wraps, a letter typed
    inside it or not: Beautify says nothing about memory, adds a step to Undo
    and Ctrl-U gives the text back."""
    with EditSession(str(tmp_path), BODY, filename="t.c", xwperc=RC) as s:
        if typed:
            s.send(typed)
        before = _window(s)
        text, steps = list(before.lines), before.ud
        s.send(BEAUTIFY)
        after = _window(s)
        says = "\n".join(s.display()[-2:])
        assert "Undo emptied" not in says and "memory" not in says, says
        assert list(after.lines) != text, "Beautify laid nothing out"
        assert after.ud > steps, "Beautify left no step to undo"
        s.send(keymap.keys_for(keymap.STYLE_OLD, "undo"))
        assert list(_window(s).lines) == text


CODE = ("int x;\nint f(int a) { if (a) { a = 1; } else { a  =  2; } do { a++; } while (a < 9); return a; }\n"
        "int b;\nint c;\n")


# @scenario SC-edit-model-26
@pytest.mark.parametrize("columns", [40, 2000])
@pytest.mark.parametrize("letter", [18, 20, 46, 80])
def test_what_stands_on_the_text_stays_on_its_character(tmp_path, letter, columns):
    """A marker on a character of the long line, a breakpoint below it, all of the text marked: they stand where they
    stood after Beautify, as before it after Ctrl-U, and as Beautify left them after Ctrl-R, the cursor too."""
    style = keymap.STYLE_OLD

    def press(s, name, arg=None):
        return s.send(keymap.keys_for(style, name, arg)).win

    def character(w):
        x, y = w.pt[3]
        return w.lines[y][1][x:x + 1], b"".join(b"".join(d for _e, d in w.lines[:y]).split()) + w.lines[y][1][:x].replace(b" ", b"")

    with EditSession(str(tmp_path), CODE, filename="t.c", xwperc="[General]\nMaxColumn : %d\n" % columns) as s:
        press(s, "file_start")
        press(s, "down")
        s.send(["\033[H"] + [RIGHT] * letter)
        press(s, "marker_set", 3)
        press(s, "file_end")
        s.send(keymap.BREAKPOINT_KEYS[style])
        before = press(s, "block_all")
        assert character(before)[0].strip(), "the marker is on a character"
        done = s.send(["\x0b", "f"]).win
        assert done.lines != before.lines and done.ud == 1
        assert [a.replace(b" ", b"") for a in character(done)] == [a.replace(b" ", b"") for a in character(before)]
        assert [done.lines[y][1] for y in done.brp] == [b"int c;"]
        w = press(s, "undo")
        assert (w.lines, w.cursor, w.pt, w.brp, w.mb, w.me) == (
            before.lines, before.cursor, before.pt, before.brp, before.mb, before.me)
        w = press(s, "redo")
        assert (w.lines, w.cursor, w.pt, w.brp) == (done.lines, done.cursor, done.pt, done.brp)


# @scenario SC-edit-model-26
@pytest.mark.parametrize("columns", [40, 2000], ids=["a-line-wraps", "no-wrap"])
def test_beautify_with_no_memory_changes_nothing(tmp_path, columns):
    """Memory is refused at every allocation of Beautify in turn until it goes through: refused, the text, the block, the
    cursor, the markers, the breakpoint and the Undo list are as before and the status row says so; else it is whole."""
    style = keymap.STYLE_OLD
    refused = 0
    whole = None                    # what Beautify makes when nothing is refused
    for n in range(0, 400):
        folder = tmp_path / ("n%d" % n)
        folder.mkdir()
        with EditSession(str(folder), CODE, filename="t.c", xwperc="[General]\nMaxColumn : %d\n" % columns,
                         env_extra={"XWPE_TEST_FAULT": "beautify:%d" % n} if n else {}) as s:
            s.send(keymap.keys_for(style, "down", None) + [RIGHT] * 20)
            s.send(keymap.keys_for(style, "marker_set", 3))
            s.send(keymap.BREAKPOINT_KEYS[style])
            before = s.send(keymap.keys_for(style, "block_all", None)).win
            w = s.send(["\x0b", "f"]).win
            says = "memory" in "\n".join(s.display()[-2:])
            made = (w.lines, w.cursor, w.mb, w.me, w.pt, w.brp, w.ud)
            if n == 0:
                assert w.lines != before.lines and not says
                whole = made
                continue
            if w.lines != before.lines:
                assert made == whole and not says, "made at %d, and not as with memory" % n
                break
            refused += 1
            assert says, "refused at %d and nothing said" % n
            assert (w.ud, w.cursor, w.mb, w.me, w.pt, w.brp) == (
                before.ud, before.cursor, before.mb, before.me, before.pt, before.brp), "refused at %d" % n
    else:
        pytest.fail("Beautify was never made")
    assert refused, "no refusal reached Beautify"


# @scenario SC-edit-model-26
def test_a_very_long_line_in_a_long_text_asks_for_little_memory(tmp_path):
    """The text is laid out on a copy with room for its longest line in every row: a line of 300,000 letters below 3,000
    others would need 900 MB that way.  The copy is held to 64 MB."""
    text = "int f(int a) { if (a) { a = 1; } return a; }\n" * 3000 + 'char s[] = "' + "w" * 300000 + '";\n'
    with EditSession(str(tmp_path), text, filename="t.c", xwperc="[General]\nMaxColumn : 118\n") as s:
        before = s.send(keymap.keys_for(keymap.STYLE_OLD, "block_all", None)).win
        done = s.send(["\x0b", "f"], timeout=60).win
        peak = procinfo.peak_resident_kb(s.proc.pid)
        assert done.lines[0][1] == b"int f(int a) {  if (a) {  a = 1;  } return a;  }" and done.ud == 1
        assert s.send(keymap.keys_for(keymap.STYLE_OLD, "undo", None), timeout=60).win.lines == before.lines
    skip_on_a_sanitizer_build("it holds freed memory back, so its peak is not the editor's")
    assert peak is None or peak < 300 * 1024, "%d MB" % (peak // 1024)      # None: only Linux says it
