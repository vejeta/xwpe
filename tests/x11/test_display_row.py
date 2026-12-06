"""The X11 suite's own use of the display cycle (tests/display_state.py).

tests/test_display_state.py proves the owner with a DisplayState of its own.
These rows prove the suite's conftest hands every row what the owner
guarantees, between separate tests: a server and a window manager that the
session holds (so a row's end never ends them), the pointer at the home place
and nothing held down, and a server or window manager that died is replaced
once, without the rows after it erroring.

Each group depends on the order of its rows inside this file (the second row
asserts against what the first left), and skips when it runs alone.  Two
rows go through the fixtures every real row uses (xwpe and xserver, never
display_row itself), so taking the cycle off the editor rows turns them red,
whichever rows ran before.  The others start no editor: what is asserted is
the display."""
import signal

import pytest

import gui_owner as owner_api
from conftest import _ROW_DOORS, _check_window_named, _wm_is_ready
from display_state import HOME, OuterX
from test_display_state import _key_down_around_the_door

_STATE = {}
_SERVER = {}
_MANAGER = {}
AWAY = (300, 200)
DEATH_S = 10.0


def _held_by_the_server(row):
    """What the row's X server holds now."""
    return OuterX.read(row.x_display.name)


def _manages_the_display(display):
    """True when the window the root names as the window manager's check
    window exists and names itself."""
    named = _check_window_named(display, "-root")
    return named is not None and _check_window_named(
        display, "-id", named) == named


def test_an_editor_row_has_the_door_of_the_cycle(xwpe, x_session):
    """The fixture every editor row uses hands it the door of the cycle that
    served its display, and the row leaves the display away from home with a
    key down, for the row after it (which asks for another fixture)."""
    assert xwpe.door is _ROW_DOORS[x_session.x_display]
    xwpe.door.pointer(*AWAY)
    _key_down_around_the_door(x_session.x_display)


def test_a_row_that_asks_only_for_the_server_starts_idle_at_home(
        xserver, x_session):
    """A row that asks for the server alone gets a display the cycle proved:
    nothing held down and the pointer at the home place, whatever the rows
    before it did."""
    held = OuterX.read(x_session.x_display.name)
    assert held.idle(), held.describe()
    assert held.pointer == HOME, held.pointer
    assert _ROW_DOORS[x_session.x_display] is not None


def test_a_row_leaves_the_pointer_away_and_a_key_down(x_session, display_row):
    """The first row of the pair: it leaves the display the way a chord whose
    window went away does, and records the services the session holds."""
    display_row.door.pointer(*AWAY)
    _key_down_around_the_door(display_row.x_display)
    assert _held_by_the_server(display_row).keys
    _STATE["server"] = x_session.x_display.server
    _STATE["wm"] = x_session.wm


def test_the_next_row_starts_idle_at_home_on_the_same_services(
        x_session, display_row):
    """Nothing the first row left (the place of the pointer, the key down)
    reaches this row, and the server and window manager are the session's:
    the first row's end did not end them."""
    if "wm" not in _STATE:
        pytest.skip("runs after the row that leaves the display away")
    held = _held_by_the_server(display_row)
    assert held.idle(), held.describe()
    assert held.pointer == HOME, held.pointer
    assert x_session.x_display.server is _STATE["server"]
    assert x_session.wm is _STATE["wm"]
    assert x_session.wm.running()


def test_a_row_that_ends_the_session_server_is_the_only_one_that_notices(
        x_session, display_row):
    """The first row of the server group: it ends the session's X server on
    purpose and says so.  The cycle starts a new one, and a window manager on
    it, for the rows after."""
    server = x_session.x_display.server
    _SERVER["dead"] = server
    _SERVER["dead_wm"] = x_session.wm
    x_session.expect_server_loss()
    server.watch.signal(signal.SIGKILL)
    owner_api.wait_for(lambda: not server.running(),
                       "the session's X server to end", DEATH_S)


def test_the_row_after_it_runs_on_a_new_server_and_window_manager(
        x_session, display_row):
    """It finds a new server and a new window manager, both alive, the
    pointer at home and nothing held, and is not blamed for the loss."""
    if "dead" not in _SERVER:
        pytest.skip("runs after the row that ends the session server")
    server = x_session.x_display.server
    assert server is not _SERVER["dead"]
    assert server.running()
    assert x_session.wm is not _SERVER["dead_wm"]
    assert x_session.wm.running()
    held = _held_by_the_server(display_row)
    assert held.idle() and held.pointer == HOME, held.describe()
    _SERVER["second"] = server
    _SERVER["second_wm"] = x_session.wm


def test_and_the_one_after_that_finds_the_same_services_alive(
        x_session, display_row):
    """The server and window manager the row before found are the session's,
    not that row's: ending that row's processes must not end them."""
    if "second" not in _SERVER:
        pytest.skip("runs after the row that finds the new server")
    assert x_session.x_display.server is _SERVER["second"]
    assert x_session.x_display.server.running()
    assert x_session.wm is _SERVER["second_wm"]
    assert x_session.wm.running()
    assert _held_by_the_server(display_row).pointer == HOME


def test_a_restarted_window_manager_is_waited_for_until_it_manages_the_display(
        x_session, display_row, gui_owner, request, tmp_path):
    """After a window manager is killed, the root window still names its old
    check window.  The wait for the next one must not be answered by that
    stale name: when it returns, the check window is on the server and names
    itself.  The session's own window manager is ended on purpose and
    replaced by the next row's cycle."""
    wm = x_session.wm
    x_session.expect_server_loss()
    wm.watch.signal(signal.SIGKILL)
    owner_api.wait_for(lambda: not wm.running(),
                       "the session's window manager to end", DEATH_S)
    assert _check_window_named(x_session.x_display, "-root") is not None, \
        "the root window no longer names the killed manager's check window"
    assert not _wm_is_ready(x_session.x_display), \
        "a stale name on the root window was taken for a manager"
    x_session.start_wm(gui_owner, request, x_session.x_display, str(tmp_path))
    assert _manages_the_display(x_session.x_display)


def test_a_row_that_ends_the_window_manager_is_the_only_one_that_notices(
        x_session, display_row):
    """The first row of the window manager group: it ends the session's window
    manager on purpose and says so.  The cycle starts a new one, on the same
    X server, for the rows after."""
    wm = x_session.wm
    _MANAGER["dead"] = wm
    _MANAGER["server"] = x_session.x_display.server
    x_session.expect_server_loss()
    wm.watch.signal(signal.SIGKILL)
    owner_api.wait_for(lambda: not wm.running(),
                       "the session's window manager to end", DEATH_S)


def test_the_row_after_it_runs_on_a_new_window_manager(x_session, display_row):
    """It finds a new window manager alive on the same X server, and is not
    blamed for the loss."""
    if "dead" not in _MANAGER:
        pytest.skip("runs after the row that ends the window manager")
    assert x_session.wm is not _MANAGER["dead"]
    assert x_session.wm.running()
    assert _manages_the_display(x_session.x_display)
    assert x_session.x_display.server is _MANAGER["server"]
    _MANAGER["second"] = x_session.wm


def test_and_the_window_manager_after_that_is_still_alive(
        x_session, display_row):
    """The window manager the row before found is the session's, not that
    row's: ending that row's processes must not end it."""
    if "second" not in _MANAGER:
        pytest.skip("runs after the row that finds the new window manager")
    assert x_session.wm is _MANAGER["second"]
    assert x_session.wm.running()
    assert _held_by_the_server(display_row).idle()
