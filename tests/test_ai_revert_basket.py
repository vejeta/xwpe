"""What r takes away goes to the user's wastebasket.

A new file can be one of his that a command moved in from another disk, and nothing tells it from the run's.  So what r
takes away goes where he looks for a file that is gone: into one folder for each review, <project>-reverted, at the path
it had.  When his File Manager deletes for good, so does r, and the line after it says so.

Every row has a home of its own (tmp_path/home), and the wastebasket in it.

Run: WPE_BIN=$PWD/wpe python3 -m pytest -q tests/test_ai_revert_basket.py
"""
import os
import shutil
import signal
import stat
import tempfile

import pytest

import gui_owner
import host_git
from build_config import requires
from seen_premise import BIRTHS, proves_age, reports_birth_time
from test_ai_host_review_turn import in_his_file, shown
from test_ai_review_kept import ALT_X, OWED_S, Ws
from wpe_driver import (pane_rows_drawn, pane_says, pane_text_with_history, wait_answering_asks, wait_file_question, wait_screen, wait_trace,
                        wait_until)

pytestmark = [pytest.mark.wpe_row_budget(300), requires("enable-ai")]

GIT = pytest.mark.parametrize("git", [True, False], ids=["git", "no-git"])
BIRTH = pytest.mark.parametrize("birth", list(BIRTHS))
ALL = "ALL changes reverted"
RUN_DONE = "agent done"                     # the trace's line at the end of a run
HIS = "his only copy\n"
MB = 1024 * 1024
FM_USUAL = 0x20 | 0x100 | 0x1000           # the File Manager's options as shipped, but for Remove; see options.h
REMOVE = {"basket": 0x40, "ask": 0x80, "now": 0}
FM_DELETE_AT_EXIT = 0x4
ESC = "\x1b"
SECOND_DISK = pytest.mark.skipif(not os.path.isdir("/dev/shm"), reason="no second file system that every user can write to")


def _ws(tmp_path, command, git=True, remove=None, more=0):
    ws = Ws(tmp_path, git=git, builtin="TOOL run_command " + command + "@@TURN@@DONE ok")
    ws.env["XWPE_AI_CONTAIN_FORCE"] = "none"      # a sandbox lets no run take a file from outside
    if remove is not None:
        cfg = tmp_path / "home" / ".config" / "xwpe"
        cfg.mkdir(parents=True)
        (cfg / "xwperc").write_text("[General]\nOptions1 : %d\n" % (FM_USUAL | REMOVE[remove] | more))
    return ws


def _basket(ws):
    return ws.top / "home" / ".wastebasket"


def _in_basket(ws):
    top = _basket(ws)
    return {str(p.relative_to(top)): p.read_text(errors="replace") for p in sorted(top.rglob("*")) if p.is_file()} if top.exists() else {}


def _r(ws, count=1):
    ws.answer("r")
    assert wait_until(ws.s, lambda: ws.trace().count("changeset revert all failed=") >= count, 60, what="the revert"), shown(ws.s)
    ws.s._drain(0.5)
    return shown(ws.s)


def _line_of_the_revert(s):
    """What Messages says after r, without the pane beside it, whose words can stand on the same row."""
    rows = s.display()
    top = next(r for r in rows if " Messages " in r)
    half = len(top) // 2
    assert top.index(" Messages ") < half < top.index(" AI "), "Messages and the pane do not share the row:\n" + "\n".join(rows)
    said = " ".join("\n".join(r[1:half - 1] for r in rows[rows.index(top):]).split())
    assert "reverted" in said, "Messages does not show the line of the revert:\n" + "\n".join(rows)
    return said.partition("reverted")[2]


def _review(ws):
    done = ws.trace().count(RUN_DONE)
    ws.ask()
    # A system with no sandbox asks before the command runs: the run ends only once he has answered.
    wait_answering_asks(ws.s, ws.ai, lambda: ws.trace().count(RUN_DONE) > done, OWED_S, what="the run's end")
    ws.owed()
    ws.open_it()
    return shown(ws.s)


def _again(ws):
    reviews = ws.trace().count(gui_owner.REVIEW_SETTLED)
    ws.s.open_question_by_key()
    ws.opens(count=reviews + 1)


# @scenario SC-ai-revert-basket-01
@GIT
@BIRTH
def test_new_files_are_in_the_wastebasket_at_their_paths(tmp_path, birth, git):
    """Two of one name stay apart, and the bits stay."""
    ws = _ws(tmp_path, "mkdir -p b/c; echo one > a.o; echo two > b/c/a.o; chmod 600 a.o; chmod 755 b/c/a.o", git)
    ws.env.update(BIRTHS[birth])
    with ws.start() as s:
        _review(ws)
        screen = _r(ws)
        assert ALL in screen and "2 new files in the wastebasket" in screen and "   in ws-reverted" in screen, screen
        assert _in_basket(ws) == {"ws-reverted/a.o": "one\n", "ws-reverted/b/c/a.o": "two\n"}
        bits = [stat.S_IMODE((_basket(ws) / "ws-reverted" / n).stat().st_mode) for n in ("a.o", "b/c/a.o")]
        assert bits == [0o600, 0o755] and not (ws.dir / "b").exists(), bits
        assert stat.S_IMODE(_basket(ws).stat().st_mode) == 0o700
        assert s.alive()


# @scenario SC-ai-revert-basket-02
@SECOND_DISK
@GIT
def test_his_file_from_another_disk_outlives_the_quit(tmp_path, git):
    with tempfile.TemporaryDirectory(prefix="xwpe-basket-", dir="/dev/shm") as shm:
        his = os.path.join(shm, "notes.txt")
        with open(his, "w") as f:
            f.write(HIS)
        ws = _ws(tmp_path, "mv %s ." % his, git)
        with ws.start():
            assert "notes.txt:1: [AI] new file" in _review(ws), shown(ws.s)
            screen = _r(ws)
            assert "1 new file in the wastebasket" in screen, screen
        assert not os.path.exists(his) and not (ws.dir / "notes.txt").exists()
        assert _in_basket(ws) == {"ws-reverted/notes.txt": HIS}, _in_basket(ws)


# @scenario SC-ai-revert-basket-03
@GIT
def test_the_way_back_takes_them_out_and_r_puts_them_in_one_folder_again(tmp_path, git):
    ws = _ws(tmp_path, "echo new > n.txt; dd if=/dev/zero of=large.bin bs=1000000 count=5 2>/dev/null", git)
    with ws.start() as s:
        _review(ws)
        assert "cannot be taken back" not in shown(s), shown(s)
        _r(ws, 1)
        _again(ws)
        _r(ws, 2)
        assert (ws.dir / "n.txt").read_text() == "new\n" and (ws.dir / "large.bin").stat().st_size == 5000000, shown(s)
        assert _in_basket(ws) == {} and not list(_basket(ws).iterdir()), "an empty folder stayed"
        _again(ws)
        _r(ws, 3)
        assert sorted(_in_basket(ws)) == ["ws-reverted/large.bin", "ws-reverted/n.txt"], shown(s)


# @scenario SC-ai-revert-basket-28
def test_r_after_he_emptied_the_wastebasket_takes_the_file_again(tmp_path):
    """r, the wastebasket emptied, the way back, and r once more: the file goes into a folder made anew."""
    ws = _ws(tmp_path, "echo new > n.txt")
    with ws.start() as s:
        _review(ws)
        _r(ws, 1)
        shutil.rmtree(_basket(ws) / "ws-reverted")
        _again(ws)
        _r(ws, 2)
        assert (ws.dir / "n.txt").read_text() == "new\n", shown(s)
        _again(ws)
        screen = _r(ws, 3)
        assert not (ws.dir / "n.txt").exists(), screen
        assert _in_basket(ws) == {"ws-reverted/n.txt": "new\n"}, screen


