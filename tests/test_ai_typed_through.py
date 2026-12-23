"""Every letter he types in his file through a run's end is in his file, whatever the run does.

A table of runs: how the run ends (nothing to review, changes to review, a slow git that finds nothing,
Messages in front when it started), and whether a second task is queued behind it.  Whoever is in front
when it ends, a switch back to his file is never judged under the assistant's own window, and bringing
the pane or Messages forward is always judged by what he typed.  The assertion is always the same: the
whole of what he typed is in his file and none of it went to the model.

Run: WPE_BIN=$PWD/wpe python3 -m pytest -q tests/test_ai_typed_through.py
"""
import os

import pytest

from build_config import requires
from test_ai_changeset import _git_repo
from test_ai_queue import SLOW, _start_agent
from wpe_driver import WpeSession, wait_screen, wait_until

pytestmark = requires("enable-ai")

SEED = "int main(void){return 0;}\n"
F6 = "\033[17~"
LINES = ["call_%02d();" % i for i in range(14)]
WRITE_THEN_DONE = "TOOL write_file ONE\nhello\n@@END@@TURN@@DONE ok"

# How the run ends: its reply, the dial and what is different about it.
KINDS = {
    "nothing-to-review": ("DONE ok", {"XWPE_AI_POLICY": "auto"}),
    "changes-to-review": (WRITE_THEN_DONE, {"XWPE_AI_POLICY": "auto"}),
    "slow-git-nothing": ("DONE ok", {"XWPE_AI_POLICY": "auto"}),
    "messages-in-front": (WRITE_THEN_DONE, {"XWPE_AI_POLICY": "auto"}),
    "no-review-asked": ("DONE ok", {}),
}


def front(s):
    """The title row of the window in front (the only one with the close button)."""
    rows = [r for r in s.display() if "✕" in r]
    return rows[0] if rows else ""


def to_the_file(s):
    for _ in range(4):
        if "t.c" in front(s):
            return
        s.key(F6, delay=0.4)
    assert "t.c" in front(s), "\n".join(s.display())


def type_one_by_one(s, text):
    for ch in text:
        os.write(s.input_fd, ch.encode())
        s._read_for(0.12, 0.5)


@pytest.mark.parametrize("queued", [0, 1], ids=["alone", "queued"])
@pytest.mark.parametrize("kind", sorted(KINDS))
def test_what_he_types_in_his_file_through_the_end_of_a_run_is_in_his_file(tmp_path, kind, queued):
    reply, more = KINDS[kind]
    _git_repo(tmp_path)
    trace = str(tmp_path.parent / (tmp_path.name + ".trace"))
    env = dict(SLOW, XWPE_AI_MOCK_REPLY=reply, XWPE_AI_MOCK_DELAY_MS="14000", XWPE_UI_TRACE=trace,
               XWPE_AI_TRACE=trace + ".ai", **more)
    if kind == "slow-git-nothing":
        slow = tmp_path.parent / (tmp_path.name + "_bin")
        slow.mkdir()
        (slow / "git").write_text("#!/bin/sh\nsleep 0.6\nexec /usr/bin/git \"$@\"\n")
        (slow / "git").chmod(0o755)
        env["PATH"] = "%s:/usr/local/bin:/usr/bin:/bin" % slow

    def ai_trace():
        return open(trace + ".ai").read() if os.path.exists(trace + ".ai") else ""

    with WpeSession(str(tmp_path), SEED, env_extra=env, filename="t.c") as s:
        if kind == "messages-in-front":
            s.key("\033[20~", delay=1.0)                    # Run: Messages comes up
            assert wait_screen(s, "Messages", 30), "\n".join(s.display())
            s._read_for(2.0, 3.0)
            to_the_file(s)
        _start_agent(s, "TASKONE")
        assert wait_until(s, lambda: "stream start" in ai_trace(), 60, what="the run's stream")
        if queued:
            _start_agent(s, "TASKTWO")
        to_the_file(s)
        s._read_for(0.5, 1.0)
        type_one_by_one(s, "".join(l + "\r" for l in LINES))
        s._read_for(2.0, 3.0)
        to_the_file(s)
        s.key("\033OQ", delay=1.0)                          # F2: save
    text = (tmp_path / "t.c").read_text()
    sent = [l for l in ai_trace().splitlines() if l.startswith("mock question") and "call_" in l]
    assert not sent, "what he typed went to the model:\n" + "\n".join(sent)
    want = "".join(l + "\n" for l in LINES)
    assert want in text, "not every letter he typed is in his file:\n" + text
