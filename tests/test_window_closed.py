"""A window closed to the user's changes says why, from one owner.

we_closed.c answers "may this window be changed" and spells the one line said
for each reason.  This file holds the rows of its first pass: the owner's
assistant line is counted by the state dump like every other refusal, and the
windows that are closed by their nature carry the read-only flag whoever runs
the editor.

Every row drives the editor through ``EditSession`` (tests/edit_model/oracle.py),
so each key answers with a dump: ``says`` counts the status lines said since
the dump before, ``ro`` is the window's lock as the padlock shows it.
"""
import os
import sys
import time

import pytest

HERE = os.path.dirname(os.path.abspath(__file__))
if HERE not in sys.path:
    sys.path.insert(0, HERE)

import gui_owner  # noqa: E402
from build_config import requires  # noqa: E402
from edit_model.oracle import (BACKSPACE, CTRL_DEL, DELETE, DOWN, ENTER, ESC, HOME,
                               INSERT, SHIFT_INS, SHIFT_RIGHT, TAB, EditSession,
                               alt, ctrl)  # noqa: E402
from host_tools import needs  # noqa: E402

READ_ONLY_LINE = "Read-only window: the text is unchanged"
ASSISTANT_LINE = "The assistant is working on this window (Esc cancels)"

# The reply must not arrive while the rows run.
MOCK_DELAY_MS = 30000


def _status_row(s):
    return s.display()[-1]


def _window_named(d, name):
    for w in d.windows.values():
        if w.name.endswith(name):
            return w
    raise AssertionError("no window %r in the dump:\n%s" % (name, d.raw))


def _assistant_env():
    return {
        "XWPE_AI_ENABLE": "1",
        "XWPE_AI_BACKEND": "mock",
        "XWPE_AI_MOCK_REPLY": "int a = 1;\n",
        "XWPE_AI_MOCK_DELAY_MS": str(MOCK_DELAY_MS),
    }


# @scenario SC-window-closed-11
@requires("enable-ai")
def test_a_typed_letter_in_a_window_waiting_for_the_assistant_says_so_once(tmp_path):
    """While an Edit waits for its reply the window's text must stay as sent:
    a typed letter changes nothing and the status row says why, counted as one
    line said (the old refusal painted the bar without being counted)."""
    seed = "int a = 1;\nint b = 2;\n"
    with EditSession(str(tmp_path), seed, filename="t.c",
                     env_extra=_assistant_env()) as s:
        s.send([alt("a"), "e"])
        s.send(list("do it"))
        s.send([ENTER])
        before = _window_named(s.last, "t.c").text_rows()
        d = s.send(["Q"])
        assert d.says == 1, "a typed letter said %d lines:\n%s" % (d.says, d.raw)
        assert ASSISTANT_LINE in _status_row(s), s.display()
        assert _window_named(d, "t.c").text_rows() == before, d.raw
        assert d.ctx == "edit", d.raw


# @scenario SC-window-closed-11
@requires("enable-ai")
def test_each_refused_letter_in_a_waiting_window_says_its_line(tmp_path):
    """One line per key, not one per wait: the second refused letter says
    its line again, so the latch that keeps a command to one line is
    cleared when the next key is read."""
    seed = "int a = 1;\nint b = 2;\n"
    with EditSession(str(tmp_path), seed, filename="t.c",
                     env_extra=_assistant_env()) as s:
        s.send([alt("a"), "e"])
        s.send(list("do it"))
        s.send([ENTER])
        assert s.send(["Q"]).says == 1, s.last.raw
        d = s.send(["R"])
        assert d.says == 1, "the second letter said %d lines:\n%s" % (d.says, d.raw)
        assert ASSISTANT_LINE in _status_row(s), s.display()


