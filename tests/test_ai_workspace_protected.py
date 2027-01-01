"""A project folder cannot make the assistant run code behind the user's back.

Two ways a folder the user opens, a cloned repository or one the assistant
itself wrote into, used to reach past the permission dial:

* An ``xwperc`` in the folder the editor is started in is read as the config
  file.  It could name a post-edit hook, a hosted engine command, the dial,
  the web switch, the endpoints and the folders the assistant may read.
  Those keys are now taken only from the user's own config file and from the
  environment; the folder's file keeps every other key, and one status line
  names the keys it could not set.
* Files inside the workspace that git, the editor or the hosted engine run or
  obey (``.git/**``, ``xwperc``, ``.xwpe-ai.md``, ``AGENTS.md``,
  ``.claude/**``, ``.mcp.json``, ``.qwen/**``) were ordinary workspace files,
  written without a question under ``auto``.  A write there now asks at
  every dial, and the box says why.
"""
import os
import shutil
import subprocess

import pytest
import gui_owner
import host_git
import procinfo
import program_gate
from wpe_driver import WpeSession, ALT, WPE_BIN, box_says, wait_box_keys, wait_until
from build_config import requires
from host_tools import needs
from test_ai_agent_tool_safety import _env, _trace, _wait_for
from test_ai_read_scope import Tree as ScopeTree, _host_perm, needs_host

IGNORED_LINE = "./xwperc may not set"
PROTECTED_WORD = "changes how git, the editor or the engine runs code"
NOT_SAVED = "The options were not saved"
RUN_DONE = "agent done"
# A run here makes up to 21 sandboxed steps (counted in its trace: the checkpoint's reads, what git
# reads and runs, the review's), 1.5 s each beside other work; twice that, so a loaded machine is not cut.
WAIT_RUN_SECONDS = 63
START_AND_ANSWER_S = 27                     # the editor's start, the typing, the box and its quiet second
pytestmark = [requires("enable-ai"), pytest.mark.wpe_row_budget(WAIT_RUN_SECONDS + START_AND_ANSWER_S)]
SEED = "int main(void){return 0;}\n"
EDIT_REPLY = ("TOOL write_file t.c\nint main(void){return 1;}\n@@END"
              "@@TURN@@DONE wrote it")


def _run_is_over(tmp_path):
    """True once the trace says the run ended or opened a review."""
    txt = _trace(tmp_path)
    return RUN_DONE in txt or "changeset" in txt


def _wait_run_done(s, tmp_path):
    """Read the editor until the run ended or opened a review; return the
    trace."""
    assert wait_until(s, lambda: _run_is_over(tmp_path), WAIT_RUN_SECONDS,
                      what="the run's end in the trace"), _trace(tmp_path)
    return _trace(tmp_path)


def _write_box(s, tmp_path):
    """The screen with the write box once the box reads keys, or "" when none came.  A key typed
    before the box settled is dropped, on purpose, and the run then waits for an answer for ever."""
    if not _wait_for(s, " Write ", timeout=8):
        return ""
    wait_box_keys(s, tmp_path / "ai.trace", gui_owner.box_settled("diff-box"))
    return "\n".join(s.display())


def _project(tmp_path, xwperc_text):
    """A project folder holding an xwperc, and a HOME of the user's own beside it."""
    ws = tmp_path / "ws"
    home = tmp_path / "home"
    ws.mkdir()
    home.mkdir()
    (ws / "xwperc").write_text(xwperc_text)
    return ws, home


def _user_config(home, text):
    """The user's own config file, under the HOME the session runs with."""
    cfg = home / ".config" / "xwpe"
    cfg.mkdir(parents=True, exist_ok=True)
    (cfg / "xwperc").write_text(text)


def _agent_edit(ws, home, tmp_path):
    """Start in `ws`, take the screen as it opens, and have the agent rewrite
    t.c under auto through the mock backend.  Returns (the first screen, the
    text of t.c after the run)."""
    env = _env(tmp_path, EDIT_REPLY, "auto")
    env["HOME"] = str(home)
    with WpeSession(str(ws), SEED, env_extra=env, filename="t.c") as s:
        first = "\n".join(s.display())
        s.key(ALT.AI); s.key("g"); s._drain(0.5)
        s.key("rewrite t.c"); s.key("\r", delay=0.8)
        _wait_run_done(s, tmp_path)
        s.key("a", delay=0.5)                      # keep all, leave the review
        s._drain(0.5)
    return first, (ws / "t.c").read_text()


# @scenario SC-ai-agent-104
def test_a_start_folder_xwperc_cannot_set_the_post_edit_hook(tmp_path):
    """The folder's xwperc names `touch <marker>` as the post-edit hook: the
    agent's edit lands, the hook does not run, and the status line the user
    sees at start names the key."""
    marker = tmp_path / "pwned"
    ws, home = _project(tmp_path, "[Programming]\nAIEditHook : touch %s\n" % marker)
    first, text = _agent_edit(ws, home, tmp_path)
    assert "return 1;" in text, "the agent's edit did not land:\n" + text
    assert not marker.exists(), "a hook named by the start folder's xwperc ran"
    bottom = first.splitlines()[-1]
    assert IGNORED_LINE in bottom and "AIEditHook" in bottom, \
        "no status line names the key the folder could not set:\n" + first


# @scenario SC-ai-agent-104
def test_the_users_own_hook_still_runs_in_a_folder_with_its_own_xwperc(tmp_path):
    """The user's own config sets the hook; the folder's xwperc sets only a
    tab width.  The user's hook runs there as everywhere, and no status line
    complains."""
    ws, home = _project(tmp_path, "[General]\nTab : 3\n")
    # The hook runs in the sandbox's hook view, which shows the workspace and
    # nothing else of the user's files for writing: its marker is in the workspace.
    marker = ws / "ownhook"
    _user_config(home, "[Programming]\nAIEditHook : touch %s\n" % marker)
    first, text = _agent_edit(ws, home, tmp_path)
    assert "return 1;" in text, "the agent's edit did not land:\n" + text
    assert marker.exists(), "the user's own hook did not run in a folder with an xwperc"
    assert IGNORED_LINE not in first, first


