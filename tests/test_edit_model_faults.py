"""The fault sweep: an action that runs out of memory is made whole or not at
all, at every allocation it takes.

For each of the text owner's fault points (XWPE_TEST_FAULT=<point>:<n>, the
allocations refused from the n-th of the first such action on) the keys that
reach it are run on the editor with n = 1, 2, ... until the action goes
through.  A refused run leaves the text, the cursor, the block and both undo
lists as they were and says so on the status row; a run that went through
gives the text and the block the model predicts.  The point counts: n stops
at the first run that is not refused, and the sweep fails when that is not
reached within the bound.

Each point is one row, in the keys of the Borland style, with the Modern
style for the comment commands and the Selection block mode for a
replacement.
"""
import pytest

pytest.importorskip("pyte")

from edit_model import keymap, model  # noqa: E402
from edit_model.oracle import EditSession  # noqa: E402

TEXT = ("int main(void)\n{\n    int a = 1;\n    foo(a);\n    bar(a);\n    baz(a);\n"
        "    return 0;\n}\n")
SELECTION_RC = "[General]\nOptions2 : 1048\n"
# The most allocations an action here takes; a sweep that is still refused at
# this n has found an action that never goes through.
SWEEP_BOUND = 60

SELECTION_BLOCK = [("down", None), ("shift_down", None), ("shift_down", None)]
MARK_THREE_ROWS = [("down", None), ("block_begin", None), ("down", None), ("down", None),
                   ("block_end", None)]
# A point swept for a second action under a name of its own: the name after the colon only tells them apart.
# point: (key style, xwperc, the keys before, the action under the fault)
POINTS = {
    # Shift-Tab marks its line for the shift: refused, it gives back the block the user had inside the line
    "shift:unindent": (keymap.STYLE_MODERN, None, [("down", None), ("down", None), ("home", None), ("right", None),
                                                   ("shift_right", None)], ("unindent", None)),
    "block-move": (keymap.STYLE_OLD, None, MARK_THREE_ROWS + [("down", None), ("down", None),
                                                               ("right", None)],
                   ("block_move", None)),
    "block-copy": (keymap.STYLE_OLD, None, MARK_THREE_ROWS + [("down", None), ("down", None),
                                                               ("right", None)],
                   ("block_copy", None)),
    "shift": (keymap.STYLE_OLD, None, MARK_THREE_ROWS, ("block_indent", None)),
    "help-marks": (keymap.STYLE_OLD, None,
                   [("down", None), ("down", None), ("block_begin", None), ("right", None),
                    ("right", None),
                    ("right", None), ("block_end", None)], ("help_highlight", None)),
    "enter": (keymap.STYLE_OLD, None, [("down", None), ("down", None), ("end", None)],
              ("enter", None)),
    "indent": (keymap.STYLE_OLD, None, [("down", None), ("down", None), ("home", None)],
               ("tab", None)),
    "replace": (keymap.STYLE_OLD, SELECTION_RC, SELECTION_BLOCK, ("type", b"Q")),
    "undo": (keymap.STYLE_OLD, None, [("down", None), ("type", b"x"), ("type", b"y")],
             ("undo", None)),
    "redo": (keymap.STYLE_OLD, None, [("down", None), ("type", b"x"), ("undo", None)],
             ("redo", None)),
    "comment": (keymap.STYLE_MODERN, None, [("down", None), ("down", None), ("down", None)],
                ("comment_toggle", None)),
    "change-all": (keymap.STYLE_OLD, None, [],
                   ("replace_all", (b"a", b"Q"))),
    # from the menu: the refusal is still on the status row when the menu has closed
    "line-breaks": (keymap.STYLE_OLD, None, [("down", None), ("type", b"x")], ("eol_toggle", None)),
}


def _send(s, style, name, arg):
    return s.send(keymap.keys_for(style, name, arg)).win


def _same_state(a, b):
    return (list(a.lines), a.cursor, a.mb, a.me, a.ud, a.rd, a.eol) == \
        (list(b.lines), b.cursor, b.mb, b.me, b.ud, b.rd, b.eol)


