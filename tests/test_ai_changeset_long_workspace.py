"""AI assistant -- a workspace as deep as the system allows is reviewed and reverted.

The review and the revert in a git workspace run git through shell lines that
name the workspace and the file quoted for the shell.  Those lines used to be
built in buffers of 1100 to 4200 bytes, so a workspace of about 1095 bytes or
more was refused by the checkpoint (it fell back to copies of the open files)
or by the revert (the file stayed changed).  Each row below builds a
workspace out of nested folders as deep as the installed git keeps (measured
once, up to 4000 bytes; PATH_MAX is 4096), or a file 100 bytes less down, and
asserts the ground truth on disk.
"""
import functools
import os
import shutil
import tempfile

import pytest
import deep_folder
import gui_owner
import host_git
import host_tools
from host_tools import needs
from build_config import requires
from test_ai_changeset import _git, _git_commit, TWENTY, CHANGED_LINE
from test_ai_changeset_scope import _drive, _edit_reply
from test_ai_changeset import _trace_text
from test_ai_changeset_overlay_page import PATH_TOO_DEEP_PANE, PATH_TOO_DEEP_TRACE
from test_ai_contain_d185_commit import FAKE_GPG, RUN_EDIT, _end_of_commit, _out, _press_c, _run_c, _session
from test_ai_contain_git_escapes import _repo
from test_ai_contain_round13 import _head
from wpe_driver import pane_logical_lines, pane_says, read_pane

pytestmark = [
    requires("enable-ai"),
    needs("git"),
]

# The deepest workspace the installed git keeps is a property of that git
# (PATH_MAX is 4096 with the NUL; git 2.53 keeps about 4000 bytes, git 2.56
# fails well before that), so it is measured, not assumed.  The deepest the
# rows ever ask for, and the least that still makes them mean something:
DEEP_WORKSPACE_CEILING = 4000
DEEP_WORKSPACE_FLOOR = 3000
# Long names, so a deep folder is few folders: every folder of the path is
# looked at by the editor and by git, and sixty of them make a slow row.
FOLDER_NAME_BYTES = 200
# The folders above a file in a short workspace: the file's own name and the
# workspace come to this much less than the workspace git keeps.
DEEP_FILE_MARGIN = 100
# The first bubblewrap that mounts mount options longer than one page.
BWRAP_LONG_OPTIONS_VERSION = (0, 12)


def _bwrap_version():
    """The installed bubblewrap's version as a tuple of numbers, or None when it cannot be told."""
    return host_tools.bubblewrap_version()
# The least the probe tries, and the smallest step it settles for.
PROBE_START_BYTES = 500
PROBE_STEP_BYTES = 50
# The longest one git line of the probe may take on an idle machine (scaled).
PROBE_GIT_TIMEOUT_S = 30
# The git lines the editor's checkpoint and review run in the workspace.
PROBE_GIT_LINES = (
    ("add", "-A"), ("commit", "-qm", "seed"), ("status", "--porcelain"),
    ("diff", "HEAD"), ("show", "HEAD:t.c"), ("rev-parse", "--verify", "HEAD"),
)


def _git_keeps_folder(scratch, total):
    """True when git works in a fresh folder of `total` bytes under `scratch`.

    Runs init, then the lines the checkpoint and the review run (add, commit,
    status, diff, show), each of which must exit 0.
    """
    base = os.path.join(scratch, "p%d" % total)
    os.mkdir(base)
    folder = deep_folder.at_least(base, total, component=FOLDER_NAME_BYTES)
    env = {"XDG_CONFIG_HOME": scratch, "GIT_CONFIG_NOSYSTEM": "1"}
    git = host_git.argv([*host_git.IDENTITY,
                         "-c", "commit.gpgsign=false"])

    def run(*args):
        done = gui_owner.run_tool(git + list(args), PROBE_GIT_TIMEOUT_S, cwd=folder,
                                  home=scratch, extra_env=env)
        return done.returncode == 0

    with open(os.path.join(folder, "t.c"), "w") as f:
        f.write(TWENTY)
    if not run("init", "-q"):
        return False
    return all(run(*line) for line in PROBE_GIT_LINES)


@functools.lru_cache(maxsize=None)
def _deepest_workspace_git_keeps():
    """The deepest workspace, in bytes, the installed git works in (once per session).

    The rows put the editor at git's own limit.  That limit differs by git
    version (the path of its own `.git/hooks/...` folders must fit), so a row
    that assumed one number failed on a machine whose git keeps less, for a
    premise that is no defect of the editor.  The answer is found by growing a
    folder in a scratch place and running the lines the editor runs; it is
    capped at DEEP_WORKSPACE_CEILING.
    """
    scratch = tempfile.mkdtemp(prefix="gitlimit.")
    try:
        if _git_keeps_folder(scratch, DEEP_WORKSPACE_CEILING):
            return DEEP_WORKSPACE_CEILING
        low, high = PROBE_START_BYTES, DEEP_WORKSPACE_CEILING
        if not _git_keeps_folder(scratch, low):
            return 0
        while high - low > PROBE_STEP_BYTES:
            mid = (low + high) // 2
            if _git_keeps_folder(scratch, mid):
                low = mid
            else:
                high = mid
        return low
    finally:
        shutil.rmtree(scratch, ignore_errors=True)