# @scenario SC-window-closed-11
@requires("enable-ai")
def test_the_assistant_line_goes_when_the_reply_lands(tmp_path):
    """The line said for a refused letter names a wait that is over once the
    reply is in: when the review of the change is up, the status row no
    longer says the assistant is working (its Esc would now cancel the
    review, not the task)."""
    seed = "int a = 1;\nint b = 2;\n"
    env = _assistant_env()
    env["XWPE_AI_MOCK_REPLY"] = "int a = 1;\nint b = 3;\n"
    env["XWPE_AI_MOCK_DELAY_MS"] = "3000"
    with EditSession(str(tmp_path), seed, filename="t.c", env_extra=env) as s:
        s.send([alt("a"), "e"])
        s.send(list("do it"))
        s.send([ENTER])
        s.send(["Q"])
        # The refused letter was typing: the review waits for his key, and says so.
        gui_owner.wait_for(
            lambda: any("Alt-A O" in r for r in s.display()),
            "the line of a question that waits", 20, poll=0.2,
            state_fn=lambda: "\n".join(s.display()))
        s.send([alt("a"), "o"])
        # The reply paints with no key sent; the owner's wait reads it.
        gui_owner.wait_for(
            lambda: any("Proposed change" in r for r in s.display()),
            "the proposed change on the screen", 20, poll=0.2,
            state_fn=lambda: "\n".join(s.display()))
        assert ASSISTANT_LINE not in _status_row(s), s.display()


PASTE_BEG = ESC + "[200~"


# @scenario SC-window-closed-11
@requires("enable-ai")
def test_a_paste_after_a_refused_letter_in_a_waiting_window_says_so(tmp_path):
    """A refused letter, then a paste into the same waiting window: the paste
    is refused too and its line is on the status row while it streams.
    The paste's first character is a key of its own, so the line said for the
    letter before must not keep the paste silent.  The paste is left open: the
    reader of its end marker waits for the next key, so no dump answers it."""
    seed = "int a = 1;\nint b = 2;\n"
    with EditSession(str(tmp_path), seed, filename="t.c",
                     env_extra=_assistant_env()) as s:
        s.send([alt("a"), "e"])
        s.send(list("do it"))
        s.send([ENTER])
        before = _window_named(s.last, "t.c").text_rows()
        d = s.send(["Q"])
        assert d.says == 1, d.raw
        d = s.send([PASTE_BEG + "x", "y", "z"])
        assert ASSISTANT_LINE in _status_row(s), s.display()
        assert _window_named(d, "t.c").text_rows() == before, d.raw


# @scenario SC-window-closed-11
@requires("enable-ai")
def test_a_paste_after_a_refused_letter_says_its_own_line_once(tmp_path):
    """The paste's own line, counted: its first character says once and the
    rest of the paste says nothing.  The row above sees the letter's line
    kept on the row and cannot tell it from the paste's."""
    seed = "int a = 1;\nint b = 2;\n"
    with EditSession(str(tmp_path), seed, filename="t.c",
                     env_extra=_assistant_env()) as s:
        s.send([alt("a"), "e"])
        s.send(list("do it"))
        s.send([ENTER])
        assert s.send(["Q"]).says == 1, s.last.raw
        d = s.send([PASTE_BEG + "x"])
        assert d.says == 1, "the paste's first character said %d lines:\n%s" % (
            d.says, d.raw)
        rest = sum(s.send(["y"]).says for _ in range(50))
        assert rest == 0, "the rest of the paste said %d lines" % rest
        assert ASSISTANT_LINE in _status_row(s), s.display()


# @scenario SC-window-closed-11
def test_a_typed_letter_in_the_same_window_after_esc_changes_the_text(tmp_path):
    """The control: Esc frees the window and the letter is text again, with
    nothing said."""
    seed = "int a = 1;\nint b = 2;\n"
    with EditSession(str(tmp_path), seed, filename="t.c",
                     env_extra=_assistant_env()) as s:
        s.send([alt("a"), "e"])
        s.send(list("do it"))
        s.send([ENTER])
        s.send([ESC])
        s.send([ESC])                  # the second Esc leaves the armed chat input
        d = s.send(["Q"])
        assert d.says == 0, d.raw
        assert any(b"Q" in data for _, data in _window_named(d, "t.c").lines), d.raw