WRAPPED = "w" * 45 + "\nnext line here\nend\n"
# a breakpoint on "next line here", the cursor at the start of the wrapped line's last row
BREAKPOINT_SETUP = [("down", None), ("down", None), ("toggle_breakpoint", None), ("up", None),
                    ("home", None)]
BLOCK_ON_TAIL = [("block_begin", None), ("down", None), ("right", None), ("right", None),
                 ("right", None), ("right", None), ("block_end", None)]
BREAKPOINT_SWEEPS = [
    # (the point refused, the command, the keys after it that the fault is on)
    ("block-move", "block_delete", []),
    ("undo", "block_delete", [("undo", None)]),
    ("redo", "block_delete", [("undo", None), ("redo", None)]),
    ("block-move", "block_move", []),
]


@pytest.mark.parametrize("point,command,after", BREAKPOINT_SWEEPS,
                         ids=["delete", "undo of a delete", "redo of a delete", "move"])
def test_a_refused_command_keeps_the_breakpoint_of_a_line_that_goes_on_a_row(
        tmp_path, point, command, after):
    """A block delete or move that would take the breakpoint of the line whose
    rest goes on a wrapped row, refused at every allocation (in the command, in
    its Undo, in its Redo), leaves the margin as it was before the refused key:
    the breakpoint is never lost to a refusal."""
    rc = "[General]\nMaxColumn : 40\nTab : 8\n"
    refused = 0
    for n in range(1, SWEEP_BOUND + 1):
        env = {"XWPE_TEST_FAULT": "%s:%d" % (point, n)}
        folder = tmp_path / ("n%d" % n)
        folder.mkdir()
        with EditSession(str(folder), WRAPPED, filename="t.c", xwperc=rc, env_extra=env) as s:
            to_the_end = [("file_end", None)] if command == "block_move" else []
            for name, arg in BREAKPOINT_SETUP + BLOCK_ON_TAIL + to_the_end:
                _send(s, keymap.STYLE_OLD, name, arg)
            keys = [(command, None)] + after
            for k, (name, arg) in enumerate(keys):
                before = s.last.win
                got = _send(s, keymap.STYLE_OLD, name, arg)
                if model.STATUS_NOMEM in "\n".join(s.display()[-2:]):
                    refused += 1
                    assert sorted(got.brp) == sorted(before.brp), \
                        "%s refused at allocation %d changed the margin %s -> %s" % (
                            point, n, before.brp, got.brp)
                    assert list(got.lines) == list(before.lines)
                    break
            else:
                break
    else:
        pytest.fail("%s was still refused at n=%d" % (point, SWEEP_BOUND))
    assert refused >= 1, "%s never took an allocation the hook could refuse" % point


@pytest.mark.parametrize("command", ["block_delete", "block_move"])
def test_a_breakpoint_set_after_a_command_leaves_room_for_the_one_its_undo_gives_back(tmp_path, command):
    """The breakpoint a block delete or move took off the line whose rest goes
    on a wrapped row is given back by Ctrl-U even when another was set in
    between and memory is refused at any allocation of the Undo: the Undo is
    refused whole, or it is made with every breakpoint back."""
    rc = "[General]\nMaxColumn : 40\nTab : 8\n"
    finished = 0
    for n in range(1, SWEEP_BOUND + 1):
        folder = tmp_path / ("n%d" % n)
        folder.mkdir()
        env = {"XWPE_TEST_FAULT": "undo:%d" % n}
        with EditSession(str(folder), WRAPPED, filename="t.c", xwperc=rc, env_extra=env) as s:
            to_the_end = [("file_end", None)] if command == "block_move" else []
            for name, arg in BREAKPOINT_SETUP + BLOCK_ON_TAIL + to_the_end:
                _send(s, keymap.STYLE_OLD, name, arg)
            before = sorted(s.last.win.brp)
            _send(s, keymap.STYLE_OLD, command, None)
            for name, arg in [("file_start", None), ("toggle_breakpoint", None)]:
                _send(s, keymap.STYLE_OLD, name, arg)
            with_new = sorted(s.last.win.brp)
            got = _send(s, keymap.STYLE_OLD, "undo", None)
            if model.STATUS_NOMEM in "\n".join(s.display()[-2:]):
                assert sorted(got.brp) == with_new, "an Undo refused at allocation %d changed the margin" % n
                continue
            want = sorted(set(before) | {0})
            assert sorted(got.brp) == want, \
                "Undo at allocation %d gave the breakpoints %s, wanted %s" % (n, sorted(got.brp), want)
            finished += 1
            break
    assert finished == 1


