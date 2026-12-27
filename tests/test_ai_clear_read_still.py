"""What the chat read is still read after a clear that was refused, and is not after a clear that was made.

The promise is the question itself: the chat reads notes.txt, Clear conversation is refused (the record is held by
another editor, or the state folder cannot be written) or made, and the next task wants a web search.  The question
"after file notes.txt" comes, with no request sent, after a refusal (the talk is whole, so is what it read), and it
does not come after a clear that was made.  Both the agent and the chat are tried for the next task.
"""
import contextlib
import fcntl
import glob
import os

import pytest

from build_config import requires
from test_ai_chat_web import _web_server
from test_ai_contain_taint import ANSWER, OPEN_NETWORK, READ, _mock_env, _setup
from wpe_driver import ALT, WpeSession, wait_screen, wait_trace, wait_until

pytestmark = requires("enable-ai")


def _state(tmp_path):
    return str(tmp_path / ".local" / "state" / "xwpe" / "ai")


@contextlib.contextmanager
def _refusing(folder, how):
    """The record held by another editor (flock), the state folder unwritable, or neither (a clear that is made)."""
    fd = os.open(folder, os.O_RDONLY | os.O_DIRECTORY)
    try:
        if how == "held":
            fcntl.flock(fd, fcntl.LOCK_EX)
        if how == "unwritable":
            os.chmod(folder, 0o500)
        yield
    finally:
        os.chmod(folder, 0o700)
        os.close(fd)


# @scenario SC-ai-agent-186
@OPEN_NETWORK
@pytest.mark.parametrize("next_by", ["agent", "chat"])
@pytest.mark.parametrize("how", ["held", "unwritable", "cleared"])
def test_the_question_about_what_the_chat_read_comes_after_a_refused_clear_and_not_after_a_made_one(tmp_path, how, next_by):
    requests = []
    srv, port = _web_server(requests)
    try:
        _setup(tmp_path, port)
        env = _mock_env(tmp_path, READ + "@@TURN@@FIRST ANSWER@@TURN@@TOOL web_search xwpe editor@@TURN@@" + ANSWER,
                        policy="auto")
        trace = tmp_path / "ai.trace"
        with WpeSession(str(tmp_path), "int main(void){return 0;}\n", env_extra=env) as s:
            s.key(ALT.AI)
            s.key("a", delay=0.6)
            s.key("look at it")
            s.key("\r", delay=1.0)
            assert wait_screen(s, "FIRST ANSWER", tmo=30), "\n".join(s.display())
            assert wait_until(s, lambda: glob.glob(_state(tmp_path) + "/*.session"), 10, what="the file")
            s.key("\x1b", delay=0.6)
            with _refusing(_state(tmp_path), how):
                s.key(ALT.AI, delay=0.3)
                s.key("n", delay=0.9)
                line = s.display()[-1].rstrip()
            assert ("NOT cleared" in line) == (how != "cleared"), line
            s.key(ALT.AI)
            s.key("g" if next_by == "agent" else "a")
            s._drain(0.5)
            s.key("now search")
            s.key("\r", delay=1.0)
            asked = wait_trace(s, trace, "after file notes.txt", 8)
            if asked:
                s.key("n", delay=1.0)
            assert bool(asked) == (how != "cleared"), \
                "%s/%s: the question about what was read %s" % (how, next_by, "did not come" if how != "cleared" else "came")
    finally:
        srv.shutdown()
        srv.server_close()
