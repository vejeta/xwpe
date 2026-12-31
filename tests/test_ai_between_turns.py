"""Assistant: files that change between two turns of a hosted engine are named at his next task.

The engine of a session lives on between two turns and may write; so may his git, or any other
program.  Such a change belongs to no turn, so no review has it.  The pane names the files once, as
his next task starts, and says whose they are not: they are in no review.  A file he saved in the
editor or put back with r is not named, and neither is one that git ignores.

Run: WPE_BIN=$PWD/wpe python3 -m pytest -q tests/test_ai_between_turns.py
"""
import pytest

import gui_owner
from build_config import requires
from test_ai_host_review_turn import in_his_file, shown
from test_ai_review_kept import OLD, OWED_S, Ws
from wpe_driver import ALT, F2_KEY, no_sandbox_here, wait_box_keys, wait_until

pytestmark = pytest.mark.wpe_row_budget(150)

LINE = "changed while no turn ran"
NOTED = "between two turns begins files="
COMPARED = "between two turns changed="
HOOK_FIX_BOX = "box review-hook-apply settled"
HOOKS_ON_HIS_FILES = "changeset hooks asked"


def _said(s):
    """The words of the pane, which stands to the right of Messages, its wrapped rows joined."""
    rows = [r.rpartition("xx")[2].strip().rstrip("xa^v\u25ae").strip() for r in shown(s).split("\n") if "xx" in r]
    return " ".join(" ".join(r.removeprefix("| ") for r in rows).split())


def _first_turn(ws, answer, looks=True):
    """A turn that writes two files; the engine lives on, and he answers the review of it."""
    s = ws.s
    ws.ask()
    noted = (lambda: NOTED in ws.trace()) if looks else (lambda: "changeset looked" in ws.trace())
    assert wait_until(s, noted, OWED_S, what="the look at the turn's end"), ws.trace()[-1200:]
    in_his_file(s)
    s.key(ALT.AI, delay=0.4)
    s.key("b", delay=1.0)                 # Build & fix: the session's review comes first
    ws.opens()
    s.open_question_by_key()
    ws.answer(answer)
    if answer == "c":                     # the dialog of the message is up
        assert wait_until(s, lambda: "ommit message" in shown(s), OWED_S, what="the message's box"), shown(s)
        return
    done = "changeset keep all" if answer == "a" else "changeset revert all"
    assert wait_until(s, lambda: done in ws.trace(), OWED_S, what="his answer"), ws.trace()[-1200:]


def _second_task(ws):
    s = ws.s
    in_his_file(s)
    ws.ask("once more")
    assert wait_until(s, lambda: "WROTE2" in shown(s) or "WROTE2" in ws.trace(), OWED_S, what="the second turn"), \
        ws.trace()[-1200:] + shown(s)


def _let_the_hooks_fix_in(ws):
    """Answer the question of the commit's hooks: a in the box of what they changed in the private copy, or y to run
    them on his files where the editor says it can make no such copy.  True when he took the fix in the box."""
    s = ws.s

    def asked():
        return HOOK_FIX_BOX in ws.trace() or HOOKS_ON_HIS_FILES in ws.trace()
    assert wait_until(s, asked, OWED_S, what="the hook's question"), ws.trace()[-1200:]
    if HOOKS_ON_HIS_FILES in ws.trace():
        assert no_sandbox_here(), "the editor made no private copy, and this host gives it one:\n" + ws.trace()[-1200:]
        assert wait_until(s, lambda: "hooks run at a commit, and here" in shown(s), OWED_S, what="its words"), shown(s)
        wait_box_keys(s, ws.ai, gui_owner.box_settled("commit-hooks-on-your-files"), OWED_S)
        s.key("y", delay=0.5)
        return False
    assert wait_until(s, lambda: gui_owner.QUESTION_QUIET in ws.trace().rpartition(HOOK_FIX_BOX)[2], OWED_S,
                      what="its second"), shown(s)
    s.key("a", delay=0.5)
    return True


def _compared(ws):
    return ws.trace().partition(COMPARED)[2].partition("\n")[0]


