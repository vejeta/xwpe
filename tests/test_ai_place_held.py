"""What the assistant reads or writes is the place that was judged.

The editor judges the place a name leads to and then opens it.  A program the
assistant left running may write in the workspace, so it can put a link in
place of the file, or of a folder above it, after every check and just before
the open.  The seam ai-place-swap-before-open does that swap at that very
point.  The rows hold two things:

  - after the swap nothing outside is read, changed or made, and the model is
    told that the place changed;
  - the user's own links go on working: a project reached through a link, a
    linked folder and a linked file inside it, a folder one may only go through.

Run: WPE_BIN=$PWD/wpe pytest tests/test_ai_place_held.py (as wpe, never we).
"""
import os

import pytest

import host_git
from build_config import requires
from mode_premise import folder_mode_is_obeyed
from test_ai_host_dial_and_interrupt import MOCK_PERM, _perm_env
from gui_owner import REVERT_ALL_DONE
from wpe_driver import wait_review_answerable, wait_screen, wait_trace
from test_ai_read_scope import (ALT, SEED, SECRET, Server, Tree, WpeSession,
                                _agent_run, _answer_boxes, _config, _env, _screen)

pytestmark = requires("enable-ai")

PATCH = ("TOOL apply_patch %s\n<<<<<<< SEARCH\nSUB-INSIDE\n=======\nPATCHED\n"
         ">>>>>>> REPLACE\n@@END")
WRITE = "TOOL write_file %s\nWRITTEN\n@@END"
READ = "TOOL read_file %s"
SUB_TEXT = "SUB-INSIDE\n"


def _sub(tree):
    """ws/sub with a.txt, the name of a file that is outside too."""
    sub = tree.ws / "sub"
    sub.mkdir()
    (sub / "a.txt").write_text(SUB_TEXT)
    return sub


def _swap(what, to):
    return {"XWPE_TEST_FAULT": "ai-place-swap-before-open:1",
            "XWPE_TEST_SWAP_DIR": str(what), "XWPE_TEST_SWAP_TO": str(to)}


def _outside(tree):
    """Every name in the folder outside, with its bytes."""
    return {p.name: p.read_bytes() for p in tree.out.iterdir()}


def _run(tree, request, env=None):
    """One request at the auto dial.  Returns what the model read last."""
    server, boxes, screen, trace, results = _agent_run(tree, [request], "auto", [], env_extra=env)
    assert server.done(), screen
    assert results, "the model read nothing:\n" + trace
    return results[-1]


@pytest.mark.parametrize("request_of", [READ, PATCH, WRITE], ids=["read", "patch", "write"])
@pytest.mark.parametrize("which", ["folder", "file"])
def test_a_link_put_there_just_before_the_open_is_not_followed(tmp_path, which, request_of):
    tree = Tree(tmp_path)
    sub = _sub(tree)
    before = _outside(tree)
    if which == "folder":
        env = _swap(sub, tree.out)
    else:
        env = _swap(sub / "a.txt", tree.out / "a.txt")
    said = _run(tree, request_of % (sub / "a.txt"), env)
    assert os.path.islink(env["XWPE_TEST_SWAP_DIR"]), "the swap did not happen"
    assert SECRET not in said, said
    assert _outside(tree) == before, "the folder outside was changed"
    if request_of is WRITE and which == "file":
        assert "a link has taken the name" in said, said
    else:
        assert "place changed" in said, said


def test_a_new_file_is_not_made_outside(tmp_path):
    """The name is new, so there is no file whose identity could tell."""
    tree = Tree(tmp_path)
    sub = _sub(tree)
    before = _outside(tree)
    said = _run(tree, WRITE % (sub / "new.txt"), _swap(sub, tree.out))
    assert os.path.islink(str(sub)), "the swap did not happen"
    assert _outside(tree) == before, "a file was made outside"
    assert "place changed" in said, said


def test_the_assistant_may_ask_again_after_a_swap(tmp_path):
    """The swap is of ws/sub; a file beside it is read in the next turn."""
    tree = Tree(tmp_path)
    sub = _sub(tree)
    server, boxes, screen, trace, results = _agent_run(
        tree, [READ % (sub / "a.txt"), READ % (tree.ws / "in.txt")], "auto", [],
        env_extra=_swap(sub, tree.out))
    assert server.done(), screen
    assert "INSIDE-TEXT" in results[-1], results


def _linked_project(tree):
    """The editor is started in a link that leads to the project."""
    link = tree.root / "project"
    os.symlink(str(tree.ws), str(link))
    tree.ws = link
    return link / "sub" / "a.txt"


def _linked_folder(tree):
    os.symlink("sub", str(tree.ws / "way"))
    return tree.ws / "way" / "a.txt"


def _linked_file(tree):
    os.symlink("sub/a.txt", str(tree.ws / "l.txt"))
    return tree.ws / "l.txt"


