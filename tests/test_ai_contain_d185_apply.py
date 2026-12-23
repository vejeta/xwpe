"""What the user accepted of their hooks' changes is written all or none, and put back when the commit fails.

At `c` the user's hooks run in a private copy.  When they changed files (a formatter) the user may apply the
changes to the project and commit them.  The apply owner of the editor judges every path before any byte is
written (a name git reads as its own folder on any file system, a nested repository, a link on the way, two
names that a case-folding file system reads as one, a file open with unsaved changes), holds the old bytes in
memory and in a journal of the editor's own before the first write, puts every file back and takes away every
folder it made when the commit is not made, and an editor that is killed in the middle is finished by the next
one, which never undoes files under a commit that was published.

A row asserts on the HOST (the disk, git), and never on the screen alone.
"""
import os
import re
import shlex
import signal

import pytest
from host_tools import needs
from wpe_driver import WpeSession, ALT, expect_until, wait_until, arm_the_open_question
from build_config import requires
from test_ai_changeset import _trace_text, ORIG
from git_questions import unanswered
from test_ai_contain_git_escapes import _git, _host, _repo
from test_ai_contain_round11 import QUESTION, KEY_APPLY, KEY_WITHOUT
from test_ai_contain_round13 import _hooks, _head
from test_ai_contain_d185_commit import (_env, _open_review, _press_c, _screen, _session, _end_of_commit, _porcelain,
                                         RUN_EDIT, RUN_TWO, FORMAT_T, COMMIT_ENDS, PLANTED_PATHS)
from test_ai_contain_d185 import _journal_folder

pytestmark = [
    requires("enable-ai"),
    needs("git", "fact:namespaces"),
]

BOX_OPENED = "box review-hook-apply open"
BOX_SETTLED = "box review-hook-apply settled"       # the hooks' question is drawn and has dropped what was typed before it
FAILS_AT_INDEX = {"XWPE_TEST_FAULT": "commit-fail-info:1"}      # the commit line fails after the files were applied, leaving the index alone
HOLD = "XWPE_TEST_APPLY_HOLD"
GIT_FAILS = unanswered("ref")      # the replay's question about the ref the commit moves gets no answer
PLANTED = "PLANTED\n"
APPLY_HOLD_FIRST = "apply hold 1"
APPLY_HOLD_PUBLISHED = "apply hold published"
PUT_BACK_WORDS = re.compile(r"(was|were) put back")          # "1 file was put back", "2 files were put back" (the live line)
LEFT_WORDS = "was left as it is"
GIT_UNANSWERED_WORDS = "git gave no answer"
OTHER_FOLDER_WORDS = "Open the editor there"
COMMITTED_WORDS = "The files were left as they are"
FORMATTED_T = "int  x ;\n"
RUN_X = "int x;\n"


def _hostile(path):
    """Is this a name git refuses to add, because it reads it as its own folder (.git, git~1 and their spellings)?"""
    low = path.lower()
    return b".git" in low or b"git~" in low


def _plant_files_hook(paths):
    """Shell lines that make each of @paths (bytes) as a new file with the planted bytes, in the hook's work tree."""
    lines = []
    for p in paths:
        rel = os.fsdecode(p)
        folder = os.path.dirname(rel)
        if folder:
            lines.append("mkdir -p %s" % shlex.quote(folder))
        lines.append("printf 'PLANTED\\n' > %s" % shlex.quote(rel))
    return "".join(line + "\n" for line in lines)


def _hooked(ws, paths, format_t=True, plant=False):
    """A repository whose pre-commit hook formats t.c and makes @paths as new files in the copy.

    The hooks' changes are what they leave in the work tree, and git adds no path through a name it reads as its own
    folder, so a hostile name cannot be made by a hook: the editor is told to offer it as a file the hooks made
    (the test seam), and the apply owner judges it as it judges every path.  @plant: offer every path through the
    seam, for a path no hook can write (through a link that leads outside the sandbox)."""
    def seamed(p):
        return plant or _hostile(p)

    real = [p for p in paths if not seamed(p)]
    body = (FORMAT_T if format_t else "#!/bin/sh\n") + _plant_files_hook(real)
    _hooks(ws, {"pre-commit": body})
    PLANTED_PATHS[str(ws.parent)] = [p for p in paths if seamed(p)]


def _whole_screen(s):
    """Every row of the screen: the hooks' question is a box over it, not a line of Messages."""
    return "\n".join(r.rstrip() for r in s.display(drain=0))


