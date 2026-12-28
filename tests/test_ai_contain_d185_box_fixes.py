"""Rows for the one box and the hooks' question: the gate decisions the first rows left open.

Each row names the decision it guards and asserts on the disk, git and the trace, never on the screen alone.
"""
import os
import re

import pytest
from gui_owner import KEEP_ANSWER_SILENCE
from host_tools import needs
from wpe_driver import WpeSession, ALT, wait_box_keys, wait_until
from build_config import requires
from test_ai_changeset import _trace_text, ORIG
from test_ai_contain_round13 import _hooks, _head
from contain_support import SEED
from test_ai_contain_git_escapes import _repo
from test_ai_contain_d185_commit import _env, _open_review, _press_c, _session, _screen, COMMIT_ENDS, FORMAT_T
from test_ai_contain_d185_apply import _answer_the_question
from test_ai_contain_round11 import KEY_APPLY
from test_ai_contain_d185 import _open_review as d185_open_review, _env as d185_env
from test_ai_contain_d185_box import (_hook_session, _screen_whole, _page_to_open, _many_lines_hook,
                                      PGDN, OPEN_HINT, RUN_EDIT, RUN_TWO, TITLE, MANY, PAGES_MAX)
import test_ai_contain_d185_box_callers as callers

pytestmark = [
    requires("enable-ai"),
    needs("git", "fact:namespaces"),
]

EACH_OPEN_TRACE = "box review-hook-each open"
IN_ONE_PIECE = "question dropped text that came in one piece"
EACH_OPEN_HINT = "y apply"
FORMATTED_T = "int  x ;\n"
FORMATTED_S = "int  s ;\n"
MANY_U = "".join("int u%d;\n" % i for i in range(1, MANY + 1))


def _each_boxes(trace):
    return _trace_text(trace).count(EACH_OPEN_TRACE)


def _wait_each(s, trace, count):
    assert wait_until(s, lambda: _each_boxes(trace) >= count, 30, what="file by file box %d" % count), \
        "file by file box %d never opened:\n%s" % (count, _trace_text(trace)[-400:])
    s._drain(0.8)


def _end_of_commit(s, trace, count=1, tmo=60):
    """Wait for the end of the commit, and fail when it never comes (wait_until only returns False)."""
    assert wait_until(s, lambda: _trace_text(trace).count(COMMIT_ENDS) >= count, tmo, what="the end of the commit"), \
        "the commit never ended:\n" + _trace_text(trace)[-400:]
    s._drain(0.8)


def _wait_title(s, tmo, what):
    assert wait_until(s, lambda: TITLE in _screen_whole(s), tmo, what=what), what + " never came:\n" + _screen_whole(s)


# ---- file by file: y waits for its own file -----------------------------------------------------------
# guards: the gate of an item covers that item's section (mutation: the summary's section counted instead)
def test_v33b_each_y_waits_for_its_own_section(tmp_path):
    ws = tmp_path / "ws"
    hook = ("#!/bin/sh\nprintf 'int  x ;\\n' > t.c\nfor i in $(seq 1 %d); do echo \"int u$i;\"; done > u.c\n"
            "git add t.c u.c\n" % MANY)
    _hooks(ws, {"pre-commit": hook})
    seen = {}

    def steps(s, trace):
        s.key("f", delay=1.0)
        _wait_each(s, trace, 1)                     # t.c: short, on the screen whole
        s.key("y", delay=1.0)
        _wait_each(s, trace, 2)                     # u.c: taller than the box
        s.key("y", delay=1.0)
        seen["trace"] = _trace_text(trace)
        seen["u_early"] = (ws / "u.c").read_text()
        s.key("\033", delay=1.0)                    # stop asking: u.c is no
        _end_of_commit(s, trace)

    _hook_session(tmp_path, ws, RUN_TWO, steps)
    assert "box review-hook-each key=Y refused" in seen["trace"], \
        "y on a file whose diff was not on the screen was taken:\n" + seen["trace"][-600:]
    assert (ws / "u.c").read_text() != MANY_U, "a file was applied by a y typed before its diff was shown"
    assert (ws / "t.c").read_text() == FORMATTED_T, "the y on the shown file was not applied"


# guards: an item too long to show is never asked about in file by file (mutation: askable ignores too_long)
def test_v33b_too_long_item_is_not_asked_file_by_file(tmp_path):
    ws = tmp_path / "ws"
    hook = ("#!/bin/sh\nprintf 'int  x ;\\n' > t.c\n"
            "awk 'BEGIN{ s=\"\"; for(i=0;i<50000;i++) s=s \"y\"; print s }' > big.c\ngit add t.c big.c\n")
    _hooks(ws, {"pre-commit": hook})

    def steps(s, trace):
        s.key("f", delay=1.0)
        assert wait_until(s, lambda: _each_boxes(trace) > 0 or "changeset commit end" in _trace_text(trace), 30,
                          what="the first box or the end"), _trace_text(trace)[-400:]
        for _ in range(4):
            if "changeset commit end" in _trace_text(trace):
                break
            _page_to_open(s, hint=EACH_OPEN_HINT)
            n = _each_boxes(trace)
            s.key("y", delay=1.5)
            assert wait_until(s, lambda: _each_boxes(trace) > n or "changeset commit end" in _trace_text(trace), 30,
                       what="the next box or the end")
        _end_of_commit(s, trace)

    trace = _hook_session(tmp_path, ws, RUN_EDIT, steps)
    assert not (ws / "big.c").exists(), "file by file asked about, and wrote, an item too long to show:\n" + trace[-600:]
    assert trace.count(EACH_OPEN_TRACE) == 1, "file by file opened a box for an item it must not ask about"
    assert (ws / "t.c").read_text() == FORMATTED_T