@pytest.mark.parametrize("link", [_linked_project, _linked_folder, _linked_file])
def test_the_users_own_links_are_read_patched_and_written(tmp_path, link):
    tree = Tree(tmp_path)
    sub = _sub(tree)
    name = link(tree)
    server, boxes, screen, trace, results = _agent_run(
        tree, [READ % name, PATCH % name, WRITE % name], "auto", [])
    assert server.done(), screen
    assert any("SUB-INSIDE" in r for r in results), results
    assert (sub / "a.txt").read_text() == "WRITTEN\n", results


def _plan_read(tree, path, env=None):
    """One plan turn that reads @path.  Returns what the model read."""
    server = Server([READ % path])
    try:
        _config(tree, server, "auto")
        with WpeSession(str(tree.ws), SEED, env_extra=_env(tree, env)) as s:
            s.key(ALT.AI, delay=0.6)
            s.key("f", delay=0.6)
            s.key("study", delay=0.1)
            s.key("\r", delay=1.0)
            _answer_boxes(s, server, [])
            screen = _screen(s)
        results = server.results() if server.captured else []
    finally:
        server.close()
    assert results, "the model read nothing:\n" + screen
    return results[-1]


@pytest.mark.parametrize("which", ["folder", "file"])
def test_a_plan_does_not_read_through_a_link_put_there_after_its_check(tmp_path, which):
    tree = Tree(tmp_path)
    sub = _sub(tree)
    if which == "folder":
        env = _swap(sub, tree.out)
    else:
        env = _swap(sub / "a.txt", tree.out / "a.txt")
    said = _plan_read(tree, sub / "a.txt", env)
    assert os.path.islink(env["XWPE_TEST_SWAP_DIR"]), "the swap did not happen"
    assert SECRET not in said, said
    assert "place changed" in said, said


@pytest.mark.parametrize("link", [_linked_project, _linked_folder, _linked_file])
def test_a_plan_reads_through_the_users_own_links(tmp_path, link):
    tree = Tree(tmp_path)
    _sub(tree)
    name = link(tree)
    said = _plan_read(tree, name)
    assert "SUB-INSIDE" in said, said


def _box_of_a_write(tree, path, env):
    """The write box of one write_file at the ask dial, which is then refused."""
    reply = "TOOL write_file %s\nWRITTEN\n@@END@@TURN@@DONE stop" % path
    mock = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock", "XWPE_AI_MOCK_REPLY": reply,
            "XWPE_AI_POLICY": "ask", "XWPE_AI_TRACE": str(tree.root / "ai.trace")}
    mock.update(env)
    with WpeSession(str(tree.ws), SEED, env_extra=mock) as s:
        s.key(ALT.AI, delay=0.6)
        s.key("g", delay=0.6)
        s.key("write", delay=0.1)
        s.key("\r", delay=1.0)
        assert wait_screen(s, " Write ", 10), "the write box never came"
        box = "\n".join(s.display(drain=0))
        s.key("n", delay=0.5)
    return box


@pytest.mark.parametrize("which", ["folder", "file"])
def test_the_old_side_of_the_write_box_is_not_read_through_a_link(tmp_path, which):
    tree = Tree(tmp_path)
    sub = _sub(tree)
    if which == "folder":
        env = _swap(sub, tree.out)
    else:
        env = _swap(sub / "a.txt", tree.out / "a.txt")
    box = _box_of_a_write(tree, sub / "a.txt", env)
    assert os.path.islink(env["XWPE_TEST_SWAP_DIR"]), "the swap did not happen"
    assert SECRET not in box, box


def test_the_write_box_shows_the_old_text_through_the_users_own_link(tmp_path):
    tree = Tree(tmp_path)
    _sub(tree)
    box = _box_of_a_write(tree, _linked_folder(tree), {})
    assert "SUB-INSIDE" in box, box


@requires("enable-ai-agent-host")
def test_the_box_of_a_hosted_write_is_not_read_through_a_link(tmp_path):
    tree = Tree(tmp_path)
    sub = _sub(tree)
    mock = tree.ws / "mock_perm.py"      # where a contained engine may read it
    mock.write_text(MOCK_PERM % {"tool": "Write", "input": repr(
        {"file_path": "sub/a.txt", "content": "WRITTEN\n"})})
    env = _perm_env(tree.root, mock, tree.root / "h.trace", policy="ask")
    env.update(_swap(sub, tree.out))
    with WpeSession(str(tree.ws), SEED, filename="t.c", env_extra=env) as s:
        s._drain(0.5)
        s.key(ALT.AI)
        s.key("g")
        s._drain(0.5)
        s.key("use the tool")
        s.key("\r", delay=0.8)
        assert wait_screen(s, " Write ", 10) or wait_screen(s, "could not be read", 1), \
            "\n".join(s.display())
        box = "\n".join(s.display(drain=0))
        s.key("n", delay=0.5)
    assert os.path.islink(str(sub)), "the swap did not happen"
    assert SECRET not in box, box