# @scenario SC-window-closed-14
@needs("man")
def test_a_man_page_window_is_read_only_by_its_nature(tmp_path):
    """The man page is closed because the editor marks it so, not because its
    temporary file happened to be written 0400 (a process that may write
    anything, such as root, would otherwise find it open)."""
    workdir = str(tmp_path)
    mandir = os.path.join(workdir, "man")
    os.makedirs(os.path.join(mandir, "man1"))
    with open(os.path.join(mandir, "man1", "wcpage.1"), "w") as fh:
        fh.write(".TH WCPAGE 1\n.SH NAME\nwcpage \\- page of a test\n"
                 ".SH DESCRIPTION\nWC-BODY-MARKER\n")
    env = {"MANPATH": mandir, "MANWIDTH": "80"}
    with EditSession(workdir, "wcpage\n", filename="t.txt", env_extra=env) as s:
        d = s.send([alt("h"), "t"], timeout=30)
        assert any("WC-BODY-MARKER" in r for r in s.display()), s.display()
        assert d.win is not None and d.win.ro == 1, d.raw


# ---- Pass B: the key's other job comes before the one refusal ask ---------

F1 = "\033OP"
PASTE_END = ESC + "[201~"
CLOSED_WINDOWS = ("file", "help", "messages", "clipboard")
CLOSED_SEED = "one\ntwo\nthree\n"


def _open_closed_window(s, kind):
    """Open one of the four closed windows and return its answering dump."""
    if kind == "file":
        return s.last
    if kind == "help":
        return s.send([F1])
    if kind == "messages":
        return s.send([alt("w"), "m"])
    if kind == "clipboard":
        return s.send([ctrl("k"), "x", ctrl("c"), alt("y")])
    raise AssertionError("unknown closed window %r" % kind)


def _closed_session(tmp_path, kind, style="borland", full_clipboard=False):
    """An editor waiting in the requested closed window."""
    env = {"XWPE_KEYS": style}
    file_mode = 0o444 if kind == "file" else None
    s = EditSession(str(tmp_path), CLOSED_SEED, filename="t.txt",
                    file_mode=file_mode, env_extra=env)
    if full_clipboard:
        s.send([ctrl("k"), "x", ctrl("c")])
    d = _open_closed_window(s, kind)
    assert d.win is not None and d.win.ro == 1, d.raw
    assert d.ctx == "edit", d.raw
    return s


def _send_count(s, keys):
    """Send one command, adding the lines said by each of its keys."""
    said = 0
    for key in keys:
        said += s.send([key]).says
    return said


def _assert_refused(s, keys, before):
    """One command says why once and leaves its closed window alone."""
    said = _send_count(s, keys)
    d = s.last
    assert said == 1, "the command said %d lines:\n%s" % (said, d.raw)
    assert READ_ONLY_LINE in _status_row(s), s.display()
    assert d.win.text_rows() == before, d.raw
    assert d.ctx == "edit", d.raw


# @scenario SC-window-closed-01
@pytest.mark.parametrize("kind", CLOSED_WINDOWS)
@pytest.mark.parametrize("style,key", [("borland", "Q"), ("modern", "Q"),
                                      ("borland", "λ")],
                         ids=["borland-letter", "modern-letter", "utf8"])
def test_a_typed_character_in_a_closed_window_says_read_only_once(
        tmp_path, kind, style, key):
    """Typing is an edit in every closed window, in either key style."""
    with _closed_session(tmp_path, kind, style) as s:
        _assert_refused(s, [key], s.last.win.text_rows())