# @scenario SC-ai-between-turns-01
@requires("enable-ai-agent-host")
@pytest.mark.parametrize("answer", ["a", "r"])
def test_what_changed_between_two_turns_is_named_once_at_the_next_task(tmp_path, answer):
    """A tracked file written, a new one made and one removed, by a program that is not the editor.  What he saved
    himself, what r put back and what git ignores are not among them, and the next review has none of them."""
    ws = Ws(tmp_path)
    (ws.dir / "gone.txt").write_text("it goes\n")
    (ws.dir / ".gitignore").write_text("*.log\n")
    ws.commit("gone.txt", ".gitignore")
    with ws.start() as s:
        _first_turn(ws, answer)
        in_his_file(s)
        s.key("X", delay=0.3)
        s.key(F2_KEY, delay=1.0)
        assert (ws.dir / "t.c").read_text().startswith("X"), shown(s)
        (ws.dir / "engine.py").write_text((ws.dir / "engine.py").read_text() + "# more\n")
        (ws.dir / "made1.txt").write_text("written again\n")      # the turn made it; r took it away
        (ws.dir / "new.txt").write_text("new\n")
        (ws.dir / "gone.txt").unlink()
        (ws.dir / "run.log").write_text("ignored\n")
        _second_task(ws)
        assert _compared(ws) == "4", ws.trace()[-1500:]
        said = _said(s)
        assert "4 files changed while no turn ran: engine.py, gone.txt, made1.txt and 1 more. They are not in the next review." \
            in said, said
        assert said.count(LINE) == 1, said


# @scenario SC-ai-between-turns-04
@requires("enable-ai-agent-host")
def test_a_fix_of_his_hook_that_he_took_is_not_named(tmp_path):
    """He commits the review and his pre-commit hook adds a line to old.txt.  Where the hook ran in a private copy he
    presses a in its box and the editor writes the file for him, as with his Save.  Where none can be made (macOS) he
    allows the hook on his own files: he saw no line of what it wrote, so the file is named."""
    ws = Ws(tmp_path)
    hook = ws.dir / ".git" / "hooks" / "pre-commit"
    hook.write_text("#!/bin/sh\necho formatted >> old.txt\ngit add old.txt\n")
    hook.chmod(0o755)
    with ws.start() as s:
        _first_turn(ws, "c")
        s.key("his message", delay=0.3)
        s.key("\r", delay=0.5)
        he_took_it = _let_the_hooks_fix_in(ws)
        assert wait_until(s, lambda: "changeset commit end" in ws.trace(), OWED_S, what="the commit"), ws.trace()[-1200:]
        assert (ws.dir / "old.txt").read_text().endswith("formatted\n"), ws.trace()[-1200:]
        _second_task(ws)
        said = _said(s)
        if he_took_it:
            assert _compared(ws) == "0", ws.trace()[-1500:]
            assert LINE not in said, said
        else:
            assert _compared(ws) == "1", ws.trace()[-1500:]
            assert "1 file changed while no turn ran: old.txt. It is not in the next review." in said, said


# @scenario SC-ai-between-turns-02
@requires("enable-ai-agent-host")
def test_the_line_names_three_files_and_counts_the_rest(tmp_path):
    ws = Ws(tmp_path)
    with ws.start() as s:
        _first_turn(ws, "a")
        for i in range(5):
            (ws.dir / ("n%d.txt" % i)).write_text("new\n")
        _second_task(ws)
        assert "5 files changed while no turn ran: n0.txt, n1.txt, n2.txt and 2 more. They are" in _said(s), _said(s)


# @scenario SC-ai-between-turns-03
@requires("enable-ai-agent-host")
@pytest.mark.parametrize("git", [True, False], ids=["nothing-changed", "no-git"])
def test_nothing_is_said_where_there_is_nothing_to_say(tmp_path, git):
    """No file changed; or no git keeps the workspace, so nobody can tell all that changed."""
    ws = Ws(tmp_path, git=git)
    with ws.start() as s:
        _first_turn(ws, "r", looks=git)
        assert (ws.dir / "old.txt").read_text() == OLD or not git, ws.trace()[-800:]
        if not git:
            (ws.dir / "new.txt").write_text("new\n")
        _second_task(ws)
        assert LINE not in _said(s), _said(s)
        assert _compared(ws) == ("0" if git else ""), ws.trace()[-1500:]
