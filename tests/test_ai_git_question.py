"""AI assistant -- a question put to the editor's git ends in a reply the editor names.

Every yes/no question of the checkpoint and the review is answered by the exit number of its line, and a
start that got no answer (the sandbox that holds git would not start, or git ran and gave neither answer) is
one line of the assistant's trace that names the question.  The test seam rows git-refused and git-unanswered
(tests/git_questions.py holds the question numbers) make one question end that way, at one start of it, without
breaking every other start of the editor's git.

Rows for what the pane says after each question are the passes that give each caller its sentence; these rows
are the owner's: the same sentence for the seam and for the real refusal, the trace line, and the addressing.
"""
import os
import re
import shutil
import subprocess

import pytest
import gui_owner
import host_git
from host_tools import needs
from build_config import requires
from test_ai_changeset import ORIG, _trace_text
from test_ai_contain_d185_commit import RUN_EDIT, _env, _press_c, _session
from test_ai_contain_git_escapes import _git, _repo, SEED
from wpe_driver import ALT, WpeSession, wait_trace, wait_until
from git_questions import refused, unanswered

pytestmark = [
    requires("enable-ai"),
    needs("git"),
    needs("fact:namespaces"),
]

WRAPPER_BROKEN = {"XWPE_TEST_FAULT": "contain-wrapper:1"}
# The variable the wrapper step used to be read from: nothing reads it any more.
STRAY_WRAPPER_WORD = {"XWPE_TEST_FAIL": "contain-wrapper"}
SANDBOX_REFUSED_PANE = "the sandbox that holds git could not be started on this system"
COPIES_ONLY = "so only the files open in the editor are kept. The review cannot see changes to other files."
CHECKPOINT_REFUSED_SENTENCE = "checkpoint: " + SANDBOX_REFUSED_PANE + ", " + COPIES_ONLY
CHECKPOINT_UNANSWERED_SENTENCE = "checkpoint: git did not answer, " + COPIES_ONLY
NO_COMMIT_YET_TRACE = "checkpoint: nothing committed yet, snapshot copies of the open files only"
NO_COMMIT_YET_PANE_END = "The review's c (commit) comes after the first commit."    # the pane's last row of that sentence
QUESTION_LINE = "git question "
CHECKPOINT_IS_GIT = "checkpoint git ref="


def _squeezed(text):
    """The screen text with its borders and line breaks gone, so a sentence the pane wrapped reads whole."""
    return " ".join(text.replace("│", " ").split())


NOISE_TOKENS_BETWEEN_WORDS = 14    # the other windows' border cells and text a wrapped row has between its pieces


def _says(pane, sentence):
    """Does @pane hold @sentence, word for word and in order, though the pane wrapped it between other windows?

    A wrapped row starts with the border cell of the window beside it, glued to its first word, so a word is
    found at the end of a token.
    """
    tokens = pane.split()
    at = 0
    for number, word in enumerate(sentence.split()):
        last = len(tokens) if number == 0 else min(len(tokens), at + 1 + NOISE_TOKENS_BETWEEN_WORDS)
        found = [i for i in range(at, last) if tokens[i].endswith(word)]
        if not found:
            return False
        at = found[0] + 1
    return True


def _unborn_repo(folder):
    """A repository whose branch has no commit yet, with one file added to its index."""
    folder.mkdir(parents=True, exist_ok=True)
    (folder.parent / "hosthome").mkdir(exist_ok=True)
    _git(folder, "init", "-q")
    (folder / "t.c").write_text(SEED)
    _git(folder, "add", "t.c")


def _pane_after_checkpoint(tmp_path, name, more, make_repo=_repo):
    """Run the mock assistant's edit in a new repository with @more in its environment; (pane text, trace)."""
    home = tmp_path / name
    home.mkdir()
    ws = home / "ws"
    make_repo(ws)
    seen = {}

    def look(s, trace):
        s._drain(1.0)
        seen["screen"] = _squeezed("\n".join(r.rstrip() for r in s.display(drain=0)))

    _, trace = _session(home, ws, RUN_EDIT, look, more=more)
    return seen["screen"], trace


def _lines_naming(trace, question):
    """The trace lines that say a start of @question got no answer."""
    return [l for l in trace.splitlines() if (QUESTION_LINE + question + " ") in l]