# @scenario SC-window-closed-02
@pytest.mark.parametrize("kind", CLOSED_WINDOWS)
@pytest.mark.parametrize("key", [BACKSPACE, DELETE, ENTER, TAB],
                         ids=["backspace", "delete", "enter", "tab"])
def test_a_raw_edit_key_in_a_closed_window_says_read_only_once(tmp_path, kind, key):
    """The raw deletion and insertion keys ask the owner exactly once."""
    if kind == "help" and key in (BACKSPACE, ENTER):
        pytest.skip("Help's Backspace and Enter have their navigation row")
    if kind == "messages" and key == ENTER:
        pytest.skip("Messages Enter has its empty-pane row")
    with _closed_session(tmp_path, kind) as s:
        _assert_refused(s, [key], s.last.win.text_rows())


# @scenario SC-window-closed-03
@pytest.mark.parametrize("kind", CLOSED_WINDOWS)
@pytest.mark.parametrize("keys", [
    [ctrl("y")], [ctrl("t")], [ctrl("z")],
    [ctrl("o"), "y"], [ctrl("o"), "t"],
], ids=["ctrl-y", "ctrl-t", "ctrl-z", "ctrl-o-y", "ctrl-o-t"])
def test_a_line_delete_in_a_closed_window_says_read_only_once(tmp_path, kind, keys):
    """Borland's line and word deletions cannot silently change a closed view."""
    with _closed_session(tmp_path, kind) as s:
        _assert_refused(s, keys, s.last.win.text_rows())


# @scenario SC-window-closed-12
def test_help_enter_and_backspace_do_their_navigation_jobs_silently(tmp_path):
    """Enter follows a Help link and Backspace returns, with no edit refusal."""
    workdir = str(tmp_path)
    page = ("\x01target\x05 first link\n\nFIRST-PAGE-MARKER\n\x06\n"
            "\x02target\x05 Target title\nTARGET-PAGE-MARKER\n\x06\n")
    with open(os.path.join(workdir, "help.xwpe"), "w") as fh:
        fh.write(page)
    with EditSession(workdir, CLOSED_SEED, filename="t.txt",
                     env_extra={"XWPE_LIB": workdir}) as s:
        d = s.send([F1, DOWN, HOME, ENTER])
        assert d.says == 0, d.raw
        assert any("TARGET-PAGE-MARKER" in row for row in s.display()), s.display()
        d = s.send([BACKSPACE])
        assert d.says == 0, d.raw
        assert any("FIRST-PAGE-MARKER" in row for row in s.display()), s.display()
        assert READ_ONLY_LINE not in _status_row(s), s.display()


# @scenario SC-window-closed-12
@pytest.mark.parametrize("kind", CLOSED_WINDOWS)
def test_insert_in_a_closed_window_leaves_the_mode_and_says_nothing(tmp_path, kind):
    """Insert neither unlocks a closed window nor turns its other job into an edit."""
    with _closed_session(tmp_path, kind) as s:
        before = s.last.win.ins
        d = s.send([INSERT])
        assert d.win.ins == before, d.raw
        assert d.says == 0, d.raw
        assert d.ctx == "edit", d.raw


# @scenario SC-window-closed-04
def test_a_complete_long_paste_into_a_read_only_file_says_once(tmp_path):
    """One bracketed paste says once, however long, and the next key answers."""
    body = "x" * 2000
    with _closed_session(tmp_path, "file") as s:
        before = s.last.win.text_rows()
        d = s.send([PASTE_BEG + body[0]])
        assert d.says == 1, "the paste said %d lines:\n%s" % (d.says, d.raw)
        said = sum(s.send([key]).says for key in body[1:])
        assert said == 0, "the rest of the paste said %d lines" % said
        assert s.last.win.text_rows() == before, s.last.raw
        d = s.send([PASTE_END + "Q"])
        assert d.says == 1, "the next key said %d lines:\n%s" % (d.says, d.raw)
        assert d.win.text_rows() == before, d.raw
        assert d.ctx == "edit", d.raw


