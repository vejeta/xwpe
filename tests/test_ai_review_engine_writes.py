"""The review holds what a hosted engine wrote, whenever in its session it wrote it.

The engine was started before the checkpoint was taken.  What it, or a hook of
its own, wrote as soon as it ran was in the list of what was there before: a new
file was not named, a changed one was kept with the engine's text as the user's,
and the session ended without a word.

Run: WPE_BIN=$PWD/wpe python3 -m pytest -q tests/test_ai_review_engine_writes.py
"""
import os
import textwrap

import pytest

import gui_owner
from build_config import requires
from test_ai_host_review_turn import shown
from test_ai_review_kept import OLD, Ws
from wpe_driver import wait_screen, wait_trace

# It writes with plain calls, as a hook or a command of the engine's does: nothing tells the editor.
ENGINE = textwrap.dedent('''\
    import json, os, sys
    WHEN = "@WHEN@"
    def emit(o):
        sys.stdout.write(json.dumps(o) + "\\n"); sys.stdout.flush()
    def write(when):
        if when == WHEN:
            for name in ("meeting notes.md", "old.txt"):
                with open(name, "w") as fh:
                    fh.write("the engine's\\n")
    write("at-its-start")
    emit({"type": "system", "subtype": "init", "session_id": "k"})
    sys.stdin.readline()
    write("before-the-result")
    emit({"type": "result", "subtype": "success", "is_error": False, "result": "done"})
    if WHEN == "after-the-result":
        open("go").read()           # the row says the editor has taken the result
    write("after-the-result")
    sys.exit(0)
''')

ENDED = "host end notice="              # the session is over; its own files are looked at after this line

pytestmark = [pytest.mark.wpe_row_budget(120), requires("enable-ai-agent-host")]


# @scenario SC-ai-review-engine-01
@pytest.mark.parametrize("git", [True, False], ids=["git", "no-git"])
@pytest.mark.parametrize("when", ["at-its-start", "before-the-result", "after-the-result"])
def test_what_the_engine_writes_is_in_the_review_whenever_it_writes_it(tmp_path, git, when):
    """A new file and a changed one are listed.  What was written while the turn was open goes back with r.  What a
    program of the engine's writes after its turn's result is left and named: a server he started himself may run
    while he edits, and nothing tells that write from his own."""
    ws = Ws(tmp_path, git=git)
    (ws.dir / "engine.py").write_text(ENGINE.replace("@WHEN@", when))
    late = when == "after-the-result"
    if late:
        os.mkfifo(ws.dir / "go")
    new = ws.dir / "meeting notes.md"
    with ws.start() as s:
        ws.ask()
        if late:
            assert wait_trace(s, ws.ai, "changeset looked n=0", 60), ws.trace()[-1500:]
            (ws.dir / "go").write_text("x\n")
        assert wait_trace(s, ws.ai, ENDED, 60), ws.trace()[-1500:]
        assert new.exists() and (ws.dir / "old.txt").read_text() != OLD, "the stand-in did not write"
        ws.owed()
        ws.open_it()
        assert "meeting notes.md" in shown(s) and "old.txt" in shown(s), shown(s)
        assert "engine.py:" not in shown(s), "his own file is listed:\n" + shown(s)
        if not late:
            ws.answer("r")
            ws.is_put_back("meeting notes.md")
            return
        # written a moment later it is out of the run's time: both words leave the file to him
        assert "by it or by you" in shown(s) or "[AI] changed since" in shown(s), shown(s)
        ws.answer("r")
        assert wait_screen(s, "reverted;", 40), shown(s)
        assert new.read_text() == (ws.dir / "old.txt").read_text() == "the engine's\n", shown(s)


# @scenario SC-ai-review-engine-02
def test_a_session_that_wrote_nothing_brings_no_review(tmp_path):
    """What the editor and its sandbox put in place for the engine is not the engine's work."""
    ws = Ws(tmp_path, git=False)
    (ws.dir / "engine.py").write_text(ENGINE.replace("@WHEN@", "never"))
    before = sorted(p.name for p in ws.dir.iterdir())
    with ws.start() as s:
        ws.ask()
        assert wait_trace(s, ws.ai, ENDED, 60), ws.trace()[-1500:]
        assert wait_trace(s, ws.ai, "changeset looked n=0", 30), ws.trace()[-1500:]
        assert gui_owner.REVIEW_SETTLED not in ws.trace(), shown(s)
        assert set(before) <= {p.name for p in ws.dir.iterdir()}
