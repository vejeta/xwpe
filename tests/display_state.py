"""display_state.py -- the owner of the display state a row starts from.

A graphical row used to inherit what the row before it left on the display:
a pointer button still down, a key still down, a compositor whose pointer
mapping had been shifted by a resize, a server that had died.  Nobody owned
that state, so a failure in one row showed up as a cascade in the rows after
it.  This module owns it, with one rule: a row never inherits state that
cannot be proven.

  * State inside the compositor cannot be read from outside, so the
    compositor is born with the row and ends with it (DisplayState.row).
  * State on the X server (pointer, buttons, keys) can be read in one round
    trip, so the server stays for the session (started with -noreset, or it
    regenerates whenever its last client leaves) and the cycle proves it idle
    before the row and restores and judges it after (OuterX).
  * Every synthetic input goes through one door (Door), which releases what
    it pressed in a `finally`, so a row cannot leave a button down by
    failing.

At the start of a row, proven and not assumed: the session's servers live,
nothing is held down, the pointer is at the home place (the last pixel of the
screen, not 0,0 which is the menu bar's first cell), no editor or editor
window of an earlier row is there, and on Wayland a compositor was started for
this row with its output at the size every editor is started for and its
window holding the keyboard focus.  At the end, in this order and all of them
run with their errors collected: the compositor is ended and judged, its
window leaves, the servers are still alive, and nothing is held down.  A
button found down is an error of the row that left it; a key found down is
released and written to the row's note file.

Every process this module starts or runs goes through tests/gui_owner.py
(launch, ledger, run_tool, wait_for); it adds no second way to start
anything.  The check that nothing else sends synthetic input is
tests/check-display-state.sh.
"""
import contextlib
import ctypes
import ctypes.util
import os
import sys

import gui_owner as owner_api
import typed_keymap
from gui_owner import (DisplayDied, OwnerFailure, OwnerRefused, OwnerTimeout,
                       PreviousRowLeft, wait_for)

SCREEN_W, SCREEN_H = (int(v) for v in owner_api.SCREEN.split("x")[:2])
# The place the pointer rests between rows: the last pixel of the screen.
HOME = (SCREEN_W - 1, SCREEN_H - 1)
WL_WIDTH, WL_HEIGHT = int(owner_api.WL_WIDTH), int(owner_api.WL_HEIGHT)

TOOL_S = 30.0
WINDOW_S = 20.0
WM_START_S = 20.0
GEOMETRY_S = 10.0
FOCUS_S = 10.0

TOOL_NAME = "xdotool"
WESTON_CLASS = "weston"
NOTE_FILE = "display-state.log"

# The verbs of xdotool that only a Door method may send: a button or key
# pressed without its release, and a resize (which the door must see to know
# what a held button did to the pointer).  Door.tool refuses them.
OWNED_VERBS = ("mousedown", "mouseup", "keydown", "keyup", "windowsize")
# The xdotool option that lets a held button go and presses it again as an
# event sent to the window, which aborts weston's x11 backend.
RESET_MODIFIERS = "--clearmodifiers"
WINDOW_OPTION = "--window"
BUTTON_COUNT = 5
KEYMAP_BYTES = 32
BUTTON_MASK_SHIFT = 8
BITS_PER_BYTE = 8


class LeftInputHeld(OwnerFailure):
    """A row ended with a pointer button still down on the X server."""


class PointerUnproven(OwnerRefused):
    """A Wayland row used the pointer after a resize with a button held: the
    compositor's pointer no longer maps to the X server's."""


class DisplayStateUnproven(OwnerFailure):
    """The cycle could not prove a guarantee a row starts from."""


class DisplayCycleFailed(OwnerFailure):
    """More than one thing was found wrong at the end of a row; .errors holds
    each of them."""

    def __init__(self, errors):
        self.errors = list(errors)
        OwnerFailure.__init__(
            self, "\n".join("%s: %s" % (type(e).__name__, e) for e in errors))


# ---------------------------------------------------------------------------
# What the X server holds, asked through libxcb