# ---- an unlisted tracked file -------------------------------------------------------------------------
UNLISTED_HOOK = "#!/bin/sh\nprintf 'int  x ;\\n' > t.c\nprintf 'int  u9 ;\\n' > u.c\ngit add t.c u.c\n"


def _each_yes_all(s, trace, boxes):
    s.key("f", delay=1.0)
    for k in range(1, boxes + 1):
        _wait_each(s, trace, k)
        s.key("y", delay=1.0)
    _end_of_commit(s, trace)


# guards: an unlisted file is applied by its own y only while it still holds HEAD's bytes (mutation: check dropped)
def test_v33b_unlisted_file_with_the_users_edits_is_refused_by_its_y(tmp_path):
    ws = tmp_path / "ws"
    _hooks(ws, {"pre-commit": UNLISTED_HOOK})
    (ws / "u.c").write_text("int u_users_work;\n")          # uncommitted work of the user's, not in the review
    head = _head(ws, tmp_path)
    trace = _hook_session(tmp_path, ws, RUN_EDIT, lambda s, tr: _each_yes_all(s, tr, 2))
    assert (ws / "u.c").read_text() == "int u_users_work;\n", "the user's uncommitted work was overwritten:\n" + trace[-600:]
    assert _head(ws, tmp_path) == head, "a commit was made though the apply was refused"
    assert (ws / "t.c").read_text() == "int x;\n", "the apply was not all or none"


# guards the positive half: an unlisted clean file is applied by its own y
def test_v33b_unlisted_clean_file_is_applied_by_its_own_y(tmp_path):
    ws = tmp_path / "ws"
    _hooks(ws, {"pre-commit": UNLISTED_HOOK})
    trace = _hook_session(tmp_path, ws, RUN_EDIT, lambda s, tr: _each_yes_all(s, tr, 2))
    assert (ws / "u.c").read_text() == "int  u9 ;\n", "the unlisted file's own y did not apply it:\n" + trace[-600:]
    assert (ws / "t.c").read_text() == FORMATTED_T


# guards: what c leaves out of the commit is left alone by the apply too (mutation: the listed row counts)
LEFT_OUT_HOOK = "#!/bin/sh\nprintf 'int  x ;\\n' > t.c\nprintf 'int  w9 ;\\n' > w.c\ngit add t.c\n"


def test_v33b_a_file_the_commit_leaves_out_is_not_applied(tmp_path):
    ws = tmp_path / "ws"
    _hooks(ws, {"pre-commit": LEFT_OUT_HOOK})
    (ws / "w.c").write_text("int w_users_work;\n")          # untracked before the run: c leaves it out
    command = "printf 'int x;\\n' > t.c && printf 'int w_run;\\n' > w.c && echo ok"

    def apply_all(s, trace):
        s.key(KEY_APPLY, delay=1.0)
        _end_of_commit(s, trace)

    trace = _hook_session(tmp_path, ws, command, apply_all, cols=160, rows=40)
    assert (ws / "t.c").read_text() == FORMATTED_T, "the hooks' change of the committed file:\n" + trace[-900:]
    assert (ws / "w.c").read_text() == "int w_run;\n", "a file left out of the commit was written:\n" + trace[-900:]


# ---- type-ahead (the paint owner) -----------------------------------------------------------------
# guards: a key typed while the hooks run, before the box opens, answers nothing.  A guard only: the first-settle
# mutation leaves it green, because a key typed during the run does not reach the box at all.
def test_v33b_typeahead_a_before_the_box_answers_nothing(tmp_path):
    ws = tmp_path / "ws"
    # The hook's own sleep keeps the box from opening while the row types: the room the hook runs in shows it
    # no file the row could make, so there is no gate to hold it at.
    _hooks(ws, {"pre-commit": "#!/bin/sh\nsleep 3\nprintf 'int  x ;\\n' > t.c\ngit add t.c\n"})
    env, trace = _env(tmp_path, RUN_EDIT)
    head = _head(ws, tmp_path)
    with WpeSession(str(ws), ORIG, filename="t.c", env_extra=env, cols=80, rows=24) as s:
        _open_review(s, trace)
        s.key("c", delay=1.2)
        s.key("\r", delay=0.3)
        s.key("a", delay=0.2)                       # typed while the hooks run
        s._drain(1.0)
        _wait_title(s, 60, "the hooks' question")
        s._drain(1.5)
        still = TITLE in _screen_whole(s)
        text = (ws / "t.c").read_text()
        s.key("\033", delay=1.0)
        _end_of_commit(s, trace)
        s.key("a", delay=0.5)
    assert still, "the question closed by itself: a key typed before it answered it:\n" + _trace_text(trace)[-600:]
    assert text == "int x;\n", "a key typed before the box opened applied the hooks' change"
    assert _head(ws, tmp_path) == head