# @scenario SC-window-closed-12
def test_enter_in_empty_messages_does_its_pane_job_without_a_refusal(tmp_path):
    """Messages owns Enter even with no error to follow, and says nothing."""
    with _closed_session(tmp_path, "messages") as s:
        before = s.last.win.text_rows()
        d = s.send([ENTER])
        assert d.says == 0, d.raw
        assert d.win.text_rows() == before, d.raw
        assert d.ctx == "edit", d.raw
        assert READ_ONLY_LINE not in _status_row(s), s.display()


# @scenario SC-window-closed-04
BLOCK_EDIT_COMMANDS = {
    "block-delete": [ctrl("k"), "y"],
    "cut": [ctrl("x")],
    "menu-delete": [alt("e"), "d"],
    "menu-cut": [alt("e"), "t"],
    "block-move": [ctrl("k"), "v"],
    "menu-move": [alt("b"), "m"],
}


@pytest.mark.parametrize("kind", CLOSED_WINDOWS)
@pytest.mark.parametrize("command,keys", sorted(BLOCK_EDIT_COMMANDS.items()))
def test_a_block_edit_in_a_closed_window_says_read_only_once(tmp_path, kind, command, keys):
    """Delete, Cut and Move ask before touching a marked closed window."""
    with _closed_session(tmp_path, kind) as s:
        s.send([ctrl("k"), "l"])
        _assert_refused(s, keys, s.last.win.text_rows())


# @scenario SC-window-closed-04
@pytest.mark.parametrize("kind", CLOSED_WINDOWS)
@pytest.mark.parametrize("keys", [[ctrl("x")], [DELETE], [CTRL_DEL], ["Q"]],
                         ids=["cut", "delete", "ctrl-delete", "typing"])
def test_a_modern_selection_edit_in_a_closed_window_says_once(tmp_path, kind, keys):
    """Modern selection commands are the same edits as their menu entries."""
    with _closed_session(tmp_path, kind, style="modern") as s:
        s.send([SHIFT_RIGHT, SHIFT_RIGHT, SHIFT_RIGHT])
        _assert_refused(s, keys, s.last.win.text_rows())


# @scenario SC-window-closed-04
def test_a_refused_cut_does_not_fill_the_clipboard(tmp_path):
    """Cut in a closed file must not do its copy half before the refusal."""
    with _closed_session(tmp_path, "file") as s:
        s.send([ctrl("k"), "l"])
        _assert_refused(s, [ctrl("x")], s.last.win.text_rows())
        s.send([ctrl("w")])
        s.send([alt("f"), "n"])
        before = s.last.win.text_rows()
        d = s.send([ctrl("v")])
        assert d.win.text_rows() == before, d.raw
        assert "clipboard is empty" in _status_row(s), s.display()


# @scenario SC-window-closed-05
@pytest.mark.parametrize("kind", CLOSED_WINDOWS)
@pytest.mark.parametrize("keys", [[ctrl("k"), "r"], [alt("b"), "r"]],
                         ids=["ctrl-k-r", "block-menu"])
def test_block_read_in_a_closed_window_opens_no_file_manager(tmp_path, kind, keys):
    """The refusal comes before the File Manager exists."""
    with _closed_session(tmp_path, kind) as s:
        _assert_refused(s, keys, s.last.win.text_rows())


# @scenario SC-window-closed-06
@pytest.mark.parametrize("kind", CLOSED_WINDOWS)
@pytest.mark.parametrize("full", [False, True], ids=["empty", "full"])
@pytest.mark.parametrize("keys", [[ctrl("v")], [SHIFT_INS], [alt("e"), "p"]],
                         ids=["ctrl-v", "shift-insert", "edit-menu"])
def test_paste_in_a_closed_window_asks_before_reading_the_clipboard(
        tmp_path, kind, full, keys):
    """Paste says read-only whether the clipboard is empty or holds text."""
    with _closed_session(tmp_path, kind, full_clipboard=full) as s:
        _assert_refused(s, keys, s.last.win.text_rows())


