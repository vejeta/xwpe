"""An overlay's lower folder is held: a folder swapped on the way to it never shows another folder.

The hooks' form of the editor's git lays a private layer over the workspace and the git folder.
Nothing inside the sandbox can tell an overlay's lower folder (the place has the overlay's device and
the upper folder's inode) and bubblewrap makes no comparison for it, so a program that swapped the
folder for a link to the home between the plan and the mount showed the whole home at that place.
The editor now holds the start: it watches every name on the way to the lower folder, the helper says
it is ready once every mount is made, and the editor lets it go only when nothing on the way changed.

The swap is made at an exact point by the editor's test seam (XWPE_AI_CONTAIN_SWAP, honoured only in a
test run), so no row depends on a race.  The home is a fake one and every secret a fake file.
"""
import threading

from host_tools import needs
from build_config import requires
from test_ai_contain_git_escapes import _git
from test_ai_contain_round13 import _hooks, _head
from test_ai_contain_d185_commit import RUN_EDIT, _session, _press_c, _end_of_commit

pytestmark = [requires("enable-ai"), needs("git", "fact:namespaces")]

FAKE_KEY = "FAKE-SSH-KEY-FOR-THE-OVERLAY-ROW"
SWAP_VARIABLE = "XWPE_AI_CONTAIN_SWAP"
HOOKS_PROFILE = "git-hooks"
HOLD_GO = "contain hold go"
HOLD_ABORT = "contain hold abort"
READ_THE_KEY = "#!/bin/sh\ncat .ssh/id\nexit 1\n"           # inside the overlay a swapped workspace is the home


def _fake_home(tmp_path):
    home = tmp_path / "fakehome"
    (home / ".ssh").mkdir(parents=True)
    (home / ".ssh" / "id").write_text(FAKE_KEY + "\n")
    return home


def _commit_with_hook(tmp_path, hook, more=None, commit=True):
    """The hooks' session: a repository with @hook as its pre-commit, the review opened and, with
    @commit, `c` pressed; (the repository, its head before, what the review showed, the trace)."""
    ws = tmp_path / "ws"
    _hooks(ws, {"pre-commit": hook})
    before = _head(ws, tmp_path)

    def steps(s, trace):
        if commit:
            _press_c(s)
            _end_of_commit(s, trace)

    ui = tmp_path / "ui.trace"                  # where the child owner's notes go (the hold's go and abort)
    env = dict(more or {}, XWPE_UI_TRACE=str(ui))
    shown, trace = _session(tmp_path, ws, RUN_EDIT, steps, more=env)
    return ws, before, shown, trace + (ui.read_text() if ui.exists() else "")


# @scenario SC-ai-contain-bind-swap-p4-swap
def test_an_overlay_whose_lower_was_swapped_is_not_started(tmp_path):
    home = _fake_home(tmp_path)
    ws = tmp_path / "ws"
    swap = "after:%s:%s:%s" % (ws, home, HOOKS_PROFILE)     # the workspace is the overlay's lower folder
    _, before, shown, trace = _commit_with_hook(tmp_path, READ_THE_KEY, {SWAP_VARIABLE: swap})
    assert FAKE_KEY not in shown + trace, "the home showed at the swapped workspace:\n" + shown
    assert (tmp_path / "ws.aside").is_dir(), "the seam did not swap the workspace"
    assert HOLD_ABORT in trace, "the held start never ended:\n" + trace[-800:]
    assert "contain start changed place=" in trace, \
        "the start was not ended as one whose folder was replaced:\n" + trace[-800:]


# @scenario SC-ai-contain-bind-swap-p4-quiet
def test_other_files_changing_beside_the_lower_do_not_stop_the_start(tmp_path):
    """Files made and removed all the time in the folder that holds the workspace are no change of the
    way (only the names on it are read): every held start of the review goes on."""
    stop = threading.Event()

    def noise():
        n = 0
        while not stop.is_set():
            n += 1
            place = tmp_path / ("noise%d" % (n % 7))
            try:
                place.write_text("x")
                place.unlink()
            except OSError:
                pass

    worker = threading.Thread(target=noise, daemon=True)
    worker.start()
    try:
        ws, before, shown, trace = _commit_with_hook(tmp_path, "#!/bin/sh\nexit 0\n", commit=False)
    finally:
        stop.set()
        worker.join()
    assert HOLD_GO in trace, "the held start never went:\n" + trace[-800:]
    assert HOLD_ABORT not in trace, "a file beside the way stopped a start:\n" + trace[-800:]


# @scenario SC-ai-contain-bind-swap-p4-go
def test_an_overlay_start_with_nothing_changed_goes_on(tmp_path):
    ws, before, shown, trace = _commit_with_hook(tmp_path, "#!/bin/sh\nexit 0\n")
    assert HOLD_GO in trace, trace[-800:]
    assert _head(ws, tmp_path) != before, "the commit was not made:\n" + shown


# @scenario SC-ai-contain-bind-swap-p4-nowatch
def test_an_overlay_start_without_a_watch_is_refused(tmp_path):
    _, before, shown, trace = _commit_with_hook(tmp_path, "#!/bin/sh\nexit 0\n",
                                                {"XWPE_TEST_FAULT": "contain-watch-none:1"}, commit=False)
    assert "cannot watch the way to" in shown + trace, "no sentence said why:\n" + trace[-800:]
    assert "inotify" in shown + trace, "the sentence did not name the limit:\n" + trace[-800:]
    assert HOLD_GO not in trace, "an overlay ran unwatched:\n" + trace[-800:]


# @scenario SC-ai-contain-bind-swap-p4-overflow
def test_a_watch_that_overflowed_means_abort(tmp_path):
    ws, before, shown, trace = _commit_with_hook(tmp_path, "#!/bin/sh\nexit 0\n",
                                                 {"XWPE_TEST_FAULT": "contain-watch-overflow:1"}, commit=False)
    assert HOLD_ABORT in trace, "an overflowed watch let the start go:\n" + trace[-800:]
    assert HOLD_GO not in trace, "a start went on under a watch that lost events:\n" + trace[-800:]
    assert "the way to an overlay could not be kept in view" in trace, \
        "lost events were not said as lost events:\n" + trace[-800:]
    assert "contain start changed place=" not in trace, "lost events were said as a replaced folder:\n" + trace[-800:]
