"""The editor's state channel: with XWPE_TEST_DUMP_FD set, the editor
writes what it holds each time it waits for a key, so a test knows the
editor has taken its keys without waiting a fixed time, and reads the text,
cursor, marks and undo depth without saving the file.

These rows pin the channel itself: it answers every kind of operation
wherever the keys land, it counts keys, it names where the next key is
read, it reports what an autosave wrote, the trace tells a fresh change
from a replay, and the self-checks built on it have teeth.
"""
import os
import signal

import pytest

pytest.importorskip("pyte")

import gui_owner  # noqa: E402
import procinfo  # noqa: E402
from edit_model import inventory, probe, selfcheck  # noqa: E402
from edit_model.oracle import (ESC, F2, F3, ChannelTimeout, EditSession, Window,  # noqa: E402
                               alt, ctrl)

SEED = "one\ntwo\nthree\n"
AUTOSAVE_ON = 2        # Options > Editor's Autosave, as xwperc writes it
AUTOSAVE_AFTER = 3     # Max. Changes: an autosave after the fourth character


def _session(tmp_path, seed=SEED, **kw):
    return EditSession(str(tmp_path), seed, **kw)


# @scenario SC-edit-model-01
@pytest.mark.parametrize("context", inventory.CONTEXT_NAMES)
def test_every_kind_of_operation_is_answered_wherever_the_keys_land(tmp_path, context):
    """Each operation kind, sent in the text, after a prefix, in the menu
    bar, in a dialog, in a message box or in the File Manager, gets the
    dump that counts its keys: no key path leaves the test waiting."""
    contexts = [c for c in inventory.CONTEXTS if c[0] == context]
    table, _prober, _ms = probe.probe_all(str(tmp_path), contexts=contexts)
    missed = {op: v for (_c, op), v in table.items() if v[0] != "yes"}
    assert not missed, "no answer in %s for: %s" % (context, missed)


# @scenario SC-edit-model-02
def test_the_dump_names_where_the_next_key_is_read(tmp_path):
    """The context field follows the user: a prefix, the menu bar, a
    dialog with its title, a message box, the File Manager, and the text
    again after Esc; and the key count is the keys sent."""
    with _session(tmp_path) as s:
        assert (s.last.seq, s.last.ctx) == (0, "edit")
        assert s.send([ctrl("k")]).ctx == "prefix"
        assert s.send(["h"]).ctx == "edit"
        assert s.send([ctrl("o")]).ctx == "prefix"
        assert s.send([ESC]).ctx == "edit"
        assert s.send([alt("o")]).ctx == "menu"
        assert s.send(["e"]).ctx == "dialog:Editor-Options"
        assert s.send([ESC]).ctx == "edit"
        assert s.send([alt("#"), "a"]).ctx == "message"
        assert s.send([ESC]).ctx == "edit"
        assert s.send([F3]).ctx == "filemanager"
        d = s.send([ESC])
        assert d.ctx == "edit"
        assert d.seq == s.keys_sent == 12


# @scenario SC-edit-model-03
def test_the_dump_holds_the_text_cursor_and_undo_lists(tmp_path):
    """Typing, Enter, Ctrl-U and Ctrl-R as the dump reports them: the
    lines with their ends, the cursor, the modified count, one undo step
    per key, and each Ctrl-U moving one step to the redo list and back;
    Save writes exactly the dump's text."""
    with _session(tmp_path) as s:
        w = s.send(["a", "b"]).win
        assert w.lines[0] == ("H", b"abone") and w.cursor == (0, 2)
        assert (w.ud, w.rd) == (2, 0) and w.save > 0
        w = s.send(["\r"]).win
        assert [l for l in w.lines] == [("H", b"ab"), ("H", b"one"),
                                         ("H", b"two"), ("H", b"three")]
        assert w.cursor == (1, 0) and (w.ud, w.rd) == (3, 0)
        w = s.send([ctrl("u")]).win
        assert w.lines[0] == ("H", b"abone") and (w.ud, w.rd) == (2, 1)
        w = s.send([ctrl("r")]).win
        assert len(w.lines) == 4 and (w.ud, w.rd) == (3, 0)
        w = s.send([F2]).win
        assert w.save == 0
        assert s.disk() == w.disk() == b"ab\none\ntwo\nthree\n"
        disp = s.display()
        assert selfcheck.check_screen(w, disp) == [], "the window does not show the dump"
        assert selfcheck.check_modified_mark(w, disp) == []
        w.lines[1] = ("H", b"0ne")
        assert selfcheck.check_screen(w, disp) != [], "the screen check compares nothing"