# @scenario SC-ai-agent-99
def test_a_refused_question_by_the_seam_says_what_a_refused_sandbox_says(tmp_path):
    """git-refused:inside ends the first question as the sandbox's own refusal does, and the pane says the same.

    Red on a tree with no such row: the editor stops at its start (a fault name it does not know), and the
    wrapper broken by hand is the only way to the sentence.
    """
    by_wrapper, _ = _pane_after_checkpoint(tmp_path, "wrapper", dict(WRAPPER_BROKEN))
    by_seam, trace = _pane_after_checkpoint(tmp_path, "seam", refused("inside"))
    assert SANDBOX_REFUSED_PANE in by_wrapper, by_wrapper[-800:]
    assert SANDBOX_REFUSED_PANE in by_seam, by_seam[-800:]
    assert any("reply=refused" in l for l in _lines_naming(trace, "inside")), trace[-800:]


# @scenario SC-ai-agent-99
@pytest.mark.parametrize("guard", ["with the guard", "without the guard"])
def test_a_stray_wrapper_word_in_the_environment_leaves_the_sandbox_starting(tmp_path, guard):
    """XWPE_TEST_FAIL=contain-wrapper left in a shell does not refuse the sandbox that holds git.

    Red when the editor reads that variable itself: the checkpoint's pane then says the sandbox could not
    be started and the trace holds no checkpoint ref.  The seam form (XWPE_TEST_FAULT with the guard,
    WRAPPER_BROKEN) still refuses it, in the row above.
    """
    more = dict(STRAY_WRAPPER_WORD)
    if guard == "without the guard":
        more[gui_owner.TEST_SEAMS_GUARD_VAR] = None
        # Without the guard the row's folder is not told to be a project: the editor holds a home as it
        # does for a user, so the home is a folder of its own beside the project, as a user's is.
        user_home = tmp_path / "userhome"
        user_home.mkdir()
        more["HOME"] = str(user_home)
    pane, trace = _pane_after_checkpoint(tmp_path, "stray", more)
    assert SANDBOX_REFUSED_PANE not in pane, pane[-800:]
    assert CHECKPOINT_IS_GIT in trace, "the sandbox was refused:\n" + trace[-800:]


# @scenario SC-ai-agent-99
def test_a_question_that_got_no_answer_is_one_trace_line_naming_it(tmp_path):
    """git-unanswered:diff names the question "diff" in the trace and leaves the rest of git working.

    Red on a tree with no owner: no line names the question, and the seam row is unknown.
    """
    _, trace = _pane_after_checkpoint(tmp_path, "diff", unanswered("diff"))
    lines = _lines_naming(trace, "diff")
    assert lines, "no line names the question:\n" + trace[-800:]
    assert all("reply=unanswered status=3" in l for l in lines), lines
    assert CHECKPOINT_IS_GIT in trace, "the other questions were refused too:\n" + trace[-800:]


GIT_SAYS = "fatal: stand-in write-tree failure"


# @scenario SC-ai-agent-99
def test_a_checkpoint_git_that_fails_leaves_its_first_line_in_the_trace(tmp_path):
    """A git that exits 128 with a message: the trace line of the question carries the first line it said.

    Red before this pass: the line held the status only, and a red CI run named neither the verb nor the cause.
    """
    stand_in = _failing_git(tmp_path, "write-tree", says=GIT_SAYS)
    path = "%s:%s" % (stand_in, os.environ.get("PATH", "/usr/bin:/bin"))
    _, trace = _pane_after_checkpoint(tmp_path, "says", {"PATH": path})
    lines = _lines_naming(trace, "checkpoint")
    assert lines, "no line names the question:\n" + trace[-800:]
    assert any("reply=unanswered status=128 said=" + GIT_SAYS in l for l in lines), lines


# @scenario SC-ai-agent-99
def test_a_row_from_the_second_start_leaves_the_first_alone(tmp_path):
    """git-unanswered:where@2 lets the first start of the question about HEAD answer and fails the rest.

    The question "where" is asked when the review opens, at `c`, and when the review ends; the row that
    starts at 2 loses one start fewer than the row that starts at 1.
    Red when the entry is not honoured: both rows lose the same starts.
    """
    lost = {}
    for start in (1, 2):
        home = tmp_path / ("from%d" % start)
        home.mkdir()
        ws = home / "ws"
        _repo(ws)

        def press_c(s, trace):
            _press_c(s)
            s._drain(2.0)

        _, trace = _session(home, ws, RUN_EDIT, press_c, more=unanswered("where", start=start))
        lost[start] = len(_lines_naming(trace, "where"))
    assert lost[2] >= 1 and lost[1] == lost[2] + 1, lost


