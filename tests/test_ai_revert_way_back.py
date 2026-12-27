"""r is a decision he can take back.

After "revert all" the assistant's work was gone for good, but for one Ctrl-U in
a file that was open.  The texts r takes away are kept in the run's folder as the
old ones are, the review says which key brings them back, and a file that he or
another program wrote since is left and named, as in every review.

Run: WPE_BIN=$PWD/wpe python3 -m pytest -q tests/test_ai_revert_way_back.py
"""
import os

import pytest

import gui_owner
from build_config import requires
from test_ai_host_review_turn import in_his_file, shown
from test_ai_review_kept import ALT_X, OLD, Ws
from wpe_driver import wait_trace, wait_until

ESC = "\x1b"
WAY_BACK = "changeset way back files="
RUNS = "TOOL write_file old.txt\nthe run's\n@@END@@TURN@@TOOL write_file made1.txt\nmade\n@@END@@TURN@@DONE ok"
TOO_LARGE = 4000000 + 1

pytestmark = [pytest.mark.wpe_row_budget(180), requires("enable-ai-agent-host")]


def _reviewed(tmp_path, engine, git=True, **more):
    """A run changed old.txt and made made1.txt, and its review is open."""
    ws = Ws(tmp_path, builtin=RUNS, git=git, **more) if engine == "built-in" else Ws(tmp_path, "exits", git=git, **more)
    s = ws.start()
    ws.ask()
    ws.owed()
    ws.open_it()
    ws.runs = {n: (ws.dir / n).read_text() for n in ("old.txt", "made1.txt")}
    assert ws.runs["old.txt"] != OLD
    return ws, s


def _answer_and_wait(ws, s, key, count):
    s.key(key, delay=0.5)
    assert wait_until(s, lambda: ws.trace().count(WAY_BACK) >= count, 60, what="the files"), ws.trace()[-1500:]


def _open_the_way_back(ws, s):
    reviews = ws.trace().count(gui_owner.REVIEW_SETTLED)
    s.open_question_by_key()
    ws.opens(count=reviews + 1)


def _files(ws):
    return {n: (ws.dir / n).read_text() for n in ("old.txt", "made1.txt") if (ws.dir / n).exists()}


# @scenario SC-ai-revert-back-01
@pytest.mark.parametrize("engine", ["built-in", "hosted"])
@pytest.mark.parametrize("git", [True, False], ids=["git", "no-git"])
def test_r_again_brings_everything_back_and_once_more_reverts_it(tmp_path, engine, git):
    """r reverts, the pane names the key, r again brings back the changed and the new file as the run left them,
    their permission bits too, and that can be taken back in its turn."""
    ws, s = _reviewed(tmp_path, engine, git)
    with s:
        (ws.dir / "made1.txt").chmod(0o750)
        _answer_and_wait(ws, s, "r", 1)
        assert _files(ws) == {"old.txt": OLD}, _files(ws)
        assert "Alt-A O, then r: brings it back" in shown(s), shown(s)
        assert "until your next task or you quit" in shown(s), shown(s)
        _open_the_way_back(ws, s)
        assert "you reverted these" in shown(s) and "r = bring them back" in shown(s), shown(s)
        _answer_and_wait(ws, s, "r", 2)
        assert _files(ws) == ws.runs, _files(ws)
        assert os.stat(ws.dir / "made1.txt").st_mode & 0o777 == 0o750
        assert "brought back: 2 files" in shown(s), shown(s)
        _open_the_way_back(ws, s)
        _answer_and_wait(ws, s, "r", 3)
        assert _files(ws) == {"old.txt": OLD}, _files(ws)