# @scenario SC-window-closed-07
@pytest.mark.parametrize("kind", CLOSED_WINDOWS)
@pytest.mark.parametrize("keys", [[ctrl("u")], [ctrl("r")], [alt("e"), "u"],
                                  [alt("e"), "r"]],
                         ids=["undo-key", "redo-key", "undo-menu", "redo-menu"])
def test_undo_and_redo_in_a_closed_window_say_read_only(tmp_path, kind, keys):
    """Undo and Redo refuse at their entries, even with empty histories."""
    with _closed_session(tmp_path, kind) as s:
        _assert_refused(s, keys, s.last.win.text_rows())


# @scenario SC-window-closed-07
@pytest.mark.parametrize("kind", CLOSED_WINDOWS)
@pytest.mark.parametrize("keys", [[ctrl("z")], [ctrl("y")]], ids=["undo", "redo"])
def test_modern_undo_and_redo_in_a_closed_window_say_read_only(tmp_path, kind, keys):
    """The Modern Undo and Redo keys reach the same owner."""
    with _closed_session(tmp_path, kind, style="modern") as s:
        _assert_refused(s, keys, s.last.win.text_rows())


# @scenario SC-window-closed-08
VIEW_EDIT_COMMANDS = {
    "indent": [ctrl("k"), "i"],
    "unindent": [ctrl("k"), "u"],
    "help-end": [ctrl("o"), "e"],
    "help-delete": [ctrl("o"), "l"],
    "help-mark": [ctrl("o"), "u"],
    "change-case": [ctrl("k"), "d"],
    "beautify-block": [ctrl("k"), "f"],
    "beautify-dialog": [ctrl("o"), "b"],
}


@pytest.mark.parametrize("kind", ["help", "messages"])
@pytest.mark.parametrize("command,keys", sorted(VIEW_EDIT_COMMANDS.items()))
def test_a_view_edit_command_says_once_and_opens_no_dialog(tmp_path, kind, command, keys):
    """Help and Messages refuse every listed edit before its dialog or text change."""
    with _closed_session(tmp_path, kind) as s:
        s.send([ctrl("k"), "l"])
        _assert_refused(s, keys, s.last.win.text_rows())


# @scenario SC-window-closed-08
def test_beautify_block_in_a_read_only_file_says_once(tmp_path):
    """Ctrl-K F asks before allocating its beautifier work areas."""
    with _closed_session(tmp_path, "file") as s:
        s.send([ctrl("k"), "x"])
        _assert_refused(s, [ctrl("k"), "f"], s.last.win.text_rows())


# @scenario SC-window-closed-10
def test_find_prefill_reads_a_read_only_block_silently(tmp_path):
    """Find copies the marked word into its field without an edit refusal."""
    with _closed_session(tmp_path, "file") as s:
        s.send([SHIFT_RIGHT, SHIFT_RIGHT, SHIFT_RIGHT])
        d = s.send([alt("s"), "f"])
        assert d.says == 0, d.raw
        assert d.find is not None and d.find[0] == b"one", d.raw
        assert READ_ONLY_LINE not in _status_row(s), s.display()


# @scenario SC-window-closed-12
@pytest.mark.parametrize("kind", CLOSED_WINDOWS)
def test_block_copy_in_a_closed_window_fills_the_clipboard_silently(tmp_path, kind):
    """Block Copy remains a clipboard read of the closed window, not an edit."""
    with _closed_session(tmp_path, kind) as s:
        if kind == "help":
            s.send([DOWN, DOWN])
        s.send([ctrl("k"), "l"])
        before = s.last.win.text_rows()
        d = s.send([ctrl("k"), "c"])
        assert d.says == 0, d.raw
        assert d.win.text_rows() == before, d.raw
        if kind != "clipboard":
            d = s.send([alt("y")])
        copied = b"".join(data for _, data in d.win.lines)
        expected = {"help": b"XWindow", "messages": b"No Messages"}.get(kind, b"one")
        assert expected in copied, d.raw
        assert READ_ONLY_LINE not in _status_row(s), s.display()


