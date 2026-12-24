"""Resizing with the AI pane open re-lays-out and never crashes (X11).

Backend parity: the AI pane is a docked FENSTER, and resize is the
exact class of bug a new backend brings (a docked window's relayout regressed
unnoticed because no suite resized with it open).  This opens the AI chat pane,
then sweeps the window through a deep shrink/grow -- including sizes where the
bottom bar no longer fits -- and asserts xwpe survives with the pane present.
"""
import time
import pytest
from build_config import requires_gui
from resize_owner import assert_grids_moved, make_the_window_sizeable, send_size

TRACE = "ui.trace"
SWEEP_GRIDS_MIN = 8       # the sweep goes through many sizes of the grid; far fewer means it was not taken

AI_ENV = {
    "XWPE_AI_ENABLE": "1",
    "XWPE_AI_BACKEND": "mock",
    "XWPE_AI_MOCK_REPLY": "a docked reply that keeps the pane on screen",
    "XWPE_UI_TRACE": TRACE,
}


@requires_gui("enable-ai")
@pytest.mark.parametrize("xwpe", [AI_ENV], indirect=True)
def test_ai_pane_survives_resize_x11(xwpe, tmp_path):
    make_the_window_sizeable(xwpe)    # a window the manager leaves to its size: the sizes are taken
    xwpe.key("alt+a")                 # open the AI chat pane
    xwpe.key("a", delay=0.6)
    xwpe.type("hello")
    xwpe.key("Return", delay=1.5)     # pane docked at the bottom with a reply
    assert xwpe.proc.poll() is None, "xwpe died opening the AI pane"
    for rep in range(2):
        for w in range(1000, 380, -24):        # shrink deep (bottom bar overflows)
            send_size(xwpe, w, int(w * 0.75))
            time.sleep(0.03)
        for w in range(380, 1000, 24):
            send_size(xwpe, w, int(w * 0.75))
            time.sleep(0.03)
        assert xwpe.proc.poll() is None, \
            "xwpe died resizing with the AI pane open (rep %d)" % rep
    send_size(xwpe, 1000, 750)
    time.sleep(0.4)
    assert xwpe.proc.poll() is None, "xwpe died after the AI-pane resize sweep"
    assert_grids_moved(str(tmp_path / TRACE), SWEEP_GRIDS_MIN)
