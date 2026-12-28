"""The owner of the display state a row starts from (tests/display_state.py).

Every row here runs the display cycle (DisplayState.row) one or two times
inside one test, on a private Xvfb (and weston, for the Wayland rows) that
the row's own DisplayState starts, so a row does not depend on which row ran
before it or on which worker it runs on.  What the cycle guarantees is shown
by what a second cycle, or the end of the first, finds.

Rows that press a button or a key around the door do it on purpose, with
_around_the_door: the cycle must find and name what a row bypassed.
"""
import os
import re
import signal
import subprocess
import sys

import pytest

import display_state
import gui_owner as owner_api
from gui_owner import gui_owner, wait_for  # noqa: F401  (the fixture)
from display_state import (HOME, DisplayState, Door, OuterX, LeftInputHeld,
                           DisplayCycleFailed, PointerUnproven,
                           WL_WIDTH, WL_HEIGHT)
from host_tools import needs, require

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
XWPE_BIN = os.environ.get("XWPE_BIN") or os.path.join(REPO, "xwpe")
TOOL_S = 30.0
EDITOR_S = 30.0
SHIFTED_X = 800
RESIZED = (800, 560)
THUMB = (1019, 70)
MOTION = re.compile(r"wl_pointer#\d+\.motion\(\d+, (-?\d+\.\d+), (-?\d+\.\d+)\)")
WM_START_S = 20.0
CONNECTED_LINE = "connected"
HOLD_CONNECTION = (
    "import ctypes, os, signal\n"
    "lib = ctypes.CDLL('libxcb.so.1')\n"
    "lib.xcb_connect.restype = ctypes.c_void_p\n"
    "lib.xcb_connect.argtypes = [ctypes.c_char_p, ctypes.c_void_p]\n"
    "lib.xcb_connect(os.environ['DISPLAY'].encode(), None)\n"
    "print('" + CONNECTED_LINE + "', flush=True)\n"
    "signal.pause()\n")
WAIT_FOR_A_SIGNAL = "import signal\nsignal.pause()\n"
HELD_BUTTON = 1
HELD_KEY = "a"

pytestmark = needs("Xvfb", "xdotool")


# ---------------------------------------------------------------------------
# Helpers


def _around_the_door(display, *args):
    """Send one input the way a row that bypasses the door would."""
    return owner_api.run_tool(["xdotool"] + list(args), TOOL_S, display=display)


def _press_around_the_door(display):
    """Press the pointer button without the door, so nothing releases it."""
    _around_the_door(display, "mousedown", str(HELD_BUTTON))


def _release_around_the_door(display):
    """Release the pointer button a row pressed without the door."""
    _around_the_door(display, "mouseup", str(HELD_BUTTON))


def _key_down_around_the_door(display):
    """Press a key without the door, as a chord whose window went away
    leaves it."""
    _around_the_door(display, "keydown", HELD_KEY)


def _start_connected_client(owner, request, x_display, log_dir):
    """The stand-in window manager of the X11 rows: a client that connects to
    the session's display and stays, as a window manager does.  It is a
    process of kind wm on the owner's ledger, ready when it says so."""
    wm = owner.start_service(
        [sys.executable, "-E", "-s", "-c", HOLD_CONNECTION],
        "stand-in window manager of the display-state rows", log_dir,
        log_dir, kind="wm", extra_env={"DISPLAY": x_display.name},
        request=request)
    wait_for(lambda: CONNECTED_LINE in wm.log_text(),
             "the stand-in window manager to connect", WM_START_S,
             state_fn=wm.log_text)
    return wm


@pytest.fixture
def x11_state(gui_owner, request, tmp_path):
    """A session of the X11 kind: an X server and a window manager."""
    return DisplayState(gui_owner, request, str(tmp_path), "x11",
                        start_wm=_start_connected_client, window_class="xwpe")


@pytest.fixture
def bare_state(gui_owner, request, tmp_path):
    """A session of the X11 kind with no window manager: nothing is
    connected to the server between two cycles."""
    return DisplayState(gui_owner, request, str(tmp_path), "x11")


@pytest.fixture
def wl_state(gui_owner, request, tmp_path):
    """A session of the Wayland kind: an X server, and a compositor born
    with each cycle."""
    require("weston")
    return DisplayState(gui_owner, request, str(tmp_path), "wayland")