def _answer_the_question(s, trace, key):
    """Wait for the question about the hooks' changes or the end of the commit, and answer the question when asked."""
    ends = _trace_text(trace).count(COMMIT_ENDS)

    def ended():
        return _trace_text(trace).count(COMMIT_ENDS) > ends

    def asked_and_settled():
        text = _trace_text(trace)
        opened = text.count(BOX_OPENED)
        return opened > 0 and text.count(BOX_SETTLED) == opened and QUESTION in _whole_screen(s)

    assert wait_until(s, lambda: ended() or asked_and_settled(), 60, what="the question or the end"), \
        _trace_text(trace)[-400:]
    if not ended():
        s.key(key, delay=1.0)


def _apply(tmp_path, ws, command=RUN_EDIT, more=None, before_c=None, after_c=None, filename="t.c"):
    """Run @command, press c, answer the question with `a`, wait for the commit's end; (Messages text, trace).

    @before_c(s) runs before `c`, @after_c(s) after the commit's end and while the editor still runs (the editor's own
    emergency copy of a window is made when it ends, so a row that looks at the project looks before that)."""
    def steps(s, trace):
        if before_c:
            before_c(s)
        _press_c(s)
        _answer_the_question(s, trace, KEY_APPLY)
        _end_of_commit(s, trace)
        if after_c:
            after_c(s)
    return _session(tmp_path, ws, command, steps, more, filename=filename)


def _exists(ws, rel):
    return os.path.lexists(str(ws / rel))


# ---- Q5: no path through a name git reads as its own folder is written ------------------------------------------
GIT_SPELLINGS = [
    b"vend/.git/commondir2", b"x/.GIT/planted", b"x/.Git/planted", b"x/.git./planted", b"x/.git /planted",
    b"x/GIT~1/planted", b"x/.git:$INDEX_ALLOCATION/planted", b"x/.gi\xe2\x80\x8ct/planted", b"x/.g\xef\xbb\xbfit/planted",
    b"x/.\xe2\x81\xaagit/planted",
]


# @scenario SC-ai-contain-d185-apply-dot-git
@pytest.mark.parametrize("spelling", GIT_SPELLINGS, ids=[s.decode("latin-1") for s in GIT_SPELLINGS])
def test_a_a_path_through_dot_git_is_never_written(tmp_path, spelling):
    ws = tmp_path / "ws"
    _hooked(ws, [spelling])
    if spelling.startswith(b"vend/"):
        (ws / "vend").mkdir()
        _git(ws / "vend", "init", "-q")                    # an untracked nested clone the user has
    else:
        folder = os.path.join(os.fsencode(str(ws)), os.path.dirname(spelling))
        os.makedirs(folder)                                # the folder is there, so only the judge can refuse the file
        with open(os.path.join(folder, b"mine"), "w") as fp:
            fp.write("mine\n")
    shown, trace = _apply(tmp_path, ws)
    wrote = [os.path.join(r, n) for r, _d, files in os.walk(str(ws)) for n in files + _d if n == "planted" or n == "commondir2"]
    assert not wrote, "the apply wrote a file of a path through a name git reads as its own folder: %s\n%s" % (wrote, shown[-600:])
    # the end state alone cannot tell a refused path from one written and put back after git refused it: the
    # plan itself must have refused it, before any byte was written
    assert "changeset commit applied hook changes n=1" in trace, "the plan wrote the file and put it back:\n" + shown[-600:]
    if spelling.isascii():            # a name with invisible code points is drawn cut at the window's edge
        assert "cannot be applied" in shown, "the plan did not say it refused the path:\n" + shown[-600:]


# ---- a refused commit leaves nothing written or staged ---------------------------------------------------------------
# @scenario SC-ai-contain-d185-apply-failed-commit
def test_a_a_refused_commit_leaves_nothing_written_or_staged(tmp_path):
    ws = tmp_path / "ws"
    _hooked(ws, [b"gen/new/x.c"])
    seen = {}

    def before_c(s):
        seen["porcelain"] = _porcelain(ws, tmp_path)
        seen["head"] = _head(ws, tmp_path)

    def after_c(s):
        seen["after"] = _porcelain(ws, tmp_path)
        seen["text"] = (ws / "t.c").read_text()
        seen["gen"] = _exists(ws, "gen")

    shown, trace = _apply(tmp_path, ws, more=FAILS_AT_INDEX, before_c=before_c, after_c=after_c)
    assert _head(ws, tmp_path) == seen["head"], "a commit was made:\n" + trace[-400:]
    assert seen["text"] == RUN_X, "t.c keeps the formatter's bytes after the commit failed:\n" + shown[-600:]
    assert not seen["gen"], "a file or folder the apply made is still there"
    assert seen["after"] == seen["porcelain"], "something was left staged or changed:\n" + seen["after"]
    assert PUT_BACK_WORDS.search(shown), "the user is not told the changes were put back:\n" + shown[-600:]