# @scenario SC-ai-revert-basket-30
def test_a_second_r_after_he_emptied_the_wastebasket_keeps_his_text_again(tmp_path):
    """r puts the old text back and his file, moved there by the run, into the wastebasket; the way back brings it;
    he empties the wastebasket; r once more: his text is in the wastebasket again."""
    ws = _loose_over_a_tracked_one(tmp_path)
    with ws.start() as s:
        _review(ws)
        _r(ws, 1)
        _again(ws)
        _r(ws, 2)
        assert (ws.dir / "d" / "a.txt").read_text() == HIS, shown(s)
        shutil.rmtree(_basket(ws), ignore_errors=True)
        _again(ws)
        screen = _r(ws, 3)
        assert (ws.dir / "d" / "a.txt").read_text() == "the old one\n", screen
        assert HIS in _in_basket(ws).values(), "%s\n%s" % (_in_basket(ws), screen)


# @scenario SC-ai-revert-basket-04
def test_two_reviews_are_not_mixed_and_his_own_name_stays(tmp_path):
    ws = _ws(tmp_path, "echo new > n.txt")
    del ws.env["XWPE_AI_CONTAIN_FORCE"]           # a second start without a sandbox would ask him first
    _basket(ws).mkdir(mode=0o700)
    (_basket(ws) / "ws-reverted").write_text("his own file\n")
    for name in ("ws-reverted-2", "ws-reverted-3"):
        with ws.start():
            _review(ws)
            assert name in _r(ws), shown(ws.s)
    assert _in_basket(ws) == {"ws-reverted": "his own file\n", "ws-reverted-2/n.txt": "new\n", "ws-reverted-3/n.txt": "new\n"}


# @scenario SC-ai-revert-basket-05
def test_file_by_file_is_one_folder(tmp_path):
    ws = _ws(tmp_path, "for i in 1 2 3; do echo $i > n$i.txt; done")
    with ws.start() as s:
        _review(ws)
        ws.answer("f")
        for i in (1, 2, 3):
            assert wait_file_question(s, "n%d.txt" % i), shown(s)
            s._drain(1.6)                     # past the quiet second of the question
            s.key("n", delay=0.8)
        assert wait_screen(s, "3 new files in the wastebasket", 20), shown(s)
        assert sorted(_in_basket(ws)) == ["ws-reverted/n%d.txt" % i for i in (1, 2, 3)]


# @scenario SC-ai-revert-basket-06
@pytest.mark.parametrize("remove", ["ask", "now"])
def test_who_deletes_for_good_is_told_so(tmp_path, remove):
    ws = _ws(tmp_path, "echo new > n.txt", remove=remove)
    with ws.start() as s:
        _review(ws)
        screen = _r(ws)
        assert "1 new file deleted for good" in screen and "as Options > File Manager says" in screen and not _basket(ws).exists(), screen
        assert not (ws.dir / "n.txt").exists() and s.alive()


# @scenario SC-ai-revert-basket-07
def test_a_basket_that_cannot_be_used_leaves_the_file_and_names_it(tmp_path):
    ws = _ws(tmp_path, "echo new > n.txt")
    _basket(ws).write_text("a file is in the way\n")
    with ws.start():
        _review(ws)
        screen = _r(ws)
        assert (ws.dir / "n.txt").read_text() == "new\n", screen
        assert ALL not in screen and "wastebasket" in screen, screen


# @scenario SC-ai-revert-basket-08
def test_what_the_assistant_wrote_itself_does_not_go_in(tmp_path):
    """Its text is in the run's record.  With a byte more, which a command added, it goes."""
    ws = Ws(tmp_path, builtin="TOOL write_file own.txt\nits own\n@@END@@TURN@@TOOL write_file more.txt\nits own\n@@END@@TURN@@"
                              "TOOL run_command echo . >> more.txt@@TURN@@DONE ok")
    ws.env["XWPE_AI_CONTAIN_FORCE"] = "none"
    with ws.start():
        _review(ws)
        screen = _r(ws)
        assert not (ws.dir / "own.txt").exists() and not (ws.dir / "more.txt").exists(), screen
        assert list(_in_basket(ws)) == ["ws-reverted/more.txt"], _in_basket(ws)


# @scenario SC-ai-revert-basket-09
@pytest.mark.parametrize("repository", [True, False], ids=["a-repository", "plain"])
def test_the_home_as_the_project_never_lists_the_basket(tmp_path, repository):
    """The wastebasket lies in the project then: no row, in this review and the next, and a command does not see it."""
    ws = _ws(tmp_path, "echo new > n.txt; cat .wastebasket/old.txt", git=repository)
    del ws.env["XWPE_AI_CONTAIN_FORCE"]
    ws.env["HOME"] = str(ws.dir)
    basket = ws.dir / ".wastebasket"
    basket.mkdir(mode=0o700)
    (basket / "old.txt").write_text("OLD AND PRIVATE\n")
    for count in (1, 2):
        with ws.start() as s:
            screen = _review(ws)
            rows = [r for r in screen.split("\n") if ":1: [AI]" in r]
            assert len(rows) == 1 and "n.txt:1: [AI] new file" in rows[0], screen
            if "contained" in ws.trace() and "UNCONTAINED" not in ws.trace():
                assert "OLD AND PRIVATE" not in screen, screen
            _r(ws)
            assert (basket / "old.txt").read_text() == "OLD AND PRIVATE\n", shown(s)
    names = sorted(p.name for p in basket.iterdir())
    assert names == ["old.txt", "ws-reverted", "ws-reverted-2"], names


# @scenario SC-ai-revert-basket-10
def test_an_editor_killed_after_r_moved_a_file_says_where_it_is(tmp_path):
    """The kill stands between the move and the end of r: here it is the state such an editor leaves."""
    ws = _ws(tmp_path, "echo new > n.txt; echo new > m.txt")
    with ws.start() as s:
        ws.ask()
        ws.owed()
        assert wait_until(s, lambda: "changeset kept files=" in ws.trace(), 40, what="the list on disk"), ws.trace()[-800:]
        s.kill_editor(signal.SIGKILL)
        assert s.ended_within(30) is not None
    at = ws.top / "state" / "xwpe" / "checkpoints"
    folder = [d for d in at.iterdir() if (d / "review").exists()]
    assert len(folder) == 1, folder
    (folder[0] / "basket").write_text("ws-reverted")
    (folder[0] / "basket").chmod(0o600)
    (_basket(ws) / "ws-reverted").mkdir(parents=True, mode=0o700)
    _basket(ws).chmod(0o700)
    os.rename(ws.dir / "n.txt", _basket(ws) / "ws-reverted" / "n.txt")
    with ws.start() as s:
        assert wait_screen(s, "for your review", 30), shown(s)
        ws.open_it()
        assert "an earlier revert was cut off" in shown(s) and "   in ws-reverted" in shown(s), shown(s)
        _r(ws)
        assert sorted(_in_basket(ws)) == ["ws-reverted/m.txt", "ws-reverted/n.txt"], shown(s)


# @scenario SC-ai-revert-basket-11
def test_a_basket_that_is_emptied_at_the_exit_promises_no_more(tmp_path):
    ws = _ws(tmp_path, "echo new > n.txt", remove="basket", more=FM_DELETE_AT_EXIT)
    with ws.start() as s:
        _review(ws)
        screen = _r(ws).split("in the wastebasket")[-1]
        assert "   until you quit" in screen.split("Alt-A O")[0], shown(ws.s)
        in_his_file(s)
        s.key(ALT_X, delay=0.0)
        assert s.ended_within(60) == 0, shown(s)
    assert _in_basket(ws) == {} and not list(_basket(ws).iterdir()), _in_basket(ws)


# @scenario SC-ai-revert-basket-12
def test_a_reverts_folder_alone_brings_no_question_at_the_quit(tmp_path):
    """Who never removes a file himself would be asked at every quit from then on."""
    ws = _ws(tmp_path, "echo new > n.txt")
    with ws.start() as s:
        _review(ws)
        _r(ws)
        in_his_file(s)
        s.key(ALT_X, delay=0.0)
        assert s.ended_within(60) == 0, shown(s)
    assert _in_basket(ws) == {"ws-reverted/n.txt": "new\n"}, _in_basket(ws)


# @scenario SC-ai-revert-basket-13
def test_the_question_for_his_own_files_empties_all(tmp_path):
    ws = _ws(tmp_path, "echo new > n.txt")
    _basket(ws).mkdir(mode=0o700)
    (_basket(ws) / "removed.txt").write_text("he removed it\n")
    with ws.start() as s:
        _review(ws)
        _r(ws)
        in_his_file(s)
        s.key(ALT_X, delay=0.0)
        assert "Empty wastebasket (2)" in ws.quit_question(), shown(s)
        s.key("e", delay=0.4)
        s.key("q", delay=0.0)
        assert s.ended_within(60) == 0, shown(s)
    assert _in_basket(ws) == {}, _in_basket(ws)