# guards: each file of file by file is a new question (mutation: first settle skipped)
def test_v33b_f_and_y_typed_at_once_answer_only_f(tmp_path):
    ws = tmp_path / "ws"
    _hooks(ws, {"pre-commit": "#!/bin/sh\nprintf 'int  x ;\\n' > t.c\ngit add t.c\n"})
    seen = {}

    def steps(s, trace):
        s.key("fy", delay=0.5)                  # in one piece: neither letter is an answer
        assert wait_until(s, lambda: IN_ONE_PIECE in _trace_text(trace), 20, what="the piece to be dropped")
        s._drain(1.5)
        assert _each_boxes(trace) == 0, "an f that came with a y opened the files:\n" + _trace_text(trace)[-400:]
        s.key("f", delay=0.0)
        assert wait_until(s, lambda: _each_boxes(trace) >= 1, 30, what="the first file"), _trace_text(trace)[-400:]
        s.key("y", delay=1.5)                   # at once behind the f: before the file's own second is over
        seen["text"] = (ws / "t.c").read_text()
        seen["open"] = "apply this file" in _screen_whole(s)
        s.key("\033", delay=1.0)
        _end_of_commit(s, trace)

    trace = _hook_session(tmp_path, ws, RUN_EDIT, steps, more={KEEP_ANSWER_SILENCE: "1"})
    assert seen["open"], "the file's box closed: the y typed with f answered it:\n" + trace[-600:]
    assert seen["text"] == "int x;\n" and (ws / "t.c").read_text() == "int x;\n", "the y typed with f applied the file"


# ---- one bad path still stops all, when it turns bad while the question waits ---------------------------
# guards the all-or-none half of section 3.5 that the renamed one-bad-path row no longer covers (a guard: with
# the plan's refusal removed the write owner's own look still refuses the link)
def test_v33b_a_path_made_bad_while_asked_stops_all(tmp_path):
    ws = tmp_path / "ws"
    outside = tmp_path / "outside"
    outside.mkdir()
    hook = "#!/bin/sh\nprintf 'int  x ;\\n' > t.c\nmkdir -p gen\nprintf 'int g;\\n' > gen/ok.c\ngit add t.c gen\n"
    _hooks(ws, {"pre-commit": hook})

    def steps(s, trace):
        (ws / "gen").symlink_to(outside)            # the user makes gen a link while the box is up
        _page_to_open(s)
        s.key("a", delay=1.0)
        _end_of_commit(s, trace)

    trace = _hook_session(tmp_path, ws, RUN_EDIT, steps)
    assert not os.listdir(str(outside)), "a file was written through a link made while the question waited"
    assert (ws / "t.c").read_text() == "int x;\n", "the plan was not all or none:\n" + trace[-600:]


# guards the plan's second judge: a nested repository made while the question waits stops all
# (mutation: the plan's refusal of a chosen item that turned bad removed; the write owner does not see this one)
def test_v33b_a_nested_repository_made_while_asked_stops_all(tmp_path):
    ws = tmp_path / "ws"
    hook = "#!/bin/sh\nprintf 'int  x ;\\n' > t.c\nmkdir -p gen\nprintf 'int g;\\n' > gen/ok.c\ngit add t.c gen\n"
    _hooks(ws, {"pre-commit": hook})

    def steps(s, trace):
        (ws / "gen" / ".git").mkdir(parents=True)  # the user makes gen a repository of its own meanwhile
        _page_to_open(s)
        s.key("a", delay=1.0)
        _end_of_commit(s, trace)

    trace = _hook_session(tmp_path, ws, RUN_EDIT, steps)
    assert not (ws / "gen" / "ok.c").exists(), "a file was written into a repository made while the question waited"
    assert (ws / "t.c").read_text() == "int x;\n", "the plan was not all or none:\n" + trace[-600:]


# ---- the write box: Enter is gated like y ------------------------------------------------------------------
# guards: Enter in a box whose y writes waits for the rows (mutation: Enter taken before the rows were shown)
def test_v33b_write_box_enter_waits_for_the_diff(tmp_path):
    seen = {}

    def steps(s):
        # A question that opened by itself takes no Enter until a key that moves in it was
        # pressed; after one, the Enter is the box's to refuse while the diff is not all shown.
        s.key("\033[6~", delay=0.5)
        s.key("\r", delay=1.0)
        seen["early"] = callers._btrace(tmp_path)
        seen["disk"] = (tmp_path / "t.c").read_text()
        s.key("n", delay=1.0)
        assert wait_until(s, lambda: "agent deny write_file t.c" in callers._btrace(tmp_path), 30, what="the deny"), \
            callers._btrace(tmp_path)[-400:]

    callers._write_session(tmp_path, steps)
    assert seen["disk"] == callers.OLD, "Enter wrote the file before its diff was shown"
    assert "refused" in seen["early"].split(callers.WRITE_BOX_OPEN)[-1], seen["early"][-400:]