COMMIT_WHERE_START = 3    # the question "where" is started when the review opens, at `c`, and after the commit
BLAMES_A_FILTER = "a filter of yours"
VERIFY_NOT_ANSWERED_WORDS = "could not be checked: git did not answer"


# @scenario SC-ai-agent-99
def test_a_head_git_did_not_answer_after_the_commit_is_not_blamed_on_the_users_filter(tmp_path):
    """git-unanswered:where at the start after the commit: the pane says git did not answer, not "a filter of yours".

    Red before this pass: the check of the new commit reads no answer as other bytes and names the user's filter.
    """
    home = tmp_path / "verify"
    home.mkdir()
    ws = home / "ws"
    _repo(ws)

    def press_c(s, trace):
        _press_c(s)
        assert wait_trace(s, trace, "changeset commit verify differs", 60)
        s._drain(1.0)

    shown, trace = _session(home, ws, RUN_EDIT, press_c, more=unanswered("where", start=COMMIT_WHERE_START))
    text = _squeezed(shown)
    assert len(_lines_naming(trace, "where")) == 1, _lines_naming(trace, "where")
    assert VERIFY_NOT_ANSWERED_WORDS in text, text[-800:]
    assert BLAMES_A_FILTER not in text, text[-800:]


# ---- the lines themselves: each ends with the exit number the owner reads --------------------------------
# The lines are the string literals of the macros in we_ai_ws.c; the rows run them with the host's git and
# the shell the sandbox gives, so a line that ends with the status of a command instead of the test of its
# answer (a "false" with exit 0, an empty listing with exit 0) is red here and nowhere else.

SOURCE = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "we_ai_ws.c")
GIT_IDENT = ["-c", "user.name=p", "-c", "user.email=p@x", "-c", "commit.gpgsign=false"]
LINE_NEITHER = 3


def _macro_text(name, defines):
    """The text of the line macro @name: its string literals joined, the macros it names expanded."""
    out = []
    for token in re.findall(r'"(?:[^"\\]|\\.)*"|[A-Za-z_][A-Za-z0-9_]*', defines[name]):
        if token.startswith('"'):
            out.append(bytes(token[1:-1], "utf-8").decode("unicode_escape"))
        elif token == "WS_GIT_WORD":
            out.append("git")
        elif token in defines:
            out.append(_macro_text(token, defines))
    return "".join(out)


def _line_macros():
    """Every #define of we_ai_ws.c with its continuation lines, comments dropped: name -> body text."""
    with open(SOURCE, encoding="utf-8", errors="replace") as fp:
        text = fp.read()
    defines = {}
    for m in re.finditer(r"^#define[ \t]+([A-Za-z_][A-Za-z0-9_]*)((?:[^\n\\]|\\\n|\\.)*)", text, re.M):
        body = re.sub(r"/\*.*?\*/", " ", m.group(2).replace("\\\n", " "), flags=re.S)
        defines[m.group(1)] = body
    return defines


def _failing_git(folder, verb, says=""):
    """A folder with a `git` that fails (exit 128) when @verb is among its words and is git otherwise.

    @says, when given, is the line it prints on its error output first, as git does when it fails."""
    bin_dir = folder / "failing-git"
    bin_dir.mkdir()
    script = bin_dir / "git"
    script.write_text('#!/bin/sh\nfor a in "$@"; do [ "$a" = "%s" ] && { %s exit 128; }; done\nexec %s "$@"\n'
                      % (verb, ("echo '%s' >&2;" % says) if says else "", host_git.real_path()))
    script.chmod(0o755)
    return bin_dir


def _run_line(name, folder, *args, git_dir=None):
    """The exit number of the product's line @name (see _run_line_full)."""
    return _run_line_full(name, folder, *args, git_dir=git_dir)[0]


def _run_line_full(name, folder, *args, git_dir=None):
    """Run the product's line @name with its %s words filled by @args, in a clean shell; (exit number, output).

    @git_dir, when given, is put first on the PATH so its `git` answers for the line.  The line has a folder of
    its own to write in, as the editor gives one to each question.
    """
    room = folder / "room-out"
    room.mkdir(exist_ok=True)
    line = _macro_text(name, _line_macros())
    shell_line = line % tuple("'%s'" % a for a in args)
    path = os.environ.get("PATH", "/usr/bin:/bin")
    env = {"PATH": "%s:%s" % (git_dir, path) if git_dir else path, "GIT_CONFIG_NOSYSTEM": "1",
           "GIT_CEILING_DIRECTORIES": str(folder), "WS_OUT": str(room)}
    done = gui_owner.run_tool(["sh", "-c", shell_line], 30, cwd=str(folder), home=str(folder), extra_env=env)
    return done.returncode, done.stdout.decode("utf-8", "replace")