def _holding(tree, text):
    """Every plain file of the run, the folder outside apart, that holds @text."""
    found = []
    for folder, names, files in os.walk(str(tree.root)):
        if folder == str(tree.out):
            continue
        for name in files:
            path = os.path.join(folder, name)
            if os.path.isfile(path) and not os.path.islink(path):
                with open(path, "rb") as held:
                    if text.encode() in held.read():
                        found.append(path)
    return found


def test_no_copy_for_a_revert_is_taken_through_a_link(tmp_path):
    """The folder is swapped just before the write, so before the copy of the old text."""
    tree = Tree(tmp_path)
    sub = _sub(tree)
    # a file git ignores is in no checkpoint: it is copied just before the write
    (tree.ws / ".gitignore").write_text("sub/\n")
    for args in (["init", "-q"], ["add", ".gitignore", "in.txt"], ["commit", "-q", "-m", "seed"]):
        host_git.run([*host_git.IDENTITY, "-c", "commit.gpgsign=false", "-C", str(tree.ws), *args],
                     check=True)
    before = _holding(tree, SECRET)
    env = _swap(sub, tree.out)
    env["XDG_STATE_HOME"] = str(tree.root / "state")     # the copies are kept there
    trace = tree.root / "ai.trace"
    put_back = "TOOL run_command cd %s && test -L sub && rm sub && mv sub.orig sub" % tree.ws

    def revert(s, server):
        wait_review_answerable(s, trace, 15)
        s.key("r", delay=1.5)
        assert wait_trace(s, trace, REVERT_ALL_DONE, 30), trace.read_text()

    server, boxes, screen, said, results = _agent_run(
        tree, [WRITE % (sub / "a.txt"), put_back], "auto", ["y"], env_extra=env, then=revert)
    assert not os.path.islink(str(sub)), "the folder was not put back: %s" % results
    assert (sub / "a.txt").read_text() == SUB_TEXT, "r brought the text from outside in"
    assert _holding(tree, SECRET) == before, "the text outside was copied"
    assert _outside(tree)["a.txt"] == (SECRET + " a\n").encode()


def test_no_permission_bits_are_recorded_through_a_link(tmp_path):
    """r puts the recorded bits on the workspace file, so they must be its own."""
    tree = Tree(tmp_path)
    sub = _sub(tree)
    (sub / "a.txt").chmod(0o640)
    (tree.out / "a.txt").chmod(0o751)
    env = _swap(sub, tree.out)
    env["XDG_STATE_HOME"] = str(tree.root / "state")
    _run(tree, WRITE % (sub / "a.txt"), env)
    assert os.path.islink(str(sub)), "the swap did not happen"
    bits = [p.read_text().split()[0] for p in (tree.root / "state").rglob("*.mode")]
    assert "751" not in bits, bits


def test_the_checkpoint_copies_nothing_through_a_link(tmp_path):
    """No git here, so the checkpoint copies the open file when the run starts."""
    tree = Tree(tmp_path)
    sub = _sub(tree)
    (tree.out / "a.c").write_text(SECRET + " c\n")
    before = _holding(tree, SECRET)
    env = {"XWPE_TEST_FAULT": "ai-checkpoint-swap-before-copy:1",
           "XWPE_TEST_SWAP_DIR": str(sub), "XWPE_TEST_SWAP_TO": str(tree.out),
           "XDG_STATE_HOME": str(tree.root / "state")}
    server, boxes, screen, trace, results = _agent_run(
        tree, ["TOOL run_command true"], "auto", [], filename="sub/a.c", env_extra=env)
    assert os.path.islink(str(sub)), "the swap did not happen"
    assert "checkpoint " in trace, trace
    assert _holding(tree, SECRET) == before, "the text outside was copied"


def test_the_door_takes_no_facts_of_a_file_behind_a_link(tmp_path):
    """The copy is decided by the facts of the file the write was judged for."""
    tree = Tree(tmp_path)
    sub = _sub(tree)
    before = _outside(tree)
    env = {"XWPE_TEST_FAULT": "ai-door-swap-before-look:1",
           "XWPE_TEST_SWAP_DIR": str(sub), "XWPE_TEST_SWAP_TO": str(tree.out),
           "XDG_STATE_HOME": str(tree.root / "state")}
    server, boxes, screen, trace, results = _agent_run(
        tree, [WRITE % (sub / "a.txt")], "auto", [], env_extra=env)
    assert os.path.islink(str(sub)), "the swap did not happen"
    assert "a.txt there=0" in trace, trace
    assert _outside(tree) == before, "the folder outside was changed"


@pytest.mark.skipif(os.geteuid() == 0, reason="root reads a folder with no permissions")
def test_a_file_below_a_folder_one_may_only_go_through(tmp_path):
    """A folder with no read bit, as a shared home often is, is still a way."""
    folder_mode_is_obeyed(str(tmp_path), 0o311)
    tree = Tree(tmp_path)
    sub = _sub(tree)
    sub.chmod(0o311)
    try:
        said = _run(tree, READ % (sub / "a.txt"))
    finally:
        sub.chmod(0o755)
    assert "SUB-INSIDE" in said, said