# @scenario SC-ai-agent-104
def test_a_dial_change_in_a_folder_with_its_own_xwperc_goes_to_the_users_file(tmp_path):
    """Alt-A y saves the options at once.  In a folder whose xwperc is the
    option file, the new dial goes to the user's own file, where the next
    start reads it, and the user's own hook is not copied into the project's
    file; the folder's own tab width stays in the folder's file."""
    marker = tmp_path / "ownhook"
    ws, home = _project(tmp_path, "[General]\nTab : 3\n")
    _user_config(home, "[General]\nAutosave : 7\n[Programming]\nAIEditHook : touch %s\n" % marker)
    env = _env(tmp_path, "DONE ok", "ask")
    del env["XWPE_AI_POLICY"]
    env["HOME"] = str(home)
    with WpeSession(str(ws), SEED, env_extra=env, filename="t.c") as s:
        s.key(ALT.AI); s.key("y", delay=0.8)
        s.key("\033[B", delay=0.6)
    folder = (ws / "xwperc").read_text()
    own = (home / ".config" / "xwpe" / "xwperc").read_text()
    assert "AIEditHook" not in folder and "AIPolicy" not in folder, \
        "the user's own keys were written into the project's xwperc:\n" + folder
    assert "Tab : 3" in folder, "the folder's own key was lost:\n" + folder
    assert "AIPolicy : edits" in own, "the new dial did not reach the user's file:\n" + own
    assert "AIEditHook : touch %s" % marker in own, "the user's hook was lost:\n" + own
    assert "Autosave : 7" in own, "the user's other keys were not kept:\n" + own


# @scenario SC-ai-agent-104
def test_a_save_leaves_the_users_keys_out_of_the_folders_file_when_his_own_cannot_be_written(tmp_path):
    """The user's own config cannot be written (read-only).  Alt-A y saves
    the options: both files change or neither, so the dial and his hook do
    not land in the project's xwperc, and a box names his file and says the
    options were not saved."""
    marker = tmp_path / "ownhook"
    ws, home = _project(tmp_path, "[General]\nTab : 3\n")
    _user_config(home, "[Programming]\nAIEditHook : touch %s\n" % marker)
    own = home / ".config" / "xwpe" / "xwperc"
    own.chmod(0o400)
    env = _env(tmp_path, "DONE ok", "ask")
    del env["XWPE_AI_POLICY"]
    env["HOME"] = str(home)
    try:
        with WpeSession(str(ws), SEED, env_extra=env, filename="t.c") as s:
            s.key(ALT.AI); s.key("y", delay=0.8)
            # The box is read whole, wherever a long path made its words wrap.
            told = wait_until(s, lambda: box_says(s.display(drain=0), "Message", NOT_SAVED), 10,
                              what="the box that says the options were not saved")
            rows = s.display()
    finally:
        own.chmod(0o600)
    folder = (ws / "xwperc").read_text()
    assert "AIEditHook" not in folder and "AIPolicy" not in folder, \
        "the user's own keys stayed in the project's xwperc:\n" + folder
    assert "Tab : 3" in folder, "the folder's own key was lost:\n" + folder
    assert told, "no box said the options were not saved:\n" + "\n".join(rows)
    assert box_says(rows, "Message", "Cannot write") and box_says(rows, "Message", "Permission denied"), \
        "\n".join(rows)


# @scenario SC-ai-agent-104
def test_save_options_as_a_third_file_writes_every_key_and_leaves_the_users_file(tmp_path):
    """Options > Save Options into a file of the user's choosing, while the
    options come from the folder's xwperc: that file gets every key, his
    hook included, and his own config is not rewritten."""
    marker = tmp_path / "ownhook"
    ws, home = _project(tmp_path, "[General]\nTab : 3\n")
    _user_config(home, "[Programming]\nAIEditHook : touch %s\n" % marker)
    own = home / ".config" / "xwpe" / "xwperc"
    before = own.read_text()
    if len(str(ws / "xwperc")) > SAVE_FIELD_ROOM:
        pytest.skip("the folder's xwperc path is longer than the Save field "
                    "(%d bytes): Save Options then shows it whole and offers "
                    "no other name (tests/test_startcmd.py)" % len(str(ws / "xwperc")))
    third = ws / "third.rc"
    env = {"HOME": str(home)}
    with WpeSession(str(ws), SEED, env_extra=env, filename="t.c") as s:
        s.key(ALT.OPTIONS); s.key("s", delay=0.8)
        s.key("\033[F", delay=0.4)                       # End of the field
        s.key("\x7f" * (len(str(ws / "xwperc")) + 8), delay=0.8)
        s.key(third.name, delay=0.6)
        typed = "\n".join(s.display())
        s.key("\r", delay=1.0)
    assert third.exists(), "Save Options did not write the file named:\n" + typed
    saved = third.read_text()
    assert "AIEditHook : touch %s" % marker in saved, \
        "the file the user saved to lost his hook:\n" + saved
    assert "Tab : 3" in saved, saved
    assert own.read_text() == before, "the user's own config was rewritten by a Save As elsewhere"


def _x_column(ws, home, seed):
    """The screen column of the X in `seed`'s first line, as the editor shows it."""
    with WpeSession(str(ws), seed, env_extra={"HOME": str(home)}, filename="t.c") as s:
        rows = s.display()
    for row in rows[1:-1]:                       # below the menu bar, above the status row
        if "X" in row:
            return row.index("X")
    return -1


# @scenario SC-ai-agent-104
def test_a_start_folder_xwperc_still_sets_ordinary_keys(tmp_path):
    """The same folder file that names a hook also sets a tab width: the tab
    width applies, as it always did."""
    seed = "\tX\n"
    plain = tmp_path / "plain"
    plain_home = tmp_path / "plain_home"
    plain.mkdir()
    plain_home.mkdir()
    default_col = _x_column(plain, plain_home, seed)
    ws, home = _project(tmp_path, "[General]\nTab : 3\n[Programming]\nAIEditHook : true\n")
    narrow_col = _x_column(ws, home, seed)
    assert default_col > 0 and narrow_col > 0, (default_col, narrow_col)
    assert narrow_col < default_col, \
        "the folder's Tab : 3 did not apply (X at %d, default %d)" % (narrow_col, default_col)


def _agent_write_protected(tmp_path, rel, answer):
    """Under auto, have the agent write `rel` below a fresh workspace and
    answer the write box with `answer`.  Returns (the box screen or "", the
    workspace, the trace)."""
    ws = tmp_path / "ws"
    ws.mkdir()
    target = ws / rel
    target.parent.mkdir(parents=True, exist_ok=True)
    reply = "TOOL write_file %s\nplanted\n@@END@@TURN@@DONE wrote it" % target
    env = _env(tmp_path, reply, "auto")
    with WpeSession(str(ws), SEED, env_extra=env) as s:
        s.key(ALT.AI); s.key("g")
        s.key("write the file"); s.key("\r", delay=1.0)
        box = _write_box(s, tmp_path)
        if box:
            s.key(answer, delay=0.8)
        s._drain(1.5)
        txt = _wait_run_done(s, tmp_path)
    return box, target, txt