def _plain_repo(folder, commit=True):
    folder.mkdir(parents=True)
    host_git.run([*GIT_IDENT, "-C", str(folder), "init", "-q"], check=True, env={"PATH": os.environ["PATH"]})
    if commit:
        host_git.run([*GIT_IDENT, "-C", str(folder), "commit", "-q", "--allow-empty", "-m", "x"], check=True,
                     env={"PATH": os.environ["PATH"]})


def test_the_inside_line_ends_one_for_the_git_folder_and_for_a_folder_that_is_no_repository(tmp_path):
    """exit 0 only for "true": git's own folder prints "false" with exit 0, a folder outside any repository is 128.

    Red when the line ends with the status of rev-parse: the git folder is then read as a work tree.
    """
    _plain_repo(tmp_path / "r")
    (tmp_path / "plain").mkdir()
    assert _run_line("WS_INSIDE_LINE", tmp_path, tmp_path / "r") == 0
    assert _run_line("WS_INSIDE_LINE", tmp_path, tmp_path / "r" / ".git") == 1
    assert _run_line("WS_INSIDE_LINE", tmp_path, tmp_path / "plain") == 1
    assert _run_line("WS_INSIDE_LINE", tmp_path, tmp_path / "missing") == LINE_NEITHER


def test_the_unborn_line_tells_a_branch_with_no_commit_from_a_commit_and_a_detached_head(tmp_path):
    """exit 0 for a branch that names nothing, 1 for a commit or a detached HEAD, 3 when git fails.

    Red when the line prints a word and ends 0 whatever it found: every repository then reads as unborn.
    """
    _plain_repo(tmp_path / "new", commit=False)
    _plain_repo(tmp_path / "old")
    assert _run_line("WS_UNBORN_LINE", tmp_path, tmp_path / "new") == 0
    assert _run_line("WS_UNBORN_LINE", tmp_path, tmp_path / "old") == 1
    host_git.run([*GIT_IDENT, "-C", str(tmp_path / "old"), "checkout", "-q", "--detach"], check=True,
                 env={"PATH": os.environ["PATH"]})
    assert _run_line("WS_UNBORN_LINE", tmp_path, tmp_path / "old") == 1
    assert _run_line("WS_UNBORN_LINE", tmp_path, tmp_path / "missing") == LINE_NEITHER


def test_the_filter_line_reads_the_value_after_the_last_colon_of_git_s_answer(tmp_path):
    """exit 0 when a driver is named, 1 for unspecified or unset, whatever the file's own name holds.

    A file named "y: unspecified" with a filter set used to read as "no filter".  Red when the line looks for
    the words anywhere in git's answer.
    """
    _plain_repo(tmp_path / "r")
    (tmp_path / "r" / ".gitattributes").write_text("a.x filter=foo\ny* filter=evil\n")
    for name in ("a.x", "b.y", "y: unspecified", "y: unset"):
        (tmp_path / "r" / name).write_text("x\n")
    assert _run_line("WS_FILTER_LINE", tmp_path, tmp_path / "r", "a.x") == 0
    assert _run_line("WS_FILTER_LINE", tmp_path, tmp_path / "r", "b.y") == 1
    assert _run_line("WS_FILTER_LINE", tmp_path, tmp_path / "r", "y: unspecified") == 0
    assert _run_line("WS_FILTER_LINE", tmp_path, tmp_path / "r", "y: unset") == 0
    assert _run_line("WS_FILTER_LINE", tmp_path, tmp_path / "missing", "a.x") == LINE_NEITHER


def test_the_link_line_is_yes_for_a_link_and_no_for_a_file_or_a_name_that_is_not_there(tmp_path):
    """exit 0 for mode 120000, 1 for another mode or no entry (ls-tree prints nothing and exits 0 for it).

    Red when the line ends with ls-tree's status: a name that is not in the checkpoint reads as a link.
    """
    _plain_repo(tmp_path / "r", commit=False)
    (tmp_path / "r" / "f").write_text("x\n")
    os.symlink("f", tmp_path / "r" / "l")
    host_git.run([*GIT_IDENT, "-C", str(tmp_path / "r"), "add", "f", "l"], check=True, env={"PATH": os.environ["PATH"]})
    host_git.run([*GIT_IDENT, "-C", str(tmp_path / "r"), "commit", "-q", "-m", "x"], check=True, env={"PATH": os.environ["PATH"]})
    assert _run_line("WS_LINK_LINE", tmp_path, tmp_path / "r", "HEAD", "./l") == 0
    assert _run_line("WS_LINK_LINE", tmp_path, tmp_path / "r", "HEAD", "./f") == 1
    assert _run_line("WS_LINK_LINE", tmp_path, tmp_path / "r", "HEAD", "./nope") == 1
    assert _run_line("WS_LINK_LINE", tmp_path, tmp_path / "missing", "HEAD", "./l") == LINE_NEITHER