# @scenario SC-window-closed-12
@pytest.mark.parametrize("keys", [[ctrl("k"), "l", ctrl("k"), "y"],
                                  [ctrl("k"), "l", ctrl("x")],
                                  [ctrl("v")], [ctrl("u")], [ctrl("r")]],
                         ids=["delete", "cut", "paste", "undo", "redo"])
def test_the_same_commands_in_a_writable_window_stay_silent(tmp_path, keys):
    """Writable controls still perform their edits without a refusal line."""
    with EditSession(str(tmp_path), CLOSED_SEED, filename="t.txt") as s:
        if keys == [ctrl("v")]:
            s.send([ctrl("k"), "x", ctrl("c")])
        elif keys == [ctrl("u")]:
            s.send(["Q"])
        elif keys == [ctrl("r")]:
            s.send(["Q", ctrl("u")])
        before = s.last.win.text_rows()
        said = _send_count(s, keys)
        assert said == 0, s.last.raw
        assert s.last.win.text_rows() != before, s.last.raw
        assert READ_ONLY_LINE not in _status_row(s), s.display()


def _waiting_for_the_assistant(s):
    """Mark a line and leave its window waiting for a deterministic reply."""
    s.send([ctrl("k"), "l"])
    s.send([alt("a"), "e"])
    s.send(list("do it"))
    s.send([ENTER])


# @scenario SC-window-closed-12
@requires("enable-ai")
@pytest.mark.parametrize("keys", [[ctrl("k"), "i"], [alt("q"), "c"],
                                  [alt("q"), "a"], [alt("q"), "f"],
                                  [alt("q"), "n"]],
                         ids=["block-indent", "lsp-complete", "lsp-code-actions",
                              "lsp-format", "lsp-rename"])
def test_an_assistant_locked_edit_command_says_once(tmp_path, keys):
    """Block indent and every editing LSP command ask before doing any work."""
    with EditSession(str(tmp_path), CLOSED_SEED, filename="t.c",
                     env_extra=_assistant_env()) as s:
        _waiting_for_the_assistant(s)
        before = s.last.win.text_rows()
        assert _send_count(s, keys) == 1, s.last.raw
        assert ASSISTANT_LINE in _status_row(s), s.display()
        assert s.last.win.text_rows() == before, s.last.raw
        assert s.last.ctx == "edit", s.last.raw


# @scenario SC-window-closed-12
@requires("enable-ai")
def test_block_copy_in_an_assistant_locked_window_is_a_silent_clipboard_copy(tmp_path):
    """A pending reply does not turn the read-only Block Copy into an edit."""
    with EditSession(str(tmp_path), CLOSED_SEED, filename="t.c",
                     env_extra=_assistant_env()) as s:
        _waiting_for_the_assistant(s)
        before = s.last.win.text_rows()
        d = s.send([ctrl("k"), "c"])
        assert d.says == 0, d.raw
        assert d.win.text_rows() == before, d.raw
        d = s.send([alt("y")])
        assert any(b"one" in data for _, data in d.win.lines), d.raw


# Search > Replace asks first, as every editing command does: a window whose
# text cannot change refuses it at once, with the same line, and no dialog opens.
REPLACE_WAYS = [("borland", [alt("s"), "r"]), ("modern", [alt("s"), "r"]),
                ("borland", [ctrl("o"), "a"]), ("modern", [ctrl("r")])]
REPLACE_WAY_IDS = ["borland-menu", "modern-menu", "ctrl-o-a", "ctrl-r"]
REPLACE_BOX = "Replaced"


