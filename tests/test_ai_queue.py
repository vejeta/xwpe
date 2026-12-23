"""A second AI request while one runs is QUEUED, not a cancel.

Alt-A no longer cancels a running task; it opens the menu, and starting another
action queues it (depth 1) to run when the current one finishes.  Esc is the
explicit cancel, and it also clears the queue.
"""
import os
import subprocess
import pytest
from build_config import requires
import gui_owner
from wpe_driver import WpeSession, ALT, WPE_BIN, expect_screen, wait_screen

# Seconds, on an idle machine, the queued request has to start after the
# first one ends, and the window a cleared queue is watched for a start.
# START_WAIT_S is the ceiling for the pane to say a task runs, queued or cancelled.
START_WAIT_S = 30
QUEUED_RUN_WAIT_S = 20
CLEARED_QUEUE_WATCH_S = 10

# The driver scales its key waits by XWPE_TEST_WAIT_SCALE (the sanitizer build
# runs at 2); the mock's reply delay must grow with them, or under the slower
# binary the reply lands before the Esc the test sends and the cancel is read
# as a cancel of nothing.
WAIT_SCALE = gui_owner.wait_scale()
SLOW_DELAY_MS = int(2500 * WAIT_SCALE)
LONG_DELAY_MS = int(12000 * WAIT_SCALE)
SLOW = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock",
        "XWPE_AI_MOCK_REPLY": "DONE finished",
        "XWPE_AI_MOCK_DELAY_MS": str(SLOW_DELAY_MS)}


pytestmark = requires("enable-ai")


def _start_agent(s, task):
    # space the menu -> agent -> prompt steps: while a task runs, the menu needs
    # a beat to render before the 'g' shortcut and the prompt before typing.
    s.key(ALT.AI); s._drain(0.5)
    s.key("g"); s._drain(0.6)
    s.key(task); s._drain(0.3)
    s.key("\r", delay=0.8); s._drain(0.5)


# @scenario SC-ai-runtime-15
def test_second_request_queues_and_runs(tmp_path):
    with WpeSession(str(tmp_path), "int main(void){return 0;}\n",
                    env_extra=dict(SLOW), filename="t.c") as s:
        _start_agent(s, "TASKONE")
        expect_screen(s, "working", START_WAIT_S)        # task one is running: the pane says so
        _start_agent(s, "TASKTWO")                       # while busy -> queue
        expect_screen(s, "queued", START_WAIT_S)         # the pane says it queued: what a cancel would not say
        assert not any("cancelled" in r for r in s.display()), \
            "the second request cancelled the first:\n" + "\n".join(s.display())
        ran = wait_screen(s, "task: TASKTWO", QUEUED_RUN_WAIT_S)
    assert ran, "the queued request never ran after the first finished"


def test_esc_cancels_running_task(tmp_path):
    with WpeSession(str(tmp_path), "int main(void){return 0;}\n",
                    env_extra=dict(SLOW), filename="t.c") as s:
        _start_agent(s, "TASKONE")
        s.key("\033", delay=0.6)                          # Esc -> cancel
        s._drain(0.5)
        disp = "\n".join(s.display())
    assert "cancelled" in disp, "Esc did not cancel the running task:\n" + disp


# @scenario SC-ai-runtime-15
def test_esc_clears_the_queue(tmp_path):
    # task one must still be running when Esc is pressed, so it runs long enough
    # that the enqueue + Esc happen well within its window.
    env = dict(SLOW); env["XWPE_AI_MOCK_DELAY_MS"] = str(LONG_DELAY_MS)
    with WpeSession(str(tmp_path), "int main(void){return 0;}\n",
                    env_extra=env, filename="t.c") as s:
        _start_agent(s, "TASKONE")
        expect_screen(s, "working", START_WAIT_S)        # task one is running: the pane says so
        _start_agent(s, "TASKTWO")                       # queued (task one still busy)
        expect_screen(s, "queued", START_WAIT_S)
        # cancel (Esc) tears down task one AND clears the queue; task two must
        # therefore never run.  The cancel is the event that comes first.
        s.key("\033")
        expect_screen(s, "cancelled", START_WAIT_S)
        ran = wait_screen(s, "task: TASKTWO", CLEARED_QUEUE_WATCH_S)
    assert not ran, "Esc did not clear the queued request (it still ran)"
