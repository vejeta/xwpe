"""XWPE_BACKEND=wayland is an order, not a hint.

A session or a test that names the Wayland backend must never end up with a
window on some X display just because no compositor answered: the user then
works in a window of another server than the one chosen, and a test that
believes it drives Wayland silently drives X11.  The rows here start the
graphical editor on an X server of the owner's, with a Wayland socket that
nothing serves, and look at what the editor does.

Forced "wayland": it says why on stderr and exits non-zero, and no window
appears on the X server.  Forced "x11" still opens its window there.
"""
import os

import pytest

import gui_owner as owner_api
from gui_owner import gui_owner, wait_for  # noqa: F401  (the fixture)

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
XWPE_BIN = os.environ.get("XWPE_BIN") or os.path.join(REPO, "xwpe")
EXIT_S = 20.0
WINDOW_S = 30.0
TOOL_S = 20.0
REFUSAL = ("xwpe: XWPE_BACKEND=wayland but no Wayland compositor is "
           "reachable; unset it or set XWPE_BACKEND=auto")
REFUSED_EXIT = 1
NO_SOCKET ="wl-xwpe-unserved"
MISSING = [tool for tool in ("Xvfb", "xdotool") if not any(
    os.access(os.path.join(d, tool), os.X_OK)
    for d in os.environ.get("PATH", "").split(os.pathsep))]

pytestmark = pytest.mark.skipif(
    bool(MISSING) or not os.path.exists(XWPE_BIN),
    reason="needs Xvfb, xdotool and the xwpe binary")


@pytest.fixture
def xdisplay(gui_owner, tmp_path, request):
    """An X display the owner started, ended when the row ends.  It stays up
    when the last client leaves: a look for the editor's window is a client
    too, and a server that starts itself again then refuses the editor."""
    return owner_api.start_x_server(gui_owner, request, str(tmp_path),
                                    owner_api.SCREEN, noreset=True)


@pytest.fixture
def unserved_socket(gui_owner, xdisplay):
    """A Wayland socket name in a runtime folder of the owner's that no
    compositor serves, with the owner's X display as the place a fallback
    would land.  The X server stands as its owner on the ledger only."""
    runtime = gui_owner.make_runtime_dir()
    return gui_owner.register_wayland(runtime, NO_SOCKET, xdisplay.server,
                                      xdisplay.name)


def _windows(xdisplay):
    """The ids of the editor's windows on the display."""
    out = owner_api.run_tool(["xdotool", "search", "--classname", "xwpe"],
                             TOOL_S, display=xdisplay)
    return out.stdout.decode("utf-8", "replace").split()


def _start(gui_owner, request, tmp_path, backend, display):
    """Start the graphical editor on a new file under the pinned backend."""
    return owner_api.Editor.start(
        gui_owner, XWPE_BIN, [str(tmp_path / "t.c")], backend, display,
        str(tmp_path), str(tmp_path), extra_env=None,
        label=request.node.nodeid, request=request)


# @scenario SC-display-04
def test_forced_wayland_without_a_compositor_says_why_and_exits(
        gui_owner, request, tmp_path, xdisplay, unserved_socket):
    """XWPE_BACKEND=wayland, no compositor, an X display at hand: the editor
    exits with an error that names the variable and opens no window."""
    editor = _start(gui_owner, request, tmp_path, "wayland", unserved_socket)
    # The owner judges the exit when the row ends: exactly this failure code.
    editor.expect_exit(REFUSED_EXIT)
    wait_for(lambda: not editor.running(),
             "the editor to refuse the unserved Wayland socket", EXIT_S,
             state_fn=lambda: "windows %s" % _windows(xdisplay))
    assert REFUSAL in editor.log_text()
    assert _windows(xdisplay) == [], "no window may appear on the X server"


# @scenario SC-display-04
def test_forced_x11_opens_an_x11_window(gui_owner, request, tmp_path,
                                        xdisplay):
    """XWPE_BACKEND=x11 opens its window on the X display."""
    _start(gui_owner, request, tmp_path, "x11", xdisplay)
    wait_for(lambda: _windows(xdisplay), "an editor window on the X display",
             WINDOW_S)