# @scenario SC-window-closed-09
@pytest.mark.parametrize("kind", CLOSED_WINDOWS)
@pytest.mark.parametrize("style,keys", REPLACE_WAYS, ids=REPLACE_WAY_IDS)
def test_replace_in_a_closed_window_says_read_only_and_opens_no_dialog(
        tmp_path, kind, style, keys):
    """Every way into Replace is refused in a window whose text cannot change."""
    with _closed_session(tmp_path, kind, style) as s:
        _assert_refused(s, keys, s.last.win.text_rows())


# @scenario SC-window-closed-09
@pytest.mark.parametrize("kind", CLOSED_WINDOWS)
def test_replace_over_a_marked_block_in_a_closed_window_is_refused(tmp_path, kind):
    """A marked block does not open Replace's Selected Text scope either."""
    with _closed_session(tmp_path, kind) as s:
        s.send([ctrl("k"), "l"])
        _assert_refused(s, [alt("s"), "r"], s.last.win.text_rows())


# @scenario SC-window-closed-09
@pytest.mark.parametrize("kind", ["file", "clipboard"])
def test_change_all_in_a_closed_window_has_no_dialog_and_no_box(tmp_path, kind):
    """The keys of a Change All (the text to find, the new text) change
    nothing, on screen or on disk, and the box that counted the occurrences
    left alone is gone: they reach no dialog, only a closed window."""
    with _closed_session(tmp_path, kind) as s:
        before = s.last.win.text_rows()
        s.send([alt("s"), "r"])
        for key in list("two") + [TAB] + list("x"):
            s.send([key])
        assert s.last.win.text_rows() == before, s.last.raw
        assert s.last.ctx == "edit", s.last.raw
        assert REPLACE_BOX not in "\n".join(s.display()), s.display()
        if kind == "file":
            assert s.disk("t.txt") == CLOSED_SEED.encode()


# @scenario SC-window-closed-09
@pytest.mark.parametrize("kind", ["file", "help"])
def test_search_again_after_a_refused_replace_finds_and_changes_nothing(tmp_path, kind):
    """Search Again only finds: in a closed window it stays silent."""
    with _closed_session(tmp_path, kind) as s:
        s.send([alt("s"), "f"])
        s.send(list("o"))
        s.send([ENTER])
        s.send([alt("s"), "r"])
        before = s.last.win.text_rows()
        d = s.send([alt("s"), "s"])
        assert d.says == 0, d.raw
        assert d.win is not None and d.win.text_rows() == before, d.raw
        assert d.ctx == "edit", d.raw


# @scenario SC-window-closed-09
def test_replace_in_a_writable_window_still_changes_the_text(tmp_path):
    """Control: the same keys in a window the user may change open the dialog
    and Change All replaces."""
    with EditSession(str(tmp_path), CLOSED_SEED, filename="t.txt") as s:
        d = s.send([alt("s"), "r"])
        assert d.ctx != "edit", d.raw
        s.send(list("two"))
        s.send([alt("n")])
        s.send(list("2"))
        d = s.send([alt("a")])
        assert READ_ONLY_LINE not in _status_row(s), s.display()
        d = s.send([ENTER])
        assert b"2" in b"".join(data for _, data in d.win.lines), d.raw


# @scenario SC-window-closed-09
@requires("enable-ai")
def test_replace_in_an_assistant_locked_window_says_so_and_opens_no_dialog(tmp_path):
    """A window waiting for a reply refuses Replace with the assistant's line."""
    with EditSession(str(tmp_path), CLOSED_SEED, filename="t.c",
                     env_extra=_assistant_env()) as s:
        _waiting_for_the_assistant(s)
        before = s.last.win.text_rows()
        assert _send_count(s, [alt("s"), "r"]) == 1, s.last.raw
        assert ASSISTANT_LINE in _status_row(s), s.display()
        assert s.last.win.text_rows() == before, s.last.raw
        assert s.last.ctx == "edit", s.last.raw