# ---- hostile content ----------------------------------------------------------------------------------------
HOSTILE_HOOK = r"""#!/bin/sh
printf 'int  x ;\n' > t.c
printf 'a\033]0;PWNEDBODY\007b\033[2Jc\302\2332Jd\377\376e\r\tf\n' > h.c
printf 'int p;\n' > "$(printf 'e\033]0;PWNEDPATH\007.c')"
printf 'int q;\n' > "$(printf 'n\nl.c')"
printf 'int r;\n' > "$(printf 'c1\302\2332Jx.c')"
printf 'int s;\n' > "$(printf 'inv\377.c')"
awk 'BEGIN{ s=""; for(i=0;i<1048576;i++) s=s "z"; print s }' > mega.c
awk 'BEGIN{ s=""; for(i=0;i<75;i++) s=s "w"; print s "\344\270\255END" }' > wide.c
git add -A .
printf 'HOOKSAID\302\2333J\n'
"""


def _no_raw(raw):
    """The hostile sequences never reached the terminal as bytes (2J: a body or a path; 3J: what the hook printed)."""
    bad = [b"PWNEDBODY\x07", b"PWNEDPATH\x07", b"\x1b]0;PWNED", b"\xc2\x9b2J", b"\xff\xfe", b"\xc2\x9b3J"]
    return [b for b in bad if b in raw]


def test_v33b_hostile_content_never_reaches_the_terminal_and_is_not_applied_unseen(tmp_path):
    ws = tmp_path / "ws"
    _hooks(ws, {"pre-commit": HOSTILE_HOOK})
    env, trace = _env(tmp_path, RUN_EDIT)
    with WpeSession(str(ws), ORIG, filename="t.c", env_extra=env, cols=80, rows=24) as s:
        _open_review(s, trace)
        _press_c(s)
        _wait_title(s, 90, "the hooks' question")
        s._drain(1.0)
        s.key("a", delay=1.0)
        early = (ws / "t.c").read_text()
        for _ in range(400):
            if OPEN_HINT in _screen_whole(s):
                break
            s.key(PGDN, delay=0.05)
        s._drain(1.0)
        opened = OPEN_HINT in _screen_whole(s)
        if opened:
            s.key("a", delay=1.0)
        else:
            s.key("\033", delay=1.0)
        _end_of_commit(s, trace, tmo=90)
        assert s.alive(), "the editor died"
        raw = bytes(s.raw)
        s.key("a", delay=0.5)
    assert early == "int x;\n", "a was taken before the hostile view was shown"
    assert not _no_raw(raw), "hostile bytes reached the terminal: %r" % _no_raw(raw)
    names = os.listdir(str(ws))
    assert not [n for n in names if any(ord(ch) < 32 for ch in n)], "a name with a control byte was written: %r" % names
    assert not (ws / "mega.c").exists(), "an item too long to show was written"
    assert opened, "the gate never opened over the hostile view"


# ---- what the diff maker does not show ----------------------------------------------------------------------
BIG_LINES = 4001
BIG_T = "".join("int v%d;\n" % i for i in range(1, BIG_LINES + 1))


def _view_lines(trace):
    found = re.findall(r"changeset hook view lines=(\d+)", trace)
    return int(found[-1]) if found else -1


# guards P-2 and 2.5 item 3: a file over the diff maker's line bound is shown whole or never applied
def test_v33b_a_file_over_4000_lines_is_shown_or_not_applied(tmp_path):
    ws = tmp_path / "ws"
    hook = ("#!/bin/sh\ni=1\nwhile [ $i -le %d ]; do echo \"int v$i;\"; i=$((i+1)); done > t.c\n"
            "printf 'int  s ;\\n' > s.c\ngit add t.c s.c\n" % BIG_LINES)    # s.c: an item `a` can apply, so the key is offered
    _hooks(ws, {"pre-commit": hook})
    seen = {}

    def steps(s, trace):
        _page_to_open(s)
        seen["screen"] = _screen_whole(s)
        s.key("a", delay=1.0)
        _end_of_commit(s, trace)

    trace = _hook_session(tmp_path, ws, RUN_EDIT, steps)
    written = (ws / "t.c").read_text() == BIG_T
    assert not written or _view_lines(trace) > BIG_LINES, \
        "a %d-line change was applied after a view of %d lines:\n%s" % (BIG_LINES, _view_lines(trace), seen["screen"])
    assert (ws / "s.c").read_text() == FORMATTED_S, "the item that could be shown was not applied by a:\n" + trace[-600:]


# guards P-3: a change of the last newline alone is a change the box shows, or it is not applied
def test_v33b_a_dropped_final_newline_is_shown_or_not_applied(tmp_path):
    ws = tmp_path / "ws"
    _hooks(ws, {"pre-commit": "#!/bin/sh\nprintf 'int x;' > t.c\ngit add t.c\n"})
    seen = {}

    def steps(s, trace):
        _page_to_open(s)
        seen["screen"] = _screen_whole(s)
        s.key("a", delay=1.0)
        _end_of_commit(s, trace)

    _hook_session(tmp_path, ws, RUN_EDIT, steps)
    rows = [r for r in seen["screen"].splitlines() if "t.c" in r]
    shows_change = not any(re.search(r"M t\.c\s+\+0 -0", r) for r in rows)
    shows_no_newline = "No newline at end of file" in seen["screen"]
    assert (ws / "t.c").read_text() == "int x;\n" or shows_change, \
        "the final newline was removed by a change the box showed as +0 -0:\n" + seen["screen"]
    assert shows_no_newline, \
        "the box does not show 'No newline at end of file' for a dropped final newline:\n" + seen["screen"]