# @scenario SC-ai-revert-basket-18
@GIT
def test_a_file_linked_in_from_a_store_does_not_go_in(tmp_path, git):
    """The store has it still; the run's own new file goes in.  Where no birth time proves that a file is older than the
    run, nothing tells the two apart, and both go in."""
    told = proves_age(tmp_path)
    (tmp_path / "store").mkdir()
    (tmp_path / "store" / "p.js").write_text("a package\n")
    ws = _ws(tmp_path, "ln ../store/p.js .; echo new > n.txt", git)
    with ws.start():
        _review(ws)
        screen = _r(ws)
        assert ALL in screen and "for good" not in screen, screen
        assert sorted(_in_basket(ws)) == ["ws-reverted/n.txt"] + ([] if told else ["ws-reverted/p.js"]), _in_basket(ws)
        assert not (ws.dir / "p.js").exists(), screen
        assert (tmp_path / "store" / "p.js").read_text() == "a package\n"


def _loose_over_a_tracked_one(tmp_path, then="", remove=None):
    """git has d/a.txt; loose.txt it does not have, and the run moves that over the first."""
    ws = _ws(tmp_path, "mv loose.txt d/a.txt" + then, remove=remove)
    (ws.dir / "d").mkdir()
    (ws.dir / "d" / "a.txt").write_text("the old one\n")
    ws.commit("d/a.txt")
    (ws.dir / "loose.txt").write_text(HIS)
    return ws


# @scenario SC-ai-revert-basket-19
@pytest.mark.skipif(os.getuid() == 0, reason="root enters every folder")
@pytest.mark.parametrize("sandbox", [True, False], ids=["sandbox", "no-sandbox"])
@pytest.mark.parametrize("closed", [False, True], ids=["open", "closed"])
@BIRTH
def test_his_text_that_the_run_moved_over_a_tracked_file_is_kept(tmp_path, birth, closed, sandbox):
    """His only copy: in an open folder it goes into the wastebasket and the old text is back, in a closed one, where no
    row showed it, it stays.  So too where a birth time proves nothing or is not kept: the date of his text is old."""
    ws = _loose_over_a_tracked_one(tmp_path, "; chmod 000 d" if closed else "")
    ws.env.update(BIRTHS[birth])
    if sandbox:
        del ws.env["XWPE_AI_CONTAIN_FORCE"]
    try:
        with ws.start() as s:
            _review(ws)
            screen = _r(ws)
            text = (ws.dir / "d" / "a.txt").read_text()
            assert ALL not in screen, screen
            if closed:
                assert text == HIS and "kept" in screen and not _in_basket(ws), screen
                return
            assert text == "the old one\n" and _in_basket(ws) == {"ws-reverted/d/a.txt": HIS}, screen
            assert "1 older file in the wastebasket" in screen and "new file" not in screen.split("reverted;")[1], screen
            named = "It is in the wastebasket, in ws-reverted."
            assert named in " ".join("\n".join(pane_text_with_history(s, [named])).split()), shown(s)
            _again(ws)
            _r(ws, 2)
            assert (ws.dir / "d" / "a.txt").read_text() == HIS, shown(s)
            _again(ws)
            _r(ws, 3)
            assert (ws.dir / "d" / "a.txt").read_text() == "the old one\n", shown(s)
        assert _in_basket(ws) == {"ws-reverted/d/a.txt": HIS}
    finally:
        (ws.dir / "d").chmod(0o755)


# @scenario SC-ai-revert-basket-21
@pytest.mark.skipif(os.getuid() == 0, reason="root enters every folder")
@pytest.mark.parametrize("end", ["killed", "he-quit"])
@pytest.mark.parametrize("closed", [False, True], ids=["open", "closed"])
@BIRTH
def test_at_the_next_start_his_text_over_a_tracked_file_is_kept_too(tmp_path, birth, closed, end):
    """Another editor shows the review: it opens the closed folder for its look, so the file has a row there too."""
    ws = _loose_over_a_tracked_one(tmp_path, "; chmod 000 d" if closed else "")
    ws.env.update(BIRTHS[birth])
    try:
        with ws.start() as s:
            if end == "killed":
                ws.ask()
                ws.owed()
                assert wait_until(s, lambda: "changeset kept files=" in ws.trace(), 40, what="the list on disk"), ws.trace()[-800:]
                s.kill_editor(signal.SIGKILL)
            else:
                _review(ws)
                s.key(ESC, delay=1.0)
                s.key(ALT_X, delay=1.0)
            assert s.ended_within(60) is not None, shown(s)
        with ws.start() as s:
            assert wait_screen(s, "for your review", 30), shown(s)
            ws.open_it()
            screen = _r(ws)
            text = (ws.dir / "d" / "a.txt").read_text()
            assert text == "the old one\n", screen
            assert _in_basket(ws) == {"ws-reverted/d/a.txt": HIS}, screen
    finally:
        (ws.dir / "d").chmod(0o755)


# @scenario SC-ai-revert-basket-20
@pytest.mark.parametrize("why", ["in-the-way", "for-good"])
@BIRTH
def test_his_text_stays_when_the_wastebasket_cannot_have_it(tmp_path, birth, why):
    ws = _loose_over_a_tracked_one(tmp_path, remove="now" if why == "for-good" else None)
    ws.env.update(BIRTHS[birth])
    if why == "in-the-way":
        _basket(ws).write_text("a file is in the way\n")
    with ws.start():
        _review(ws)
        screen = _r(ws)
        if why == "for-good" and not reports_birth_time(tmp_path, ws.env):      # in doubt it is put away, not left standing
            assert (ws.dir / "d" / "a.txt").read_text() == "the old one\n", screen
            assert _in_basket(ws) == {"ws-reverted/d/a.txt": HIS}, screen
            return
        assert (ws.dir / "d" / "a.txt").read_text() == HIS, screen
        assert "reverted; 2 kept" in screen and ALL not in screen, screen
        assert "for good" not in _line_of_the_revert(ws.s), screen


# @scenario SC-ai-revert-basket-29
@BIRTH
def test_without_git_his_file_that_the_run_moved_over_another_is_kept_too(tmp_path, birth):
    """No git: the run writes a file, so that the editor holds its old text, and then moves his loose file over it.
    r puts the old text back and his file goes into the wastebasket, so nothing he wrote is written over."""
    ws = _ws(tmp_path, "mv loose.txt d/a.txt", git=False)
    ws.env["XWPE_AI_MOCK_REPLY"] = "TOOL write_file d/a.txt\nrun\n@@END@@TURN@@" + ws.env["XWPE_AI_MOCK_REPLY"]
    (ws.dir / "d").mkdir()
    (ws.dir / "d" / "a.txt").write_text("the old one\n")
    (ws.dir / "loose.txt").write_text(HIS)
    ws.env.update(BIRTHS[birth])
    with ws.start() as s:
        _review(ws)
        screen = _r(ws)
        assert (ws.dir / "d" / "a.txt").read_text() == "the old one\n", screen
        assert HIS in _in_basket(ws).values(), "%s\n%s" % (_in_basket(ws), screen)


# @scenario SC-ai-revert-basket-53
@SECOND_DISK
@pytest.mark.parametrize("how", ["mv {his} d/a.txt", "cp -p {his} d/a.txt"], ids=["mv", "written-into"])
@pytest.mark.parametrize("remove", ["basket", "now"])
@BIRTH
def test_his_text_from_another_disk_over_a_file_is_kept(tmp_path, birth, remove, how):
    """The move makes a new file here, or writes into the old one, and only the date of the text is from before the run.
    The old text comes back with no question, and his is in the wastebasket, also when his File Manager deletes for good."""
    with tempfile.TemporaryDirectory(prefix="xwpe-basket-", dir="/dev/shm") as shm:
        his = os.path.join(shm, "a.txt")
        with open(his, "w") as f:
            f.write(HIS)
        ws = _ws(tmp_path, how.format(his=his), remove=remove)
        (ws.dir / "d").mkdir()
        (ws.dir / "d" / "a.txt").write_text("the old one\n")
        ws.commit("d/a.txt")
        ws.env.update(BIRTHS[birth])
        with ws.start():
            _review(ws)
            screen = _r(ws)
            assert (ws.dir / "d" / "a.txt").read_text() == "the old one\n", screen
            assert _in_basket(ws) == {"ws-reverted/d/a.txt": HIS}, screen
            assert "1 older file in the wastebasket" in screen, screen