# ---- all or none --------------------------------------------------------------------------------------------------------
# @scenario SC-ai-contain-d185-apply-one-bad-path
def test_a_one_bad_path_is_named_and_left_out_and_the_rest_is_applied(tmp_path):
    ws = tmp_path / "ws"
    _hooked(ws, [b"gen/ok.c", b"x/GIT~1/planted"])
    for folder in ("gen", "x/GIT~1"):                       # the folders are there, so only the judge can refuse a file
        (ws / folder).mkdir(parents=True)
        (ws / folder / "mine").write_text("mine\n")
    shown, trace = _apply(tmp_path, ws)
    assert "cannot be applied" in shown, "the refusal is not said:\n" + shown[-600:]
    assert "x/GIT~1/planted" in shown, "the file that cannot be applied is not named:\n" + shown[-600:]
    assert not _exists(ws, "x/GIT~1/planted"), "a path git reads as its own folder was written"
    assert (ws / "t.c").read_text() == FORMATTED_T, "`a` did not apply the files that can be applied:\n" + shown[-600:]
    assert (ws / "gen/ok.c").read_text() == PLANTED, "the other new file was not applied"


# @scenario SC-ai-contain-d185-apply-link-out
def test_a_a_path_through_a_link_out_of_the_workspace_is_never_written(tmp_path):
    ws = tmp_path / "ws"
    outside = tmp_path / "outside"
    outside.mkdir()
    _hooked(ws, [b"cache/evil.txt"], plant=True)
    (ws / "cache").symlink_to(outside)                     # an untracked link the user has (a cache, a build folder)
    shown, trace = _apply(tmp_path, ws)
    assert not (outside / "evil.txt").exists(), "the editor wrote a hook's file outside the workspace:\n" + shown[-600:]
    assert (ws / "t.c").read_text() == FORMATTED_T, "the file that can be applied was not, because another could not be"


FOLD_PAIRS = [
    pytest.param([b"Gen.c", b"gen.c"], id="case"),
    pytest.param([b"caf\xc3\xa9.c", b"cafe\xcc\x81.c"], id="accent"),
]


# @scenario SC-ai-contain-d185-apply-fold
@pytest.mark.parametrize("pair", FOLD_PAIRS)
def test_a_two_names_that_fold_equal_are_both_refused(tmp_path, pair):
    ws = tmp_path / "ws"
    _hooked(ws, pair)
    shown, trace = _apply(tmp_path, ws)
    written = [n for n in os.listdir(str(ws)) if n.lower().startswith("gen") or n.startswith("caf")]
    assert not written, "two names a file system reads as one were written: %s\n%s" % (written, shown[-600:])
    assert (ws / "t.c").read_text() == FORMATTED_T, "the formatter change was not applied because two other names were refused"


# @scenario SC-ai-contain-d185-apply-fold-taken
def test_a_new_name_that_folds_to_one_the_folder_holds_is_refused(tmp_path):
    ws = tmp_path / "ws"
    _hooked(ws, [b"gen.c"])
    (ws / "Gen.c").write_text("mine\n")                   # the user's own, untracked
    shown, trace = _apply(tmp_path, ws)
    assert not _exists(ws, "gen.c"), "a new name was written beside one a case-folding file system reads as the same"
    assert (ws / "Gen.c").read_text() == "mine\n"


# @scenario SC-ai-contain-d185-apply-new-folder
def test_a_a_new_file_in_a_new_folder_is_made_and_put_back(tmp_path):
    ws = tmp_path / "ws"
    _hooked(ws, [b"gen/new/x.c"])
    shown, trace = _apply(tmp_path, ws, more=FAILS_AT_INDEX)
    assert not _exists(ws, "gen"), "a folder the apply made stands after the failure:\n" + shown[-600:]
    second = tmp_path / "two"
    second.mkdir()
    ws2 = second / "ws"
    _hooked(ws2, [b"gen/new/x.c"])
    shown, trace = _apply(second, ws2)
    assert (ws2 / "gen" / "new" / "x.c").read_text() == PLANTED, "the new file in its new folders was not applied:\n" + shown[-600:]
    assert _host(ws2, second / "hosthome", "show", "HEAD:gen/new/x.c")[1] == PLANTED, "it is not in the commit"