# ---- many items too long to show: the head of each is laid out without relaying the whole box per line -------
TOO_LONG_ITEMS = 400
BOX_OPENS_WITHIN_S = 60             # a box over hundreds of items or thousands of files opens within this (it took 4 s)


def test_v33b_many_too_long_items_open_the_box_in_time(tmp_path):
    ws = tmp_path / "ws"
    hook = ("#!/bin/sh\nmkdir -p gen\ni=1\nwhile [ $i -le %d ]; do seq 1 401 > gen/f$i.c; i=$((i+1)); done\n"
            "git add gen\n" % TOO_LONG_ITEMS)
    _hooks(ws, {"pre-commit": hook})
    env, trace = _env(tmp_path, RUN_EDIT)
    with WpeSession(str(ws), ORIG, filename="t.c", env_extra=env, cols=80, rows=24) as s:
        _open_review(s, trace)
        _press_c(s)
        _wait_title(s, BOX_OPENS_WITHIN_S, "the hooks' question over many long items")
        s._drain(1.0)
        s.key("\033", delay=1.0)
        _end_of_commit(s, trace, tmo=160)
        s.key("a", delay=0.5)
    assert not (ws / "gen").exists()


# ---- 10 000 files ------------------------------------------------------------------------------------------------
TEN_K = 10000


def test_v33b_ten_thousand_files_open_the_box_and_esc_commits_nothing(tmp_path):
    ws = tmp_path / "ws"
    hook = ("#!/bin/sh\nmkdir -p gen\ni=1\nwhile [ $i -le %d ]; do echo \"int g$i;\" > gen/f$i.c; i=$((i+1)); done\n"
            "git add gen\n" % TEN_K)
    _hooks(ws, {"pre-commit": hook})
    env, trace = _env(tmp_path, RUN_EDIT)
    head = _head(ws, tmp_path)
    with WpeSession(str(ws), ORIG, filename="t.c", env_extra=env, cols=80, rows=24) as s:
        _open_review(s, trace)
        _press_c(s)
        _wait_title(s, BOX_OPENS_WITHIN_S, "the hooks' question over 10000 files")
        s._drain(1.0)
        s.key("a", delay=1.0)
        s.key("\033", delay=1.0)
        _end_of_commit(s, trace, tmo=160)
        assert s.alive()
        s.key("a", delay=0.5)
    tr = _trace_text(trace)
    assert "key=A refused" in tr, "a over 10000 unshown files was not refused"
    assert _head(ws, tmp_path) == head, "Esc made a commit"
    assert not (ws / "gen").exists(), "a file of the 10000 was written"


# ---- R2-13: a rebuilt review with no rows reads no answer -----------------------------------------------------
# guards: the review loop ends on an empty round (mutation: the empty round's return removed, so an answer is read)
def test_v33b_an_empty_rebuilt_review_reads_no_answer(tmp_path):
    ws = tmp_path / "ws"
    _repo(ws)
    seen = {}

    def undo_then_c(s, trace):
        s.key("c", delay=1.2)                       # the message prompt is open
        (ws / "t.c").write_text(SEED)               # the user undoes the run's file meanwhile
        s.key("\r", delay=1.2)
        assert wait_until(s, lambda: "changeset empty" in _trace_text(trace), 60, what="the empty review"), \
            _trace_text(trace)[-400:]
        s._drain(1.0)
        s.key("r", delay=1.0)                       # no answer is read: r is never "revert all" here
        s._drain(1.5)
        seen["trace"] = _trace_text(trace)

    _session(tmp_path, ws, RUN_EDIT, undo_then_c)
    after = seen["trace"].split("changeset empty")[-1]
    assert "changeset revert all" not in after and "changeset keep all" not in after, \
        "the empty review read an answer:\n" + after[-400:]


# ---- trailing blanks on a changed line ------------------------------------------------------------------------
# guards P-3: the box pads every row, so a blank at the end of a changed line is said in words
def test_d185d_trailing_blanks_on_a_changed_line_are_marked(tmp_path):
    ws = tmp_path / "ws"
    _hooks(ws, {"pre-commit": "#!/bin/sh\nprintf 'int x; \\n' > t.c\ngit add t.c\n"})
    seen = {}

    def steps(s, trace):
        _page_to_open(s)
        seen["screen"] = _screen_whole(s)
        s.key("\033", delay=1.0)
        _end_of_commit(s, trace)

    _hook_session(tmp_path, ws, RUN_EDIT, steps)
    rows = [r for r in seen["screen"].splitlines() if "+int x;" in r]
    assert rows and all("[trailing blanks]" in r for r in rows), \
        "a changed line that ends in a blank is shown like the one that does not:\n" + seen["screen"]
    assert not [r for r in seen["screen"].splitlines() if "-int x;" in r and "[trailing blanks]" in r], \
        "a line without trailing blanks was marked:\n" + seen["screen"]