OLD_ONE = "the old one\n"
OF_ONE_LENGTH = "his one too\n"            # as long as the old one
assert len(OF_ONE_LENGTH) == len(OLD_ONE)
CUT_SHORT = {"XWPE_TEST_FAULT": "bits-look-cut:1"}          # the checkpoint's look ended after one file
# How his file, @his in another file system, gets over d/a.txt: the command, his text, has it the old one's date, more
# for the editor.
WAYS_IN = {
    "the-run-had-changed-it": ("echo run >> d/a.txt; cp -p {his} d/a.txt", HIS, False, {}),
    "moved-over-the-runs": ("echo run >> d/a.txt; mv {his} d/a.txt", HIS, False, {}),
    "empty": ("mv {his} d/a.txt", "", False, {}),
    "empty-written-into": ("cp -p {his} d/a.txt", "", False, {}),
    "same-size": ("cp -p {his} d/a.txt", OF_ONE_LENGTH, False, {}),
    "same-date": ("cp -p {his} d/a.txt", HIS, True, {}),
    "same-date-and-size": ("cp -p {his} d/a.txt", OF_ONE_LENGTH, True, {}),
    "moved-with-both": ("mv {his} d/a.txt", OF_ONE_LENGTH, True, {}),
    "through-a-link": ("cp -p {his} l.txt", HIS, False, {}),
    "through-a-linked-folder": ("mv {his} e/a.txt", HIS, False, {}),
    "list-cut-short": ("mv {his} d/a.txt", HIS, False, CUT_SHORT),
    "list-cut-short-written-into": ("cp -p {his} d/a.txt", HIS, False, CUT_SHORT),
}


# @scenario SC-ai-revert-basket-55
@SECOND_DISK
@pytest.mark.parametrize("end", ["now", "killed"])
@pytest.mark.parametrize("way", list(WAYS_IN))
def test_his_text_is_kept_however_it_got_over_the_old_one(tmp_path, way, end):
    """Two files of one date and one size, a list of the tracked files that was cut short, a link on the way: the old
    text comes back and his is in the wastebasket, by a next editor too."""
    command, text, one_date, more = WAYS_IN[way]
    with tempfile.TemporaryDirectory(prefix="xwpe-basket-", dir="/dev/shm") as shm:
        his = os.path.join(shm, "a.txt")
        with open(his, "w") as f:
            f.write(text)
        ws = _ws(tmp_path, command.format(his=his))
        ws.env.update(more)
        (ws.dir / "d").mkdir()
        (ws.dir / "d" / "a.txt").write_text(OLD_ONE)
        os.utime(str(ws.dir / "d" / "a.txt"), (1000000000, 1000000000))
        if one_date:
            os.utime(his, (1000000000, 1000000000))
        os.symlink("d/a.txt", str(ws.dir / "l.txt"))
        os.symlink("d", str(ws.dir / "e"))
        ws.commit("d/a.txt", "l.txt", "e")
        with ws.start() as s:
            if end == "killed":
                ws.ask()
                ws.owed()
                assert wait_until(s, lambda: "changeset kept files=" in ws.trace(), 40, what="the list on disk"), ws.trace()[-800:]
                assert not more or "cut=1" in ws.trace(), "the look was not cut short"
                s.kill_editor(signal.SIGKILL)
                assert s.ended_within(60) is not None, shown(s)
            else:
                _review(ws)
                assert not more or "cut=1" in ws.trace(), "the look was not cut short"
                screen = _r(ws)
        if end == "killed":
            with ws.start() as s:
                assert wait_screen(s, "for your review", 30), shown(s)
                ws.open_it()
                screen = _r(ws)
        assert (ws.dir / "d" / "a.txt").read_text() == OLD_ONE, screen
        assert _in_basket(ws) == {"ws-reverted/d/a.txt": text}, screen
        assert "1 older file in the wastebasket" in screen, screen


# @scenario SC-ai-revert-basket-56
@pytest.mark.parametrize("cut, command", [(cut, command) for cut in (False, True) for command in (
    "echo run > d/a.txt", "echo run >> d/a.txt", "sed -i.old s/old/new/ d/a.txt; rm d/a.txt.old", "echo run > n; mv n d/a.txt",
    "echo run > ../n; mv ../n d/a.txt", "cp -p b.txt d/a.txt; touch d/a.txt", "mv b.txt d/a.txt", ": > d/a.txt",
    "mv d/a.txt ../gone", "mv d/a.txt ../gone; echo run > d/a.txt")] + [(False, "chmod 755 d/a.txt")])
def test_what_only_the_run_wrote_comes_back_without_a_word(tmp_path, cut, command):
    """Nothing in it is his: no wastebasket, and no name in the pane."""
    ws = _ws(tmp_path, command)
    if cut:
        ws.env.update(CUT_SHORT)
    (ws.dir / "d").mkdir()
    (ws.dir / "d" / "a.txt").write_text(OLD_ONE)
    (ws.dir / "b.txt").write_text("another of git's\n")
    ws.commit("d/a.txt", "b.txt")
    with ws.start() as s:
        _review(ws)
        screen = _r(ws)
        assert (ws.dir / "d" / "a.txt").read_text() == OLD_ONE, screen
        assert (ws.dir / "b.txt").read_text() == "another of git's\n", screen
        said = "\n".join(pane_text_with_history(s, ["ok"]))
        assert ("1 not seen" if cut else ALL) in screen, screen      # a cut list says so, and says no "all"
        assert "wastebasket" not in screen and not _in_basket(ws), screen
        assert "date from before the run" not in said, said


# @scenario SC-ai-revert-basket-54
def test_an_unpacked_archive_over_tracked_files_is_one_line(tmp_path):
    """The run's own files with old dates cannot be told from his: a folder in the wastebasket, and one line for all.
    A tracked file the run wrote into in the ordinary way does not go there."""
    ws = _ws(tmp_path, "tar xf ../a.tar; echo run >> plain.txt")
    names = ["f%d.txt" % i for i in range(8)]
    (tmp_path / "in").mkdir()
    for name in names:
        (ws.dir / name).write_text("the old one\n")
        (tmp_path / "in" / name).write_text("unpacked\n")
        os.utime(str(tmp_path / "in" / name), (1000000000, 1000000000))
    shutil.make_archive(str(tmp_path / "a"), "tar", str(tmp_path / "in"))
    (ws.dir / "plain.txt").write_text("the old one\n")
    ws.commit("plain.txt", *names)
    with ws.start() as s:
        _review(ws)
        screen = _r(ws)
        assert ALL in screen and "8 older files in the wastebasket" in screen, screen
        assert {(ws.dir / n).read_text() for n in names + ["plain.txt"]} == {"the old one\n"}, screen
        assert sorted(_in_basket(ws)) == ["ws-reverted/" + n for n in names], _in_basket(ws)
        said = " ".join("\n".join(pane_text_with_history(s, ["and 3 more had dates"])).split())
        assert said.count("from before the run") == 1, said


MANY = 200
MANY_R_BOUND_S = 15             # under 3 s on a developer's machine; the rest is room for a loaded one