def _deep_workspace_bytes():
    """How long the deep workspace is on this machine; the row skips when git
    keeps too little for the row to mean anything (a premise skip: the rows
    are about the editor at git's limit, and this git's limit is too low)."""
    kept = _deepest_workspace_git_keeps()
    if kept < DEEP_WORKSPACE_FLOOR:
        pytest.skip("the installed git keeps a workspace of %d bytes; these "
                    "rows need at least %d" % (kept, DEEP_WORKSPACE_FLOOR))
    return kept


def _deep_file_bytes():
    """How deep below a short workspace the deep file lies: git's limit less
    the room for the file's own name."""
    return _deep_workspace_bytes() - DEEP_FILE_MARGIN


def _deep_folder(base, total):
    """A folder under `base` whose path is `total` bytes (the row skips on a
    system that holds no path so long), made by the one owner of such folders."""
    return type(base)(deep_folder.at_least(base, total, component=FOLDER_NAME_BYTES))


def _deep_workspace(base):
    """The deepest workspace under `base` git can keep."""
    return _deep_folder(base, _deep_workspace_bytes())


def _deep_file_repo(tmp_path, attributes=None, content=TWENTY):
    """A repository at `tmp_path` whose one file lies in folders about 3900 bytes deep.

    The workspace is short and the file's path below it is long, which is the
    other half of what the quote buffers hold: the file's name, and the ref
    and the file's name together.  @attributes is the text of a
    .gitattributes committed with the files; @content is the file's bytes.
    """
    _git(tmp_path, "init", "-q")
    if attributes:
        (tmp_path / ".gitattributes").write_text(attributes)
    folder = _deep_folder(tmp_path, _deep_file_bytes())
    (folder / "f.c").write_bytes(content.encode())
    (tmp_path / "t.c").write_text(TWENTY)
    _git_commit(tmp_path, "seed")
    return folder / "f.c"


def _assert_kept_by_git(txt):
    """The checkpoint was git's, not the copies of the open files it falls back to."""
    assert "checkpoint git ref=" in txt, "git did not keep the deep workspace:\n" + txt[-600:]


def _deep_repo(tmp_path):
    """A repository at the deep workspace, with the committed t.c and one more file."""
    ws = _deep_workspace(tmp_path)
    _git(ws, "init", "-q")
    (ws / "t.c").write_text(TWENTY)
    (ws / "u.c").write_text("int u;\n")
    _git_commit(ws, "seed")
    return ws


# @scenario SC-ai-agent-99
def test_a_deep_workspace_is_checkpointed_by_git_and_reviewed(tmp_path):
    """The review of a run in a deep git workspace lists the changed line.

    Checkpointed through git, the review holds t.c at its changed line; a
    checkpoint that fell back to copies would hold the open file too, so the
    trace line that names the git ref is what tells the two apart.
    """
    ws = _deep_repo(tmp_path)
    review, _, txt = _drive(tmp_path, ws, _edit_reply(ws / "t.c"), ["a"])
    shown = "\n".join(review)
    _assert_kept_by_git(txt)
    assert "t.c:%d: [AI] +1 -1" % CHANGED_LINE in shown, shown


# @scenario SC-ai-agent-99
def test_a_deep_workspace_puts_a_changed_file_back_with_r(tmp_path):
    """`r` restores a file of a deep git workspace from the checkpoint.

    The restore reads the file's stored bytes through a git line that names
    the workspace and the file twice; it must run, not be refused as too long.
    """
    ws = _deep_repo(tmp_path)
    other = ws / "u.c"      # not open in the editor: only git can restore it
    reply = "TOOL write_file %s\nint u2;\n@@END@@TURN@@DONE changed a file" % other
    _, _, txt = _drive(tmp_path, ws, reply, ["r"], wait_revert=True)
    _assert_kept_by_git(txt)
    assert other.read_text() == "int u;\n", "r did not put u.c back:\n" + txt[-600:]