def _kinds(error):
    """The class names of the errors a cycle raised, in order."""
    errors = error.errors if isinstance(error, DisplayCycleFailed) else [error]
    return [type(e).__name__ for e in errors]


def _read(state):
    return OuterX.read(state.x_display.name)


# ---------------------------------------------------------------------------
# What the X server holds, read through libxcb


def test_a_read_sees_the_pointer_a_button_and_a_key(bare_state, request):
    """The read gives the pointer place, the buttons and the keys down; a
    held button is the door's and its release leaves the server idle."""
    with bare_state.row(request) as row:
        row.door.pointer(300, 200)
        assert _read(bare_state).pointer == (300, 200)
        with row.door.held_button(HELD_BUTTON):
            assert _read(bare_state).buttons == (HELD_BUTTON,)
        with row.door.held_key(HELD_KEY):
            assert len(_read(bare_state).keys) == 1
        assert _read(bare_state).idle()


def test_a_read_on_a_server_that_has_ended_returns_an_error_and_pytest_lives(
        gui_owner, request, tmp_path):
    """The read uses libxcb, not Xlib: Xlib ends the calling process when
    its server goes away, and the caller is pytest."""
    display = owner_api.start_x_server(gui_owner, request, str(tmp_path),
                                       noreset=True)
    # The owner loaded the typed layout there and says so.
    assert display.typed_layout is True
    assert OuterX.read(display.name).error is None
    display.server.end()
    assert not display.server.running()
    state = OuterX.read(display.name)
    # Another run's server may have taken the freed display number, and the
    # read then answers; what is asserted is that the ended server is the
    # one judged by identity, and that the read returned instead of ending
    # the process.
    assert state.error is not None or not display.server.running()


# ---------------------------------------------------------------------------
# The door releases what it pressed


def test_a_body_that_raises_inside_held_button_leaves_no_button_down(
        bare_state, request):
    """The release is in a `finally`: a row that fails while holding a
    button cannot leave it down for the rows after it."""
    with bare_state.row(request) as row:
        with pytest.raises(ZeroDivisionError):
            with row.door.held_button(HELD_BUTTON):
                assert _read(bare_state).buttons == (HELD_BUTTON,)
                1 / 0
        assert _read(bare_state).idle()


def test_a_button_pressed_around_the_door_is_released_and_named(
        bare_state, request):
    """A row that presses without the door is the row named: the cycle's
    end releases the button and errors with LeftInputHeld."""
    with pytest.raises(LeftInputHeld) as caught:
        with bare_state.row(request) as row:
            _press_around_the_door(row.x_display)
    assert str(HELD_BUTTON) in str(caught.value)
    assert _read(bare_state).idle()


def test_a_key_left_down_is_released_and_is_not_an_error(bare_state, request):
    """A chord whose window went away with the editor leaves a key down by
    itself: the cycle releases it and writes it to the row's notes."""
    with bare_state.row(request) as row:
        _key_down_around_the_door(row.x_display)
    assert _read(bare_state).idle()
    assert any("were down at the end" in note for note in row.notes)


def test_input_held_between_two_rows_is_released_at_the_next_start(
        bare_state, request):
    """What no end named (the row before never reached its end) is released
    before the row starts, written to the notes naming the row before, and
    is no error."""
    with bare_state.row(request, "the row before") as row:
        pass
    _press_around_the_door(bare_state.x_display)
    with bare_state.row(request, "this row") as row:
        assert _read(bare_state).idle()
    assert any("left by the row before" in note for note in row.notes)


def test_the_pointer_starts_every_row_at_the_home_place(bare_state, request):
    """The pointer rests on the last pixel of the screen, wherever the row
    before left it."""
    with bare_state.row(request) as row:
        row.door.pointer(10, 10)
    with bare_state.row(request) as row:
        assert _read(bare_state).pointer == HOME


def test_the_session_server_keeps_the_pointer_when_its_last_client_leaves(
        bare_state, request):
    """The server runs with -noreset.  Without it the server regenerates
    whenever the last client leaves and the home place is undone."""
    with bare_state.row(request):
        pass
    assert _read(bare_state).pointer == HOME
    assert _read(bare_state).pointer == HOME


# ---------------------------------------------------------------------------
# The door's rules