# @scenario SC-ai-revert-basket-57
def test_many_files_of_another_branch_with_old_dates_come_back_at_once(tmp_path):
    """As `git checkout` of another branch and then `touch -d`: every tracked file has another text and an old date.  r
    brings them all back with one line in the pane and no question."""
    ws = _ws(tmp_path, "git checkout -q other -- . && touch -d 2001-09-09T01:46:40 f*.txt")
    names = ["f%03d.txt" % i for i in range(MANY)]
    for name in names:
        (ws.dir / name).write_text(OLD_ONE)
    ws.commit(*names)
    ws.git("checkout", "-q", "-b", "other")
    for name in names:
        (ws.dir / name).write_text("of the other branch\n")
    ws.commit(*names)
    ws.git("checkout", "-q", "-")
    with ws.start() as s:
        _review(ws)
        sent = tmp_path / "r-sent"
        sent.touch()                 # its date and the trace's are of one clock
        s.key("r", delay=0)
        assert wait_until(s, lambda: "changeset revert all failed=" in ws.trace(), 60, what="the revert"), shown(s)
        took = ws.ai.stat().st_mtime - sent.stat().st_mtime
        print("r on %d files took %.2f s" % (MANY, took))
        assert took < MANY_R_BOUND_S, "r took %.1f s" % took
        assert wait_until(s, lambda: ALL in shown(s), 30, what="the line of the revert"), shown(s)
        screen = "\n".join(pane_rows_drawn(s, "Messages"))      # half the width here: the line takes two rows
        assert pane_says(screen, ALL) and pane_says(screen, "%d older files in the wastebasket" % MANY), screen
        said = " ".join("\n".join(pane_text_with_history(s, ["and 195 more had dates"])).split())
        assert said.count("from before the run") == 1, said
        assert {(ws.dir / n).read_text() for n in names} == {OLD_ONE}, screen
        assert len(_in_basket(ws)) == MANY, sorted(_in_basket(ws))[:5]


COUNTED = 40                    # more files than one start of git fetches the texts of


@pytest.mark.parametrize("names", ["plain", "odd"])
def test_a_revert_of_many_files_starts_git_twice_a_file_at_most(tmp_path, monkeypatch, names):
    """Each start of git costs a slow machine 20 ms and more, so what one git can say of all files is asked once.
    Names that git writes in quotes are found too, and each file still comes back with its own line ends."""
    monkeypatch.setenv("XWPE_TEST_CONTAIN_FORCE", "none")       # git runs beside the row and can write its count
    odd = ["f %03d ñ 'x' $HOME: filter: a.txt", 'f"%03d.txt', "f\\%03d\t.txt", "f*%03d.txt"]
    held = {(odd[i % len(odd)] if names == "odd" else "f%03d.txt") % i: b"old %d\r\n" % i for i in range(COUNTED)}
    ws = _ws(tmp_path, "for f in f*; do echo run > \"$f\"; done")
    (ws.dir / ".gitattributes").write_text("*.txt text eol=crlf\n")
    for name, text in held.items():
        (ws.dir / name).write_bytes(text)
    ws.commit(".gitattributes", *held)
    folder, count = tmp_path / "counting", tmp_path / "gits"
    folder.mkdir()
    (folder / "git").write_text("#!/bin/sh\necho \"$*\" >>'%s'\nexec '%s' \"$@\"\n" % (count, host_git.real_path()))
    (folder / "git").chmod(0o755)
    ws.env["PATH"] = "%s:%s" % (folder, ws.env.get("PATH", os.environ["PATH"]))
    with ws.start() as s:
        _review(ws)
        before = len(count.read_text().splitlines())
        screen = _r(ws)
        assert wait_until(s, lambda: "changeset revert all failed=0" in ws.trace(), 60, what="the revert"), screen
        gits = count.read_text().splitlines()[before:]
    wrong = {n: (ws.dir / n).read_bytes() for n, text in held.items() if (ws.dir / n).read_bytes() != text}
    assert wrong == {}, wrong
    quoted = COUNTED // len(odd) * 2 if names == "odd" else 0        # git writes two of the odd names in quotes
    assert len(gits) <= 2 * COUNTED + 20 + quoted, "%d starts of git:\n%s" % (len(gits), "\n".join(gits[:40]))


def _killed_at(ws, hold, tmp_path):
    """r, and the editor is killed where it stands at @hold."""
    fifo = tmp_path / "stop"
    os.mkfifo(fifo)
    ws.env["XWPE_AI_MOCK_HOLD"] = "%s=%s" % (hold, fifo)
    with ws.start() as s:
        _review(ws)
        ws.answer("r")
        assert wait_until(s, lambda: "mock hold " + hold in ws.trace(), 40, what="the stop"), ws.trace()[-800:]
        s.kill_editor(signal.SIGKILL)
        assert s.ended_within(30) is not None
    del ws.env["XWPE_AI_MOCK_HOLD"]


def _next_start(ws, key):
    with ws.start() as s:
        assert wait_screen(s, "for your review", 30), shown(s)
        ws.open_it()
        if key == "r":
            return _r(ws)
        ws.answer(key)
        assert wait_until(s, lambda: "changeset keep all" in ws.trace(), 40, what="the answer"), shown(s)
        s._drain(1.0)
        return shown(s)


def _a_tracked_one(tmp_path, command="echo run > 0.txt"):
    ws = _ws(tmp_path, command)
    (ws.dir / "0.txt").write_text("one\ntwo\n")
    ws.commit("0.txt")
    return ws


# @scenario SC-ai-revert-basket-24
@pytest.mark.parametrize("key", ["r", "a"])
@pytest.mark.parametrize("left", ["empty", "beginning", "his-own-text", "a-link", "a-folder", "no-record"])
def test_a_kill_while_r_writes_an_ordinary_file_is_finished(tmp_path, key, left):
    """Killed with a tracked file emptied or half written: r, and a too, finish it.  A text that is no beginning of
    the old one, a link and a folder are the user's and stay.  A checkpoint without the record of the file in hand,
    as an earlier version left it, is read as before: the empty file is not written."""
    ws = _a_tracked_one(tmp_path)
    _killed_at(ws, "in-hand", tmp_path)
    there = ws.dir / "0.txt"
    there.write_text({"beginning": "one\n", "his-own-text": "mine\n"}.get(left, ""))
    if left in ("a-link", "a-folder"):
        there.unlink()
        there.symlink_to("nowhere") if left == "a-link" else there.mkdir()
    elif left == "no-record":
        records = list((ws.top / "state" / "xwpe" / "checkpoints").glob("*/hand"))
        assert len(records) == 1, records
        records[0].unlink()
    screen = _next_start(ws, key)
    if left == "a-link":
        assert there.is_symlink() and os.readlink(there) == "nowhere", screen
    elif left == "a-folder":
        assert there.is_dir(), screen
    else:
        want = {"his-own-text": "mine\n", "no-record": ""}.get(left, "one\ntwo\n")
        assert there.read_text() == want, screen
    if left == "no-record":               # nothing says whose the empty file is: neither answer gives the old text up
        _f_takes_the_old_text(ws)


# @scenario SC-ai-revert-basket-49
@pytest.mark.parametrize("left", ["untouched", "empty", "beginning", "whole"])
@pytest.mark.parametrize("way", ["back", "again"])
@GIT
def test_a_kill_in_the_way_back_or_the_revert_after_it_costs_none_of_his_texts(tmp_path, git, way, left):
    """Killed while the first of two files is written, whichever way: the next start has a review, and r there puts
    both of his texts back.  They were committed nowhere."""
    run, names = "the run's first\nthe run's second\n", ("0.txt", "1.txt")
    ws = _ws(tmp_path, "true", git)
    ws.env["XWPE_AI_MOCK_REPLY"] = "".join("TOOL write_file %s\n%s@@END@@TURN@@" % (n, run) for n in names) + "DONE ok"
    for n in names:
        (ws.dir / n).write_text("committed\n")
    if git:
        ws.commit(*names)
    his = {n: "his only text of %s\nand more\n" % n for n in names}
    for n in names:
        (ws.dir / n).write_text(his[n])
    fifo = tmp_path / "stop"
    os.mkfifo(fifo)
    hold = "in-hand-" + way
    ws.env["XWPE_AI_MOCK_HOLD"] = "%s=%s" % (hold, fifo)
    with ws.start() as s:
        _review(ws)
        _r(ws)
        _again(ws)
        if way == "again":
            _r(ws, 2)
            _again(ws)
        ws.answer("r")
        assert wait_until(s, lambda: "mock hold " + hold in ws.trace(), 40, what="the stop"), ws.trace()[-800:]
        s.kill_editor(signal.SIGKILL)
        assert s.ended_within(30) is not None
    del ws.env["XWPE_AI_MOCK_HOLD"]
    writes = run if way == "back" else his["0.txt"]
    if left != "untouched":
        (ws.dir / "0.txt").write_text({"empty": "", "beginning": writes[:9], "whole": writes}[left])
    if (way, left) != ("back", "untouched"):      # nothing was written then: there is nothing to put back
        _next_start(ws, "r")
    assert {n: (ws.dir / n).read_text() for n in names} == his