# @scenario SC-ai-revert-back-hook
def test_a_hook_that_r_brought_back_is_the_assistants_again(tmp_path):
    """While the assistant's hook waits for a commit of his, the hooks are not offered his network and home.  His
    revert makes the hook his own; bringing it back makes it the assistant's again."""
    ws = Ws(tmp_path, builtin="TOOL run_command mkdir -p tools && echo exit > tools/pre-commit@@TURN@@DONE ok")
    ws.git("config", "core.hooksPath", "tools")
    s = ws.start()
    with s:
        ws.ask()
        ws.owed()
        ws.open_it()
        assert (ws.dir / "tools" / "pre-commit").exists()
        _answer_and_wait(ws, s, "r", 1)
        assert not (ws.dir / "tools" / "pre-commit").exists()
        _open_the_way_back(ws, s)
        _answer_and_wait(ws, s, "r", 2)
        assert (ws.dir / "tools" / "pre-commit").exists()
        assert "hooks of the assistant that wait for a commit: 1" in ws.trace(), ws.trace()[-1500:]
        _open_the_way_back(ws, s)
        _answer_and_wait(ws, s, "r", 3)
        assert "hooks of the assistant that wait for a commit: 0" in ws.trace(), ws.trace()[-1500:]


# @scenario SC-ai-revert-back-02
@pytest.mark.parametrize("engine", ["built-in", "hosted"])
def test_a_file_written_since_the_revert_is_left_and_named(tmp_path, engine):
    """He goes on in old.txt after the revert: r again leaves his text and brings the other file back."""
    ws, s = _reviewed(tmp_path, engine)
    with s:
        _answer_and_wait(ws, s, "r", 1)
        (ws.dir / "old.txt").write_text("his later work\n")
        _open_the_way_back(ws, s)
        assert "old.txt (changed since" in " ".join(shown(s).split()), shown(s)
        _answer_and_wait(ws, s, "r", 2)
        assert _files(ws) == {"old.txt": "his later work\n", "made1.txt": ws.runs["made1.txt"]}, _files(ws)


# @scenario SC-ai-revert-back-08
def test_the_last_line_counts_a_file_he_saved_from_his_own_window(tmp_path):
    """The run changed t.c, which is open: he reverts, types in it and saves.  It is left, and the line that ends
    the way back says how many of all the files came back."""
    ws = Ws(tmp_path, builtin="TOOL write_file t.c\nint run;\n\n@@END@@TURN@@" + RUNS)
    with ws.start() as s:
        ws.ask()
        ws.owed()
        ws.open_it()
        _answer_and_wait(ws, s, "r", 1)
        in_his_file(s)
        s.key("z", delay=0.3)
        his = s.saved_text()
        assert "z" in his and "int run;" not in his, his
        _open_the_way_back(ws, s)
        _answer_and_wait(ws, s, "r", 2)
        assert "brought back: 2 of 3 files" in shown(s), shown(s)
        assert (ws.dir / "t.c").read_text() == his


# @scenario SC-ai-revert-back-03
def test_a_file_reverted_by_itself_comes_back_too(tmp_path):
    """f, n for one file and y for the other: the one he reverted can be brought back."""
    ws, s = _reviewed(tmp_path, "hosted")
    with s:
        s.key("f", delay=1.5)
        first = "made1.txt" if "keep made1.txt ?" in shown(s) else "old.txt"
        s.key("n", delay=2.0)
        _answer_and_wait(ws, s, "y", 1)
        assert _files(ws) != ws.runs
        _open_the_way_back(ws, s)
        assert first in shown(s).rsplit("you reverted these", 1)[1], shown(s)
        _answer_and_wait(ws, s, "r", 2)
        assert _files(ws) == ws.runs, _files(ws)


# @scenario SC-ai-revert-back-04
def test_esc_at_the_way_back_leaves_things_and_the_offer(tmp_path):
    ws, s = _reviewed(tmp_path, "built-in")
    with s:
        _answer_and_wait(ws, s, "r", 1)
        _open_the_way_back(ws, s)
        s.key(ESC, delay=0.8)
        assert _files(ws) == {"old.txt": OLD}, _files(ws)
        in_his_file(s)
        assert "waits" not in shown(s).splitlines()[-1] and "answer" not in shown(s).splitlines()[-1], shown(s)
        _open_the_way_back(ws, s)
        _answer_and_wait(ws, s, "r", 2)
        assert _files(ws) == ws.runs, _files(ws)