def test_a_value_line_ends_three_when_git_fails_and_never_hides_it_behind_echo(tmp_path):
    """The lines that print a value (where HEAD stands, how the repository signs, a file's hash) end 3 when a
    git command inside fails, and print their values when it does not.

    Red when a line prints a value with `echo name=$(git ...)`: echo ends 0, so a git that failed reads as an
    empty value that was answered.
    """
    _plain_repo(tmp_path / "r")
    (tmp_path / "r" / "f").write_text("x\n")
    repo = tmp_path / "r"
    ok_status, ok_out = _run_line_full("WS_COMMIT_WHERE_FMT", tmp_path, repo)
    assert ok_status == 0 and "head=" in ok_out and "sym=refs/heads/" in ok_out, (ok_status, ok_out)
    assert _run_line_full("WS_SIGN_SETTINGS_FMT", tmp_path, repo)[0] == 0
    assert _run_line_full("WS_HASH_LINE", tmp_path, repo, "", "f", "HEAD")[0] == 0
    cases = (("WS_COMMIT_WHERE_FMT", "rev-parse", (repo,)),
             ("WS_COMMIT_WHERE_FMT", "symbolic-ref", (repo,)),
             ("WS_SIGN_SETTINGS_FMT", "config", (repo,)),
             ("WS_HASH_LINE", "hash-object", (repo, "", "f", "HEAD")))
    for number, (name, verb, args) in enumerate(cases):
        folder = tmp_path / ("fail%d" % number)
        folder.mkdir()
        status, out = _run_line_full(name, tmp_path, *args, git_dir=_failing_git(folder, verb))
        assert status == LINE_NEITHER, (name, verb, status, out)
        assert out == "", (name, verb, "a value was printed after git failed:", out)


# ---- the review's read path: a git that gave no answer is said as not read, never as the user's settings ----

ROW_BLAMING_FILTER = "no difference after your filter"
ROW_BLAMING_SETTINGS = "diff settings show no difference"
SANDBOX_NOTE_WORDS = "the sandbox that holds git could not be started"
LIST_NOTE_WORDS = "git could not list"


def _review_of_edit(tmp_path, name, more, command=RUN_EDIT, prepare=None, steps=None):
    """Run @command in a new repository (after @prepare(ws)) with @more armed; (the Messages text, the trace)."""
    home = tmp_path / name
    home.mkdir()
    ws = home / "ws"
    _repo(ws)
    if prepare:
        prepare(ws, home)
    return _session(home, ws, command, steps or (lambda s, trace: None), more=more)


def _review_of_edit_to_the_key(tmp_path, name, more, command=RUN_EDIT, prepare=None, steps=None):
    """As _review_of_edit; (the Messages text, the trace as it stood when the row pressed its closing key, the
    trace at the end).  The key stops the wait for git: the reads that follow it are refused and do not ask, and
    the review says it is not over, so they are not the reads the review made."""
    before = {}

    def up_to_the_key(s, trace):
        if steps:
            steps(s, trace)
        before["trace"] = _trace_text(trace)

    shown, after = _review_of_edit(tmp_path, name, more, command, prepare, up_to_the_key)
    return shown, before["trace"], after


def _row_of(shown, name):
    """The squeezed Messages lines that name @name."""
    return [_squeezed(l) for l in shown.splitlines() if name in l]


# @scenario SC-ai-agent-99
def test_a_diff_that_got_no_answer_is_a_changed_row_and_not_the_users_diff_settings(tmp_path):
    """git-unanswered:diff on a changed file: its row is "[AI] changed", never a row that blames the settings.

    Red on the tree before this pass: the diff that never ran reads as an empty diff and the row says the
    user's diff settings show no difference.
    """
    shown, trace = _review_of_edit(tmp_path, "diff", unanswered("diff"))
    rows = _row_of(shown, "t.c")
    assert any("[AI] changed" in r for r in rows), shown
    assert not any(ROW_BLAMING_SETTINGS in r or ROW_BLAMING_FILTER in r for r in rows), rows
    assert _lines_naming(trace, "diff"), trace[-800:]