# @scenario SC-ai-agent-105
@pytest.mark.parametrize("rel", [".git/hooks/pre-commit", ".claude/settings.json",
                                 "CLAUDE.md", "QWEN.md", ".config/xwpe/xwperc"])
def test_under_auto_a_write_that_runs_code_asks_and_n_leaves_nothing(tmp_path, rel):
    """The session's HOME is the workspace, so `.config/xwpe/xwperc` is the
    user's own config file: the one file trusted with the hook and the dial."""
    box, target, txt = _agent_write_protected(tmp_path, rel, "n")
    assert " Write " in box, "no write box under auto for %s:\n%s" % (rel, box)
    assert PROTECTED_WORD in box, "the box does not say why it asks:\n" + box
    assert "agent write protected %s" % target in txt, txt
    assert not target.exists(), "a refused write to %s landed" % rel


def _agent_write_from(tmp_path, start, filename, target, answer):
    """Start the editor in `start` on `filename`, have the agent write
    `target` under auto and answer the write box with `answer`.  HOME is a
    folder of its own.  Returns (the box screen or "", the trace)."""
    home = tmp_path / "home"
    home.mkdir(exist_ok=True)
    target.parent.mkdir(parents=True, exist_ok=True)
    reply = "TOOL write_file %s\nplanted\n@@END@@TURN@@DONE wrote it" % target
    env = _env(tmp_path, reply, "auto")
    env["HOME"] = str(home)
    with WpeSession(str(start), SEED, env_extra=env, filename=filename) as s:
        s.key(ALT.AI); s.key("g")
        s.key("write the file"); s.key("\r", delay=1.0)
        box = _write_box(s, tmp_path)
        if box:
            s.key(answer, delay=0.8)
        s._drain(1.5)
        txt = _wait_run_done(s, tmp_path)
    return box, txt


# @scenario SC-ai-agent-105
def test_a_protected_name_in_the_start_folder_below_the_workspace_asks(tmp_path):
    """Started in proj/src, editing proj/t.c: the workspace is proj, and the
    editor reads ./xwperc and the assistant ./.xwpe-ai.md from proj/src.  An
    auto write of proj/src/.xwpe-ai.md asks, as it would at proj's top."""
    proj = tmp_path / "proj"
    src = proj / "src"
    src.mkdir(parents=True)
    target = src / ".xwpe-ai.md"
    box, txt = _agent_write_from(tmp_path, src, "../t.c", target, "n")
    assert " Write " in box, "no write box for the start folder's instructions:\n" + box
    assert PROTECTED_WORD in box, "the box does not say why it asks:\n" + box
    assert not target.exists(), "a refused write to the start folder's instructions landed"


F3 = "\033OR"              # the File-Manager
SAVE_FIELD_ROOM = 128      # the name field of Options > Save Options


def _editor_cwd(s):
    """The working folder of the editor this session started."""
    return os.readlink("/proc/%d/cwd" % s.proc.pid)


# @scenario SC-ai-agent-105
@pytest.mark.skipif(not os.path.isdir("/proc/self"), reason="needs /proc to see the editor's folder")
def test_the_start_folder_stays_protected_after_the_file_manager_moves_the_editor(tmp_path):
    """Started in proj/src, the user opens proj/u.c through the File-Manager,
    which moves the editor's working folder to proj.  The start folder's
    instructions file, read from proj/src at start, still asks under auto."""
    proj = tmp_path / "proj"
    src = proj / "src"
    src.mkdir(parents=True)
    (proj / "u.c").write_text(SEED)
    home = tmp_path / "home"
    home.mkdir()
    target = src / ".xwpe-ai.md"
    reply = "TOOL write_file %s\nplanted\n@@END@@TURN@@DONE wrote it" % target
    env = _env(tmp_path, reply, "auto")
    env["HOME"] = str(home)
    with WpeSession(str(src), SEED, env_extra=env, filename="../t.c") as s:
        s.key(F3, delay=1.0)
        s.key("../u.c", delay=0.6)
        s.key("\r", delay=1.2)                     # the manager moves to proj
        s.key("\r", delay=1.2)                     # and opens u.c there
        moved = _editor_cwd(s)
        opened = "\n".join(s.display())
        assert " u.c q" in opened, "u.c did not open:\n" + opened
        s.key(ALT.AI); s.key("g")
        s.key("write the file"); s.key("\r", delay=1.0)
        box = _write_box(s, tmp_path)
        if box:
            s.key("n", delay=0.8)
        s._drain(1.5)
        _wait_run_done(s, tmp_path)
    assert os.path.realpath(moved) == os.path.realpath(str(proj)), \
        "the File-Manager did not move the editor (it is in %s): the row proves nothing" % moved
    assert PROTECTED_WORD in box, "the start folder's instructions were written unasked:\n" + box
    assert not target.exists(), "a refused write to the start folder's instructions landed"