# @scenario SC-ai-agent-99
def test_a_deep_workspace_removes_a_file_the_run_made_with_r(tmp_path):
    """A file the run created in a deep workspace is listed and removed by `r`."""
    ws = _deep_repo(tmp_path)
    made = ws / "made.c"
    reply = "TOOL write_file %s\nint m;\n@@END@@TURN@@DONE made a file" % made
    review, _, txt = _drive(tmp_path, ws, reply, ["r"], wait_revert=True)
    _assert_kept_by_git(txt)
    assert "made.c" in "\n".join(review), "\n".join(review)
    assert not made.exists(), "r left the file the run made:\n" + txt[-600:]


# @scenario SC-ai-agent-99
def test_a_touched_file_of_a_deep_workspace_is_no_row(tmp_path):
    """A tracked file the run only touched is no change, in a deep workspace.

    Its stamps differ and git's diff is empty, so the review compares the
    bytes with the checkpoint's through a git line that names the workspace and
    the file; refused as too long, the file would be listed as a change with
    no difference.
    """
    ws = _deep_repo(tmp_path)
    reply = "TOOL run_command touch u.c@@TURN@@" + _edit_reply(ws / "t.c")
    review, _, txt = _drive(tmp_path, ws, reply, ["a"])
    shown = "\n".join(review)
    _assert_kept_by_git(txt)
    assert "u.c" not in shown, "the review lists a file the run only touched:\n" + shown
    assert "t.c:%d: [AI] +1 -1" % CHANGED_LINE in shown, shown


# @scenario SC-ai-agent-99
def test_a_file_a_deep_path_below_the_workspace_is_put_back_with_r(tmp_path):
    """`r` restores a file whose path below the workspace is about 3900 bytes.

    The file's name is quoted for git's diff, for the ref and the name the
    stored bytes are read by, and for the check whether the entry is a link;
    each used to hold 1300 to 2700 bytes.  The file is not open in the editor,
    so only git can put it back.
    """
    deep = _deep_file_repo(tmp_path)
    reply = "TOOL write_file %s\nint changed;\n@@END@@TURN@@DONE changed a file" % deep
    _, _, txt = _drive(tmp_path, tmp_path, reply, ["r"], wait_revert=True)
    _assert_kept_by_git(txt)
    assert deep.read_text() == TWENTY, "r did not put the deep file back:\n" + txt[-600:]


# @scenario SC-ai-agent-99
def test_a_touched_file_a_deep_path_below_the_workspace_is_no_row(tmp_path):
    """A file at a deep path the run only touched is no change.

    Its bytes are compared with the checkpoint's through a git line that
    names the file, and the ref and the file together; refused as too long,
    it would be listed as a second change.
    """
    deep = _deep_file_repo(tmp_path)
    reply = "TOOL run_command touch %s@@TURN@@%s" % (deep, _edit_reply(tmp_path / "t.c"))
    _, _, txt = _drive(tmp_path, tmp_path, reply, ["a"])
    _assert_kept_by_git(txt)
    assert "changeset n=1 " in txt, "the review lists more than t.c:\n" + txt[-600:]


def _commit_repo(tmp_path, folder_bytes):
    """A repository with a committed t.c in a folder `folder_bytes` long, for a row that presses c."""
    (tmp_path / "hosthome").mkdir()
    ws = _deep_folder(tmp_path, folder_bytes)
    _repo(ws)
    return ws


# @scenario SC-ai-agent-99
@needs("fact:namespaces")
def test_c_signs_the_commit_of_a_1500_byte_workspace(tmp_path):
    """`c` in a workspace of 1500 bytes signs the commit when the repository signs.

    The line that asks how git signs held 1200 bytes, so the question was
    refused and the commit was made without a signature.
    """
    ws = _commit_repo(tmp_path, 1500)
    (ws / "fakegpg").write_text(FAKE_GPG)
    (ws / "fakegpg").chmod(0o755)
    # the user's own program: the session's HOME is the workspace, and a program the repository names is asked about
    _git(ws, "config", "--file", str(ws / ".gitconfig"), "gpg.program", str(ws / "fakegpg"))
    _git(ws, "config", "commit.gpgsign", "true")
    _git(ws, "config", "user.signingkey", "ABC")
    _, trace = _run_c(tmp_path, ws, RUN_EDIT)
    assert "gpgsig" in _out(ws, tmp_path, "cat-file", "commit", "HEAD"), trace[-400:]