# @scenario SC-edit-model-04
def test_an_autosave_is_reported_with_the_text_it_wrote(tmp_path):
    """With Autosave on and Max. Changes 3, the fourth character typed
    makes the editor write the .ASV file before it reads the next key; the
    dump of that moment says so, and the file holds the dump's text."""
    rc = "[General]\nAutosave : %d\nMaxChanges : %d\n" % (AUTOSAVE_ON, AUTOSAVE_AFTER)
    with _session(tmp_path, xwperc=rc) as s:
        d = s.send(["x", "y", "z"])
        assert not d.autosaved
        d = s.send(["w"])
        assert d.autosaved, "the dump did not report the autosave"
        assert s.disk("t.c.ASV") == d.win.disk()
        assert s.disk() == SEED.encode(), "the autosave wrote the file itself"


# @scenario SC-edit-model-05
def test_the_trace_tells_a_fresh_change_from_a_replay(tmp_path):
    """Every undo record in the trace says what pushed it: a fresh change
    (replay=none), a Ctrl-U (replay=undo) or a Ctrl-R (replay=redo), so a
    count of the user's steps leaves the replays out."""
    with _session(tmp_path) as s:
        s.trace_since_last()
        s.send(["q"])
        typed = [t for t in s.trace_since_last() if t.startswith("buffer record")]
        s.send([ctrl("u")])
        undone = [t for t in s.trace_since_last() if t.startswith("buffer record")]
        s.send([ctrl("r")])
        redone = [t for t in s.trace_since_last() if t.startswith("buffer record")]
    assert typed and all("replay=none" in t for t in typed), typed
    assert undone and all("replay=undo" in t for t in undone), undone
    assert redone and all("replay=redo" in t for t in redone), redone


def _window(lines, **kw):
    """A dump window built by hand, for the self-checks' own rows."""
    fields = {"ro": 0, "mx": 120, "y": 0, "x": 0, "mb": "0,0", "me": "0,0",
              "ks": "0,0", "ins": 1, "flg": 0, "save": 0,
              "view": "0,0,1,0,20,79", "pt": "-1,-1", "brp": "-", "ud": 0, "rd": 0}
    fields.update(kw)
    if "ks" not in kw:
        fields["ks"] = "%s,%s" % (fields["y"], fields["x"])    # the anchor rests on the cursor
    w = Window(["W", "1", "t.c"] + ["%s=%s" % kv for kv in fields.items()])
    w.lines = list(lines)
    return w