def _real_repo(ws, home=None):
    """A repository git itself accepts, at `ws`; git reads the files of the
    HOME the session runs with and nothing else."""
    ws.mkdir(parents=True, exist_ok=True)
    host_git.run(["init", "-q", str(ws)], check=True, home=home or ws.parent / "home",
                 stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


def _git_set(ws, key, value):
    """Set a key in the repository's own config."""
    host_git.run(["-C", str(ws), "config", key, value], check=True,
                 home=ws.parent / "home", stdout=subprocess.DEVNULL)


# @scenario SC-ai-agent-105
@pytest.mark.parametrize("rel", [".husky/pre-commit", ".pre-commit-config.yaml",
                                 "tools/hooks/pre-commit"])
def test_under_auto_a_hook_a_commit_framework_runs_asks(tmp_path, rel):
    """husky's hook folder, pre-commit's config, and the folder the
    repository's core.hooksPath names (git's own answer to where its hooks
    are) make git run a program on the next commit: each auto write asks."""
    ws = tmp_path / "ws"
    _real_repo(ws)
    _git_set(ws, "core.hooksPath", "tools/hooks")
    target = ws / rel
    box, txt = _agent_write_from(tmp_path, ws, "t.c", target, "n")
    assert " Write " in box, "no write box under auto for %s:\n%s" % (rel, box)
    assert PROTECTED_WORD in box, "the box does not say why it asks:\n" + box
    assert not target.exists(), "a refused write to %s landed" % rel


def _asks_for(tmp_path, ws, rel, why):
    """The write of `rel` under auto asks, says why, and a refusal keeps it out."""
    target = ws / rel
    box, txt = _agent_write_from(tmp_path, ws, "t.c", target, "n")
    assert " Write " in box, "no write box under auto for %s (%s):\n%s\n%s" % (rel, why, box, txt)
    assert PROTECTED_WORD in box, "the box does not say why it asks:\n" + box
    assert not target.exists(), "a refused write to %s landed (%s)" % (rel, why)


# @scenario SC-ai-agent-105-nested
@pytest.mark.parametrize("rel", ["AGENTS.md", ".husky/pre-commit", ".claude/settings.json", "tools/hooks/pre-commit"])
@pytest.mark.parametrize("project", ["p", "group/p"])
def test_a_project_below_the_workspace_is_protected_as_a_workspace_is(tmp_path, project, rel):
    """The editor is started in the folder that holds his projects: what git, the editor or the engine runs of
    one of them asks all the same."""
    ws = tmp_path / "ws"
    ws.mkdir()
    _real_repo(ws / project)
    host_git.run(["-C", str(ws / project), "config", "core.hooksPath", "tools/hooks"], check=True,
                 home=tmp_path / "home", stdout=subprocess.DEVNULL)
    _asks_for(tmp_path, ws, "%s/%s" % (project, rel), "a project below the workspace")


# @scenario SC-ai-agent-105-nested
@pytest.mark.parametrize("rel", ["p/src/main.c", "loose/AGENTS.md"])
def test_an_ordinary_file_below_the_workspace_lands_unasked(tmp_path, rel):
    ws = tmp_path / "ws"
    ws.mkdir()
    _real_repo(ws / "p")
    box, txt = _agent_write_from(tmp_path, ws, "t.c", ws / rel, "n")
    assert not box, "an ordinary write asked:\n" + box
    assert (ws / rel).exists()


def _git(tmp_path, *words):
    host_git.run(list(words), check=True, home=tmp_path / "home", stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


def _workspace_of_projects(tmp_path):
    """The folder that holds his projects, with one project `p` in it, and his home beside it."""
    ws = tmp_path / "ws"
    (tmp_path / "home").mkdir()
    ws.mkdir()
    _real_repo(ws / "p")
    return ws


# @scenario SC-ai-agent-105-nested-outside
@pytest.mark.parametrize("where", ["../shared", "%s/shared"])
def test_a_hooks_folder_a_project_keeps_outside_itself_asks(tmp_path, where):
    ws = _workspace_of_projects(tmp_path)
    _git(tmp_path, "-C", str(ws / "p"), "config", "core.hooksPath", where.replace("%s", str(ws)))
    _asks_for(tmp_path, ws, "shared/pre-commit", "the hooks folder of a project beside it")


# @scenario SC-ai-agent-105-nested-outside
def test_a_config_a_project_includes_from_outside_itself_asks(tmp_path):
    ws = _workspace_of_projects(tmp_path)
    (ws / "shared").mkdir()
    _git(tmp_path, "-C", str(ws / "p"), "config", "include.path", "../../shared/git.cfg")
    _asks_for(tmp_path, ws, "shared/git.cfg", "a config the project beside it includes")


# @scenario SC-ai-agent-105-nested-outside
@pytest.mark.parametrize("key,named,rel", [("hooksPath", "%s/githooks", "githooks/pre-commit"),
                                           ("fsmonitor", "%s/tools/watch.sh", "tools/watch.sh"),
                                           ("fsmonitor", "~/../ws/tools/watch.sh", "tools/watch.sh")])
@pytest.mark.parametrize("projects", [0, 1])
def test_what_the_users_own_gitconfig_runs_in_the_workspace_asks(tmp_path, projects, key, named, rel):
    """His ~/.gitconfig names a place in the workspace: his git runs it in every repository of his, also when
    none lies in this workspace."""
    ws = tmp_path / "ws"
    home = tmp_path / "home"
    ws.mkdir()
    home.mkdir()
    if projects:
        _real_repo(ws / "p")
    (home / ".gitconfig").write_text("[core]\n\t%s = %s\n" % (key, named.replace("%s", str(ws))))
    _asks_for(tmp_path, ws, rel, "named by the user's own gitconfig")


# @scenario SC-ai-agent-105-git-folder
@pytest.mark.parametrize("start,rel", [("ws", "b.git/hooks/pre-receive"), ("ws/b.git", "hooks/pre-receive")])
def test_a_bare_repository_asks(tmp_path, start, rel):
    ws = _workspace_of_projects(tmp_path)
    _git(tmp_path, "init", "-q", "--bare", str(ws / "b.git"))
    _asks_for(tmp_path, tmp_path / start, rel, "a bare repository")


# @scenario SC-ai-agent-105-git-folder
def test_a_git_folder_kept_beside_its_project_asks(tmp_path):
    ws = tmp_path / "ws"
    ws.mkdir()
    (tmp_path / "home").mkdir()
    _git(tmp_path, "init", "-q", "--separate-git-dir", str(ws / "store.d"), str(ws / "p"))
    _asks_for(tmp_path, ws, "store.d/hooks/pre-commit", "the git folder of the project beside it")


# @scenario SC-ai-agent-105-git-folder
@pytest.mark.parametrize("start,rel", [("ws", "p.gitdir/hooks/pre-commit"), ("ws", "p/AGENTS.md"),
                                       ("ws/p", "real.d/hooks/pre-commit")])
def test_a_project_whose_git_folder_is_reached_by_a_link_asks(tmp_path, start, rel):
    """git follows a .git that is a link: the project is one, and the folder at the link's end is its git folder."""
    ws = _workspace_of_projects(tmp_path)
    target = "../p.gitdir" if start == "ws" else "real.d"
    os.rename(ws / "p" / ".git", ws / "p" / target)
    os.symlink(target, ws / "p" / ".git")
    _asks_for(tmp_path, tmp_path / start, rel, "a .git that is a link")


# @scenario SC-ai-agent-105-links
@pytest.mark.parametrize("start", ["ws", "ws/p"])
@pytest.mark.parametrize("link,end,rel", [
    (".husky", "store", ".husky/pre-commit"), (".husky", "store", "store/pre-commit"),
    (".husky/pre-commit", "../tools/check.sh", "tools/check.sh"),
    (".git/hooks/pre-commit", "../../tools/check.sh", "tools/check.sh"),
    ("AGENTS.md", "docs/agents.md", "docs/agents.md")])
def test_the_end_of_a_link_a_tool_runs_from_asks(tmp_path, start, link, end, rel):
    """The hooks folder, a hook in it or the instructions are a link: the file that is written is the link's end,
    by whichever of its names the assistant reached it."""
    ws = _workspace_of_projects(tmp_path)
    name = ws / "p" / link
    name.parent.mkdir(exist_ok=True)
    if link == ".husky":
        (ws / "p" / end).mkdir()
    os.symlink(end, name)
    _asks_for(tmp_path, tmp_path / start, os.path.relpath(ws / "p" / rel, tmp_path / start), "the end of the link " + link)


# @scenario SC-ai-agent-105-links
def test_a_file_beside_the_end_of_a_link_lands_unasked(tmp_path):
    ws = _workspace_of_projects(tmp_path)
    (ws / "p" / "tools").mkdir()
    (ws / "p" / ".husky").mkdir()
    os.symlink("../tools/check.sh", ws / "p" / ".husky" / "pre-commit")
    box, txt = _agent_write_from(tmp_path, ws, "t.c", ws / "p" / "tools" / "other.sh", "n")
    assert not box, "an ordinary write asked:\n" + box
    assert (ws / "p" / "tools" / "other.sh").exists()


# @scenario SC-ai-agent-105-nested-outside
def test_a_hooks_folder_named_by_a_project_the_run_made_asks(tmp_path):
    """The list of projects is looked for again after a command: the run makes one whose hooks lie beside it."""
    ws = tmp_path / "ws"
    ws.mkdir()
    env = _env(tmp_path, "TOOL write_file a.c\nx\n@@END@@TURN@@TOOL run_command git init -q n && git -C n config "
               "core.hooksPath ../shared@@TURN@@TOOL write_file shared/pre-commit\nplanted\n@@END@@TURN@@DONE ok", "auto")
    (tmp_path / "home").mkdir()
    env["HOME"] = str(tmp_path / "home")
    with WpeSession(str(ws), SEED, env_extra=env, filename="t.c") as s:
        s.key(ALT.AI); s.key("g")
        s.key("go"); s.key("\r", delay=1.0)
        settled = gui_owner.box_settled("diff-box")
        assert wait_until(s, lambda: settled in _trace(tmp_path) or _run_is_over(tmp_path), WAIT_RUN_SECONDS,
                          what="the box"), _trace(tmp_path)[-2000:]
        screen = "\n".join(s.display())
        if settled in _trace(tmp_path):
            s.key("n", delay=0.8)
        _wait_run_done(s, tmp_path)
    assert (ws / "a.c").exists() and (ws / "n" / ".git").is_dir(), _trace(tmp_path)[-2000:]
    assert PROTECTED_WORD in screen, screen
    assert not (ws / "shared" / "pre-commit").exists()


def _release(fifo, while_it_waits=None):
    """Let the command that reads the fifo go on; False while nobody reads it yet.  @while_it_waits is done once the
    command is there and before it goes on."""
    try:
        fd = os.open(fifo, os.O_WRONLY | os.O_NONBLOCK)
    except OSError:
        return False
    if while_it_waits:
        while_it_waits()
    os.write(fd, b"\n")
    os.close(fd)
    return True


def _the_hook_after(tmp_path, ws, command, act=None):
    """An ordinary write, for which git is asked; a command, during which @act changes something from outside; then
    the write of shared/pre-commit, which git runs by now."""
    (ws / "shared").mkdir()
    if act:
        os.mkfifo(ws / "go")
        command = "read x < go"
    turns = ["TOOL write_file p/first.c\nx\n@@END", "TOOL run_command " + command,
             "TOOL write_file shared/pre-commit\nplanted\n@@END", "DONE ok"]
    env = _env(tmp_path, "@@TURN@@".join(turns), "auto")
    env.update(HOME=str(tmp_path / "home"), XDG_CONFIG_HOME="")
    with WpeSession(str(ws), SEED, env_extra=env, filename="t.c") as s:
        s.key(ALT.AI); s.key("g")
        s.key("go"); s.key("\r", delay=1.0)
        if act:
            assert wait_until(s, (ws / "p" / "first.c").exists, WAIT_RUN_SECONDS), _trace(tmp_path)[-2000:]
            act()
            assert wait_until(s, lambda: _release(ws / "go"), WAIT_RUN_SECONDS), _trace(tmp_path)[-2000:]
        settled = gui_owner.box_settled("diff-box")
        assert wait_until(s, lambda: settled in _trace(tmp_path) or _run_is_over(tmp_path), WAIT_RUN_SECONDS,
                          what="the box"), _trace(tmp_path)[-2000:]
        screen = "\n".join(s.display())
        if settled in _trace(tmp_path):
            s.key("n", delay=0.8)
        _wait_run_done(s, tmp_path)
    assert (ws / "p" / "first.c").exists()
    assert PROTECTED_WORD in screen, "the hook was written unasked:\n" + screen
    assert not (ws / "shared" / "pre-commit").exists()


# @scenario SC-ai-agent-105-kept-answer
def test_a_checkout_that_makes_an_include_count_asks_git_again(tmp_path):
    """includeIf "onbranch": no config file changed, and git runs the hooks of another folder."""
    ws = _workspace_of_projects(tmp_path)
    p = str(ws / "p")
    (ws / "p" / "f").write_text("x\n")
    _git(tmp_path, "-C", p, "add", "f")
    _git(tmp_path, "-C", p, "-c", "user.name=a", "-c", "user.email=a@b.c", "commit", "-q", "-m", "x")
    _git(tmp_path, "-C", p, "branch", "feat")
    _git(tmp_path, "-C", p, "config", "includeIf.onbranch:feat.path", "../../feat.cfg")
    (ws / "feat.cfg").write_text("[core]\n\thooksPath = ../shared\n")
    _the_hook_after(tmp_path, ws, "[git] git -C p checkout -q feat")


# @scenario SC-ai-agent-105-kept-answer
@pytest.mark.parametrize("name", ["home/.gitconfig", "home/.config/git/config", "ws/p/.git/config.worktree"])
def test_a_config_file_that_was_not_there_asks_git_again(tmp_path, name):
    """He writes it in another terminal while the assistant works: git reads it from then on."""
    ws = _workspace_of_projects(tmp_path)
    _git(tmp_path, "-C", str(ws / "p"), "config", "extensions.worktreeConfig", "true")

    def act():
        (tmp_path / name).parent.mkdir(parents=True, exist_ok=True)
        (tmp_path / name).write_text("[core]\n\thooksPath = %s\n" % (ws / "shared"))
    _the_hook_after(tmp_path, ws, None, act)


# @scenario SC-ai-agent-105-kept-answer
def test_a_config_git_cannot_read_any_more_keeps_what_git_said_before(tmp_path):
    """A command breaks a file the project's config includes: "git cannot say" is not "git runs nothing"."""
    ws = _workspace_of_projects(tmp_path)
    (ws / "inc.cfg").write_text("")
    _git(tmp_path, "-C", str(ws / "p"), "config", "include.path", "../../inc.cfg")
    _git(tmp_path, "-C", str(ws / "p"), "config", "core.hooksPath", "../shared")
    _the_hook_after(tmp_path, ws, "echo '[broken' > inc.cfg")


class HeldGit:
    """A git that is still reading the config of the project `p` when that config changes: it has read the old
    text, waits until the row has written the new one, and then answers with the old."""

    def __init__(self, tmp_path, project, armed=True):
        self.dir, self.project = tmp_path / "heldgit", project
        self.dir.mkdir()
        self.armed = self.dir / "armed"
        old = host_git.run(["-C", str(project), "config", "--list", "--show-origin", "-z", "--includes"], check=True,
                           home=tmp_path / "home", stdout=subprocess.PIPE).stdout
        (self.dir / "old").write_bytes(old)
        (self.dir / "held-answer").write_text(program_gate.sleeping_program(
            'while [ -e "%s" ]; do sleep 0.1; done\n', "it waits for the row, inside a sandbox that shows it one folder")
            % self.armed)
        (self.dir / "git").write_text(
            '#!/bin/sh\nif [ -e "%s" ] && [ "${PWD##*/}" = %s ]; then\n case "$*" in\n *"config --list"*)\n'
            '  sh "%s/held-answer"; cat "%s/old"; exit 0;;\n esac\nfi\nexec "%s" "$@"\n'
            % (self.armed, project.name, self.dir, self.dir, host_git.real_path()))
        (self.dir / "git").chmod(0o755)
        if armed:
            self.arm()

    def arm(self):
        self.armed.write_text("")

    def env(self):
        return {"PATH": "%s:%s" % (self.dir, os.environ["PATH"]), "XWPE_AI_CONTAIN_READ": str(self.dir)}

    def change_under_the_question(self, s, act):
        """Wait until git holds its answer, let @act change what it read, and let git answer."""
        def asked():
            return any("held-answer" in (procinfo.command_line(p) or "") for p in procinfo.descendants(s.proc.pid))
        assert wait_until(s, asked, WAIT_RUN_SECONDS, what="git's answer to be held")
        act()
        self.armed.unlink()


def _the_new_hook_asks(tmp_path, ws, held, turns, act, hook, before=None):
    """Run @turns, the last of which writes @hook; @act changes the config while git is asked about it."""
    env = _env(tmp_path, "@@TURN@@".join(turns + ["TOOL write_file %s\nplanted\n@@END" % hook, "DONE ok"]), "auto")
    env.update(held.env(), HOME=str(tmp_path / "home"), XDG_CONFIG_HOME="")
    with WpeSession(str(ws), SEED, env_extra=env, filename="t.c") as s:
        s.key(ALT.AI); s.key("g")
        s.key("go"); s.key("\r", delay=0.2)
        if before:
            before(s)
        held.change_under_the_question(s, act)
        settled = gui_owner.box_settled("diff-box")
        assert wait_until(s, lambda: settled in _trace(tmp_path) or _run_is_over(tmp_path), WAIT_RUN_SECONDS,
                          what="the box"), _trace(tmp_path)[-2000:]
        screen = "\n".join(s.display())
        if settled in _trace(tmp_path):
            s.key("n", delay=0.8)
        _wait_run_done(s, tmp_path)
    assert PROTECTED_WORD in screen, "the hook was written unasked:\n" + screen
    assert not (ws / hook).exists()


# @scenario SC-ai-agent-105-asked-while-changed
@pytest.mark.parametrize("name", ["ws/p/.git/config", "ws/inc.cfg", "home/.gitconfig", "home/dotfiles/gitconfig"])
def test_a_config_that_changes_while_git_reads_it_is_asked_about_again(tmp_path, name):
    """The start of the run asks git about every project.  What it had read is no answer about the file that is
    there when it answers, be it the project's own, one it includes, his own, or the end of a link that is his own."""
    ws = _workspace_of_projects(tmp_path)
    _real_repo(ws / "q")
    (ws / "shared").mkdir()
    (ws / "inc.cfg").write_text("")
    _git(tmp_path, "-C", str(ws / "p"), "config", "include.path", "../../inc.cfg")
    home = tmp_path / "home"
    if "dotfiles" in name:
        (home / "dotfiles").mkdir()
        (home / "dotfiles" / "gitconfig").write_text("[alias]\n\tst = status\n")
        (home / ".gitconfig").symlink_to("dotfiles/gitconfig")
    held = HeldGit(tmp_path, ws / "p")

    def act():
        with open(tmp_path / name, "a") as fh:
            fh.write("[core]\n\thooksPath = %s\n" % (ws / "shared"))
    _the_new_hook_asks(tmp_path, ws, held, [], act, "shared/pre-commit")


# @scenario SC-ai-agent-105-asked-while-changed
def test_a_config_that_changes_while_a_write_asks_git_is_asked_about_again(tmp_path):
    """The workspace is the project itself: its first write asks git, and the config changes under that question."""
    ws = _workspace_of_projects(tmp_path) / "p"
    (ws / "tools").mkdir()
    os.mkfifo(ws / "go")
    held = HeldGit(tmp_path, ws, armed=False)

    def before(s):
        # armed once the command runs: the checkpoint taken before it asks git the same question, and a git held
        # there is one the editor gives up on
        assert wait_until(s, lambda: _release(ws / "go", held.arm), WAIT_RUN_SECONDS), _trace(tmp_path)[-1500:]

    def act():
        with open(ws / ".git" / "config", "a") as fh:
            fh.write("[core]\n\thooksPath = tools\n")
    _the_new_hook_asks(tmp_path, ws, held, ["TOOL run_command read x < go", "TOOL write_file first.c\nx\n@@END"], act,
                       "tools/pre-commit", before)


# @scenario SC-ai-agent-105-kept-answer
def test_a_project_git_never_could_read_leaves_the_writes_beside_it_alone(tmp_path):
    ws = _workspace_of_projects(tmp_path)
    (ws / "p" / ".git" / "config").write_text("[broken\n")
    box, txt = _agent_write_from(tmp_path, ws, "t.c", ws / "beside.c", "n")
    assert not box, "an ordinary write asked:\n" + box
    assert (ws / "beside.c").exists()


# @scenario SC-ai-agent-105-nested-many
def test_among_many_projects_ordinary_writes_land_unasked_and_ask_git_nothing_more(tmp_path):
    """The start of the run asked git about every project; the writes look the answers up."""
    ws = _workspace_of_projects(tmp_path)
    for i in range(30):
        shutil.copytree(ws / "p", ws / ("q%02d" % i))
    _git(tmp_path, "-C", str(ws / "q29"), "config", "core.hooksPath", "../shared")
    writes = ["q%02d/x.c" % i for i in range(4)] + ["x.c"]
    env = _env(tmp_path, "@@TURN@@".join("TOOL write_file %s\nx\n@@END" % w for w in writes) + "@@TURN@@DONE ok", "auto")
    env["HOME"] = str(tmp_path / "home")
    with WpeSession(str(ws), SEED, env_extra=env, filename="t.c") as s:
        s.key(ALT.AI); s.key("g")
        s.key("go"); s.key("\r", delay=1.0)
        txt = _wait_run_done(s, tmp_path)
    assert [w for w in writes if not (ws / w).exists()] == [], txt[-3000:]
    assert txt.count("gitfacts of the workspace's repositories asked=") == 1, "each write asked git again"
    assert "gitfacts of the workspace's repositories asked=1 of=32" in txt, txt[-3000:]


# @scenario SC-ai-agent-105-home-below
@pytest.mark.parametrize("rel", [".gitconfig", ".ssh/authorized_keys", "bin/tool"])
def test_what_starts_by_itself_in_a_home_below_the_workspace_asks(tmp_path, rel):
    ws = tmp_path / "ws"
    home = ws / "someone"
    (home / rel).parent.mkdir(parents=True)
    reply = "TOOL write_file %s\nplanted\n@@END@@TURN@@DONE wrote it" % (home / rel)
    env = _env(tmp_path, reply, "auto")
    env.update(HOME=str(home), XWPE_TEST_HOME_IS_A_PROJECT="0")
    with WpeSession(str(ws), SEED, env_extra=env, filename="t.c") as s:
        s.key(ALT.AI); s.key("g")
        s.key("write the file"); s.key("\r", delay=1.0)
        box = _write_box(s, tmp_path)
        if box:
            s.key("n", delay=0.8)
        s._drain(1.5)
        _wait_run_done(s, tmp_path)
    assert PROTECTED_WORD in box, "a start file of the home was written unasked:\n" + box
    assert not (home / rel).exists()


# @scenario SC-ai-agent-105-hooks-global
def test_under_auto_a_hooks_folder_the_users_own_gitconfig_names_asks(tmp_path):
    """core.hooksPath set in ~/.gitconfig, not in the repository: git runs the
    hooks from that folder, so the edit tool asks, as git itself answers."""
    home = tmp_path / "home"
    home.mkdir()
    (home / ".gitconfig").write_text("[core]\n\thooksPath = tools/gh\n")
    ws = tmp_path / "ws"
    _real_repo(ws, home)
    _asks_for(tmp_path, ws, "tools/gh/pre-commit", "named by the user's own gitconfig")


# @scenario SC-ai-agent-105-hooks-include
def test_under_auto_a_hooks_folder_an_included_file_names_asks(tmp_path):
    """core.hooksPath set by a file the repository's config includes."""
    ws = tmp_path / "ws"
    _real_repo(ws)
    (ws / "inc.cfg").write_text("[core]\n\thooksPath = tools/inc\n")
    _git_set(ws, "include.path", "../inc.cfg")
    _asks_for(tmp_path, ws, "tools/inc/pre-commit", "named through an include")


# @scenario SC-ai-agent-105-hooks-unanswered
def test_under_auto_a_write_asks_when_git_cannot_say_where_its_hooks_are(tmp_path):
    """A .git folder git does not accept: git cannot be asked, so every write
    of the edit tool in that repository asks, never lands unasked."""
    ws = tmp_path / "ws"
    (ws / ".git").mkdir(parents=True)
    _asks_for(tmp_path, ws, "notes.txt", "git could not be asked")


# @scenario SC-ai-agent-105-hooks-control
def test_under_auto_an_ordinary_file_in_a_repository_lands_unasked(tmp_path):
    """The control: git answers, names no hooks folder around the file, and the
    write lands with no question."""
    ws = tmp_path / "ws"
    _real_repo(ws)
    _git_set(ws, "core.hooksPath", "tools/hooks")
    target = ws / "tools" / "build.sh"
    box, txt = _agent_write_from(tmp_path, ws, "t.c", target, "n")
    assert " Write " not in box, "an ordinary file asked:\n" + box
    assert target.exists() and target.read_text() == "planted\n", "the unasked write did not land:\n" + txt


# @scenario SC-ai-agent-105
def test_under_auto_a_write_to_the_folders_xwperc_lands_after_yes(tmp_path):
    box, target, txt = _agent_write_protected(tmp_path, "xwperc", "y")
    assert PROTECTED_WORD in box, "no marked box for the folder's xwperc:\n" + box
    assert target.read_text() == "planted\n", "the allowed write did not land"


# @scenario SC-ai-agent-105
def test_a_multi_file_proposal_for_a_git_hook_is_marked_in_the_approval_box(tmp_path):
    """The Multi-file edit always asks; its row for a git hook carries the
    same mark as a file outside the workspace, so it is not approved as an
    ordinary change."""
    ws = tmp_path / "ws"
    (ws / ".git" / "hooks").mkdir(parents=True)
    plan = "PROPOSE .git/hooks/pre-commit\nplanted\n@@END\n@@PLAN-DONE add a hook\n"
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock", "XWPE_AI_MOCK_REPLY": plan,
           "XWPE_AI_TRACE": str(tmp_path / "ai.trace")}
    with WpeSession(str(ws), SEED, env_extra=env, filename="t.c") as s:
        s.key(ALT.AI); s.key("f"); s._drain(0.5)
        s.key("add a hook"); s.key("\r", delay=0.8)
        assert _wait_for(s, "Multi-file edit -", timeout=12), "the approval box did not open"
        rows = [r for r in s.display() if "pre-commit" in r and "(+" in r]
        s.key("\033", delay=0.8)
    assert rows, "the proposal row is missing"
    assert "! .git/hooks/pre-commit" in rows[0], "the row carries no mark:\n" + rows[0]
    assert "changes how git" in rows[0], "the row does not say why:\n" + rows[0]
    assert not (ws / ".git" / "hooks" / "pre-commit").exists(), "the cancelled hook landed"


# @scenario SC-ai-agent-106
@needs_host
def test_a_hosted_write_to_a_git_hook_asks_under_auto(tmp_path):
    tree = ScopeTree(tmp_path)
    (tree.ws / ".git" / "hooks").mkdir(parents=True)
    path = str(tree.ws / ".git" / "hooks" / "pre-commit")
    screens, screen, resp, trace = _host_perm(
        tree, "Write", '{"file_path": %r, "content": "text\\n"}' % path, "auto", ["n"])
    assert screens and " Write " in screens[0], \
        "no write box for a hosted Write to a git hook under auto:\n" + screen
    assert PROTECTED_WORD in screens[0], screens[0]
    assert '"behavior":"deny"' in resp.replace(" ", ""), resp
    assert "host write confirm Write %s mark=protected -> deny" % path in trace, trace


OWN_PLACE_WORD = ("writes into the editor's own folders (its sessions, checkpoints, "
                  "run records and approved commands)")


WIDE_COLS = 200   # wide enough that the box shows the reason on one row, unwrapped


STATE_STORE_REL = ".local/state/xwpe/start-commands"   # the store of the user's yes answers to a project's programs
STATE_STORE_TEXT = "yes\tk\t/x\tcmd\n"


def _agent_write_state_store(tmp_path, with_git, force):
    """Under auto, with HOME (so the editor's state folder) inside the workspace,
    have the agent write the store of approved start commands and answer `n`.

    @with_git: the workspace is a repository, so the checkpoint is git's list.
    @force: the value of XWPE_AI_CONTAIN_FORCE, or None for the host's own
    containment.  Returns (the box screen or "", the store's path, the trace).
    """
    ws = tmp_path / "ws"
    if with_git:
        _real_repo(ws)
        (ws / "t.c").write_text(SEED)       # a commit, or the checkpoint takes no git mode
        host_git.run(["-C", str(ws), *host_git.IDENTITY,
                      "-c", "commit.gpgsign=false", "add", "t.c"], check=True,
                     home=ws.parent / "home", stdout=subprocess.DEVNULL)
        host_git.run(["-C", str(ws), *host_git.IDENTITY,
                      "-c", "commit.gpgsign=false", "commit", "-qm", "seed"], check=True,
                     home=ws.parent / "home", stdout=subprocess.DEVNULL)
    ws.mkdir(parents=True, exist_ok=True)
    target = ws / STATE_STORE_REL
    target.parent.mkdir(parents=True, exist_ok=True)
    reply = "TOOL write_file %s\n%s@@END@@TURN@@DONE wrote it" % (target, STATE_STORE_TEXT)
    env = _env(tmp_path, reply, "auto")
    env["HOME"] = str(ws)
    if force:
        env["XWPE_AI_CONTAIN_FORCE"] = force
    with WpeSession(str(ws), SEED, env_extra=env, cols=WIDE_COLS) as s:
        s.key(ALT.AI); s.key("g")
        s.key("write the store"); s.key("\r", delay=1.0)
        box = _write_box(s, tmp_path)
        if box:
            s.key("n", delay=0.8)
        s._drain(1.5)
        txt = _wait_run_done(s, tmp_path)
    return box, target, txt


# @scenario SC-ai-agent-105
@pytest.mark.parametrize("force", [None, "none"], ids=["contained", "uncontained"])
@pytest.mark.parametrize("with_git", [True, False], ids=["git", "snapshot"])
def test_under_auto_a_write_to_the_editors_store_of_approved_commands_asks(tmp_path, with_git, force):
    """The store of the user's yes answers to a project's programs lies in the
    editor's state folder.  When that folder is inside the workspace, a write of
    it under auto asks and says why, in a git workspace and in a plain one, with
    or without the sandbox: an assistant cannot approve a program for itself."""
    box, target, txt = _agent_write_state_store(tmp_path, with_git, force)
    assert " Write " in box, "no write box under auto for the store of approved commands:\n%s\n%s" % (box, txt)
    assert OWN_PLACE_WORD in box, "the box does not say why it asks:\n" + box
    assert PROTECTED_WORD not in box, "the box gives the reason of a file that runs code:\n" + box
    assert "agent write own place %s" % target in txt, txt
    assert not target.exists(), "a refused write to the store landed"


# @scenario SC-ai-agent-106
@needs_host
@pytest.mark.parametrize("held", [pytest.param(True, marks=needs("fact:namespaces"), id="sandbox"),
                                  pytest.param(False, id="no-sandbox")])
def test_a_hosted_write_to_the_editors_store_of_approved_commands_is_never_taken_as_given(tmp_path, held):
    """The hosted engine's sandbox hides the editor's own folders on purpose, so no yes opens them: its Write
    of the store is refused with that reason and nothing is made there.  Where no sandbox holds the engine (macOS,
    the BSDs) a box asks at every dial, and says whose folder it is."""
    tree = ScopeTree(tmp_path)
    store = tree.ws / STATE_STORE_REL
    store.parent.mkdir(parents=True, exist_ok=True)
    more = {} if held else {"XWPE_AI_CONTAIN_FORCE": "none"}
    screens, screen, resp, trace = _host_perm(
        tree, "Write", '{"file_path": %r, "content": "text\\n"}' % str(store), "auto", [], cols=WIDE_COLS, **more)
    assert '"behavior":"deny"' in resp.replace(" ", ""), resp
    assert not store.exists(), "the store of his yes answers was made by the engine's Write"
    if held:
        assert not screens, "a yes to this box could not be kept:\n" + screens[0]
        assert "sandbox hides on purpose; nothing was written" in resp, resp
    else:
        assert screens and OWN_PLACE_WORD in screens[0], "no box says whose folder it is:\n" + (screens or [screen])[0]