# @scenario SC-ai-agent-99
def _two_committed_files(ws, home):
    """A second committed file, so a run that edits both gives the review two changed files to read."""
    (ws / "u.c").write_text("int u;\n")
    _git(ws, "add", "u.c")
    _git(ws, "commit", "-q", "-m", "second")


TWO_EDITED = "printf 'int x;\\n' > t.c && printf 'int u2;\\n' > u.c && echo ok"


READ_OVER = "changeset git not read"        # the trace's last line of a read of the review that git did not answer
KEY_TAKEN = "changeset keep all"            # the trace: the row's closing key was taken
NAMES_AT_THE_RUNS_END = 1                   # diff asks once for the changed names as the run ends, before any review


def _diff_starts_and_builds(tmp_path, name, more):
    """Edit two committed files with @more armed; (the Messages text, diff starts, builds of the review's rows)."""
    shown, trace, after = _review_of_edit_to_the_key(tmp_path, name, more, command=TWO_EDITED,
                                                    prepare=_two_committed_files)
    builds = trace.count(READ_OVER)                     # the review reads its rows more than once
    assert builds >= 1, trace[-800:]
    # A read may have begun as the row looked: only the reads that were over by then are counted.
    starts = len(_lines_naming(trace[:trace.rindex(READ_OVER)], "diff"))
    # A review whose git did not answer is not over: it is read again after his key, which says nothing here.
    assert KEY_TAKEN in after, after[-800:]
    return shown, starts, builds


# @scenario SC-ai-agent-99
def test_a_refused_diff_is_asked_once_and_every_file_still_has_its_row(tmp_path):
    """git-refused:diff on two changed files: one start of the question per read, and a row for each file.

    Red before this pass: the rows blame the diff settings and the question is asked again for the second file.
    Red when the loop does not stop at a refusal: the starts are twice the reads.
    """
    shown, starts, builds = _diff_starts_and_builds(tmp_path, "two", refused("diff"))
    for name in ("t.c", "u.c"):
        assert any("[AI] changed" in r for r in _row_of(shown, name)), (name, shown)
        assert not any(ROW_BLAMING_SETTINGS in r for r in _row_of(shown, name)), (name, shown)
    assert starts == NAMES_AT_THE_RUNS_END + builds, (starts, builds)


# @scenario SC-ai-agent-99
def test_an_unanswered_diff_is_asked_for_each_file(tmp_path):
    """git-unanswered:diff on two changed files: both are asked for in one start, and when that has no answer
    git may still answer one of them, so each is asked for alone.

    Red when the loop stops after any reply that is not an answer: the starts are as many as the reads.
    """
    shown, starts, builds = _diff_starts_and_builds(tmp_path, "twoun", unanswered("diff"))
    for name in ("t.c", "u.c"):
        assert any("[AI] changed" in r for r in _row_of(shown, name)), (name, shown)
    assert starts == NAMES_AT_THE_RUNS_END + (1 + 2) * builds, (starts, builds)


# @scenario SC-ai-agent-99
def test_a_list_the_sandbox_refused_names_the_sandbox_in_the_review(tmp_path):
    """git-refused:edit-list: the review's note says the sandbox could not be started, not that git failed.

    Red before this pass: the note is the one for a git that failed to list.
    """
    home = tmp_path / "list"
    home.mkdir()
    ws = home / "ws"
    _repo(ws)
    env, trace_file = _env(home, RUN_EDIT, refused("edit-list"))
    with WpeSession(str(ws), ORIG, filename="t.c", env_extra=env, cols=160, rows=40) as s:
        s.key(ALT.AI)
        s.key("g")
        s.key("run it")
        s.key("\r", delay=1.0)
        assert wait_trace(s, trace_file, "changeset empty", 60)
        assert wait_until(s, lambda: SANDBOX_NOTE_WORDS in _squeezed("\n".join(s.display(drain=0))), 15,
                          what="the note of the refused list")
        text = _squeezed("\n".join(r.rstrip() for r in s.display(drain=0)))
        s.key("a", delay=0.8)
    trace = _trace_text(trace_file)
    assert SANDBOX_NOTE_WORDS in text, text[-800:]
    assert LIST_NOTE_WORDS not in text, text[-800:]
    assert any("reply=refused" in l for l in _lines_naming(trace, "edit-list")), trace[-800:]


