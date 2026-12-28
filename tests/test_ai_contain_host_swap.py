"""A hosted engine whose listed folder is swapped for a link after the editor looked is not started.

The user's own host command (Alt-A g) is shown the folders the user listed to read.  The editor's test
seam swaps one of them, at the exact point between the editor's judgement and the mount.  The engine
never runs, and the pane says which folder was replaced, that the engine did not run and to start again (never
"exit 126", never only "session ended"), at 80 and at 40 columns.  Two ways end the start and both are
read:

 * "itself": the folder is swapped for a link; bubblewrap refuses to mount on it (0.11 follows the link and finds
   nothing to mount on, a later one names the link);
 * "folder": the folder is swapped for another real folder; bubblewrap mounts it, and the sandbox's
   first process finds it is not the one that was judged and refuses.

Without a swap the same start runs.
"""
import pytest
import gui_owner
from build_config import requires
from host_tools import needs
from hosted_net_support import hosted_env, write_config, NET_WAIT_S, SEED
import test_ai_contain_egress as base
from wpe_driver import ALT, WpeSession, pane_says, wait_until, pane_text_with_history

pytestmark = [requires("enable-ai"), requires("enable-ai-agent-host"), needs("fact:namespaces")]

SWAP_VARIABLE = "XWPE_AI_CONTAIN_SWAP"
SWAP_PROFILE = "host-command"
SWAP_FOLDER = "@folder"        # the seam's word for "an empty real folder instead of a link"
NOTHING_RUN = "the engine did not run, "
REPLACED = " was replaced while the engine was being started. Start it again once nothing is changing that folder"
NEEDLES = [NOTHING_RUN, REPLACED]
LISTED = "granted"             # the folder he listed, which is the one swapped
# 0.11 says the second for any mount it cannot make, so the words count only behind the listed folder's name.
BY_MOUNT = ("Can't mount on symlink destination",
            "/%s: Unable to mount source on destination: No such file or directory" % LISTED)
BY_HELPER = ("a place was replaced after it was planned",)
REASONS = [pytest.param("itself", BY_MOUNT, id="itself"), pytest.param("folder", BY_HELPER, id="folder")]
WIDTHS = [80, 40]
KEEP = "a"                     # the review's answer
PANE_WINDOW = "\0332"          # Alt-2: the pane is the second window, his file the first
ZOOM = "\033[15~"              # F5


def _look_at_the_pane(s, trace):
    """He answers a review and gives the pane the whole screen.  The link that stands where the listed folder was
    is a change below the workspace, so its review may be open beside the pane; at 40 columns the two share the
    width, and neither has room for its title."""
    if gui_owner.REVIEW_SETTLED in base._read(trace):
        s.key(KEEP, delay=0.8)
    s.key(PANE_WINDOW, delay=0.8)       # not Alt-A A: that is a task, and the review stands before it
    s.key(ZOOM, delay=0.8)


def _session(tmp_path, kind, cols):
    """One task for the stand-in engine, the folder swapped as @kind says ("none", "itself", "folder").

    Returns (whether the engine ended on its own, its output, both traces, the pane's text, the folder)."""
    up = tmp_path / "up"
    listed = up / LISTED
    listed.mkdir(parents=True)
    other = tmp_path / "other"
    (other / LISTED).mkdir(parents=True)
    write_config(tmp_path, ["AIHostRead : %s" % listed])
    env = hosted_env(tmp_path)
    if kind == "itself":
        env[SWAP_VARIABLE] = "after:%s:%s:%s" % (listed, other, SWAP_PROFILE)
    elif kind == "folder":
        env[SWAP_VARIABLE] = "after:%s:%s:%s" % (listed, SWAP_FOLDER, SWAP_PROFILE)
    out = tmp_path / "stub.out"
    with WpeSession(str(tmp_path), SEED, cols=cols, env_extra=env) as s:
        s._drain(0.5)
        s.key(ALT.AI); s.key("g"); s._drain(0.5)
        s.key("look something up"); s.key("\r", delay=1.0)
        ended = wait_until(s, lambda: "done=1" in base._read(out), NET_WAIT_S, what="the stand-in engine's end")
        s._drain(0.5)
        if kind != "none":
            _look_at_the_pane(s, tmp_path / "ai.trace")
            pane = "\n".join(pane_text_with_history(s, NEEDLES))
        else:
            pane = ""
    trace = base._read(tmp_path / "ai.trace") + base._read(tmp_path / "ui.trace")
    return ended, base._read(out), trace, pane, listed


# @scenario SC-ai-review-engine-03
@pytest.mark.parametrize("kind,reason", REASONS)
def test_an_engine_that_never_ran_has_nothing_to_review(tmp_path, kind, reason):
    """The folder is swapped between the checkpoint and the start, so something did change; the engine never ran, so
    it is not the assistant's.  Nothing asks him for a review, now or at the quit, and no copies are left."""
    _, _, trace, _, _ = _session(tmp_path, kind, 80)
    assert any(words in trace for words in reason), trace[-1500:]
    assert "changeset dropped: nothing of the assistant ran" in trace, trace[-1500:]
    assert "changeset looked" not in trace and "review question waits" not in trace, trace[-1500:]
    kept = tmp_path / ".local/state/xwpe/checkpoints"
    assert not kept.exists() or not list(kept.iterdir()), list(kept.iterdir())


def test_a_hosted_engine_with_nothing_swapped_starts(tmp_path):
    ended, _, trace, _, _ = _session(tmp_path, "none", 80)
    assert ended, trace


@pytest.mark.parametrize("cols", WIDTHS)
@pytest.mark.parametrize("kind,reason", REASONS)
def test_a_hosted_engine_whose_listed_folder_was_swapped_never_runs_and_the_pane_says_which(tmp_path, kind, reason, cols):
    ended, written, trace, pane, folder = _session(tmp_path, kind, cols)
    assert not ended, "the engine ran in a view whose listed folder was swapped:\n" + written
    assert any(words in trace for words in reason), "the start did not end the way this row is about (%s):\n%s" % (reason, trace)
    assert pane_says(pane, NOTHING_RUN) and pane_says(pane, REPLACED), pane
    assert folder.name in pane, "the pane does not name the folder:\n" + pane
    assert "exit 126" not in pane and "session ended" not in pane, pane