def test_a_key_sent_while_a_button_is_held_carries_no_modifier_reset(
        bare_state, request, monkeypatch):
    """A modifier reset while a button is down makes the sender let the
    button go and press it again as an event sent to the window: that
    aborts weston and ends an X11 client's drag.  The door adds the option
    only while nothing is down, and asks the server, so a button pressed
    around the door counts too."""
    sent = []
    with bare_state.row(request) as row:
        real = row.door._run

        def spy(*args):
            sent.append(list(args))
            return real(*args)

        monkeypatch.setattr(row.door, "_run", spy)
        row.door.key("a")
        with row.door.held_button(HELD_BUTTON):
            row.door.key("b")
            row.door.type("c")
        _press_around_the_door(row.x_display)
        row.door.key("d")
        _release_around_the_door(row.x_display)
    sends = [args for args in sent if args[0] in ("key", "type")]
    assert [display_state.RESET_MODIFIERS in args for args in sends] == [
        True, False, False, False]


@pytest.mark.parametrize("verb", display_state.OWNED_VERBS)
def test_the_door_refuses_the_verbs_only_its_methods_send(
        bare_state, request, verb):
    """A press, a release, a key held and a resize exist only as methods of
    the door, which keep their guarantees."""
    with bare_state.row(request) as row:
        with pytest.raises(owner_api.OwnerRefused):
            row.door.tool(verb, "1")


def test_the_door_refuses_a_click_sent_to_a_window_and_the_modifier_reset(
        bare_state, request):
    """A button event sent to a compositor's window aborts it; the modifier
    reset is the door's to add."""
    with bare_state.row(request) as row:
        with pytest.raises(owner_api.OwnerRefused):
            row.door.tool("click", "--window", "1", "1")
        with pytest.raises(owner_api.OwnerRefused):
            row.door.tool("key", display_state.RESET_MODIFIERS, "a")
        assert row.door.tool("getdisplaygeometry").stdout.split() == [
            b"1024", b"768"]


@needs("weston")
def test_after_a_resize_with_the_button_held_moves_work_until_the_release(
        wl_state, request):
    """The box-layout loops row shrinks the output with the button held and
    moves on until it lets go: that stays allowed.  After the release the
    pointer of that compositor is shifted, so any use of it in the same row
    is refused with the reason."""
    with wl_state.row(request) as row:
        door = row.door
        door.pointer(*THUMB)
        with door.held_button(HELD_BUTTON):
            door.resize(row.window, *RESIZED)
            door.pointer(RESIZED[0] - 5, RESIZED[1] - 15)
            door.pointer(RESIZED[0] - 5, RESIZED[1] - 5)
        door.resize(row.window, WL_WIDTH, WL_HEIGHT)
        door.key("a")
        for use in (lambda: door.pointer(*THUMB), lambda: door.click(),
                    lambda: door.wheel("up"),
                    lambda: door.held_button(HELD_BUTTON).__enter__()):
            with pytest.raises(PointerUnproven):
                use()


# ---------------------------------------------------------------------------
# What a row finds is judged


def test_a_dead_window_manager_is_one_error_and_the_next_cycle_has_a_new_one(
        x11_state, request):
    """The row in which the window manager died is named, once, and the rows
    after it run on a new one."""
    first = x11_state.wm
    with pytest.raises(owner_api.DisplayDied) as caught:
        with x11_state.row(request, "the guilty row"):
            first.watch.signal(signal.SIGKILL)
            wait_for(lambda: not first.running(), "the manager to die", 10.0)
    assert "window manager" in str(caught.value)
    assert "the guilty row" in str(caught.value)
    assert "SIGKILL" in str(caught.value)
    with x11_state.row(request, "the next row"):
        assert x11_state.wm is not first and x11_state.wm.running()


def test_a_dead_x_server_is_one_error_and_the_next_cycle_has_a_new_one(
        x11_state, request):
    """The same for the session's X server: the cycle after the guilty row
    starts a new server and a new window manager and runs."""
    first = x11_state.x_display.server
    with pytest.raises(owner_api.DisplayDied) as caught:
        with x11_state.row(request, "the guilty row"):
            first.watch.signal(signal.SIGKILL)
            wait_for(lambda: not first.running(), "the server to die", 10.0)
    assert "X server" in str(caught.value)
    with x11_state.row(request, "the next row") as row:
        assert x11_state.x_display.server is not first
        assert _read(x11_state).idle()
        assert row.door.tool("getdisplaygeometry").stdout.split()