# @scenario SC-ai-agent-99
def test_an_untracked_list_the_sandbox_refused_after_the_run_names_the_sandbox(tmp_path):
    """git-refused:untracked from its second start (the review's): the note says the sandbox, not that git failed.

    Red before this pass: the review's side of the record gives every reply that is not an answer the reason
    "git could not list", also the sandbox that would not start.
    """
    seen = {}

    def look(s, trace):
        s._drain(1.0)
        seen["screen"] = _squeezed("\n".join(r.rstrip() for r in s.display(drain=0)))

    _, trace, after = _review_of_edit_to_the_key(tmp_path, "untr", refused("untracked", start=2), steps=look)
    text = seen["screen"]
    assert "changeset keep all" in after, after[-800:]       # his key was taken
    assert "changeset note sandbox" in trace, trace[-800:]
    assert "changeset note tool" not in trace, trace[-800:]
    assert SANDBOX_NOTE_WORDS in text, text[-800:]
    assert LIST_NOTE_WORDS not in text, text[-800:]


def _driver_that_prints_nothing(ws, home):
    """A text conversion for *.dat that prints the same text for every content, so the diff is empty."""
    (ws / "tc").write_text("echo same\n")
    (ws / ".gitattributes").write_text("*.dat diff=hx\n")
    (ws / "a.dat").write_text("one\n")
    _git(ws, "config", "diff.hx.textconv", "sh ./tc")
    _git(ws, "add", ".")
    _git(ws, "commit", "-q", "-m", "tc")


# @scenario SC-ai-agent-99
def test_an_empty_diff_whose_filter_question_got_no_answer_is_a_changed_row(tmp_path):
    """git-unanswered:filter, a file whose diff driver prints nothing: the row is "[AI] changed".

    Red before this pass: the unanswered question reads as "a filter is named" and the row says the user's
    filter shows no difference.
    """
    shown, _trace = _review_of_edit(tmp_path, "filter", unanswered("filter"),
                                    command="printf 'two\\n' > a.dat && echo ok", prepare=_driver_that_prints_nothing)
    rows = _row_of(shown, "a.dat")
    assert any("[AI] changed" in r for r in rows), shown
    assert not any(ROW_BLAMING_SETTINGS in r or ROW_BLAMING_FILTER in r for r in rows), rows


def _runhash_now(trace):
    """The trace line the review's guard writes about the run's effect on git."""
    lines = [l for l in trace.splitlines() if "runhash now steered=" in l]
    assert lines, trace[-800:]
    return lines[-1]


# @scenario SC-ai-agent-99
def test_a_list_of_ignored_files_that_got_no_answer_makes_the_record_not_whole(tmp_path):
    """git-unanswered:tool-ignored from its second start (the review's): the guard takes the safe side.

    Red before this pass: the trace says whole=1 and steered=0, as if the ignored files had been listed.
    """
    _shown, trace = _review_of_edit(tmp_path, "ignored", unanswered("tool-ignored", start=2))
    line = _runhash_now(trace)
    assert "steered=1" in line and "whole=0" in line, line


# @scenario SC-ai-agent-99
def test_c_after_an_unlisted_ignored_folder_says_git_did_not_answer(tmp_path):
    """The same, then `c`: the words are the cause, not "this run changed how git stores files".

    Red before this pass: nothing is wrong with the record, so `c` makes a commit (or, with the guard
    taking the safe side, blames the run).
    """
    def press_c(s, trace):
        _press_c(s)
        s._drain(2.0)

    shown, _trace = _review_of_edit(tmp_path, "c", unanswered("tool-ignored", start=2), steps=press_c)
    text = _squeezed(shown)
    assert "git did not answer" in text, shown
    assert "changed how git stores files" not in text, shown
    assert "this run changed" not in text, shown


# @scenario SC-ai-agent-99
def test_c_after_git_did_not_answer_for_its_settings_says_git_did_not_answer(tmp_path):
    """git-unanswered:facts, then `c`: the record of git's settings is not whole, and the words say why.

    Red when the facts question does not keep its cause with the one owner of the record's cause: `c`
    then blames the run ("this run changed how git stores files") for a git that was never asked.
    """
    def press_c(s, trace):
        _press_c(s)
        s._drain(2.0)

    shown, _trace = _review_of_edit(tmp_path, "cfacts", unanswered("facts"), steps=press_c)
    text = _squeezed(shown)
    assert "not committed: git did not answer" in text, shown
    assert "changed how git stores files" not in text, shown