# @scenario SC-edit-model-06
def test_the_self_checks_refuse_a_dump_that_breaks_them(tmp_path):
    """Each model-free check fails on a dump made to break it and passes on
    a sound one, so a green walk means the editor kept them."""
    rows = [("H", b"one"), ("H", b"two")]
    assert selfcheck.check_inside(_window(rows, y=1, x=3)) == []
    assert selfcheck.check_inside(_window(rows, y=2, x=0))[0][0] == "cursor"
    assert selfcheck.check_inside(_window(rows, x=4))[0][0] == "cursor"
    assert selfcheck.check_inside(_window(rows, mb="0,0", me="5,0"))[0][0] == "marks"
    assert selfcheck.check_inside(_window(rows, mb="0,0", me="1,3")) == []
    assert selfcheck.check_inside(_window(rows, mb="0,0", me="1,4"))[0][0] == "marks"
    # a block with both marks at one place outside the text is still outside
    assert selfcheck.check_inside(_window(rows, mb="5,0", me="5,0"))[0][0] == "marks"
    assert selfcheck.check_inside(_window(rows, mb="1,4", me="1,4"))[0][0] == "marks"
    # a mark that is not set is no place
    assert selfcheck.check_inside(_window(rows, mb="-1,-1", me="-1,-1")) == []
    # a mark on a character's second byte is not on a boundary
    accent = [("H", "café".encode("utf-8"))]
    assert selfcheck.check_inside(_window(accent, mb="0,0", me="0,3")) == []
    assert selfcheck.check_inside(_window(accent, mb="0,0", me="0,5")) == []
    assert selfcheck.check_inside(_window(accent, mb="0,0", me="0,4"))[0][0] == "marks"
    # the cursor stands on a glyph as well: between the bytes of the e-acute
    # is a finding of its own, before it and after it are not
    assert selfcheck.check_inside(_window(accent, y=0, x=3)) == []
    assert selfcheck.check_inside(_window(accent, y=0, x=5)) == []
    assert selfcheck.check_inside(_window(accent, y=0, x=4))[0][0] == "cursor"
    assert "inside a character" in selfcheck.check_inside(_window(accent, y=0, x=4))[0][1]
    # a Latin-1 byte and a cut lead are glyphs of one byte: a place of their own
    stray = [("H", b"a\xe9b\xc3")]
    assert [selfcheck.check_inside(_window(stray, y=0, x=i)) for i in range(5)] == [[]] * 5
    # the editor's own check, pos=, is read from the dump: none when absent
    assert _window(rows).pos == -1
    assert _window(rows, pos=3).pos == 3
    from edit_model import model
    assert model.utf8_glyph_start(b"caf\xc3\xa9", 4) is False
    assert model.utf8_glyph_start(b"caf\xc3\xa9", 5) is True
    assert model.RULES["position_on_glyph"].fields == (model.F_CURSOR, model.F_MARKS, model.F_ANCHOR)
    assert selfcheck.check_inside(_window(rows, brp="1,1"))[0][0] == "breakpoints"
    assert selfcheck.check_inside(_window(rows, brp="2"))[0][0] == "breakpoints"
    disp = [" " * 80 for _ in range(30)]
    marked = list(disp)
    marked[20] = "   *" + " " * 76
    assert selfcheck.check_modified_mark(_window(rows, save=1), disp)[0][0] == "modified"
    assert selfcheck.check_modified_mark(_window(rows, save=0), marked)[0][0] == "modified"
    assert selfcheck.check_modified_mark(_window(rows, save=1), marked) == []
    before, after = _window(rows, ud=1), _window(rows, ud=1)
    rec = ["buffer record kind=R n_old=1 n_new=1 more=0 replay=none change=a"]
    assert selfcheck.check_trace("type_ascii", before, after, rec)[0][0][0] == "trace"
    assert selfcheck.check_trace("type_ascii", before, _window(rows, ud=2), rec)[0] == []
    undo_after = _window(rows, ud=0, rd=0)
    assert selfcheck.check_trace("undo", before, undo_after, [])[0][0][0] == "undo-lists"
    shown = list(disp)
    shown[2] = " two" + " " * 76
    assert selfcheck.check_screen(_window(rows), shown) != []
    shown[2] = " one" + " " * 76
    shown[3] = " two" + " " * 76
    assert selfcheck.check_screen(_window(rows), shown) == []


ROWS = [("H", b"one"), ("H", b"two")]
OTHER_ROWS = [("H", b"one"), ("H", b"tw0")]
STATUS_IDLE = "F1 Help  F2 Save"
STATUS_SAID = "The window is read-only"


def _undo_probe_cases():
    """(name, want, got, the class the comparison must report or None)."""
    sound = _window(ROWS, y=1, x=2, brp="1")
    return [
        ("same dump", sound, _window(ROWS, y=1, x=2, brp="1"), None),
        ("other text", sound, _window(OTHER_ROWS, y=1, x=2, brp="1"), "text"),
        ("lost row", sound, _window(ROWS[:1], y=0, x=2), "text"),
        ("breakpoint moved", sound, _window(ROWS, y=1, x=2, brp="0"), "breakpoints"),
        ("cursor moved", sound, _window(ROWS, y=0, x=2, brp="1"), "cursor"),
        ("no window", sound, None, "text"),
    ]


# @scenario SC-edit-model-06
@pytest.mark.parametrize("case", _undo_probe_cases(), ids=lambda c: c[0])
def test_the_undo_probe_comparison_refuses_a_dump_that_breaks_it(case):
    """The undo probe's comparison (check 1) reports a Ctrl-U that did not
    give back the dump from before: other text, a lost row, a breakpoint on
    another row, the cursor elsewhere, no window at all; and nothing when
    the dump is the one expected."""
    _name, want, got, cls = case
    found = [c for c, _d in selfcheck.compare_windows("after Ctrl-U", want, got)]
    if cls is None:
        assert found == []
    else:
        assert cls in found, found


