"""Alt-A B: the "fix the build" loop.

Fix-build launches the agent with NO prompt: it detects the build command
(here `make`, because a Makefile is present), then runs it, reads the errors,
edits/creates files, and re-runs until it builds.

The Makefile fails until `ok.flag` exists.  The scripted agent runs make (fails),
creates the flag, runs make again (passes), and reports DONE -- a genuine
fail -> fix -> pass loop.  Asserts: the auto goal was seeded (no prompt was
possible in this drive), the build command was detected as `make`, make ran more
than once (it looped after the fix), and the flag now exists.
"""
import os
import subprocess
import pytest
import gui_owner
from build_config import requires
from wpe_driver import (WpeSession, OwnWaySession, ALT, WPE_BIN, home_beside, wait_answering_asks, wait_box_keys,
                        wait_until)

MAKEFILE = ("all:\n"
            "\t@test -f ok.flag && echo BUILD OK || "
            "{ echo 'error: ok.flag missing' >&2; exit 1; }\n")

# scripted agent turns: run build (fails), create the fix, run build (passes), done
TURNS = ("TOOL run_command make"
         "@@TURN@@TOOL run_command touch ok.flag"
         "@@TURN@@TOOL run_command make"
         "@@TURN@@DONE created ok.flag so the build passes")


pytestmark = requires("enable-ai")


# @scenario SC-ai-runtime-18
def test_fix_build_loop(tmp_path):
    (tmp_path / "Makefile").write_text(MAKEFILE)
    trace = tmp_path / "b.trace"
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock", "XWPE_AI_POLICY": "auto",
           "XWPE_AI_MOCK_REPLY": TURNS, "XWPE_AI_TRACE": str(trace), "HOME": home_beside(tmp_path)}
    with WpeSession(str(tmp_path), "int main(void){return 0;}\n",
                    env_extra=env, filename="t.c") as s:
        s._drain(0.5)
        s.key(ALT.AI); s.key("b"); s._drain(0.5)     # Alt-A B: fix the build
        def build_fix_ended():
            t = trace.read_text() if trace.exists() else ""
            return "conv error" in t or "agent done" in t or (tmp_path / "ok.flag").exists()

        assert wait_answering_asks(s, trace, build_fix_ended, 20, what="the fix-build turn to end"), \
            "the fix-build turn never ended:\n" + (trace.read_text() if trace.exists() else "")
        s.key("a", delay=0.4); s.key("\033", delay=0.3)   # dismiss any changeset review
        s._drain(0.5)
    txt = trace.read_text()
    assert "agent task=Fix the failing build." in txt, \
        "fix-build did not auto-seed the agent goal (it should not prompt):\n" + txt
    assert "fix-build cmd=make" in txt, "build command not detected as make:\n" + txt
    assert txt.count("agent tool=run_command") >= 2, \
        "the build was not re-run after the fix (no loop):\n" + txt
    assert (tmp_path / "ok.flag").exists(), "the fix (ok.flag) was never created"


# @scenario SC-ai-review-asked-10
@pytest.mark.parametrize("key", ["esc", "enter", "a"])
def test_build_and_fix_ends_and_starts_again_however_he_leaves_its_review(tmp_path, key):
    """Build & fix is over before its review opens: Esc leaves the review for later, Enter answers nothing, a keeps
    all, and after each the next Build & fix starts and ends.  None of them leaves a run behind that hangs."""
    (tmp_path / "Makefile").write_text(MAKEFILE)
    trace = tmp_path / "b.trace"
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock", "XWPE_AI_POLICY": "auto",
           "XWPE_AI_MOCK_REPLY": TURNS + "@@TURN@@TOOL run_command make@@TURN@@DONE it builds", "XWPE_AI_TRACE": str(trace),
           "HOME": home_beside(tmp_path)}
    said = lambda what: gui_owner.trace_text(trace).count(what)                # noqa: E731
    with OwnWaySession(str(tmp_path), "int main(void){return 0;}\n", env_extra=env, filename="t.c") as s:
        s._drain(0.5)
        s.key(ALT.AI, delay=0.3)
        s.key("b", delay=0.5)
        wait_answering_asks(s, trace, lambda: said("agent done") == 1, 30, what="the run's end")
        assert wait_until(s, lambda: said("question waits for the user") or said(gui_owner.REVIEW_SETTLED), 30, what="its review"), \
            gui_owner.trace_text(trace)[-1500:]
        if not said(gui_owner.REVIEW_SETTLED):
            s.open_question_by_key()
        wait_box_keys(s, trace, gui_owner.REVIEW_SETTLED)
        if key == "enter":
            s.key("\r", delay=0.8)
            assert "Esc = later" in s.display()[-1], "\n".join(s.display())
            assert not said("changeset keep all") and not said("changeset review left")
        s.key("a" if key == "a" else "\033", delay=0.8)
        assert wait_until(s, lambda: said("changeset keep all" if key == "a" else "changeset review left") == 1, 10, what="the key")
        assert "working" not in "\n".join(s.display()).rsplit("done", 1)[-1], "\n".join(s.display())
        s.key(ALT.AI, delay=0.3)
        s.key("b", delay=0.5)
        wait_answering_asks(s, trace, lambda: said("agent done") == 2, 30, what="the second run's end")
        assert said("changeset put aside kept=1") == (0 if key == "a" else 1), gui_owner.trace_text(trace)[-1500:]