def test_a_service_that_died_between_two_rows_is_named_at_the_end_of_the_next(
        x11_state, request):
    """It died while no row ran.  The next row runs on a new one and errors
    at its end, saying the death was not its own."""
    first = x11_state.wm
    first.watch.signal(signal.SIGKILL)
    wait_for(lambda: not first.running(), "the manager to die", 10.0)
    ran = []
    with pytest.raises(owner_api.DisplayDied) as caught:
        with x11_state.row(request, "the innocent row"):
            ran.append(x11_state.wm.running())
    assert ran == [True]
    assert "between" in str(caught.value)
    assert "not the innocent row's failure" in str(caught.value)


def test_an_editor_of_an_earlier_row_that_is_still_running_is_named(
        bare_state, gui_owner, request, tmp_path):
    """The compositor and the display hold no editor of the row before."""
    with bare_state.row(request, "the first row"):
        pass
    stand_in = gui_owner.launch(
        [sys.executable, "-E", "-s", "-c", WAIT_FOR_A_SIGNAL],
        owner_api._base_env(str(tmp_path), None), str(tmp_path),
        str(tmp_path), "xwpe", "an editor left by the first row")
    try:
        with pytest.raises(owner_api.PreviousRowLeft) as caught:
            with bare_state.row(request, "the second row"):
                pass
        assert "the first row" in str(caught.value)
    finally:
        stand_in.end_collect()


@needs("xlogo")
def test_an_editor_window_of_an_earlier_row_is_named(
        x11_state, gui_owner, request, tmp_path, monkeypatch):
    """A window of the editor's class that an earlier row left on the
    display is named, instead of being found by the next row by accident."""
    monkeypatch.setattr(display_state, "WINDOW_S", 1.0)
    with x11_state.row(request, "the first row"):
        pass
    owner_api.Client.start(gui_owner, ["xlogo", "-name", "xwpe"],
                           x11_state.x_display, str(tmp_path), str(tmp_path),
                           label="a window of the first row", request=request)
    door = Door(gui_owner, x11_state.x_display)
    wait_for(lambda: door.window_ids("--classname", "xwpe"),
             "the window to appear", WM_START_S)
    with pytest.raises(owner_api.PreviousRowLeft) as caught:
        with x11_state.row(request, "the second row"):
            pass
    assert "the first row" in str(caught.value)


# ---------------------------------------------------------------------------
# The compositor is born with the row


@needs("weston")
def test_the_compositor_is_new_with_every_row_and_its_window_has_the_focus(
        wl_state, gui_owner, request):
    """A compositor keeps state that cannot be read from outside (its
    pointer mapping, its keyboard); it is born with the row and ended with
    it, at the editors' output size and with the keyboard focus on its
    window (a key sent to a window without the focus goes as a sent event)."""
    with wl_state.row(request) as row:
        first = row.wayland
        assert row.door.geometry(row.window) == (WL_WIDTH, WL_HEIGHT)
        focus = row.door.tool("getwindowfocus").stdout.decode().strip()
        assert focus == str(row.window)
    assert first.compositor.ended
    with wl_state.row(request) as row:
        assert row.wayland is not first
        assert row.wayland.compositor.pid != first.compositor.pid
        assert len(gui_owner.running("compositor")) == 1
        assert len(row.door.window_ids("--class", "weston")) == 1


@needs("weston")
def test_the_compositor_of_a_row_draws_in_software_from_the_clients_buffer(
        wl_state, request):
    """weston's GL renderer read past a client's buffer when the window
    shrank, and ended the compositor under the row (signal 11); its pixman
    renderer stays inside the buffer."""
    with wl_state.row(request) as row:
        assert "Using Pixman renderer" in row.wayland.compositor.log_text()


@needs("weston")
def test_an_ended_compositor_is_forgotten_and_its_folder_is_gone(
        wl_state, gui_owner, request):
    """One registration and one runtime folder per row would pile up over a
    session; both go when the row's compositor ends."""
    with wl_state.row(request) as row:
        folder = row.wayland.runtime_dir
        assert folder in gui_owner.runtime_dirs()
    assert folder not in gui_owner.runtime_dirs()
    assert not os.path.exists(folder)
    with pytest.raises(owner_api.OwnerRefused):
        gui_owner.wayland_display(row.wayland)