class _Cookie(ctypes.Structure):
    _fields_ = [("sequence", ctypes.c_uint)]


class _ScreenIterator(ctypes.Structure):
    _fields_ = [("data", ctypes.c_void_p), ("rem", ctypes.c_int),
                ("index", ctypes.c_int)]


class _PointerReply(ctypes.Structure):
    _fields_ = [("response_type", ctypes.c_uint8),
                ("same_screen", ctypes.c_uint8),
                ("sequence", ctypes.c_uint16), ("length", ctypes.c_uint32),
                ("root", ctypes.c_uint32), ("child", ctypes.c_uint32),
                ("root_x", ctypes.c_int16), ("root_y", ctypes.c_int16),
                ("win_x", ctypes.c_int16), ("win_y", ctypes.c_int16),
                ("mask", ctypes.c_uint16), ("pad", ctypes.c_uint8 * 2)]


class _KeymapReply(ctypes.Structure):
    _fields_ = [("response_type", ctypes.c_uint8), ("pad0", ctypes.c_uint8),
                ("sequence", ctypes.c_uint16), ("length", ctypes.c_uint32),
                ("keys", ctypes.c_uint8 * KEYMAP_BYTES)]


XCB_LIBRARY_NAMES = ("libxcb.so.1", "libxcb.1.dylib", "libxcb.dylib")
_XCB = []


def _declare(lib, name, restype, argtypes):
    """Give one libxcb function its types: a pointer without them is cut to
    32 bits."""
    function = getattr(lib, name)
    function.restype = restype
    function.argtypes = argtypes
    return function


def _load_xcb():
    """The libxcb functions this module uses, as an object with them as
    attributes, or None when the library cannot be loaded."""
    if _XCB:
        return _XCB[0]
    names = list(XCB_LIBRARY_NAMES) + [ctypes.util.find_library("xcb")]
    lib = None
    for name in names:
        try:
            lib = ctypes.CDLL(name) if name else None
        except OSError:
            lib = None
        if lib is not None:
            break
    api = None if lib is None else _bind_xcb(lib)
    _XCB.append(api)
    return api


def _bind_xcb(lib):
    """Type every function of libxcb the reads call."""
    ptr, cookie, uint = ctypes.c_void_p, _Cookie, ctypes.c_uint32

    class Api:
        connect = _declare(lib, "xcb_connect", ptr,
                           [ctypes.c_char_p, ctypes.POINTER(ctypes.c_int)])
        disconnect = _declare(lib, "xcb_disconnect", None, [ptr])
        has_error = _declare(lib, "xcb_connection_has_error", ctypes.c_int,
                             [ptr])
        get_setup = _declare(lib, "xcb_get_setup", ptr, [ptr])
        roots = _declare(lib, "xcb_setup_roots_iterator", _ScreenIterator,
                         [ptr])
        query_pointer = _declare(lib, "xcb_query_pointer", cookie, [ptr, uint])
        pointer_reply = _declare(lib, "xcb_query_pointer_reply", ptr,
                                 [ptr, cookie, ptr])
        query_keymap = _declare(lib, "xcb_query_keymap", cookie, [ptr])
        keymap_reply = _declare(lib, "xcb_query_keymap_reply", ptr,
                                [ptr, cookie, ptr])
        release = _declare(ctypes.CDLL(None), "free", None, [ptr])

    return Api


class InputState:
    """What an X server holds: the pointer place, the buttons and keys down.

    @error is set instead when the server could not be asked (it ended, or
    the library is missing); the other fields are then empty."""

    def __init__(self, pointer=None, buttons=(), keys=(), error=None):
        self.pointer = pointer
        self.buttons = tuple(buttons)
        self.keys = tuple(keys)
        self.error = error

    def idle(self):
        """True when nothing is down."""
        return self.error is None and not self.buttons and not self.keys

    def describe(self):
        """One phrase for a message: what is down."""
        if self.error is not None:
            return self.error
        return "buttons %s, keycodes %s, pointer %s" % (
            list(self.buttons) or "none", list(self.keys) or "none",
            self.pointer)