# @scenario SC-edit-model-06
def test_the_lock_check_refuses_a_locked_window_that_changed():
    """Check 2: in a locked window a key that changed a row, or pushed an
    undo step, is reported; the same change in an open window, and Ctrl-U
    in a locked one, are not."""
    locked = _window(ROWS, ro=1, ud=0)
    assert selfcheck.check_lock("type_ascii", locked, _window(ROWS, ro=1)) == []
    assert selfcheck.check_lock("type_ascii", locked,
                                _window(OTHER_ROWS, ro=1))[0][0] == "lock"
    assert selfcheck.check_lock("ctrl_k_i", locked, _window(ROWS, ro=1, ud=1))[0][0] == "lock"
    assert selfcheck.check_lock("type_ascii", _window(ROWS), _window(OTHER_ROWS)) == []
    assert selfcheck.check_lock("undo", locked, _window(OTHER_ROWS, ro=1)) == []


# @scenario SC-edit-model-06
def test_the_refusal_check_wants_the_status_row_to_say_so():
    """Check 2's "says so": a text-changing key refused in a locked window
    with the status row unchanged is reported; a refusal the status row
    names, a key that is not a change, and an open window are not."""
    locked = _window(ROWS, ro=1)
    same = _window(ROWS, ro=1)
    assert selfcheck.check_says_so("type_ascii", locked, same, STATUS_IDLE,
                                   STATUS_IDLE)[0][0] == "says-so"
    assert selfcheck.check_says_so("ctrl_y_delete_line", locked, same, STATUS_IDLE,
                                   STATUS_IDLE)[0][0] == "says-so"
    assert selfcheck.check_says_so("type_ascii", locked, same, STATUS_IDLE,
                                   STATUS_SAID) == []
    assert selfcheck.check_says_so("left", locked, same, STATUS_IDLE, STATUS_IDLE) == []
    assert selfcheck.check_says_so("type_ascii", _window(ROWS), _window(ROWS),
                                   STATUS_IDLE, STATUS_IDLE) == []
    assert selfcheck.status_row(["", "  " + STATUS_IDLE + "   "]) == "  " + STATUS_IDLE


# @scenario SC-edit-model-06
def test_the_disk_and_autosave_checks_refuse_a_file_that_differs():
    """Checks 5 and 7 on disk: after Save the file must be the dump's text
    and after an autosave the .ASV file must be; a file one byte off, or
    missing, is reported."""
    w = _window(ROWS)
    right = b"one\ntwo\n"
    assert selfcheck.check_disk("save", right, w) == []
    assert selfcheck.check_disk("save", b"one\ntw0\n", w)[0][0] == "disk"
    assert selfcheck.check_disk("save", None, w)[0][0] == "disk"
    assert selfcheck.check_disk("type_ascii", b"stale", w) == []
    assert selfcheck.check_autosave(True, right, w) == []
    assert selfcheck.check_autosave(True, b"one\ntwo", w)[0][0] == "autosave"
    assert selfcheck.check_autosave(True, None, w)[0][0] == "autosave"
    assert selfcheck.check_autosave(False, None, w) == []


# @scenario SC-edit-model-06
def test_the_no_step_check_refuses_a_change_with_no_undo_step():
    """The undo probe's guard: text that changed while no undo step was
    pushed is reported, since Ctrl-U cannot give it back."""
    before, after = _window(ROWS), _window(OTHER_ROWS)
    assert selfcheck.check_no_step(before, after, 0)[0][0] == "no-step"
    assert selfcheck.check_no_step(before, after, 1) == []
    assert selfcheck.check_no_step(before, _window(ROWS), 0) == []


# @scenario SC-edit-model-07
def test_a_seeded_walk_with_the_undo_probe_is_answered_to_the_end(tmp_path):
    """A seeded walk of 40 operations with the undo probe: the editor
    answers every operation and never ends.  What the self-checks find is
    listed by the walk; this row pins only that the walk can be run."""
    w = selfcheck.Walk(str(tmp_path), 7, 40, 0.3).run()
    lost = [f for f in w.findings if f["cls"] in ("liveness", "left")]
    assert not lost, lost
    assert len(w.op_ms) == 40