def _f_takes_the_old_text(ws, name="0.txt", old="one\ntwo\n"):
    """A start at which the review is offered still, and f, then n, puts the old text back."""
    with ws.start() as s:
        assert wait_screen(s, "for your review", 30), shown(s)
        ws.open_it()
        ws.answer("f")
        assert wait_file_question(s, name), shown(s)
        s._drain(1.6)                     # past the quiet second of the question
        s.key("n", delay=0.8)
        assert wait_until(s, lambda: (ws.dir / name).read_text() == old, 20, what="the old text"), shown(s)


# @scenario SC-ai-revert-basket-36
@pytest.mark.parametrize("what", ["changed", "removed"])
@pytest.mark.parametrize("key", ["r", "a"])
@pytest.mark.parametrize("note", ["empty", "wrong", "none"])
def test_no_answer_gives_up_the_old_text_of_a_file_that_may_be_half(tmp_path, note, key, what):
    """Killed with a file half written and no record of it: r and a leave it, name it, and keep its old text."""
    ws = _a_tracked_one(tmp_path, "echo run > 0.txt" if what == "changed" else "mv 0.txt gone.txt")
    _killed_at(ws, "in-hand", tmp_path)
    (ws.dir / "0.txt").write_text("one\ntw")
    record = next((ws.top / "state" / "xwpe" / "checkpoints").glob("*/hand"))
    if note == "none":
        record.unlink()
    else:
        record.write_text({"empty": "", "wrong": "another.txt"}[note])
    screen = _next_start(ws, key)
    assert (ws.dir / "0.txt").read_text() == "one\ntw" and ALL not in screen, screen
    with ws.start() as s:
        assert wait_screen(s, "for your review", 30), shown(s)
        ws.open_it()
        ws.answer("a")
        assert wait_until(s, lambda: "changeset review left" in ws.trace().split("changeset kept")[-1], 40, what="left"), shown(s)
        assert "may be half written" in " ".join("\n".join(pane_text_with_history(s, ["may be half written"])).split()), shown(s)
    _f_takes_the_old_text(ws)


# @scenario SC-ai-revert-basket-37
@pytest.mark.parametrize("end", ["same-start", "quit", "kill"])
def test_a_revert_that_fails_keeps_its_old_text(tmp_path, end):
    """The disk refuses one of two old texts: the review is not over, over a quit too, and r puts it back then."""
    ws = _ws(tmp_path, "echo run > 0.txt; echo run > 1.txt")
    for name in ("0.txt", "1.txt"):
        (ws.dir / name).write_text("committed\n")
    ws.commit("0.txt", "1.txt")
    for name in ("0.txt", "1.txt"):
        (ws.dir / name).write_text("the text of %s\n" % name)
    ws.env["XWPE_TEST_FAULT"] = "revert-write-fail:1"

    def texts():
        return [(ws.dir / n).read_text() for n in ("0.txt", "1.txt")]

    old = ["the text of 0.txt\n", "the text of 1.txt\n"]
    with ws.start() as s:
        _review(ws)
        screen = _r(ws)
        assert texts() == ["run\n", old[1]] and ALL not in screen, screen
        if end == "same-start":
            _again(ws)
            screen = _r(ws, 2)
            assert texts() == old, screen
            return
        if end == "quit":
            in_his_file(s)
            s.key(ALT_X, delay=1.0)
        else:
            s.kill_editor(signal.SIGKILL)
        assert s.ended_within(30) is not None
    del ws.env["XWPE_TEST_FAULT"]
    screen = _next_start(ws, "r")
    assert texts() == old, screen


# @scenario SC-ai-revert-basket-38
@pytest.mark.parametrize("command", ["mv his moved", "rmdir his"])
@GIT
def test_a_folder_of_his_that_the_run_took_is_there_again_after_r_at_the_next_start(tmp_path, command, git):
    """An empty folder of his, moved or removed by the run: r after a restart makes it again, as r at once does."""
    ws = _ws(tmp_path, command + "; echo new > n.txt", git)
    (ws.dir / "his").mkdir()
    with ws.start() as s:
        _review(ws)
        s.kill_editor(signal.SIGKILL)
        assert s.ended_within(30) is not None
    screen = _next_start(ws, "r")
    assert (ws.dir / "his").is_dir() and not (ws.dir / "moved").exists() and ALL in screen, screen


# @scenario SC-ai-revert-basket-39
def test_what_he_saves_while_r_reads_the_copy_in_the_wastebasket_stays(tmp_path):
    """A killed r had copied his file there and not taken it away.  He saves it while the next r compares the two."""
    ws = _loose_over_a_tracked_one(tmp_path)
    _killed_at(ws, "his-in-basket", tmp_path)
    there = ws.dir / "d" / "a.txt"
    there.write_text(HIS)
    fifo = tmp_path / "compared"
    os.mkfifo(fifo)
    ws.env["XWPE_AI_MOCK_HOLD"] = "basket-compared=%s" % fifo
    saved = "saved while r looked\n"
    with ws.start() as s:
        assert wait_screen(s, "for your review", 30), shown(s)
        ws.open_it()
        ws.answer("r")
        assert wait_until(s, lambda: "mock hold basket-compared" in ws.trace(), 40, what="the stop"), ws.trace()[-800:]
        there.write_text(saved)
        with open(fifo, "w") as go:
            go.write("g")
        assert wait_until(s, lambda: "changeset revert all failed=" in ws.trace(), 60, what="the revert"), shown(s)
        s._drain(0.5)
        screen = shown(s)
    assert there.read_text() == saved and ALL not in screen, screen


# @scenario SC-ai-revert-basket-31
@pytest.mark.parametrize("when", ["at-once", "after-r"])
@pytest.mark.parametrize("note", ["empty", "wrong", "none"])
def test_with_a_torn_note_the_old_text_of_a_half_written_file_is_still_offered(tmp_path, note, when):
    """Killed with a file emptied, and the record of the file in hand says nothing or names another: r leaves it and
    names it, as it may be his doing, and f offers the old text, at the first start too."""
    ws = _a_tracked_one(tmp_path)
    _killed_at(ws, "in-hand", tmp_path)
    (ws.dir / "0.txt").write_text("")
    records = list((ws.top / "state" / "xwpe" / "checkpoints").glob("*/hand"))
    assert len(records) == 1, records
    if note == "none":
        records[0].unlink()
    else:
        records[0].write_text({"empty": "", "wrong": "another.txt"}[note])
    if when == "after-r":
        with ws.start() as s:
            assert wait_screen(s, "for your review", 30), shown(s)
            ws.open_it()
            screen = _r(ws)
            assert (ws.dir / "0.txt").read_text() == "" and ALL not in screen, screen
            s.kill_editor(signal.SIGKILL)         # with the review still waiting
            assert s.ended_within(30) is not None
    _f_takes_the_old_text(ws)


# @scenario SC-ai-revert-basket-32
def test_a_note_that_cannot_be_written_takes_the_old_one_away(tmp_path):
    """The record of the file in hand cannot be written: the old one, which would name another file, does not stay."""
    ws = _a_tracked_one(tmp_path)
    fifo = tmp_path / "stop"
    os.mkfifo(fifo)
    ws.env["XWPE_AI_MOCK_HOLD"] = "in-hand=%s" % fifo
    with ws.start() as s:
        _review(ws)
        folder = next((ws.top / "state" / "xwpe" / "checkpoints").glob("*/"))
        (folder / "hand").write_text("another.txt")
        (folder / "hand.tmp").mkdir()         # the new record cannot be made
        ws.answer("r")
        assert wait_until(s, lambda: "mock hold in-hand" in ws.trace(), 40, what="the stop"), ws.trace()[-800:]
        assert not (folder / "hand").exists(), ws.trace()[-800:]
        s.kill_editor(signal.SIGKILL)
        assert s.ended_within(30) is not None