class OuterX:
    """What the session's X server holds, read and restored.

    A read is one connection of its own through libxcb (not Xlib, whose I/O
    error handler ends the calling process: a server that ends inside a read
    gives an error value here and pytest lives)."""

    @staticmethod
    def available():
        """True when libxcb can be loaded here."""
        return _load_xcb() is not None

    @staticmethod
    def read(display):
        """The InputState of the X display named @display (":7")."""
        api = _load_xcb()
        if api is None:
            return InputState(error="libxcb cannot be loaded")
        screen = ctypes.c_int(0)
        conn = api.connect(display.encode(), ctypes.byref(screen))
        try:
            if not conn or api.has_error(conn):
                return InputState(error="cannot connect to %s" % display)
            return OuterX._read_connected(api, conn)
        finally:
            if conn:
                api.disconnect(conn)

    @staticmethod
    def _read_connected(api, conn):
        """Ask pointer and key map on an open connection."""
        root = ctypes.c_uint32.from_address(
            api.roots(api.get_setup(conn)).data).value
        pointer_cookie = api.query_pointer(conn, root)
        keymap_cookie = api.query_keymap(conn)
        pointer = api.pointer_reply(conn, pointer_cookie, None)
        keymap = api.keymap_reply(conn, keymap_cookie, None)
        try:
            if not pointer or not keymap:
                return InputState(error="the server did not answer")
            return OuterX._state_of(pointer, keymap)
        finally:
            if pointer:
                api.release(pointer)
            if keymap:
                api.release(keymap)

    @staticmethod
    def _state_of(pointer, keymap):
        """The InputState of the two replies (addresses)."""
        p = _PointerReply.from_address(pointer)
        k = _KeymapReply.from_address(keymap)
        buttons = [n for n in range(1, BUTTON_COUNT + 1)
                   if p.mask >> (BUTTON_MASK_SHIFT + n - 1) & 1]
        keys = [code for code in range(KEYMAP_BYTES * BITS_PER_BYTE)
                if k.keys[code // BITS_PER_BYTE] >> (code % BITS_PER_BYTE) & 1]
        return InputState((p.root_x, p.root_y), buttons, keys)

    @staticmethod
    def make_idle(display, door):
        """Release whatever the server holds down, through @door, and prove
        it with a second read.  Returns the InputState found before.

        It asks the server, it keeps no list of what a row may have sent."""
        before = OuterX.read(display)
        if before.error is not None:
            raise DisplayStateUnproven("cannot read %s: %s"
                                       % (display, before.error))
        door.release_buttons(before.buttons)
        door.release_keys(before.keys)
        after = OuterX.read(display)
        if not after.idle():
            raise DisplayStateUnproven("%s still holds input after the "
                                       "release: %s" % (display,
                                                        after.describe()))
        return before


# ---------------------------------------------------------------------------
# The one sender of synthetic input


class Door:
    """Every synthetic input of the graphical suites goes through here.

    It runs the sender through owner_api.run_tool (bounded, on the ledger,
    with the whitelisted environment).  A row that presses a button does it
    with held_button, which releases in a `finally`; a key sent while a
    button is down goes without the option that would let the button go and
    press it again as a sent event.  @wayland is true for a row whose editor
    sits behind a compositor: there a resize with a button held shifts the
    compositor's pointer, and the pointer is refused after the release."""

    def __init__(self, owner, x_display, wayland=False):
        self.owner = owner
        self.x_display = x_display
        self.wayland = wayland
        self._held_buttons = []
        self._resized_while_held = False
        self._pointer_unproven = False

    # -- the sender -----------------------------------------------------

    def _run(self, *args):
        """One call of the sender against this door's X display."""
        return owner_api.run_tool([TOOL_NAME] + list(args), TOOL_S,
                                  display=self.x_display)

    def _display_alive(self):
        """True while the X server this door speaks to runs."""
        return self.x_display.server.running()

    def _button_down(self):
        """True when a button is held, by this door or around it."""
        if self._held_buttons:
            return True
        return bool(OuterX.read(self.x_display.name).buttons)

    def _require_pointer(self, what):
        """Refuse a pointer use after a resize with a button held, in the
        same row: the compositor's pointer then maps to another place than
        the X server's, and the row would press somewhere it did not mean."""
        if self._pointer_unproven:
            raise PointerUnproven(
                "%s refused: this row resized the compositor's output while "
                "a button was held, so its pointer no longer maps to the X "
                "server's (the editor gets the place shifted).  Use the "
                "pointer in another row." % what)

    # -- the pointer ----------------------------------------------------

    def pointer(self, x, y, window=None):
        """Move the pointer to (x, y): on the screen, or relative to
        @window.  It is what a row does before it clicks."""
        self._require_pointer("a pointer move")
        args = ["mousemove"]
        if window is not None:
            args += [WINDOW_OPTION, str(window)]
        self._run(*(args + [str(x), str(y)]))

    def pointer_through(self, places, window):
        """Move the pointer through @places, (x, y) relative to @window, in
        one call of the sender: a mouse that keeps moving, without a process
        for each place."""
        self._require_pointer("a pointer move")
        args = []
        for x, y in places:
            args += ["mousemove", WINDOW_OPTION, str(window), str(x), str(y)]
        self._run(*args)

    def click(self, button=1, repeat=1, delay_ms=None):
        """Click @button where the pointer is, @repeat times from one call of
        the sender, @delay_ms apart (the sender's own pause when None): the
        presses are spaced as asked however loaded the machine is.  Never
        sent to a window: a button event sent to a compositor's window aborts
        it."""
        self._require_pointer("a click")
        args = ["click", "--repeat", str(repeat)]
        if delay_ms is not None:
            args += ["--delay", str(delay_ms)]
        self._run(*(args + [str(button)]))

    def wheel(self, direction, count=1):
        """Scroll the wheel @count steps, "up" or "down", where the pointer
        is."""
        self._require_pointer("a wheel step")
        button = 4 if direction == "up" else 5
        self._run("click", "--repeat", str(count), str(button))

    @contextlib.contextmanager
    def held_button(self, button=1):
        """Hold @button down for the body and release it in a `finally`: the
        only way to press without releasing, so a body that fails leaves no
        button down.  If the row has ended the display meanwhile the release
        is skipped (there is nothing to release it on)."""
        self._require_pointer("a button press")
        self._run("mousedown", str(button))
        self._held_buttons.append(button)
        try:
            yield
        finally:
            self._held_buttons.remove(button)
            if self._display_alive():
                self._run("mouseup", str(button))
            self._after_release()

    def _after_release(self):
        """Note that the pointer is unproven when the output was resized
        while the button that has just been released was held."""
        if self._resized_while_held and not self._held_buttons:
            self._pointer_unproven = True
            self._resized_while_held = False

    # -- the keyboard ---------------------------------------------------

    def _key_options(self, window):
        """The options of a key or type call: the window, and the modifier
        reset only while no button is down (with one down it makes xdotool
        let the button go and press it again as a sent event)."""
        options = []
        if window is not None:
            options += [WINDOW_OPTION, str(window)]
        if not self._button_down():
            options.append(RESET_MODIFIERS)
        return options

    def _layout_loaded(self):
        """The owner's fact about this door's display: true when it loaded
        the typed layout (tests/typed_keymap.py).  A door with no display
        sends nothing, so it has nothing to refuse for lack of a layout."""
        if self.x_display is None:
            return True
        return self.x_display.typed_layout

    def key(self, *keys, window=None, delay_ms=None):
        """Send keystrokes ("alt+f", "F3") to @window, or to the focus;
        @delay_ms is the pause between two keys (0 sends them as one burst).
        A key name the loaded layout does not carry is refused, naming it,
        like a character of type."""
        typed_keymap.require_keys(keys, self._layout_loaded())
        args = ["key"] + self._key_options(window)
        if delay_ms is not None:
            args += ["--delay", str(delay_ms)]
        self._run(*(args + list(keys)))

    def type(self, text, window=None, delay_ms=None):
        """Type @text into @window, or the focus; @delay_ms is the pause
        between two keys.  A character the test displays have no key for
        (tests/typed_keymap.py) is refused before anything is sent: xdotool
        would bind a spare key at that moment, which the editor on X11 races
        and weston never hears of, and the character would be lost."""
        typed_keymap.require_typeable(text, self._layout_loaded())
        args = ["type"] + self._key_options(window)
        if delay_ms is not None:
            args += ["--delay", str(delay_ms)]
        self._run(*(args + [text]))

    @contextlib.contextmanager
    def held_key(self, name):
        """Hold the key @name for the body and release it in a `finally`
        (the modifier of an Alt-click)."""
        self._run("keydown", name)
        try:
            yield
        finally:
            if self._display_alive():
                self._run("keyup", name)

    def release_and_key(self, button, name, window=None):
        """Let go of @button and type the key @name (to @window, or to the
        focus) in ONE call of the sender, so both reach the editor in the
        same wake.  The held_button body that wraps it lets go once more at
        its end, which the server ignores."""
        options = self._key_options(window)
        self._run(*(["mouseup", str(button), "key"] + options + [name]))

    # -- windows --------------------------------------------------------

    def geometry(self, window):
        """(width, height) of @window as the server reports it, or None."""
        out = self._run("getwindowgeometry", "--shell", str(window))
        values = dict(line.split("=", 1) for line in out.stdout.decode().split()
                      if "=" in line)
        if "WIDTH" not in values or "HEIGHT" not in values:
            return None
        return int(values["WIDTH"]), int(values["HEIGHT"])

    def resize(self, window, width, height, wait=True):
        """Give @window the size and wait until the server reports it.  With
        a button held on a compositor's output the row's pointer is marked
        unproven (see _require_pointer).

        @wait is False for a window the window manager keeps at a size of
        its own (the X11 suite's managed editor window): the request is still
        sent, and the row asserts what the editor does with it, not that the
        size took."""
        if self.wayland and self._held_buttons:
            self._resized_while_held = True
        self._run("windowsize", str(window), str(width), str(height))
        if not wait:
            return
        wait_for(lambda: self.geometry(window) == (width, height),
                 "window %s to be %dx%d" % (window, width, height), GEOMETRY_S,
                 state_fn=lambda: self.geometry(window))

    def pin_window(self, window, x, y, width, height):
        """Put @window at (x, y) with the size, as the X11 suite does for an
        editor window so screen-relative pixel scans match."""
        self._run("windowmove", str(window), str(x), str(y))
        self.resize(window, width, height)

    def window_ids(self, *search):
        """The ids `search <args>` lists, in the server's order."""
        return self._run("search", *search).stdout.decode().split()

    def weston_window(self):
        """The id of the compositor's X window, or None before it exists.
        Under the kiosk shell it is the one window of the output."""
        ids = self.window_ids("--class", WESTON_CLASS)
        return ids[-1] if ids else None

    def focus(self, window):
        """Give @window the keyboard focus and wait until the server says it
        has it: a key sent to a window that does not hold the focus goes as
        a sent event, not through the server's input."""
        self._run("windowfocus", str(window))
        wait_for(lambda: self._run("getwindowfocus").stdout.decode().strip()
                 == str(window), "window %s to hold the focus" % window,
                 FOCUS_S, state_fn=lambda: self._run("getwindowfocus"))

    # -- the rest -------------------------------------------------------

    def tool(self, verb, *args):
        """Run any other verb of the sender (search, getwindowgeometry,
        windowmap, set_window ...) and return its CompletedProcess.

        The verbs of OWNED_VERBS exist only as the methods above, a click
        sent to a window is refused, and so is the modifier reset: those are
        how a row would bypass what this door guarantees."""
        if verb in OWNED_VERBS:
            raise OwnerRefused("%s is only sent by a Door method" % verb)
        if verb == "click" and WINDOW_OPTION in args:
            raise OwnerRefused("a click is never sent to a window: the "
                               "compositor aborts on a sent button event")
        if RESET_MODIFIERS in args:
            raise OwnerRefused("%s is added by Door.key and Door.type only"
                               % RESET_MODIFIERS)
        return self._run(verb, *args)

    # -- restoring ------------------------------------------------------

    def release_buttons(self, buttons):
        """Release each of @buttons (what the server shows held)."""
        for button in buttons:
            self._run("mouseup", str(button))

    def release_keys(self, keycodes):
        """Release each of @keycodes (what the server shows held)."""
        for code in keycodes:
            self._run("keyup", str(code))

    def make_idle(self):
        """Release what the server holds and prove it; returns the
        InputState found before."""
        return OuterX.make_idle(self.x_display.name, self)

    def home(self):
        """Put the pointer at the home place and prove it by a read."""
        self._pointer_unproven = False
        self.pointer(*HOME)
        state = OuterX.read(self.x_display.name)
        if state.pointer != HOME:
            raise DisplayStateUnproven("the pointer is at %s, not at the home "
                                       "place %s" % (state.pointer, HOME))


def door_on(display_name, wayland=False):
    """A Door on the X display named @display_name, which this run's owner
    started.

    For a row that has no cycle door at hand (a module of the X11 suite, or a
    helper that is given only the display's name) and still must send its
    input through the one sender.  The owner refuses a display it did not
    start, so a row cannot reach the user's session by this way."""
    owner = owner_api.current()
    return Door(owner, owner.x_display(display_name), wayland=wayland)


# ---------------------------------------------------------------------------
# The row's cycle


class RowDisplay:
    """What a row gets from its cycle: the X display, the compositor of the
    row (None on X11), the door, and the notes the cycle wrote."""

    def __init__(self, label, x_display, door, wayland, window):
        self.label = label
        self.x_display = x_display
        self.door = door
        self.wayland = wayland
        self.window = window
        self.notes = []
        self.errors = []
        self.ended_by_cycle = False


class DisplayState:
    """The session's display servers and the cycle every row runs.

    One per session (the graphical conftests build it in their session
    fixture).  @backend is "x11" or "wayland".  @start_wm, for the X11
    suite, is a callable (owner, request, x_display, log_dir) that starts and
    waits for the window manager and returns its OwnedProcess;
    @window_class is the class of the editor's windows that must be gone
    between two rows."""

    def __init__(self, owner, request, log_dir, backend, start_wm=None,
                 window_class=None):
        self.owner = owner
        self.request = request
        self.log_dir = log_dir
        self.backend = backend
        self.start_wm = start_wm
        self.window_class = window_class
        self.x_display = None
        self.wm = None
        self.last_label = None
        self._named_dead = False
        self._loss_expected = False
        self._start_servers()

    def expect_server_loss(self):
        """Declare that the row now running ends the session's X server on
        purpose.  The end of that row does not name the loss as an error and
        the next row, which finds a new server, is not blamed for it: it is
        how a row about a lost session proves the rows after it run clean."""
        self._loss_expected = True

    # -- the servers ----------------------------------------------------

    def _start_servers(self):
        """Start the session's X server (kept across rows: -noreset) and,
        when there is one, its window manager; both are judged."""
        self.x_display = owner_api.start_x_server(
            self.owner, self.request, self.log_dir, noreset=True)
        self.x_display.server.judge_service_exit()
        self.x_display.server.hold_for_session()
        self._start_window_manager()

    def _start_window_manager(self):
        """Start the window manager of the session, if the suite has one."""
        if self.start_wm is None:
            return
        self.wm = self.start_wm(self.owner, self.request, self.x_display,
                                self.log_dir)
        self.wm.judge_service_exit(server=self.x_display.server)
        self.wm.hold_for_session()

    def _dead_services(self):
        """The (name, process) pairs among server and window manager that
        are no longer running."""
        found = []
        if not self.x_display.server.running():
            found.append(("X server", self.x_display.server))
        if self.wm is not None and not self.wm.running():
            found.append(("window manager", self.wm))
        return found

    def _death_error(self, name, owned, when):
        """The DisplayDied for a service found dead, naming its log."""
        return DisplayDied("the %s died %s: %s (log %s)\n%s"
                           % (name, when, owned.death_phrase(), owned.log,
                              owned.log_tail()))

    def _revive(self, entry_errors, label):
        """I1 at the start of a row: start again what died between two rows.

        The row runs and ERRORS at its end saying the death was not its own,
        unless the previous row's end already named it."""
        dead = self._dead_services()
        if not dead:
            return
        for name, owned in dead:
            if not self._named_dead:
                entry_errors.append(self._death_error(
                    name, owned, "between %s and %s (not %s's failure)"
                    % (self.last_label or "the session's start", label, label)))
            owned.service_judged = False
        self._named_dead = False
        if any(owned is self.x_display.server for _name, owned in dead):
            self._start_servers()
        else:
            self._start_window_manager()

    # -- the cycle ------------------------------------------------------

    @contextlib.contextmanager
    def row(self, request, label=None):
        """The cycle around one row: its guarantees on entry, its judgements
        on exit.  Yields the RowDisplay.

        Used by the fixture of each graphical suite, so a row never writes
        it: the row starts from a proven display and a row that leaves
        something behind is the row named.  What the end finds is raised
        when the body did not fail; when it did, it is written to the note
        file.  A pytest fixture's teardown never sees the body's exception,
        so a row whose body failed there gets both its failure and the
        errors of the end, on the same row."""
        label = label or request.node.nodeid
        entry = RowDisplay(label, None, None, None, None)
        try:
            self._begin(entry, request)
            yield entry
        finally:
            errors = self._end(entry)
            self.last_label = label
            if errors and sys.exc_info()[0] is None:
                raise (errors[0] if len(errors) == 1
                       else DisplayCycleFailed(errors))
            for error in errors:
                self._note(entry, "not raised, the row failed first: %s: %s"
                           % (type(error).__name__, error))

    def _note(self, entry, text):
        """Keep a line for the row and append it to the note file."""
        entry.notes.append(text)
        with open(os.path.join(self.log_dir, NOTE_FILE), "a",
                  encoding="utf-8") as fh:
            fh.write("%s: %s\n" % (entry.label, text))

    def _begin(self, entry, request):
        """I1 to I5."""
        self._revive(entry.errors, entry.label)
        entry.x_display = self.x_display
        entry.door = Door(self.owner, self.x_display,
                          wayland=self.backend == "wayland")
        self._prove_input_idle(entry)
        entry.door.home()
        self._require_no_earlier_editor(entry)
        if self.backend == "wayland":
            self._start_row_compositor(entry, request)

    def _prove_input_idle(self, entry):
        """I2: nothing held down; what is found is released and written to
        the row's notes naming the row before."""
        found = entry.door.make_idle()
        if not found.idle():
            self._note(entry, "input was held at the start, left by %s: %s"
                       % (self.last_label or "an earlier row",
                          found.describe()))

    def _require_no_earlier_editor(self, entry):
        """I4: no editor and no editor window of an earlier row."""
        running = self.owner.running("xwpe")
        if running:
            raise PreviousRowLeft("%s left an editor running: %s"
                                  % (self.last_label or "an earlier row",
                                     "; ".join(o.describe() for o in running)))
        if self.window_class is None:
            return
        try:
            wait_for(lambda: not self._editor_windows(entry),
                     "the editor window of the row before to leave %s"
                     % self.x_display.name, WINDOW_S,
                     state_fn=lambda: self._editor_windows(entry))
        except OwnerTimeout as error:
            raise PreviousRowLeft("%s left an editor window on the display: "
                                  "%s" % (self.last_label or "an earlier row",
                                          error)) from error

    def _editor_windows(self, entry):
        """The ids of the editor windows on the display now."""
        return entry.door.window_ids("--classname", self.window_class)

    def _start_row_compositor(self, entry, request):
        """I5: a compositor for this row, at the editors' output size, its
        window holding the keyboard focus (I5 and the focus of R4)."""
        entry.wayland = owner_api.start_compositor(
            self.owner, request, self.x_display, self.log_dir, WL_WIDTH,
            WL_HEIGHT)
        entry.wayland.compositor.judge_service_exit(
            server=self.x_display.server)
        entry.window = wait_for(entry.door.weston_window,
                                "the compositor's window to exist", WINDOW_S)
        wait_for(lambda: entry.door.geometry(entry.window)
                 == (WL_WIDTH, WL_HEIGHT),
                 "the compositor's output to be %dx%d" % (WL_WIDTH, WL_HEIGHT),
                 GEOMETRY_S, state_fn=lambda: entry.door.geometry(entry.window))
        entry.door.focus(entry.window)

    # -- the end of the row ---------------------------------------------

    def _end(self, entry):
        """E1 to E4, every one run; returns the errors found, in order."""
        errors = list(entry.errors)
        if entry.door is None:
            return errors
        steps = (self._end_compositor, self._end_windows,
                 self._check_servers, self._judge_input)
        for step in steps:
            try:
                found = step(entry)
            except Exception as error:      # collected, the steps after run
                found = [error]
            errors.extend(found or [])
        return errors

    def _end_compositor(self, entry):
        """E1: end the row's compositor and judge its exit.  One the row
        ended itself (a row about a lost display) is not judged."""
        if entry.wayland is None:
            return []
        compositor = entry.wayland.compositor
        if compositor.ended:
            return []
        if self._loss_expected:
            compositor.service_judged = False     # it died with its server
        leaks, error = compositor.end_and_judge()
        found = [] if error is None else [self._named_for(entry, error)]
        if leaks:
            found.append(owner_api.LeakedProcesses(
                "the row's compositor left %d process(es): %s"
                % (len(leaks), "; ".join(l.describe() for l in leaks))))
        return found

    def _named_for(self, entry, error):
        """The error of a judged service with the row's name in front: the
        owner's message names the process, this names the row that lost it."""
        return type(error)("during %s: %s" % (entry.label, error))

    def _end_windows(self, entry):
        """E2: wait for the compositor's window (Wayland) or the editor's
        windows (X11) to leave the server, then forget the compositor."""
        if not self.x_display.server.running():
            return []
        found = []
        try:
            if entry.wayland is not None:
                wait_for(lambda: not entry.door.window_ids(
                    "--class", WESTON_CLASS),
                    "the compositor's window to leave %s"
                    % self.x_display.name, WINDOW_S)
            elif self.window_class is not None:
                wait_for(lambda: not self._editor_windows(entry),
                         "the ended editor's window to leave %s"
                         % self.x_display.name, WINDOW_S)
        except OwnerTimeout as error:
            found.append(error)
        if entry.wayland is not None:
            self.owner.drop_wayland(entry.wayland)
        return found

    def _check_servers(self, entry):
        """E3: the servers are still alive; one that died is named here, the
        row that did it."""
        found = []
        for name, owned in self._dead_services():
            if not self._loss_expected:
                found.append(self._death_error(name, owned,
                                               "during %s" % entry.label))
            owned.service_judged = False
            self._named_dead = True
        self._loss_expected = False
        return found

    def _judge_input(self, entry):
        """E4: a button still down is released and is the row's error; a key
        still down is released and written to the notes (a chord whose window
        went away with the editor leaves one by itself)."""
        if not self.x_display.server.running():
            return []
        left = entry.door.make_idle()
        if left.keys:
            self._note(entry, "keycodes %s were down at the end, released"
                       % list(left.keys))
        if left.buttons:
            return [LeftInputHeld("%s ended with pointer button(s) %s down; "
                                  "released" % (entry.label,
                                                list(left.buttons)))]
        return []
