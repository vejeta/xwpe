"""The user's hooks fail for want of the network or of a file of his home: he is not left stuck.

The hooks at `c` run in a private copy with no network and an empty home.  When they refuse, the box that shows
their words says what they ran without and offers one key, g, that runs them once more with the user's own network
and his home to read.  It is never the default, a key typed before the box is no answer, the project is a copy in
that run too, and the next commit starts closed again.
"""
import socket
import threading

import pytest

from build_config import requires
from contain_support import steps_budget
from gui_owner import box_settled
from host_tools import needs
from test_ai_contain_d185_commit import RUN_EDIT, _end_of_commit, _press_c, _session
from test_ai_contain_d185_hooks import _wait_box
from test_ai_contain_round13 import _head, _hooks, _show
from wpe_driver import ALT, wait_box_keys

COMMIT_STEPS = 34                 # the sandboxed steps of one run, its review and its commit (contain_support)

pytestmark = [
    requires("enable-ai"),
    needs("git", "fact:namespaces"),
    pytest.mark.wpe_row_budget(steps_budget(2 * COMMIT_STEPS)),
]

ESC = "\033"
BOX = box_settled("review-hook-output")
OWN_TRACE = "changeset hooks again own=1"
HOOK = """#!/bin/sh
sleep 8
cat "$HOME/needed.txt" || { echo NO-FILE-OF-MINE; exit 1; }
python3 -c 'import socket; socket.create_connection(("127.0.0.1", %d), timeout=5)' || { echo NO-NETWORK; exit 1; }
echo changed > "$HOME/needed.txt"
echo planted > planted-by-hook.txt
exit 0
"""


class Service:
    """A server on this machine, as a package mirror or a registry of the user's is."""

    def __init__(self):
        self.sock = socket.create_server(("127.0.0.1", 0))
        self.port = self.sock.getsockname()[1]
        self.taken = 0
        threading.Thread(target=self._serve, daemon=True).start()

    def _serve(self):
        while True:
            try:
                self.sock.accept()[0].close()
            except OSError:
                return
            self.taken += 1

    def close(self):
        self.sock.close()


# The same slow start as HOOK, then a file that keeps a login and an old conversation of the editor's.
TALK = ".local/state/xwpe/ai/1.session"
NEEDS_LOGIN = HOOK.partition("cat ")[0] + "cat \"$HOME/.npmrc\" \"$HOME/" + TALK + "\" | grep SECRET && exit 0\necho NO-LOGIN-HERE\nexit 1\n"


def _flat(s):
    return " ".join(" ".join(r.strip("x ") for r in s.display(drain=0)).split())


def _arm(s):
    """He typed ahead, so the box waits for the key it names before it takes an answer."""
    s.key(ALT.AI, delay=0.3)
    s.key("o", delay=1.5)


def _commit(tmp_path, answer, hook=HOOK):
    """One `c` with @hook; @answer(s, trace) is called with the box of the refusal on the screen."""
    ws, home, service = tmp_path / "ws", tmp_path / "caches" / "home", Service()
    home.mkdir(parents=True)
    (home / "needed.txt").write_text("a file of mine\n")
    (home / ".npmrc").write_text("//registry/:_authToken=SECRET\n")
    (home / TALK).parent.mkdir(parents=True)
    (home / TALK).write_text("SECRET: what he asked\n")
    _hooks(ws, {"pre-commit": hook % service.port if "%d" in hook else hook})
    seen = {"before": _head(ws, tmp_path)}

    def steps(s, trace):
        _press_c(s)
        _wait_box(s, trace)
        s.key("g", delay=0.1)                               # typed while the hooks run, ahead of the box that offers it
        wait_box_keys(s, trace, BOX, 60)
        seen["box"] = " ".join(" ".join(r.strip("x ") for r in s.display(drain=0)).split())
        assert OWN_TRACE not in trace.read_text(), "a g typed before the box ran the hooks"
        answer(s, trace)
        _end_of_commit(s, trace)

    try:
        seen["shown"], seen["trace"] = _session(tmp_path, ws, RUN_EDIT, steps, more={"HOME": str(home)})
    finally:
        service.close()
    seen.update(ws=ws, home=home, after=_head(ws, tmp_path), taken=service.taken)
    return seen


# @scenario SC-ai-contain-hooks-own
def test_g_runs_the_hooks_once_with_the_users_network_and_home(tmp_path):
    def answer(s, trace):
        assert "Alt-A O to answer" in "\n".join(s.display(drain=0)), "he typed ahead and the box takes answers at once"
        s.key(ALT.AI, delay=0.3)
        s.key("o", delay=1.5)
        s.key("g", delay=1.2)
        wait_box_keys(s, trace, box_settled("review-hook-apply"), 60)     # what the hook changed is asked as always
        if "to answer" in "\n".join(s.display(drain=0)):                  # the letter he typed early is still held against it
            s.key(ALT.AI, delay=0.3)
            s.key("o", delay=1.5)
        s.key("w", delay=1.0)

    seen = _commit(tmp_path, answer)
    assert "ran without network and with an empty home" in seen["box"], seen["box"]
    assert OWN_TRACE in seen["trace"], seen["trace"][-600:]
    assert seen["taken"] == 1, "the second run did not reach the user's service, or the first one did"
    assert seen["after"] != seen["before"], "no commit was made:\n" + seen["shown"]
    assert _show(seen["ws"], tmp_path, "HEAD:t.c") == "int x;\n"
    assert (seen["home"] / "needed.txt").read_text() == "a file of mine\n", "a hook wrote into the user's home"
    assert not (seen["ws"] / "planted-by-hook.txt").exists(), "a hook wrote into the project"


# @scenario SC-ai-contain-hooks-own-login
def test_a_hook_that_fails_for_a_hidden_login_is_told_so_after_g(tmp_path):
    """The second run hides the logins too.  The box says so, or he looks for the fault in his hook."""
    told = {}

    def answer(s, trace):
        _arm(s)
        s.key("g", delay=1.2)
        wait_box_keys(s, trace, BOX, 60, count=2)
        told["box"] = _flat(s)
        s.key(ESC, delay=1.0)

    seen = _commit(tmp_path, answer, NEEDS_LOGIN)
    assert "NO-LOGIN-HERE" in told["box"] and "SECRET" not in told["box"], told["box"]
    assert "keep your logins" in told["box"] and "commit in your shell" in told["box"], told["box"]
    assert "g run with" not in told["box"], "the box offers a third run:\n" + told["box"]
    assert seen["after"] == seen["before"], "a refused commit was made"


# @scenario SC-ai-contain-hooks-own
def test_esc_leaves_it_uncommitted_and_nothing_was_opened(tmp_path):
    seen = _commit(tmp_path, lambda s, trace: s.key(ESC, delay=1.0))
    assert seen["after"] == seen["before"] and OWN_TRACE not in seen["trace"], seen["shown"]
    assert seen["taken"] == 0, "the closed run reached a service of this machine"