# @scenario SC-edit-model-08
def test_without_the_variable_the_editor_writes_no_dump(tmp_path):
    """Unset, the variable changes nothing: a session without it gets no
    descriptor and the editor answers keys as before (the driver's own
    rows run this way)."""
    from wpe_driver import WpeSession
    with WpeSession(str(tmp_path), SEED) as s:
        s.key("k", delay=0.5)
        assert s.saved_text(F2) == "k" + SEED
    assert "XWPE_TEST_DUMP_FD" not in os.environ


# The editor's standard input, output and error: in a session all three are
# the terminal the user looks at.
STANDARD_STREAMS = ("0", "1", "2")


# @scenario SC-edit-model-09
@pytest.mark.parametrize("fd", STANDARD_STREAMS)
def test_a_dump_never_lands_on_the_terminal(tmp_path, fd):
    """A test that names the terminal's descriptor by mistake gets no dump:
    the dump's lines would otherwise be drawn over the editor's screen."""
    from wpe_driver import WpeSession
    with WpeSession(str(tmp_path), SEED, env_extra={"XWPE_TEST_DUMP_FD": fd}) as s:
        s.key("k", delay=0.5)
        saved = s.saved_text(F2)
        shown = "\n".join(s.display())
        assert saved == "k" + SEED
    assert "ctx=" not in shown, "a dump was drawn on the screen"


# @scenario SC-edit-model-01
@pytest.mark.parametrize("procfs", [True, False], ids=["as-the-system-has-it", "without-proc"])
def test_a_key_with_no_answer_says_what_the_editor_was_doing(tmp_path, monkeypatch, procfs):
    """The editor is stopped, so a key gets no answer: the message names its run state T, says that the key's bytes still
    lie in its terminal and that it had no processor time, and has the machine's load and the last lines of the trace.
    Let go on, the editor takes the key as if nothing had been."""
    if not procfs:
        monkeypatch.setattr(procinfo, "has_procfs", lambda: False)
    with _session(tmp_path) as s:
        s.send(["a"])
        os.kill(s.proc.pid, signal.SIGSTOP)
        try:
            gui_owner.wait_for(lambda: procinfo.run_state(s.proc.pid) == "T", "the editor to stand still", 5)
            with pytest.raises(ChannelTimeout) as raised:
                s.send(["b", "c", "d"], timeout=1)
        finally:
            os.kill(s.proc.pid, signal.SIGCONT)
        said = str(raised.value)
        assert said.startswith("no answer for key 4 within "), said
        assert "run state T, waits in " in said, said
        assert "its terminal: 3 byte(s) of the keys not read yet" in said, said
        assert "the machine: load " in said and "the last lines of its trace:\n    " in said, said
        if procinfo.has_procfs():
            assert "processor time since the key 0.00 s\n" in said and " MB available, swap " in said, said
        assert s._wait_for(4, 10).win.lines[0][1] == b"abcdone"


# @scenario SC-edit-model-28
def test_a_second_refusal_in_a_row_is_not_reported_as_silent():
    """Check 2's "says so" with the idle status row: after one refusal the
    row keeps its words, so the next refusal leaves it unchanged and is not
    a silent key.  A session that never changed its row is still caught."""
    locked = _window(ROWS, ro=1)
    same = _window(ROWS, ro=1)
    assert selfcheck.check_says_so("type_ascii", locked, same, STATUS_SAID,
                                   STATUS_SAID, STATUS_IDLE) == []
    assert selfcheck.check_says_so("type_ascii", locked, same, STATUS_IDLE,
                                   STATUS_IDLE, STATUS_IDLE)[0][0] == "says-so"
    assert selfcheck.check_says_so("type_ascii", locked, same, STATUS_SAID,
                                   STATUS_SAID)[0][0] == "says-so", "no idle row: as before"


# @scenario SC-edit-model-28
def test_a_refusal_is_told_by_the_lines_the_editor_said_not_by_the_row():
    """Check 2's "says so" counts the status lines the editor said for the
    key (the dump's says field).  A second refusal in a row says its words
    again over the same row: one line said, not silent.  A refusal that said
    nothing is seen whatever the row shows, the first one or the second."""
    locked = _window(ROWS, ro=1)
    same = _window(ROWS, ro=1)
    # the first refusal: the row reads what it read, said one line
    assert selfcheck.check_says_so("type_ascii", locked, same, STATUS_IDLE,
                                   STATUS_SAID, STATUS_IDLE, says=1) == []
    # the second refusal in a row: the row is unchanged, one line said
    assert selfcheck.check_says_so("type_ascii", locked, same, STATUS_SAID,
                                   STATUS_SAID, STATUS_IDLE, says=1) == []
    # a refusal lost, first or second: nothing said
    assert selfcheck.check_says_so("type_ascii", locked, same, STATUS_IDLE,
                                   STATUS_IDLE, STATUS_IDLE, says=0)[0][0] == "says-so"
    assert selfcheck.check_says_so("type_ascii", locked, same, STATUS_SAID,
                                   STATUS_SAID, STATUS_IDLE, says=0)[0][0] == "says-so"


