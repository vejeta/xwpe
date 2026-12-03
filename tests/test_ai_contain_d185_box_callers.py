"""The other users of the one box: the write confirmation, the read scope box, the plan box, and a resize.

Each of them asks a question that writes or grants something, and each takes its key that does so only
after the rows it covers were on the screen; its keys that write nothing answer at any time.  Rows assert on
the disk and on the editor's trace (`box diff-box key=Y refused`), never on the screen alone.
"""
import re

import pytest
from host_tools import needs
from contain_support import must_have_sandbox
from wpe_driver import WpeSession, ALT, wait_screen, wait_until
from test_ai_changeset import _ai_build
from test_ai_contain_round13 import _hooks
from test_ai_contain_d185_box import (_hook_session, _screen_whole, _page_to_open, _finish, PGDN, OPEN_HINT, RUN_EDIT,
                                      MANY, _many_lines_hook, PAGES_MAX)

pytestmark = [
    pytest.mark.skipif(not _ai_build(), reason="wpe built without --enable-ai"),
    pytest.mark.skipif(must_have_sandbox() is not None, reason=must_have_sandbox() or ""),
    needs("git"),
]

NAMES = 40
OLD = "int main(void){return 0;}\n"
BIG_FILE = "".join("int v%d;\n" % i for i in range(60))
WRITE_REPLY = "TOOL write_file t.c\n" + BIG_FILE + "@@END@@TURN@@DONE wrote it"
WRITE_BOX_OPEN = "box diff-box open"
OPEN_WRITE_HINT = "y allow"
SCOPE_SEGMENT = "d" * 120
SCOPE_SEGMENTS = 5
SCOPE_ROWS = 14               # a box of 6 body rows: the path is taller
SCOPE_TAIL = "ENDMARK"
PLAN_FILES = 20
APPLY_ALL_HINT = "Apply all"
BOX_TITLE = "Multi-file edit -"


def _agent_env(tmp_path, reply, policy="ask"):
    return {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock", "XWPE_AI_POLICY": policy,
            "XWPE_AI_MOCK_REPLY": reply, "XWPE_AI_TRACE": str(tmp_path / "b.trace")}


def _btrace(tmp_path):
    p = tmp_path / "b.trace"
    return p.read_text() if p.exists() else ""


def _wait_btrace(s, tmp_path, needle, secs=30):
    assert wait_until(s, lambda: needle in _btrace(tmp_path), secs, what="the editor's trace to say %r" % needle), \
        "the trace never said %r:\n%s" % (needle, _btrace(tmp_path)[-400:])
    return True


def _page_until(s, hint, key=PGDN):
    for _ in range(PAGES_MAX):
        if hint in "\n".join(s.display()):
            return True
        s.key(key, delay=0.4)
    return hint in "\n".join(s.display())


# @scenario SC-ai-contain-d185-box-names
def test_p_messages_names_every_file(tmp_path):
    ws = tmp_path / "ws"
    hook = "#!/bin/sh\nmkdir -p gen\nfor i in $(seq 1 %d); do echo \"int g$i;\" > gen/f$i.c; done\ngit add gen\n" % NAMES
    _hooks(ws, {"pre-commit": hook})
    seen = set()

    def steps(s, trace):
        for _ in range(PAGES_MAX):
            seen.update(re.findall(r"A gen/f\d+\.c", _screen_whole(s)))
            s.key(PGDN, delay=0.4)
        s.key("\033", delay=0.5)

    _hook_session(tmp_path, ws, RUN_EDIT, steps)
    assert len(seen) == NAMES, "the summary names %d of %d files" % (len(seen), NAMES)


# @scenario SC-ai-contain-d185-box-resize
def test_p_a_resize_keeps_what_was_shown(tmp_path):
    ws = tmp_path / "ws"
    _hooks(ws, {"pre-commit": _many_lines_hook(MANY)})
    seen = {}

    def steps(s, trace):
        _page_to_open(s)
        s.resize(60, 18, delay=1.5)
        seen["open_after"] = OPEN_HINT in _screen_whole(s)
        s.key("a", delay=1.0)
        _finish(s, trace)

    _hook_session(tmp_path, ws, RUN_EDIT, steps)
    assert seen["open_after"], "a resize closed the keys of a box that was shown whole"
    assert (ws / "t.c").read_text() == "".join("int v%d;\n" % i for i in range(1, MANY + 1))


def _write_session(tmp_path, key_steps):
    with WpeSession(str(tmp_path), OLD, env_extra=_agent_env(tmp_path, WRITE_REPLY), filename="t.c") as s:
        s.key(ALT.AI)
        s.key("g")
        s._drain(0.5)
        s.key("write t.c")
        s.key("\r", delay=0.8)
        assert _wait_btrace(s, tmp_path, WRITE_BOX_OPEN), _btrace(tmp_path)[-500:]
        s._drain(0.8)
        key_steps(s)
    return _btrace(tmp_path)