@needs("weston")
def test_a_compositor_that_dies_in_a_row_is_one_error_and_the_next_runs(
        wl_state, request):
    """The signal and the end of weston's log name the row that lost it;
    the next cycle gets a compositor and a window."""
    with pytest.raises(owner_api.DisplayDied) as caught:
        with wl_state.row(request, "the guilty row") as row:
            row.wayland.compositor.watch.signal(signal.SIGABRT)
            wait_for(lambda: not row.wayland.compositor.running(),
                     "the compositor to die", 10.0)
    assert "SIGABRT" in str(caught.value)
    assert "the guilty row" in str(caught.value)
    with wl_state.row(request, "the next row") as row:
        assert row.window is not None and row.wayland.compositor.running()


@needs("weston")
def test_every_step_of_the_end_runs_and_the_errors_are_collected(
        wl_state, request):
    """A compositor that died must not hide a button the row left down:
    both are reported, in one error."""
    with pytest.raises(DisplayCycleFailed) as caught:
        with wl_state.row(request, "the guilty row") as row:
            _press_around_the_door(row.x_display)
            row.wayland.compositor.watch.signal(signal.SIGABRT)
            wait_for(lambda: not row.wayland.compositor.running(),
                     "the compositor to die", 10.0)
    assert sorted(_kinds(caught.value)) == ["DisplayDied", "LeftInputHeld"]
    assert _read(wl_state).idle()


# ---------------------------------------------------------------------------
# The pointer of an editor on the compositor of a row (Wayland)


def _editor_on(row, request, tmp_path, state):
    """Start the Wayland editor on the row's compositor with its Wayland
    protocol trace in its log, and wait for its first frame."""
    work = tmp_path / ("work-%d" % len(os.listdir(str(tmp_path))))
    work.mkdir()
    (work / "t.c").write_text("int main(void) { return 0; }\n")
    editor = owner_api.Editor.start(
        state.owner, XWPE_BIN, [str(work / "t.c")], "wayland", row.wayland,
        str(work), str(work), extra_env={"WAYLAND_DEBUG": "client"},
        label=request.node.nodeid, request=request,
        dump=os.path.join(str(work), "frame.ppm"))
    wait_for(lambda: os.path.exists(os.path.join(str(work), "frame.ppm")),
             "the editor's first frame", EDITOR_S, state_fn=editor.log_text)
    return editor


def _last_motion(editor):
    """(x, y) of the last wl_pointer motion in the editor's trace, or None."""
    found = MOTION.findall(editor.log_text())
    return (float(found[-1][0]), float(found[-1][1])) if found else None


def _pointer_reaches(editor, wanted):
    """An event function: true once the editor's last motion is @wanted."""
    def reached():
        seen = _last_motion(editor)
        return seen is not None and abs(seen[0] - wanted[0]) < 1 \
            and abs(seen[1] - wanted[1]) < 1
    return reached


def _pointer_arrives_where_sent(row, request, tmp_path, state):
    """Start the editor on the row's compositor, send the pointer to the
    scrollbar thumb's place and wait until the editor is told that very
    place; the editor is ended before the row's cycle ends its compositor."""
    editor = _editor_on(row, request, tmp_path, state)
    row.door.pointer(*THUMB)
    wait_for(_pointer_reaches(editor, THUMB),
             "the editor to be sent the pointer at %s" % (THUMB,), EDITOR_S,
             state_fn=lambda: _last_motion(editor))
    editor.end()


@needs("weston")
@pytest.mark.skipif(not os.path.exists(XWPE_BIN), reason="needs the xwpe binary")
def test_a_resize_with_the_button_held_does_not_shift_the_pointer_of_the_next_row(
        wl_state, request, tmp_path):
    """A compositor's pointer parts from the X server's when its output is
    shrunk with a button held: the editor then gets the thumb place shifted
    by 219 pixels, for as long as that compositor lives.  The next row's
    compositor is new, so it gets the place it was sent to."""
    with wl_state.row(request, "the shrinking row") as row:
        row.door.pointer(*THUMB)
        with row.door.held_button(HELD_BUTTON):
            row.door.resize(row.window, *RESIZED)
            row.door.pointer(RESIZED[0] - 5, RESIZED[1] - 5)
        row.door.resize(row.window, WL_WIDTH, WL_HEIGHT)
    with wl_state.row(request, "the next row") as row:
        _pointer_arrives_where_sent(row, request, tmp_path, wl_state)