# @scenario SC-ai-revert-basket-27
def test_a_link_the_run_put_over_a_file_is_still_taken_back_at_the_next_start(tmp_path):
    """The editor ends with the review waiting and r not begun: the old text of a file the run replaced by a link is
    in the checkpoint, and r at the next start puts it back."""
    ws = _a_tracked_one(tmp_path, "ln -sfn nowhere 0.txt")
    with ws.start() as s:
        _review(ws)
        assert (ws.dir / "0.txt").is_symlink(), shown(s)
        s.kill_editor(signal.SIGKILL)
        assert s.ended_within(30) is not None
    screen = _next_start(ws, "r")
    assert not (ws.dir / "0.txt").is_symlink() and (ws.dir / "0.txt").read_text() == "one\ntwo\n", screen


# @scenario SC-ai-revert-basket-33
def test_without_git_a_link_over_a_file_whose_text_is_held_is_taken_back_at_the_next_start(tmp_path):
    """The same without git, for a file the run wrote first, so that the editor holds its old text."""
    ws = _ws(tmp_path, "ln -sfn nowhere 0.txt", git=False)
    ws.env["XWPE_AI_MOCK_REPLY"] = "TOOL write_file 0.txt\nrun\n@@END@@TURN@@" + ws.env["XWPE_AI_MOCK_REPLY"]
    (ws.dir / "0.txt").write_text("one\ntwo\n")
    with ws.start() as s:
        _review(ws)
        assert (ws.dir / "0.txt").is_symlink(), shown(s)
        s.kill_editor(signal.SIGKILL)
        assert s.ended_within(30) is not None
    screen = _next_start(ws, "r")
    assert not (ws.dir / "0.txt").is_symlink() and (ws.dir / "0.txt").read_text() == "one\ntwo\n", screen


# @scenario SC-ai-revert-basket-34
def test_the_record_says_no_file_is_half_written_once_r_has_written_one(tmp_path):
    """Left at the name of the file r has finished, the record would have a later r write over what he cut off it."""
    ws = _a_tracked_one(tmp_path)
    with ws.start() as s:
        _review(ws)
        _r(ws)
        assert (ws.dir / "0.txt").read_text() == "one\ntwo\n", shown(s)
        records = list((ws.top / "state" / "xwpe" / "checkpoints").glob("*/hand"))
        assert [r.read_text() for r in records] == ["/"], records


# @scenario SC-ai-revert-basket-25
@SECOND_DISK
@pytest.mark.parametrize("key", ["r", "a"])
def test_a_file_r_had_finished_and_he_then_cut_short_stays(tmp_path, other_disk, key):
    """r had put d/a.txt back and was killed at another file, which the record names.  What he then cuts off d/a.txt
    is his doing.  The state is made from a kill at d/a.txt: its old text back, the record at the next file."""
    ws = _loose_over_a_tracked_one(tmp_path)
    there = ws.dir / "d" / "a.txt"
    there.write_text("the old one\nand its end\n")
    _on_the_other_disk(ws, other_disk, "copy-slow:1")
    _killed_at(ws, "his-in-basket", tmp_path)
    records = list((ws.top / "state" / "xwpe" / "checkpoints").glob("*/hand"))
    assert len(records) == 1 and records[0].read_text() == "d/a.txt", records
    records[0].write_text("another.txt")
    there.write_text("the old one\n")
    screen = _next_start(ws, key)
    assert there.read_text() == "the old one\n", screen


# @scenario SC-ai-revert-basket-26
@SECOND_DISK
def test_a_kill_after_the_copy_to_the_basket_goes_on(tmp_path, other_disk):
    """The wastebasket is on another disk and the editor ended between the copy and the removal: the basket holds the
    bytes already, so r takes the step as done and puts the old text back."""
    ws = _loose_over_a_tracked_one(tmp_path)
    basket = _on_the_other_disk(ws, other_disk, "copy-slow:1")
    _killed_at(ws, "his-in-basket", tmp_path)
    (ws.dir / "d" / "a.txt").write_text(HIS)
    screen = _next_start(ws, "r")
    assert (ws.dir / "d" / "a.txt").read_text() == "the old one\n", screen
    assert open(os.path.join(basket, "ws-reverted", "d", "a.txt")).read() == HIS, _held(basket)


@pytest.fixture
def other_disk():
    """A home, and so a wastebasket, on another file system than the project: a file goes in by a copy."""
    with tempfile.TemporaryDirectory(prefix="xwpe-home-", dir="/dev/shm") as home:
        yield home


def _on_the_other_disk(ws, home, fault):
    ws.env.update(HOME=home, XWPE_TEST_FAULT=fault)
    return os.path.join(home, ".wastebasket")


def _held(basket):
    """Every name below the wastebasket, folders and half copies too."""
    return sorted(os.path.relpath(os.path.join(d, n), basket) for d, ds, fs in os.walk(basket) for n in ds + fs)


LARGE = 5000000
MAKES_LARGE = "mkdir -p b/c; dd if=/dev/zero of=b/c/large.bin bs=1000000 count=5 2>/dev/null"


def _esc_in_the_copy(ws, count):
    """r, and Esc once the box says that it works: the copy of the file is all there is to wait for."""
    line = gui_owner.box_open_line(gui_owner.REVERT_BOX)
    opened = ws.trace().count(line)
    ws.answer("r")
    assert wait_trace(ws.s, ws.ai, line, 60, count=opened + 1), ws.trace()[-1500:]
    ws.s.key(ESC, delay=0.0)
    assert wait_until(ws.s, lambda: ws.trace().count("changeset revert all failed=") >= count, 60, what="the end of r"), shown(ws.s)
    ws.s._drain(0.5)
    assert "changeset revert wait stopped by key" in ws.trace(), ws.trace()[-1500:]
    return shown(ws.s)


# @scenario SC-ai-revert-basket-35
def test_r_on_many_files_shows_that_it_works_and_esc_stops_it(tmp_path):
    """No command runs for these files, so nothing but r itself can put up the box and read his Esc."""
    ws = _ws(tmp_path, "for i in 1 2 3 4 5 6 7 8; do echo run > n$i.txt; done", git=False)
    ws.env["XWPE_TEST_FAULT"] = "revert-slow:700"
    with ws.start() as s:
        _review(ws)
        screen = _esc_in_the_copy(ws, 1)
        assert 0 < len(list(ws.dir.glob("n*.txt"))) < 8, sorted(ws.dir.iterdir())
        assert ALL not in screen and "not reverted" in screen, screen


# @scenario SC-ai-revert-basket-22
@SECOND_DISK
@pytest.mark.parametrize("then", ["name-free", "half-written", "basket-emptied", "his-own-new-text"])
def test_a_kill_between_the_basket_and_the_old_text_loses_neither(tmp_path, other_disk, then):
    """The editor stops with his file in the wastebasket and the old text not back, and is killed there.  The old text
    was committed nowhere: r at the next start puts it back, and leaves what he wrote there himself."""
    ws = _loose_over_a_tracked_one(tmp_path)
    there = ws.dir / "d" / "a.txt"
    there.write_text("the old one, not committed\n")
    basket = _on_the_other_disk(ws, other_disk, "copy-slow:1")
    kept = os.path.join(basket, "ws-reverted", "d", "a.txt")
    fifo = tmp_path / "stop"
    os.mkfifo(fifo)
    ws.env["XWPE_AI_MOCK_HOLD"] = "his-in-basket=%s" % fifo
    with ws.start() as s:
        _review(ws)
        ws.answer("r")
        assert wait_until(s, lambda: "mock hold his-in-basket" in ws.trace(), 40, what="the stop"), ws.trace()[-800:]
        assert not there.exists() and open(kept).read() == HIS
        s.kill_editor(signal.SIGKILL)
        assert s.ended_within(30) is not None
    del ws.env["XWPE_AI_MOCK_HOLD"]
    if then == "half-written":
        there.write_text("the old o")
    elif then == "his-own-new-text":
        there.write_text("mine, after it\n")
    elif then == "basket-emptied":
        shutil.rmtree(os.path.join(basket, "ws-reverted"))
    with ws.start() as s:
        assert wait_screen(s, "for your review", 30), shown(s)
        ws.open_it()
        screen = _r(ws)
        want = "mine, after it\n" if then == "his-own-new-text" else "the old one, not committed\n"
        assert there.read_text() == want, screen
        assert then == "basket-emptied" or open(kept).read() == HIS, _held(basket)