# @scenario SC-ai-agent-99
@needs("fact:namespaces")
def test_c_commits_in_a_4000_byte_workspace(tmp_path):
    """`c` in the deepest workspace git keeps makes the commit.

    The commit asks git where HEAD is, and later how the committed file
    compares with it, each through a line that names the workspace.
    """
    version = _bwrap_version()
    if version is None:
        pytest.skip("no bubblewrap version to say which of the two outcomes this system gives")
    ws = _commit_repo(tmp_path, _deep_workspace_bytes())
    before = _head(ws, tmp_path)
    screen, pane, ui = _run_c_whole_screen(tmp_path, ws)
    if version >= BWRAP_LONG_OPTIONS_VERSION:     # bubblewrap 0.12 and later mount the long options
        assert _head(ws, tmp_path) != before, (screen[-600:], ui[-400:])
        return
    # Bubblewrap before 0.12 passes the options in one page: the commit has no
    # read-only form, and the assistant's pane says why and what to do
    # (Messages only points there: "not committed (the pane says why)").
    assert _head(ws, tmp_path) == before, ui[-400:]
    assert pane_says(pane, " ".join(PATH_TOO_DEEP_PANE)), screen[-1200:]
    assert PATH_TOO_DEEP_TRACE in ui, "no note in the trace:\n" + ui[-800:]


def _run_c_whole_screen(tmp_path, ws):
    """Press c after the run and return (the whole screen once the commit ended, the pane's lines, the editor's trace).

    The reason a commit was not made is said in the assistant's pane, beside
    Messages, so the row reads every window on the screen, not Messages alone.
    """
    ui_path = tmp_path / "ui-trace.txt"
    seen = {}

    def press_c(s, trace):
        _press_c(s)
        _end_of_commit(s, trace)
        seen["screen"] = "\n".join(r.rstrip() for r in s.display(drain=0))
        seen["pane"] = "\n".join(pane_logical_lines(read_pane(s)))

    _session(tmp_path, ws, RUN_EDIT, press_c, more={"XWPE_UI_TRACE": str(ui_path)})
    return seen.get("screen", ""), seen.get("pane", ""), _trace_text(ui_path)


# @scenario SC-ai-agent-99
def test_r_gives_back_the_line_ends_of_a_file_a_deep_path_below_the_workspace(tmp_path):
    """`r` puts back the file as the checkout had it, line ends included.

    The file is stored with LF and checked out with CRLF (`eol=crlf`).  The
    restore goes through the file's conversions only when git says no filter
    is named for it; a check refused as too long said a filter was named, and
    the file came back with LF.
    """
    crlf = TWENTY.replace("\n", "\r\n")
    deep = _deep_file_repo(tmp_path, attributes="*.c text eol=crlf\n", content=crlf)
    reply = "TOOL write_file %s\nint changed;\n@@END@@TURN@@DONE changed a file" % deep
    _, _, txt = _drive(tmp_path, tmp_path, reply, ["r"], wait_revert=True)
    _assert_kept_by_git(txt)
    assert deep.read_bytes() == crlf.encode(), "r did not give back the CRLF original:\n" + txt[-600:]


# @scenario SC-ai-agent-99
def test_a_repository_with_no_commit_in_a_deep_workspace_says_so(tmp_path):
    """The checkpoint of a repository with nothing committed says that, in a deep workspace.

    The question whether HEAD names a branch with no commit is asked through
    a line that names the workspace; refused as too long, the pane gave the
    other sentence, about git failing.
    """
    ws = _deep_workspace(tmp_path)
    _git(ws, "init", "-q")
    (ws / "t.c").write_text(TWENTY)
    _git(ws, "add", "t.c")
    _, _, txt = _drive(tmp_path, ws, _edit_reply(ws / "t.c"), ["a"])
    assert "checkpoint: nothing committed yet" in txt, txt[-600:]


# Many short folders: the workspace is short in bytes and deep in folders.
MANY_FOLDERS = 65
SHORT_FOLDER_BYTES = 10


def _many_folders_repo(tmp_path):
    """A repository MANY_FOLDERS short folders below `tmp_path`, with a committed t.c."""
    base = len(str(tmp_path))
    total = base + MANY_FOLDERS * (SHORT_FOLDER_BYTES + 1)
    ws = type(tmp_path)(deep_folder.at_least(tmp_path, total, component=SHORT_FOLDER_BYTES))
    _git(ws, "init", "-q")
    (ws / "t.c").write_text(TWENTY)
    _git_commit(ws, "seed")
    return ws


# @scenario SC-ai-agent-99
def test_a_workspace_many_folders_deep_reviews_the_changed_line(tmp_path):
    """The review of a run in a git workspace 65 folders deep lists the changed line.

    The session's home is the workspace.  Every sandbox start judged each
    link of the PATH folders against the homes and the XDG bases, resolving
    those again for each link, and resolving a path walks each of its
    folders: 65 folders made each git of the review take 3.5 s, and the
    review did not come within the wait.  The homes are now read once per
    start, so the depth costs nothing per link.
    """
    ws = _many_folders_repo(tmp_path)
    review, _, txt = _drive(tmp_path, ws, _edit_reply(ws / "t.c"), ["a"])
    shown = "\n".join(review)
    _assert_kept_by_git(txt)
    assert "t.c:%d: [AI] +1 -1" % CHANGED_LINE in shown, shown