# ---- F9: names the box can only show as an escape ---------------------------------------------------------
NAMES_HOOK = r"""#!/bin/sh
printf 'int  x ;\n' > t.c
printf 'int r;\n' > "$(printf 'c1\302\2332Jx.c')"
printf 'int s;\n' > "$(printf 'inv\377.c')"
git add -A .
"""


# guards the path owner: a name with a C1 control or invalid UTF-8 is refused in the apply plan, never written
def test_d185d_a_name_with_a_c1_control_or_invalid_utf8_is_not_applied(tmp_path):
    ws = tmp_path / "ws"
    _hooks(ws, {"pre-commit": NAMES_HOOK})
    seen = {}

    def steps(s, trace):
        seen["first"] = _screen_whole(s)
        _page_to_open(s)
        s.key("a", delay=1.0)
        _end_of_commit(s, trace)

    trace = _hook_session(tmp_path, ws, RUN_EDIT, steps)
    names = os.listdir(os.fsencode(str(ws)))
    assert not [n for n in names if b"\xc2\x9b" in n or b"\xff" in n], "a name with a C1 control or bad UTF-8 was written: %r" % names
    assert (ws / "t.c").read_text() == FORMATTED_T, "the file with a plain name was not applied:\n" + trace[-600:]
    assert "the name has a control character" in seen["first"], seen["first"]
    assert "the name is not valid UTF-8" in seen["first"], seen["first"]


# ---- F7: no memory to show the question, nothing is allowed ----------------------------------------------------
NO_ROWS_HOOK = "ai-hook-box-no-rows:1"
NO_ROWS_WRITE = "ai-write-box-no-rows:1"

# ---- F-B: a row of a write box lost to allocation failure is not shown, the write is denied --------------------
DIFF_ROW_LOST = "ai-diff-row-lost:1"


# guards the fail-closed answer of the hooks' question (mutation: the old answer, commit without, restored)
def test_d185d_a_hooks_question_with_no_memory_commits_nothing(tmp_path):
    ws = tmp_path / "ws"
    _hooks(ws, {"pre-commit": "#!/bin/sh\nprintf 'int  x ;\\n' > t.c\ngit add t.c\n"})
    env, trace = _env(tmp_path, RUN_EDIT, {"XWPE_TEST_FAULT": NO_ROWS_HOOK})
    head = _head(ws, tmp_path)
    with WpeSession(str(ws), ORIG, filename="t.c", env_extra=env, cols=80, rows=24) as s:
        _open_review(s, trace)
        _press_c(s)
        assert wait_until(s, lambda: "changeset hook view has no memory" in _trace_text(trace), 60,
                          what="the refusal"), _trace_text(trace)[-500:]
        s._drain(1.5)
        s.key("a", delay=0.5)
        shown = _screen_whole(s)
    assert _head(ws, tmp_path) == head, "a commit was made without the question:\n" + _trace_text(trace)[-500:]
    assert (ws / "t.c").read_text() == "int x;\n", "a file was written"
    assert "changeset not committed" in _trace_text(trace).split("changeset hook view has no memory")[-1], \
        _trace_text(trace)[-500:]


# guards the fail-closed answer of the write box: a write the editor has no room to show is not allowed
def test_d185d_a_write_box_with_no_memory_denies_the_write(tmp_path):
    env = callers._agent_env(tmp_path, callers.WRITE_REPLY)
    env["XWPE_TEST_FAULT"] = NO_ROWS_WRITE
    with WpeSession(str(tmp_path), callers.OLD, env_extra=env, filename="t.c") as s:
        s.key(ALT.AI)
        s.key("g")
        s._drain(0.5)
        s.key("write t.c")
        s.key("\r", delay=0.8)
        assert wait_until(s, lambda: "agent write box has no memory" in callers._btrace(tmp_path), 30,
                          what="the refusal"), callers._btrace(tmp_path)[-500:]
        s._drain(1.0)
        assert wait_until(s, lambda: "agent deny write_file" in callers._btrace(tmp_path) or
                          "agent done" in callers._btrace(tmp_path), 30, what="the turn to go on"), \
            callers._btrace(tmp_path)[-500:]
        screen = "\n".join(s.display())
    assert (tmp_path / "t.c").read_text() == callers.OLD, "the file was written though its box could not be built"
    assert callers.WRITE_BOX_OPEN not in callers._btrace(tmp_path), "a box was opened with no rows"
    assert "no memory left to show" in screen, screen