# @scenario SC-ai-revert-back-06
@pytest.mark.parametrize("engine", ["built-in", "hosted"])
def test_a_quit_with_a_way_back_open_asks_nothing(tmp_path, engine):
    """He reverted, and leaves: no question, and the next start speaks of no review."""
    ws, s = _reviewed(tmp_path, engine)
    with s:
        _answer_and_wait(ws, s, "r", 1)
        in_his_file(s)
        s.key(ALT_X, delay=0.0)
        assert s.ended_within(30) == 0, shown(s)
    assert "endwork ask kinds=" not in gui_owner.trace_text(ws.ui), "the quit asked"
    with ws.start() as s:
        s._drain(2.0)
        assert "review" not in shown(s) and "answer" not in shown(s).splitlines()[-1], shown(s)
        assert _files(ws) == {"old.txt": OLD}, _files(ws)


# @scenario SC-ai-revert-back-07
def test_the_next_task_ends_the_way_back_without_a_question(tmp_path):
    """He reverted, and gives a new task: it starts at once.  Its own review is the one Alt-A O opens, and the
    earlier run's texts are not mixed into it."""
    ws = Ws(tmp_path, builtin=RUNS + "@@TURN@@TOOL write_file second.txt\nsecond\n@@END@@TURN@@DONE ok")
    with ws.start() as s:
        ws.ask()
        ws.owed()
        ws.open_it()
        _answer_and_wait(ws, s, "r", 1)
        reviews = ws.trace().count(gui_owner.REVIEW_SETTLED)
        ws.ask()
        assert wait_until(s, lambda: (ws.dir / "second.txt").exists(), 60, what="the next run's write"), ws.trace()[-1500:]
        assert ws.trace().count(gui_owner.REVIEW_SETTLED) == reviews, "a review came before the task:\n" + shown(s)
        assert wait_until(s, lambda: ws.trace().count("agent done") == 2, 30, what="its end"), ws.trace()[-800:]
        if ws.trace().count(gui_owner.REVIEW_SETTLED) == reviews:
            s.open_question_by_key()
        ws.opens(count=reviews + 1)
        s.key("r", delay=0.5)
        assert wait_until(s, lambda: not (ws.dir / "second.txt").exists(), 30, what="the second revert"), shown(s)
        assert _files(ws) == {"old.txt": OLD}, _files(ws)


# @scenario SC-ai-revert-back-05
def test_a_file_too_large_to_keep_is_named_before_he_answers(tmp_path):
    """The run made a file over the bound: the review says, before any key, that r cannot be taken back for it.  So it is
    when his File Manager deletes for good; from the wastebasket a file of any size comes back."""
    ws = Ws(tmp_path, builtin="TOOL run_command head -c %d /dev/zero > big.bin; echo made > made1.txt@@TURN@@DONE ok" % TOO_LARGE)
    cfg = tmp_path / "home" / ".config" / "xwpe"
    cfg.mkdir(parents=True)
    (cfg / "xwperc").write_text("[General]\nOptions1 : %d\n" % 0x1120)      # Remove: no confirmation (options.h)
    with ws.start() as s:
        ws.ask()
        ws.owed()
        ws.open_it()
        assert "r cannot be taken back for:" in shown(s) and "(too large) big.bin" in shown(s), shown(s)
        _answer_and_wait(ws, s, "r", 1)
        assert wait_trace(s, ws.ai, WAY_BACK + "1 ", 10), ws.trace()[-600:]
        assert not (ws.dir / "big.bin").exists() and not (ws.dir / "made1.txt").exists()