# @scenario SC-edit-model-28
def test_a_block_copy_in_a_locked_window_is_a_clipboard_copy_not_a_refusal():
    """Ctrl-K C with a block marked in a locked window copies it to the
    clipboard (the key says nothing and changes no row); it is not one of
    the keys that must say the text is unchanged."""
    assert "ctrl_k_c" not in selfcheck.TEXT_CHANGING_KINDS
    locked = _window(ROWS, ro=1)
    assert selfcheck.check_says_so("ctrl_k_c", locked, _window(ROWS, ro=1), STATUS_IDLE,
                                   STATUS_IDLE, STATUS_IDLE, says=0) == []


# @scenario SC-edit-model-28
def test_two_refusals_in_a_row_in_a_real_locked_window_are_not_silent(tmp_path):
    """The editor's own answer: in a read-only window each of two typed keys
    in a row says one status line, and a block copy says none; the check
    reports none of the three."""
    with _session(tmp_path, SEED, file_mode=selfcheck.READONLY_MODE) as s:
        idle = selfcheck.status_row(s.display())
        before = s.last.win
        for kind in ("type_ascii", "type_ascii"):
            said_before = selfcheck.status_row(s.display())
            d = s.send(selfcheck.KEYS[kind])
            assert d.says == 1, "%s said %d lines" % (kind, d.says)
            assert selfcheck.check_says_so(kind, before, d.win, said_before,
                                           selfcheck.status_row(s.display()), idle,
                                           says=d.says) == []
        s.send(selfcheck.KEYS["ctrl_k_b"])
        s.send(selfcheck.KEYS["down"])
        s.send(selfcheck.KEYS["ctrl_k_k"])
        said_before = selfcheck.status_row(s.display())
        d = s.send(selfcheck.KEYS["ctrl_k_c"])
        assert selfcheck.check_says_so("ctrl_k_c", before, d.win, said_before,
                                       selfcheck.status_row(s.display()), idle,
                                       says=d.says) == []


# @scenario SC-edit-model-28
def test_the_undo_probe_compares_the_marks_by_the_kind_of_record():
    """Check 1 with marks (R3): an undo of a deletion marks the text it
    brings back, a copy's undo leaves the block the user had, every
    other record gives the marks back as they were; a dump with other marks
    is reported."""
    before = _window([("H", b"abcd")], mb="0,1", me="0,1")
    after = _window([("H", b"ad")], mb="0,1", me="0,1")
    want = selfcheck.expected_marks("undo", "a", before, after)
    assert want == ((0, 1), (0, 3)), "the two bytes the undo brought back"
    other = _window([("H", b"abcd")], mb="0,0", me="0,0")
    found = selfcheck.compare_windows("after Ctrl-U", before, other, want)
    assert [c for c, _d in found] == ["marks"]
    assert selfcheck.compare_windows("after Ctrl-U", before,
                                     _window([("H", b"abcd")], mb="0,1", me="0,3"), want) == []
    copy_before = _window([("H", b"one"), ("H", b"two")], mb="0,0", me="0,0")
    copy_after = _window([("H", b"one"), ("H", b"one"), ("H", b"two")], mb="1,0", me="2,0")
    assert selfcheck.expected_marks("undo", "c", copy_before, copy_after) == ((1, 0), (1, 0))
    assert selfcheck.expected_marks("redo", "c", copy_after, copy_before) == ((1, 0), (2, 0))
    assert selfcheck.expected_marks("undo", "R", copy_before, copy_after) == ((0, 0), (0, 0))
    assert selfcheck.record_kinds(["buffer record kind=R n_old=1 n_new=1 more=0 replay=none change=a",
                                   "buffer record kind=R n_old=1 n_new=1 more=0 replay=undo change=r"]) == ["a"]
    assert selfcheck.record_kinds(["buffer record kind=R n_old=1 n_new=1 more=0 replay=none change=r",
                                   "buffer record kind=R n_old=2 n_new=2 more=0 replay=none"]) == ["r", "R"]
    assert selfcheck.record_kinds(["buffer record kind=p more=0 replay=none"]) == ["p"]