# ---- F-B: a row of a write box lost to allocation failure is not shown, the write is denied --------------------
# guards the fail-closed answer of the write box when a row is lost: the write is denied
def test_fb_a_write_box_with_a_lost_row_denies_the_write(tmp_path):
    env = callers._agent_env(tmp_path, callers.WRITE_REPLY)
    env["XWPE_TEST_FAULT"] = DIFF_ROW_LOST
    with WpeSession(str(tmp_path), callers.OLD, env_extra=env, filename="t.c") as s:
        s.key(ALT.AI)
        s.key("g")
        s._drain(0.5)
        s.key("write t.c")
        s.key("\r", delay=0.8)
        assert wait_until(s, lambda: "agent write box lost a row" in callers._btrace(tmp_path), 30,
                          what="the refusal"), callers._btrace(tmp_path)[-500:]
        s._drain(1.0)
        assert wait_until(s, lambda: "agent deny write_file" in callers._btrace(tmp_path) or
                          "agent done" in callers._btrace(tmp_path), 30, what="the turn to go on"), \
            callers._btrace(tmp_path)[-500:]
        screen = "\n".join(s.display())
    assert (tmp_path / "t.c").read_text() == callers.OLD, "the file was written though a diff row was lost"
    assert callers.WRITE_BOX_OPEN not in callers._btrace(tmp_path), "a box was opened with a lost row"
    assert "not written: a row of the diff could not be built" in screen, screen


# ---- F6: a row of a box is the box's text, whole however long ---------------------------------------------------
SEGMENTS = 17                       # 17 folders of 120 bytes: a path of about 2100 bytes
TOOL_SEGMENTS = 8                   # a path of about 1000 bytes: what a tool line of the assistant can carry
SEGMENT = "d" * 120
TAIL_FILE = "ENDMARK.c"
LAND_TAIL = "LANDTAIL"


def _long_rel(segments=SEGMENTS):
    """A path below the current folder of @segments folders of 120 bytes, ending in ENDMARK.c."""
    return "/".join("%s%d" % (SEGMENT, i) for i in range(segments)) + "/" + TAIL_FILE


PIECE = 4


def _has_tail(screen, needle):
    """Is the end of a long path on the screen?  The box wraps a row anywhere, so the needle may be split by a
    row break: then one side of the break, at least half of it, is still there whole."""
    return needle in screen or needle[:PIECE] in screen or needle[-PIECE:] in screen


def _page_to_text(s, needle):
    """Page down the open box until the end of a long path (@needle) is on the screen; whether it was."""
    for _ in range(PAGES_MAX):
        if _has_tail(_screen_whole(s), needle):
            return True
        s.key(PGDN, delay=0.3)
    return _has_tail(_screen_whole(s), needle)


def _box_session(tmp_path, reply, steps, prompt="write it", policy="ask"):
    """Ask the assistant (its reply is @reply), wait for the box, call @steps(s); the editor's trace."""
    env = callers._agent_env(tmp_path, reply, policy)
    with WpeSession(str(tmp_path), callers.OLD, env_extra=env, filename="t.c") as s:
        s.key(ALT.AI)
        s.key("g")
        s._drain(0.5)
        s.key(prompt)
        s.key("\r", delay=0.8)
        wait_box_keys(s, tmp_path / "b.trace", callers.WRITE_BOX_SETTLED)
        s._drain(0.8)
        steps(s)
    return callers._btrace(tmp_path)


def _deny_and_wait(s, tmp_path):
    s.key("n", delay=0.8)
    assert callers._wait_btrace(s, tmp_path, "agent deny"), callers._btrace(tmp_path)[-400:]


def _land_dir(tmp_path):
    """A folder outside the workspace whose path is about 2100 bytes, ending in LANDTAIL, with a link to it."""
    out = tmp_path.parent / (tmp_path.name + "-out")
    deep = out
    for i in range(SEGMENTS - 1):
        deep = deep / ("%s%d" % (SEGMENT, i))
    deep = deep / LAND_TAIL
    deep.mkdir(parents=True)
    (tmp_path / "ln").symlink_to(deep)
    return deep


def _write_reply(path):
    return "TOOL write_file %s\n%s@@END@@TURN@@DONE tried" % (path, callers.BIG_FILE)


# guards the write box of a file inside the workspace: its path is a row, and the title says no more than the box holds
def test_d185d_f6_the_write_box_of_a_long_path_shows_the_whole_path(tmp_path):
    seen = {}

    def steps(s):
        seen["tail"] = _page_to_text(s, TAIL_FILE)
        seen["screen"] = _screen_whole(s)
        _deny_and_wait(s, tmp_path)

    _box_session(tmp_path, _write_reply(_long_rel(TOOL_SEGMENTS)), steps)
    assert seen["tail"], "the end of the path is on no page of the write box (cut):\n" + seen["screen"]


# guards the mark row of a write beyond the workspace: the path of the longest tool line is whole on it
# (a guard: a tool line carries about 1100 bytes, less than the 1400 the row used to hold)
def test_d185d_f6_the_mark_row_of_a_long_path_is_whole(tmp_path):
    seen = {}
    outside = str(tmp_path.parent / (tmp_path.name + "-nowhere")) + "/" + _long_rel(TOOL_SEGMENTS - 1)

    def steps(s):
        seen["head"] = "outside the workspace" in _screen_whole(s)
        seen["tail"] = _page_to_text(s, TAIL_FILE)
        seen["screen"] = _screen_whole(s)
        _deny_and_wait(s, tmp_path)

    _box_session(tmp_path, _write_reply(outside), steps)
    assert seen["head"], "the write is not marked as outside the workspace:\n" + seen["screen"]
    assert seen["tail"], "the end of the path is on no page of the marked write box (cut):\n" + seen["screen"]