# ---- a file open in a window --------------------------------------------------------------------------------------------
def _unsaved_session(tmp_path, ws, edit_window, hook_target):
    """The editor started on @hook_target's file, the window edited or not, the run changing both files, then `c` and the answer."""
    env, trace = _env(tmp_path, RUN_TWO)
    with WpeSession(str(ws), ORIG, filename=hook_target, env_extra=env, cols=160, rows=40) as s:
        if edit_window:
            s.key("z", delay=0.6)
        _open_review(s, trace)
        _press_c(s)
        _answer_the_question(s, trace, KEY_APPLY)
        if COMMIT_ENDS not in _trace_text(trace):
            arm_the_open_question(s)                  # the `a` was no answer of this box: a letter that means nothing unarms it
            s.key(KEY_WITHOUT, delay=1.0)             # nothing the box can apply: the box offers only `w`
        _end_of_commit(s, trace)
        s._drain(0.8)
        shown = _screen(s)
        s.key("a", delay=0.8)
    return shown, _trace_text(trace)


FORMAT_U = "#!/bin/sh\nprintf 'int  u2 ;\\n' > u.c\ngit add u.c\n"


# @scenario SC-ai-contain-d185-apply-unsaved
def test_a_an_open_unsaved_file_is_not_applied(tmp_path):
    ws = tmp_path / "ws"
    _hooks(ws, {"pre-commit": FORMAT_U})
    shown, trace = _unsaved_session(tmp_path, ws, True, "u.c")
    assert (ws / "u.c").read_text() == "int u2;\n", "a change was written under a window with unsaved text:\n" + shown[-600:]


# @scenario SC-ai-contain-d185-apply-saved
def test_a_an_open_saved_file_is_applied_and_its_window_is_not_stale(tmp_path):
    ws = tmp_path / "ws"
    _hooks(ws, {"pre-commit": FORMAT_U})
    shown, trace = _unsaved_session(tmp_path, ws, False, "u.c")
    assert (ws / "u.c").read_text() == "int  u2 ;\n", "the formatter's change of a file open without changes was not applied:\n" + shown[-600:]
    assert _host(ws, tmp_path / "hosthome", "show", "HEAD:u.c")[1] == "int  u2 ;\n"


# ---- an editor killed in the middle of an apply -----------------------------------------------------------------------------
def _apply_journals(tmp_path):
    folder = _journal_folder(tmp_path)
    try:
        return sorted(n for n in os.listdir(str(folder)) if n.startswith("apply-"))
    except OSError:
        return []


def _kill_at(tmp_path, ws, point, paths=(b"gen/new/x.c",)):
    """Start an editor whose apply waits at @point, wait for it, and kill it by its exact pid; the trace of the dead editor."""
    _hooked(ws, list(paths))
    env, trace = _env(tmp_path, RUN_EDIT, {HOLD: point})
    with WpeSession(str(ws), ORIG, env_extra=env, cols=160, rows=40) as s:
        _open_review(s, trace)
        _press_c(s)
        _answer_the_question(s, trace, KEY_APPLY)
        expect_until(s, lambda: ("apply hold %s" % point) in _trace_text(trace), 90, "the apply to wait at " + point)
        s.kill_editor()
        expect_until(s, lambda: s.exit_code() is not None, 20, "the editor to end")
    return _trace_text(trace)


def _next_start(tmp_path, folder, until, more=None, filename="z.c", tmo=40):
    """Start another editor in @folder, open the assistant, and wait until @until() holds; the trace of that editor."""
    env, trace = _env(tmp_path, RUN_EDIT, more)
    env["XWPE_AI_TRACE"] = str(tmp_path / "trace2.txt")
    trace = tmp_path / "trace2.txt"
    with WpeSession(str(folder), ORIG, filename=filename, env_extra=env, cols=160, rows=40) as s:
        s.key(ALT.AI)
        expect_until(s, until, tmo, "the next editor to act on the journal")
        s._drain(0.8)
    return _trace_text(trace)