# @scenario SC-edit-model-28
def test_valid_text_stays_valid_in_the_clipboard_and_in_what_is_saved():
    """The soft rule reaches the clipboard and the files a key writes: a
    clipboard that was valid and now holds half a character, a Save or an
    autosave that wrote half a character, are reported with where they
    were; whole characters, and a stray byte the file itself held, are
    not."""
    good = [("H", "café".encode())]
    assert selfcheck.check_clipboard_utf8(good, [("H", "caf".encode())]) == []
    assert selfcheck.check_clipboard_utf8(good, [("H", b"caf\xc3")])[0][0] == "encoding"
    assert "clipboard" in selfcheck.check_clipboard_utf8(good, [("H", b"caf\xc3")])[0][1]
    assert selfcheck.check_saved_utf8("Save", good, "café\n".encode()) == []
    bad = selfcheck.check_saved_utf8("Save", good, b"caf\xc3\n")
    assert bad[0][0] == "encoding" and "Save" in bad[0][1]
    assert selfcheck.check_saved_utf8("autosave", good, b"caf\xc3")[0][0] == "encoding"
    seed = selfcheck.stray_bytes(b"caf\xe9")
    assert selfcheck.check_saved_utf8("Save", [("H", b"x")], b"caf\xe9\n", seed) == []


MARK_ROWS = [("H", b"abcdef"), ("H", b"ghijkl"), ("H", b"mnopqr")]


# @scenario SC-edit-model-28
def test_the_undo_probe_leaves_the_cursor_to_the_model():
    """Where Ctrl-U and Ctrl-R leave the cursor is decided (the editor's
    replay, behind the text that came back): the probe, which has no model,
    compares text, breakpoints and positions inside the text, not the cursor;
    a caller that asks for it still gets it."""
    want = _window(ROWS, y=1, x=2)
    moved = _window(ROWS, y=0, x=2)
    assert [c for c, _d in selfcheck.compare_windows("after Ctrl-U", want, moved)] == ["cursor"]
    assert selfcheck.compare_windows("after Ctrl-U", want, moved, cursor=False) == []
    lost = _window(OTHER_ROWS, y=0, x=2)
    assert [c for c, _d in selfcheck.compare_windows("after Ctrl-U", want, lost,
                                                     cursor=False)] == ["text"]


# @scenario SC-markers-follow-01
def test_a_bookmark_follows_its_text_whatever_the_edit_does_around_it():
    """The manual: a marker follows its text (changed from "keeps its own
    place"; the markers' places after an edit are the lockstep walk's).  What
    holds after every key: a key that left the text as it was leaves each
    marker where it was; a marker that was set stays set and one never set
    stays unset; Ctrl-K 0 sets marker 0 at the cursor."""
    before = _window(MARK_ROWS, y=1, x=3, pt="3,1/-1,-1")
    same = _window(MARK_ROWS, y=1, x=3, pt="3,1/-1,-1")
    assert selfcheck.check_markers_stay("down", before, same) == []
    shifted = _window(MARK_ROWS, y=1, x=3, pt="4,1/-1,-1")
    found = selfcheck.check_markers_stay("down", before, shifted)
    assert [c for c, _d in found] == ["markers"], "a marker moved by a key that changed no text"
    typed = _window([("H", b"abcdef"), ("H", b"gXhijkl"), ("H", b"mnopqr")], y=1, x=2,
                    pt="4,1/-1,-1")
    assert selfcheck.check_markers_stay("type_ascii", before, typed) == [], \
        "a marker that followed typed text is the model's to judge, not this check's"
    lost = _window([("H", b"abcdef")], y=0, x=0, pt="-1,-1/-1,-1")
    assert selfcheck.check_markers_stay("ctrl_k_x", before, lost)[0][0] == "markers", \
        "a marker set before the key and unset after it"
    made = _window(MARK_ROWS, y=1, x=3, pt="3,1/5,2")
    assert selfcheck.check_markers_stay("ctrl_k_x", before, made)[0][0] == "markers", \
        "a marker that was never set and is set after the key"
    set0 = _window(MARK_ROWS, y=2, x=1, pt="1,2/-1,-1")
    assert selfcheck.check_markers_stay("ctrl_k_0", before, set0) == []
    assert selfcheck.check_markers_stay("ctrl_o_0", before, set0)[0][0] == "markers"