# guards the row that says where a link leads (a place of 2100 bytes, past the 1200 the clause used to hold)
def test_d185d_f6_the_landing_row_of_a_long_place_is_whole(tmp_path):
    _land_dir(tmp_path)
    seen = {}

    def steps(s):
        seen["tail"] = _page_to_text(s, LAND_TAIL)
        seen["screen"] = _screen_whole(s)
        _deny_and_wait(s, tmp_path)

    _box_session(tmp_path, _write_reply("ln/x.c"), steps)
    assert seen["tail"], "the end of the place the link leads to is on no page of the write box (cut):\n" + seen["screen"]


# guards the scope box of a read through a link to a place of 2100 bytes: the box names the place whole (a guard:
# the scope box already shows the resolved path of a read, so its landing row is rarely the only place that holds it)
def test_d185d_f6_the_scope_box_landing_row_of_a_long_place_is_whole(tmp_path):
    _land_dir(tmp_path)
    seen = {}

    def steps(s):
        seen["tail"] = _page_to_text(s, LAND_TAIL)
        seen["screen"] = _screen_whole(s)
        s.key("n", delay=0.8)

    _box_session(tmp_path, "TOOL read_file ln/x.c@@TURN@@DONE looked", steps, prompt="read it")
    assert seen["tail"], "the end of the place the link leads to is on no page of the scope box (cut):\n" + seen["screen"]


# guards the path row of a file with two names (the warning's own row held 1400 bytes; a tool line carries less,
# so this is a guard of the row the box now owns)
def test_d185d_f6_the_path_row_of_a_linked_file_is_whole(tmp_path):
    deep = tmp_path.joinpath(*["%s%d" % (SEGMENT, i) for i in range(TOOL_SEGMENTS)])
    deep.mkdir(parents=True)
    other = tmp_path.parent / (tmp_path.name + "-other")
    other.write_text("planted\n")
    os.link(str(other), str(deep / TAIL_FILE))
    seen = {}

    def steps(s):
        seen["names"] = "names on disk" in _screen_whole(s)
        seen["tail"] = _page_to_text(s, TAIL_FILE)
        seen["screen"] = _screen_whole(s)
        _deny_and_wait(s, tmp_path)

    _box_session(tmp_path, _write_reply(_long_rel(TOOL_SEGMENTS)), steps)
    assert seen["names"], "no warning for a file with two names:\n" + seen["screen"]
    assert seen["tail"], "the end of the path is on no page of the linked-file box (cut):\n" + seen["screen"]


PLAN_REPLY_FMT = "PROPOSE %s\nint f;\n@@END\n@@PLAN-DONE one\n"


# guards the row of the Multi-file plan (it held 600 bytes and ended in "...")
def test_d185d_f6_the_plan_row_of_a_long_path_is_whole(tmp_path):
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock", "XWPE_AI_MOCK_REPLY": PLAN_REPLY_FMT % _long_rel(),
           "XWPE_AI_TRACE": str(tmp_path / "b.trace")}
    with WpeSession(str(tmp_path), callers.OLD, env_extra=env, filename="t.c", rows=24) as s:
        s.key(ALT.AI)
        s.key("f")
        s._drain(0.5)
        s.key("add one file")
        s.key("\r", delay=0.8)
        assert wait_until(s, lambda: callers.BOX_TITLE in _screen_whole(s), 30, what="the plan box"), _screen_whole(s)
        s._drain(0.5)
        tail = _page_to_text(s, TAIL_FILE)
        screen = _screen_whole(s)
        s.key("q", delay=0.8)
    assert tail, "the end of the path is on no page of the plan box (cut):\n" + screen


# ---- a Revert leaves its window saved -------------------------------------------------------------------------
def _recovery_files(ws):
    return sorted(n for n in os.listdir(str(ws)) if "ESV" in n)


# guards 3.3c: the bytes a revert puts back are the file's own, so the window counts as saved
# (mutation: the revert's reload leaves the window modified)
def test_d185d_a_revert_leaves_its_window_saved(tmp_path):
    ws = tmp_path / "ws"
    _hooks(ws, {"pre-commit": FORMAT_T})
    env, trace = d185_env(tmp_path, [RUN_EDIT, RUN_EDIT])
    with WpeSession(str(ws), ORIG, env_extra=env, cols=160, rows=40) as s:
        d185_open_review(s, trace, "run it", 1)
        s.key("r", delay=1.5)                                       # revert all: t.c is back to its old bytes
        assert wait_until(s, lambda: "changeset revert all" in _trace_text(trace), 30, what="the revert"), \
            _trace_text(trace)[-400:]
        s._drain(1.0)
        d185_open_review(s, trace, "again", 2)
        _press_c(s)
        _answer_the_question(s, trace, KEY_APPLY)
        _end_of_commit(s, trace)
        shown = _screen(s)                      # the commit ended the review: a key now would be a letter in t.c
    text = _trace_text(trace)
    assert text.count("changeset commit applied hook changes") == 1, \
        "the second c did not apply the hooks' change:\n" + shown[-800:]
    assert "unsaved" not in shown, shown[-800:]
    assert not _recovery_files(ws), "the editor wrote a recovery file of a window that holds its file's own bytes: %s" % _recovery_files(ws)