# @scenario SC-ai-contain-d185-apply-kill
def test_a_a_killed_editor_puts_the_files_back_at_the_next_start(tmp_path):
    ws = tmp_path / "ws"
    _kill_at(tmp_path, ws, "1")
    assert (ws / "gen" / "new" / "x.c").read_text() == PLANTED, "the first file was not written before the kill"
    assert _apply_journals(tmp_path), "no journal of the apply stands after the kill"
    trace = _next_start(tmp_path, ws, lambda: not _exists(ws, "gen"))
    assert not _exists(ws, "gen"), "the file and the folders the dead editor's apply made are still there"
    assert (ws / "t.c").read_text() == RUN_X
    assert PUT_BACK_WORDS.search(trace), "the next editor did not say it put the files back:\n" + trace[-600:]
    assert not _apply_journals(tmp_path), "the journal or its side folder stands after the replay: %s" % _apply_journals(tmp_path)


# @scenario SC-ai-contain-d185-apply-kill-user-change
def test_a_a_file_the_user_changed_after_the_kill_is_left(tmp_path):
    ws = tmp_path / "ws"
    _kill_at(tmp_path, ws, "1")
    (ws / "gen" / "new" / "x.c").write_text("the user's own text\n")
    trace = _next_start(tmp_path, ws, lambda: LEFT_WORDS in _trace_text(tmp_path / "trace2.txt"))
    assert (ws / "gen" / "new" / "x.c").read_text() == "the user's own text\n", "the replay overwrote a file the user changed"
    assert LEFT_WORDS in trace


# @scenario SC-ai-contain-d185-apply-kill-published
def test_a_a_kill_after_the_publish_keeps_the_committed_files(tmp_path):
    ws = tmp_path / "ws"
    _kill_at(tmp_path, ws, "published")
    head = _head(ws, tmp_path)
    trace = _next_start(tmp_path, ws, lambda: COMMITTED_WORDS in _trace_text(tmp_path / "trace2.txt"))
    assert COMMITTED_WORDS in trace, trace[-600:]
    assert (ws / "gen" / "new" / "x.c").read_text() == PLANTED and (ws / "t.c").read_text() == FORMATTED_T, "the replay undid files under a published commit"
    assert _head(ws, tmp_path) == head
    assert "gen/new/x.c" not in _porcelain(ws, tmp_path), "the committed file shows as changed: " + _porcelain(ws, tmp_path)
    assert not _apply_journals(tmp_path), "the journal stands after the replay"


# @scenario SC-ai-contain-d185-apply-kill-no-git
def test_a_a_kill_with_git_unavailable_keeps_the_journal(tmp_path):
    ws = tmp_path / "ws"
    _kill_at(tmp_path, ws, "1")
    before = _apply_journals(tmp_path)
    trace = _next_start(tmp_path, ws, lambda: GIT_UNANSWERED_WORDS in _trace_text(tmp_path / "trace2.txt"), more=GIT_FAILS)
    assert GIT_UNANSWERED_WORDS in trace, trace[-600:]
    assert (ws / "gen" / "new" / "x.c").read_text() == PLANTED, "the files were touched while git could not answer"
    assert _apply_journals(tmp_path) == before and before, "the record or its side folder is gone though nothing was decided"
    (tmp_path / "trace2.txt").unlink()
    _next_start(tmp_path, ws, lambda: not _exists(ws, "gen"))
    assert not _exists(ws, "gen") and (ws / "t.c").read_text() == RUN_X, "a later start did not put the files back"
    assert not _apply_journals(tmp_path), "the record or its side folder stands after it was decided"


# @scenario SC-ai-contain-d185-apply-kill-other-folder
def test_a_a_kill_in_another_workspace_is_kept_for_it(tmp_path):
    ws = tmp_path / "ws"
    _kill_at(tmp_path, ws, "1")
    other = tmp_path / "other"
    _repo(other)
    before = _apply_journals(tmp_path)
    trace = _next_start(tmp_path, other, lambda: OTHER_FOLDER_WORDS in _trace_text(tmp_path / "trace2.txt"))
    assert OTHER_FOLDER_WORDS in trace, trace[-600:]
    assert _apply_journals(tmp_path) == before and before, "the record was removed by an editor of another folder"
    assert (ws / "gen" / "new" / "x.c").exists()
    (tmp_path / "trace2.txt").unlink()
    _next_start(tmp_path, ws, lambda: not _exists(ws, "gen"))
    assert not _exists(ws, "gen") and not _apply_journals(tmp_path), "a start in the first folder did not finish it"