# @scenario SC-markers-follow-01
def test_the_window_compare_holds_the_bookmarks_the_anchor_and_the_find_mark():
    """A Ctrl-U or Ctrl-R gives back text, cursor and block marks, and now
    also leaves every bookmark where it was (settled onto that text), the
    anchor on the cursor, and the find mark on a place of the text."""
    want = _window(MARK_ROWS, y=1, x=3, ks="1,3", pt="3,1/-1,-1")
    came_from = _window([("H", b"abcdef")], y=0, x=0, ks="0,0", pt="3,1/-1,-1")
    got = _window(MARK_ROWS, y=1, x=3, ks="1,3", pt="3,1/-1,-1")
    assert selfcheck.compare_windows("after Ctrl-U", want, got, None, came_from) == []
    wrong_pt = _window(MARK_ROWS, y=1, x=3, ks="1,3", pt="0,0/-1,-1")
    assert [c for c, _d in selfcheck.compare_windows("after Ctrl-U", want, wrong_pt,
                                                     None, came_from)] == ["markers"]
    wrong_anchor = _window(MARK_ROWS, y=1, x=3, ks="0,0", pt="3,1/-1,-1")
    assert [c for c, _d in selfcheck.compare_windows("after Ctrl-U", want, wrong_anchor,
                                                     None, came_from)] == ["anchor"]
    lost_find = _window(MARK_ROWS, y=1, x=3, ks="1,3", pt="3,1/-1,-1", pos=3)
    assert [c for c, _d in selfcheck.check_inside(lost_find)] == ["find-mark"]
    assert [c for c, _d in selfcheck.check_inside(
        _window(MARK_ROWS, y=1, x=3, ks="1,3", pt="9,9/-1,-1"))] == ["markers"], \
        "a bookmark the text no longer has, left unsettled"


# @scenario SC-edit-model-28
def test_the_walk_checks_the_clipboard_and_the_saved_file_at_every_step():
    """The lockstep walk's model-free checks name a broken character in the
    clipboard and in a file the key wrote, as the class of the soft rule."""
    import types
    from edit_model import lockstep
    rows = [("H", "café".encode())]
    before = types.SimpleNamespace(lines=lambda: rows, clip=rows)
    w = _window(rows)
    assert lockstep.model_free_checks(before, w, clip=rows,
                                      written=[("Save", "café\n".encode())]) == []
    broken = lockstep.model_free_checks(before, w, clip=[("H", b"caf\xc3")])
    assert [f[0] for f in broken] == [lockstep.FIELD_UTF8] and "clipboard" in broken[0][2]
    broken = lockstep.model_free_checks(before, w, written=[("autosave", b"caf\xc3")])
    assert [f[0] for f in broken] == [lockstep.FIELD_UTF8] and "autosave" in broken[0][2]


# @scenario SC-edit-model-28
def test_the_utf8_check_reports_a_byte_the_key_left_alone_in_a_character():
    """The soft rule: text that was valid UTF-8 stays valid.  A Backspace
    that deletes one byte of a two-byte letter breaks it and is reported;
    ASCII typing, a key on text that was not valid already, and a whole
    character removed are not."""
    good = [("H", "café".encode())]
    assert selfcheck.check_utf8_stays_valid(good, [("H", "cafe".encode())]) == []
    assert selfcheck.check_utf8_stays_valid(good, [("H", b"caf\xc3")])[0][0] == "encoding"
    assert selfcheck.check_utf8_stays_valid(good, [("H", b"caf")]) == []
    assert selfcheck.check_utf8_stays_valid([("H", b"caf\xe9")], [("H", b"caf\xe9x")]) == []
    # a stray byte the file itself held may come back (a block pasted again,
    # an Undo), or the letter's other case; a byte of a split character may not
    seed = selfcheck.stray_bytes(b"caf\xe9 table")
    assert seed == {0xE9, 0xC9}
    assert selfcheck.check_utf8_stays_valid([("H", b"")], [("H", b"caf\xe9 t")], seed) == []
    assert selfcheck.check_utf8_stays_valid([("H", b"")], [("H", b"caf\xc3")], seed)[0][0] == "encoding"
