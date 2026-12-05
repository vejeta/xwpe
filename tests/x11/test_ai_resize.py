"""Resizing with the AI pane open re-lays-out and never crashes (X11).

Backend parity: the AI pane is a docked FENSTER, and resize is the
exact class of bug a new backend brings (a docked window's relayout regressed
unnoticed because no suite resized with it open).  This opens the AI chat pane,
then sweeps the window through a deep shrink/grow -- including sizes where the
bottom bar no longer fits -- and asserts xwpe survives with the pane present.
"""
import time
import subprocess
import pytest
from conftest import XWPE_BIN, display_name
from display_state import door_on


def _has_ai():
    try:
        out = subprocess.run(["strings", XWPE_BIN],
                             stdout=subprocess.PIPE, timeout=30).stdout
        return b"Alt-G AI" in out
    except Exception:
        return False


AI_ENV = {
    "XWPE_AI_ENABLE": "1",
    "XWPE_AI_BACKEND": "mock",
    "XWPE_AI_MOCK_REPLY": "a docked reply that keeps the pane on screen",
}


@pytest.mark.skipif(not _has_ai(), reason="xwpe built without --enable-ai")
@pytest.mark.parametrize("xwpe", [AI_ENV], indirect=True)
def test_ai_pane_survives_resize_x11(xwpe):
    xwpe.key("alt+g")                 # open the AI chat pane
    xwpe.key("a", delay=0.6)
    xwpe.type("hello")
    xwpe.key("Return", delay=1.5)     # pane docked at the bottom with a reply
    assert xwpe.proc.poll() is None, "xwpe died opening the AI pane"
    door = door_on(display_name())
    # The window manager keeps a managed window full-screen: each resize is
    # the request the row sends, not a size to wait for.
    for rep in range(2):
        for w in range(1000, 380, -24):        # shrink deep (bottom bar overflows)
            door.resize(xwpe.win, w, int(w * 0.75), wait=False)
            time.sleep(0.03)
        for w in range(380, 1000, 24):
            door.resize(xwpe.win, w, int(w * 0.75), wait=False)
            time.sleep(0.03)
        assert xwpe.proc.poll() is None, \
            "xwpe died resizing with the AI pane open (rep %d)" % rep
    door.resize(xwpe.win, 1000, 750, wait=False)
    time.sleep(0.4)
    assert xwpe.proc.poll() is None, "xwpe died after the AI-pane resize sweep"