# @scenario SC-ai-revert-basket-23
@SECOND_DISK
@pytest.mark.parametrize("then", ["name-free", "half-written", "basket-emptied", "his-own-new-text"])
def test_keep_after_a_kill_between_the_basket_and_the_old_text_leaves_no_hole(tmp_path, other_disk, then):
    """The same kill, and at the next start he answers a.  What the run left there was his own file, moved over the
    tracked one: it comes back from the wastebasket, and where it cannot, the old text does.  The old text was
    committed nowhere, and the name must not stay empty or half written while the checkpoint goes."""
    ws = _loose_over_a_tracked_one(tmp_path)
    there = ws.dir / "d" / "a.txt"
    there.write_text("the old one, not committed\n")
    basket = _on_the_other_disk(ws, other_disk, "copy-slow:1")
    kept = os.path.join(basket, "ws-reverted", "d", "a.txt")
    fifo = tmp_path / "stop"
    os.mkfifo(fifo)
    ws.env["XWPE_AI_MOCK_HOLD"] = "his-in-basket=%s" % fifo
    with ws.start() as s:
        _review(ws)
        ws.answer("r")
        assert wait_until(s, lambda: "mock hold his-in-basket" in ws.trace(), 40, what="the stop"), ws.trace()[-800:]
        s.kill_editor(signal.SIGKILL)
        assert s.ended_within(30) is not None
    del ws.env["XWPE_AI_MOCK_HOLD"]
    if then == "half-written":
        there.write_text("the old o")
    elif then == "his-own-new-text":
        there.write_text("mine, after it\n")
    elif then == "basket-emptied":
        shutil.rmtree(os.path.join(basket, "ws-reverted"))
    with ws.start() as s:
        assert wait_screen(s, "for your review", 30), shown(s)
        ws.open_it()
        ws.answer("a")
        assert wait_until(s, lambda: "changeset keep all" in ws.trace(), 40, what="the answer"), shown(s)
        want = {"name-free": HIS, "his-own-new-text": "mine, after it\n"}.get(then, "the old one, not committed\n")
        assert wait_until(s, lambda: there.exists() and there.read_text() == want, 40, what="the file"), shown(s)
        if then in ("half-written", "his-own-new-text"):
            assert open(kept).read() == HIS, _held(basket)
        said = {"name-free": "your file is back", "his-own-new-text": None}.get(then, "the old text is back")
        assert said is None or wait_screen(s, said, 20), shown(s)


# @scenario SC-ai-revert-basket-14
@SECOND_DISK
def test_esc_in_the_copy_to_another_disk_leaves_the_file_whole_at_its_place(tmp_path, other_disk):
    ws = _ws(tmp_path, MAKES_LARGE)
    basket = _on_the_other_disk(ws, other_disk, "copy-slow:20")
    with ws.start() as s:
        _review(ws)
        screen = _esc_in_the_copy(ws, 1)
        assert (ws.dir / "b/c/large.bin").stat().st_size == LARGE and _held(basket) == [], _held(basket)
        assert ALL not in screen and "in the wastebasket" not in screen, screen
        ws.opens(count=2)                     # what r did not reach is shown to him again
        _r(ws, 2)
        assert _held(basket)[-1] == "ws-reverted/b/c/large.bin" and not (ws.dir / "b/c/large.bin").exists(), shown(s)


# @scenario SC-ai-revert-basket-15
@SECOND_DISK
def test_esc_in_the_way_back_from_another_disk_leaves_the_file_in_the_basket(tmp_path, other_disk):
    ws = _ws(tmp_path, MAKES_LARGE)
    basket = _on_the_other_disk(ws, other_disk, "copy-slow:20")
    kept = os.path.join(basket, "ws-reverted", "b", "c", "large.bin")
    with ws.start() as s:
        _review(ws)
        _r(ws, 1)
        _again(ws)
        _esc_in_the_copy(ws, 2)
        assert os.path.getsize(kept) == LARGE, _held(basket)
        assert [p for p in ws.dir.rglob("*large.bin*")] == [], shown(s)
        _again(ws)
        _r(ws, 3)
        assert (ws.dir / "b/c/large.bin").stat().st_size == LARGE and _held(basket) == [], shown(s)


# @scenario SC-ai-revert-basket-16
@SECOND_DISK
def test_a_full_disk_leaves_the_file_and_nothing_half(tmp_path, other_disk):
    """The disk is full in the middle of the copy."""
    ws = _ws(tmp_path, "mkdir -p b/c; dd if=/dev/zero of=b/c/some.bin bs=100000 count=1 2>/dev/null")
    basket = _on_the_other_disk(ws, other_disk, "copy-no-room:3")
    with ws.start():
        _review(ws)
        screen = _r(ws)
        assert (ws.dir / "b/c/some.bin").stat().st_size == 100000 and _held(basket) == [], _held(basket)
        assert ALL not in screen and "some.bin" in screen, screen
        assert "No space left" in " ".join("\n".join(pane_text_with_history(ws.s, ["No space left"])).split()), screen


# @scenario SC-ai-revert-basket-17
@SECOND_DISK
def test_what_goes_over_the_reviews_limit_stays_and_is_named(tmp_path, other_disk):
    """A limit of 1500 bytes stands for the 256 MB: the first of two files goes in, the second stays."""
    ws = _ws(tmp_path, "for i in 1 2; do dd if=/dev/zero of=n$i.bin bs=1000 count=1 2>/dev/null; done")
    basket = _on_the_other_disk(ws, other_disk, "heap-all-max:1500")
    with ws.start():
        _review(ws)
        screen = _r(ws)
        assert _held(basket) == ["ws-reverted", "ws-reverted/n1.bin"], _held(basket)
        assert not (ws.dir / "n1.bin").exists() and (ws.dir / "n2.bin").stat().st_size == 1000
        assert ALL not in screen and "n2.bin" in screen and "1 new file in the wastebasket" in screen, screen
        assert "256 MB in all" in ws.trace() or "256" in screen, screen


TWO_NAMES = "echo run > a.txt; ln a.txt z.txt"


# @scenario SC-ai-revert-basket-58
@GIT
@pytest.mark.parametrize("remove", ["basket", "now"])
def test_both_names_of_one_file_of_the_run_go_without_a_birth_time(tmp_path, git, remove):
    """Taking the first name away moves the file's change time.  That is r's own doing, so the second goes too, also
    where no time of birth says that it is the same file: into the wastebasket, or for good."""
    ws = _ws(tmp_path, TWO_NAMES, git=git, remove=remove)
    ws.env.update(BIRTHS["none"])
    with ws.start():
        _review(ws)
        screen = _r(ws)
        assert not (ws.dir / "a.txt").exists() and not (ws.dir / "z.txt").exists(), screen
        assert ALL in screen, screen


# @scenario SC-ai-revert-basket-59
def test_a_second_name_touched_after_the_first_went_stays(tmp_path):
    """He changes the bits of the second name and back while r stands between the two: that is not r's change."""
    ws = _ws(tmp_path, TWO_NAMES, git=False)
    ws.env.update(BIRTHS["none"])
    fifo = tmp_path / "stop"
    os.mkfifo(fifo)
    ws.env["XWPE_AI_MOCK_HOLD"] = "name-taken=%s" % fifo
    with ws.start() as s:
        _review(ws)
        ws.answer("r")
        assert wait_until(s, lambda: "mock hold name-taken" in ws.trace(), 40, what="the stop"), ws.trace()[-800:]
        bits = stat.S_IMODE(os.lstat(ws.dir / "z.txt").st_mode)
        (ws.dir / "z.txt").chmod(0o700)
        (ws.dir / "z.txt").chmod(bits)
        fifo.write_text("g")
        assert wait_until(s, lambda: "changeset revert all failed=" in ws.trace(), 60, what="the revert"), shown(s)
        s._drain(0.5)
        screen = shown(s)
        assert not (ws.dir / "a.txt").exists() and (ws.dir / "z.txt").read_text() == "run\n", screen
        assert ALL not in screen and "z.txt" in screen, screen