@needs("weston")
@pytest.mark.skipif(not os.path.exists(XWPE_BIN), reason="needs the xwpe binary")
def test_a_compositor_is_never_started_with_a_button_down(
        wl_state, request, tmp_path):
    """A compositor started while a button is down on the X server keeps a
    shifted pointer for its whole life.  A button pressed around the door
    between two rows is released before the next compositor starts."""
    with wl_state.row(request, "the first row"):
        pass
    _press_around_the_door(wl_state.x_display)
    with wl_state.row(request, "the next row") as row:
        _pointer_arrives_where_sent(row, request, tmp_path, wl_state)


@needs("weston")
@pytest.mark.skipif(not os.path.exists(XWPE_BIN), reason="needs the xwpe binary")
def test_a_key_sent_to_the_compositor_while_a_button_is_held_leaves_it_alive(
        wl_state, request, tmp_path):
    """The modifier reset would make the sender release and press the held
    button again as events sent to weston's window, which aborts it when a
    client holds the pointer.  The door asks the server, so even a button
    pressed around it counts."""
    with wl_state.row(request) as row:
        editor = _editor_on(row, request, tmp_path, wl_state)
        row.door.pointer(*THUMB)
        wait_for(_pointer_reaches(editor, THUMB), "the pointer to reach the "
                 "editor", EDITOR_S, state_fn=lambda: _last_motion(editor))
        with row.door.held_button(HELD_BUTTON):
            row.door.key("a", window=row.window)
        _press_around_the_door(row.x_display)
        row.door.key("a", window=row.window)
        _release_around_the_door(row.x_display)
        assert row.wayland.compositor.running()
        editor.end()


# ---------------------------------------------------------------------------
# A judged service is only the one the cycle started


def _stand_in(owner, tmp_path, kind):
    """A process of @kind that sleeps until it is ended."""
    return owner.launch([sys.executable, "-E", "-s", "-c", WAIT_FOR_A_SIGNAL],
                        owner_api._base_env(str(tmp_path), None),
                        str(tmp_path), str(tmp_path), kind, "stand-in")


def _killed_then_ended(owned):
    """SIGKILL the stand-in, wait for its death, and end it as a row's end
    would; returns what the end judged."""
    owned.watch.signal(signal.SIGKILL)
    wait_for(lambda: not owned.running(), "the stand-in to die", 10.0)
    return owned.end_and_judge()[1]


@pytest.mark.parametrize("kind", ["server", "compositor", "wm"])
def test_a_service_nobody_asked_to_judge_is_not_judged(gui_owner, tmp_path,
                                                       kind):
    """A row that starts and ends its own server, compositor or window
    manager, or lets one die on purpose, is not the cycle's business."""
    assert _killed_then_ended(_stand_in(gui_owner, tmp_path, kind)) is None


def test_a_judged_service_found_dead_is_a_display_died_naming_the_signal(
        gui_owner, tmp_path):
    """The message names how it died and the end of its log."""
    owned = _stand_in(gui_owner, tmp_path, "compositor")
    owned.judge_service_exit()
    error = _killed_then_ended(owned)
    assert isinstance(error, owner_api.DisplayDied)
    assert "SIGKILL" in str(error)


def test_a_judged_service_the_row_declared_is_not_judged(gui_owner, tmp_path):
    """expect_exit is how a row says it ends the service itself."""
    owned = _stand_in(gui_owner, tmp_path, "compositor")
    owned.judge_service_exit()
    owned.expect_exit()
    assert _killed_then_ended(owned) is None


def test_a_judged_service_whose_server_was_ended_first_is_not_judged(
        gui_owner, tmp_path):
    """A compositor dies with its X server by design."""
    server = _stand_in(gui_owner, tmp_path, "server")
    owned = _stand_in(gui_owner, tmp_path, "compositor")
    owned.judge_service_exit(server=server)
    server.end_collect()
    assert _killed_then_ended(owned) is None