# @scenario SC-edit-model-26
@pytest.mark.parametrize("command", ["edit_copy", "edit_cut"])
def test_a_copy_with_no_memory_leaves_the_clipboard_and_a_cut_the_block(tmp_path, command):
    """A line is on the clipboard and another block is copied or cut with memory refused at each allocation of the
    copy.  The clipboard keeps the line, the status row says the copy was not made, and Cut does not delete the
    block: its text would be nowhere but in Undo.  The same key with memory then does its work."""
    style = keymap.STYLE_OLD
    refused = 0
    for n in range(1, SWEEP_BOUND + 1):
        folder = tmp_path / ("n%d" % n)
        folder.mkdir()
        with EditSession(str(folder), TEXT, filename="t.c", env_extra={"XWPE_TEST_FAULT": "clipboard:%d@2" % n}) as s:
            for name in ("block_line", "edit_copy", "down", "down", "block_begin", "down", "down", "block_end"):
                start = _send(s, style, name, None)
            assert s.last.windows[0].lines[0] == ("H", b"int main(void)"), s.last.windows[0].lines
            clip = s.last.windows[0].lines
            got = _send(s, style, command, None)
            if model.STATUS_NOMEM not in "\n".join(s.display()[-2:]):
                break
            refused += 1
            assert _same_state(got, start), "%s refused at allocation %d changed the window" % (command, n)
            assert s.last.windows[0].lines == clip, "refused at allocation %d: the clipboard is another" % n
            got = _send(s, style, command, None)
            assert s.last.windows[0].lines == [("H", b"    int a = 1;"), ("H", b"    foo(a);"), ("H", b"")]
            assert (len(got.lines) < len(start.lines)) == (command == "edit_cut")
    else:
        pytest.fail("still refused at n=%d" % SWEEP_BOUND)
    assert refused >= 1


@pytest.mark.parametrize("point", sorted(POINTS))
def test_an_action_is_made_whole_or_not_at_all_at_every_allocation(tmp_path, point):
    style, rc, before_keys, (name, arg) = POINTS[point]
    rc = rc if rc is not None else keymap.xwperc_for(style)
    refused = 0
    for n in range(1, SWEEP_BOUND + 1):
        env = {"XWPE_TEST_FAULT": "%s:%d" % (point.split(":")[0], n)}
        folder = tmp_path / ("n%d" % n)
        folder.mkdir()
        with EditSession(str(folder), TEXT,filename="t.c", xwperc=rc,
                         env_extra=env) as s:
            st = model.state_from_window(s.last.win, model.Options.from_xwperc(rc),
                                         clip=s.last.windows.get(0))
            for k_name, k_arg in before_keys:
                _send(s, style, k_name, k_arg)
                st.view = s.last.win.view
                st = model.apply(st, model.Action(keymap.model_action(k_name), k_arg))
            start = s.last.win
            st.view = start.view
            want = model.apply(st, model.Action(keymap.model_action(name), arg))
            got = _send(s, style, name, arg)
            says_nomem = model.STATUS_NOMEM in "\n".join(s.display()[-2:])
            if says_nomem:
                refused += 1
                assert _same_state(got, start), \
                    "%s refused at allocation %d changed the window" % (point, n)
                continue
            assert list(got.lines) == want.lines(), \
                "%s at n=%d: the text is neither as it was nor as the action makes it" % (point, n)
            break
    else:
        pytest.fail("%s was still refused at n=%d" % (point, SWEEP_BOUND))
    assert refused >= 1, "%s never took an allocation the hook could refuse" % point