# @scenario SC-ai-contain-d185-box-write
def test_p_write_box_y_needs_the_diff_shown(tmp_path):
    seen = {}

    def steps(s):
        s.key("y", delay=1.0)
        seen["early"] = _btrace(tmp_path)
        seen["disk_early"] = (tmp_path / "t.c").read_text()
        assert _page_until(s, OPEN_WRITE_HINT), "the write box never offered y:\n" + "\n".join(s.display())
        s.key("y", delay=1.0)
        assert _wait_btrace(s, tmp_path, "agent done"), _btrace(tmp_path)[-500:]

    _write_session(tmp_path, steps)
    assert "key=Y refused" in seen["early"], seen["early"][-400:]
    assert seen["disk_early"] == OLD, "an early y wrote the file"
    assert (tmp_path / "t.c").read_text() == BIG_FILE


# @scenario SC-ai-contain-d185-box-write-n
def test_p_write_box_n_answers_before_the_diff_was_shown(tmp_path):
    def steps(s):
        s.key("n", delay=1.0)
        assert _wait_btrace(s, tmp_path, "agent deny write_file t.c"), _btrace(tmp_path)[-500:]

    trace = _write_session(tmp_path, steps)
    assert "refused" not in trace.split(WRITE_BOX_OPEN)[-1].split("deny")[0], "n was taken as a closed key"
    assert (tmp_path / "t.c").read_text() == OLD


def _long_path():
    return "/var/tmp/" + "/".join(["%s%d" % (SCOPE_SEGMENT, i) for i in range(SCOPE_SEGMENTS)]) + "/" + SCOPE_TAIL


def _scope_session(tmp_path, key_steps):
    reply = "TOOL read_file %s@@TURN@@DONE looked" % _long_path()
    with WpeSession(str(tmp_path), OLD, env_extra=_agent_env(tmp_path, reply), filename="t.c", rows=SCOPE_ROWS) as s:
        s.key(ALT.AI)
        s.key("g")
        s._drain(0.5)
        s.key("read it")
        s.key("\r", delay=0.8)
        assert _wait_btrace(s, tmp_path, WRITE_BOX_OPEN), _btrace(tmp_path)[-500:]
        s._drain(0.8)
        key_steps(s)
    return _btrace(tmp_path)


# @scenario SC-ai-contain-d185-box-scope
def test_p_a_long_path_in_the_scope_box_is_wrapped(tmp_path):
    seen = {}

    def steps(s):
        for _ in range(PAGES_MAX):
            screen = "\n".join(s.display())
            if SCOPE_TAIL in screen:
                seen["tail"] = True
                break
            s.key(PGDN, delay=0.4)
        seen["screen"] = "\n".join(s.display())
        s.key("n", delay=0.8)

    _scope_session(tmp_path, steps)
    assert seen.get("tail"), "the end of the path is not on any page of the box (cut):\n" + seen["screen"]
    assert ">" not in "".join(r for r in seen["screen"].splitlines() if SCOPE_SEGMENT[:20] in r), "a clip mark is back"


# @scenario SC-ai-contain-d185-box-scope-gate
def test_p_scope_box_y_waits_for_the_path_and_n_does_not(tmp_path):
    seen = {}

    def steps(s):
        s.key("y", delay=1.0)
        seen["early"] = _btrace(tmp_path)
        s.key("n", delay=1.0)

    _scope_session(tmp_path, steps)
    assert "key=Y refused" in seen["early"], seen["early"][-400:]


def _plan_text():
    return "".join("PROPOSE f%02d.c\nint f%02d;\n@@END\n" % (i, i) for i in range(PLAN_FILES)) + "@@PLAN-DONE many\n"


def _plan_session(tmp_path, key_steps):
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock", "XWPE_AI_MOCK_REPLY": _plan_text(),
           "XWPE_AI_TRACE": str(tmp_path / "b.trace")}
    with WpeSession(str(tmp_path), OLD, env_extra=env, filename="t.c", rows=24) as s:
        s.key(ALT.AI)
        s.key("f")
        s._drain(0.5)
        s.key("add many files")
        s.key("\r", delay=0.8)
        assert wait_screen(s, BOX_TITLE), "approval box did not open"
        key_steps(s)
    return _btrace(tmp_path)


# @scenario SC-ai-contain-d185-box-plan
def test_p_plan_a_applies_every_file_by_its_row(tmp_path):
    seen = {}

    def steps(s):
        s.key("a", delay=1.0)
        seen["early"] = _btrace(tmp_path)
        assert BOX_TITLE in "\n".join(s.display()), "an early A closed the plan box"
        assert _page_until(s, APPLY_ALL_HINT), "the plan box never offered Apply all"
        s.key("a", delay=1.2)
        seen["words"] = " ".join(" ".join(s.display()).split())

    trace = _plan_session(tmp_path, steps)
    assert "key=A refused" in seen["early"], seen["early"][-400:]
    assert "applied%dof%d" % (PLAN_FILES, PLAN_FILES) in re.sub(r"[x\s]+", "", seen["words"]), \
        "not every file of the plan was applied:\n" + seen["words"][-500:]
    assert trace.count("box diff-box open") == 1, "a box was opened for a file's diff:\n" + trace[-500:]


# @scenario SC-ai-contain-d185-box-plan-gate
def test_p_plan_q_answers_before_the_rows_were_shown(tmp_path):
    def steps(s):
        s.key("q", delay=1.0)
        assert BOX_TITLE not in "\n".join(s.display()), "q did not cancel the plan"

    _plan_session(tmp_path, steps)
    assert not (tmp_path / "f00.c").exists()