# @scenario SC-ai-agent-99
def test_a_question_nobody_armed_leaves_no_line(tmp_path):
    """With no row armed, every question gets an answer and the trace holds no line that names one.

    Red when a question that was answered is told as one that was not.
    """
    _, trace = _pane_after_checkpoint(tmp_path, "plain", {})
    assert QUESTION_LINE not in trace, trace[-800:]
    assert CHECKPOINT_IS_GIT in trace, trace[-800:]


# ---- the checkpoint's callers: a question that got no answer is said, and the copies are still taken -------

# @scenario SC-ai-agent-99
def test_a_checkpoint_whose_ignored_question_is_refused_says_the_sandbox(tmp_path):
    """git-refused:ignored (is the workspace ignored by a repository) makes the pane say the sandbox sentence.

    Red on the tree before the caller read it: the refused answer was taken for "not ignored", the checkpoint
    went on as a git one, and the pane said nothing.
    """
    pane, trace = _pane_after_checkpoint(tmp_path, "ignored", refused("ignored"))
    assert _says(pane, CHECKPOINT_REFUSED_SENTENCE), pane[-800:]
    assert CHECKPOINT_IS_GIT not in trace, trace[-800:]


# @scenario SC-ai-agent-99
def test_a_checkpoint_whose_tracked_list_is_refused_says_the_sandbox(tmp_path):
    """git-refused:tracked (the list of the files git keeps) makes the pane say the sandbox sentence.

    Already said before this pass (the refused reply of the first questions was kept by the owner's first
    pass); kept as the guard of that path.  The red row of this list is the unanswered one below.
    """
    pane, trace = _pane_after_checkpoint(tmp_path, "tracked", refused("tracked"))
    assert _says(pane, CHECKPOINT_REFUSED_SENTENCE), pane[-800:]
    assert CHECKPOINT_IS_GIT not in trace, trace[-800:]


# @scenario SC-ai-agent-99
def test_a_checkpoint_whose_tracked_list_got_no_answer_says_git_did_not_answer(tmp_path):
    """git-unanswered:tracked makes the pane say git did not answer, where it said nothing.

    Red before: a list git did not give was "no file tracked", and the checkpoint was copies with no sentence.
    """
    pane, trace = _pane_after_checkpoint(tmp_path, "tracked-unanswered", unanswered("tracked"))
    assert _says(pane, CHECKPOINT_UNANSWERED_SENTENCE), pane[-800:]
    assert CHECKPOINT_IS_GIT not in trace, trace[-800:]


# @scenario SC-ai-agent-99
def test_a_checkpoint_whose_untracked_list_got_no_answer_says_git_did_not_answer(tmp_path):
    """git-unanswered:untracked (the list of the files git does not keep) makes the pane say git did not answer.

    Red before: the checkpoint took copies of the open files and the pane said nothing.
    """
    pane, trace = _pane_after_checkpoint(tmp_path, "untracked", unanswered("untracked"))
    assert _says(pane, CHECKPOINT_UNANSWERED_SENTENCE), pane[-800:]
    assert CHECKPOINT_IS_GIT not in trace, trace[-800:]


# @scenario SC-ai-agent-99
def test_a_refused_untracked_list_is_said_and_asked_once(tmp_path):
    """git-refused:untracked says the sandbox sentence, and no question is put to a sandbox that refused.

    Red before: no sentence; and the trace holds the one start of the question, so a second one is a failure.
    """
    pane, trace = _pane_after_checkpoint(tmp_path, "refused-once", refused("untracked"))
    assert _says(pane, CHECKPOINT_REFUSED_SENTENCE), pane[-800:]
    assert len(_lines_naming(trace, "untracked")) == 1, trace[-800:]
    assert QUESTION_LINE + "ignored-list " not in trace, trace[-800:]
    assert QUESTION_LINE + "checkpoint " not in trace and QUESTION_LINE + "unborn " not in trace, trace[-800:]


# @scenario SC-ai-agent-99
def test_a_repository_with_no_commit_still_says_so_when_the_checkpoint_got_no_answer(tmp_path):
    """git-unanswered:checkpoint in a repository with nothing committed says "no commit yet", not "git did not answer".

    Guards the order of the checkpoint's sentences: the unborn question is asked after a checkpoint git did not
    give.  Red under the mutation that reads that question's yes as no (the caller then says "could not save").
    """
    pane, trace = _pane_after_checkpoint(tmp_path, "unborn", unanswered("checkpoint"), make_repo=_unborn_repo)
    assert NO_COMMIT_YET_TRACE in trace, trace[-800:]
    assert _says(pane, NO_COMMIT_YET_PANE_END), pane[-800:]
    assert "checkpoint through git failed" not in trace and "git did not answer" not in pane, trace[-800:]
