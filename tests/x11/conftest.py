"""Pytest fixtures for the xwpe (X11/Xft) GUI test-suite.

These tests are the X11 counterpart to the pyte tests that cover wpe
(ncurses).  pyte can only emulate a VT100 text terminal, so it cannot
exercise xwpe's real Xft rendering or its X11 keyboard/mouse path.  We
therefore drive a real xwpe under a headless X server and assert on
screenshots.

Pipeline
--------
  Xvfb  : headless X server (a real X display, no hardware)
  matchbox-window-manager : a tiny WM.  REQUIRED -- without a window
        manager xwpe's X11 size handling oscillates into an
        unrecoverable resize feedback loop under bare Xvfb (xwpe never
        calls XResizeWindow itself; a WM owns the geometry).
  xdotool : synthetic keyboard/mouse via XTEST (real input events)
  xwd | convert (ImageMagick) : capture the root window to PNG
  Pillow  : load the PNG and assert on pixels

If any binary is missing the whole module skips with a clear reason.
Set XWPE_BIN to point at the xwpe binary (defaults to ../../xwpe).

Every process of the suite (the X server, the window manager, each editor,
a helper client) is started and ended by the owner in tests/gui_owner.py:
the X server takes a free display number by itself (Xvfb -displayfd), so
two runs at once never share a display; an editor gets a whitelisted
environment and only this suite's display; each wait is for an event, not
for a number of seconds; and what an editor leaves running is found, ended
and reported as an error of its row.  A row asks for the display by
display_name(), never by a constant.

What a row starts from is owned by tests/display_state.py: the X server and
the window manager are started once and held by the session (the server
with -noreset, so the pointer a cycle puts at its home place stays there),
and every row runs a cycle around it that proves nothing is held down, no
editor or editor window of an earlier row is there, and the servers live,
then judges what the row left.  Every synthetic key and pointer event of
the session helpers goes through the owner's door.
"""
import contextlib
import os
import pty
import sys
import time

import pytest

TESTS_DIR = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
if TESTS_DIR not in sys.path:
    sys.path.insert(0, TESTS_DIR)

import gui_owner as owner_api  # noqa: E402
import host_tools  # noqa: E402
import procinfo  # noqa: E402
from gui_owner import gui_owner, wait_for  # noqa: E402,F401  (the fixture)
from gui_owner import PreviousRowLeft  # noqa: E402,F401  (rows import it from here)
from display_state import DisplayState, Door, OuterX  # noqa: E402

# The window manager and the XWD-to-PNG converter are platform-dependent:
# matchbox + convert (ImageMagick 6) on Debian/Ubuntu CI, twm + magick +
# xwdtopnm on macOS (XQuartz ships no matchbox; IM7 dropped the legacy `convert`
# binary and its XWD codec).  Probe what's installed and pick the first chain
# that works; the suite skips with a precise reason if nothing matches.
_WM_BIN = host_tools.first_usable(("matchbox-window-manager", "twm"))
# Prefer `magick` when both are present: ImageMagick 7 keeps a `convert` shim
# but its XWD decode delegate is gone, so `convert xwd:-` errors out -- only
# `magick` (via xwdtopnm) decodes XWD on IM7.  IM6 ships `convert` only and
# decodes XWD directly.
_CONV_BIN = host_tools.first_usable(("magick", "convert"))

REQUIRED_BINS = ["Xvfb", "xdotool", "xwd"]
LAYER_TOOLS = REQUIRED_BINS + ["matchbox-window-manager|twm", "convert|magick"]
# IM7's `magick` cannot read xwd directly; needs xwdtopnm as a bridge.
if _CONV_BIN != "convert":
    LAYER_TOOLS.append("xwdtopnm")
# The tools the layer cannot use, each with its reason (the machine has none,
# the tool farm does not give it, it does not run).
_MISSING = host_tools.layer_unmet("X11 GUI layer", LAYER_TOOLS)

# A module-level `pytestmark` set in a conftest does NOT propagate to the
# sibling test modules, so an earlier skipif here never actually engaged: the
# suite ran and crashed on the first missing tool (e.g. xwdtopnm on an
# ImageMagick-7 box without netpbm). Mark every X11 test in this directory as
# skipped via a collection hook instead. This yields a clean "skipped"
# (pytest exit 0), not a crash and not "no tests collected" (exit 5, which a
# plain `collect_ignore` would give for `pytest tests/x11`), so the suite stays
# green when the GUI stack is absent (e.g. on a text-only CI runner).
def pytest_collection_modifyitems(config, items):
    if not _MISSING:
        return
    # A job that installed one of the missing tools has a broken image: the
    # layer fails the session instead of skipping whole and reading as green.
    host_tools.fail_the_session_on_expected("X11 GUI layer", _MISSING)
    here = os.path.dirname(os.path.abspath(__file__))
    skip = pytest.mark.skip(
        reason="X11 GUI test dependencies missing: " + ", ".join(_MISSING))
    for item in items:
        if str(getattr(item, "fspath", "")).startswith(here):
            item.add_marker(skip)

HERE = os.path.dirname(os.path.abspath(__file__))
XWPE_BIN = os.environ.get("XWPE_BIN") or os.path.normpath(os.path.join(HERE, "..", "..", "xwpe"))
SCREEN = owner_api.SCREEN
SCREEN_W, SCREEN_H = (int(v) for v in SCREEN.split("x")[:2])
WINDOW_NAME = "Programming Environment"
# WM_CLASS res_name set by WeXterm.c::WpeXInit -- used to locate the window via
# xdotool's --classname (--name is broken in some xdotool builds; see _launch).
WINDOW_CLASS = "xwpe"

# Deadlines, in seconds before XWPE_TEST_WAIT_SCALE, of the events the
# fixtures wait for.  Each is how long a loaded host may need, not how long
# the event takes: a wait ends the moment its event happens.
WM_START_S = 20.0
WINDOW_S = 10.0
GEOMETRY_S = 10.0
WINDOW_GONE_S = 10.0
WM_TOOL_S = 30.0
# xdotool's pause between two typed keys (milliseconds) when a row types for
# a seed: short, because the row waits on the editor's word, not on a time.
TYPE_NOW_DELAY_MS = "5"
# twm announces nothing when it is ready (it sets no window manager
# property), so the macOS fallback gets one fixed, scaled settle.
TWM_SETTLE_S = 1.5
# The line xprop prints for a root property that is set.
WM_CHECK_PROPERTY = "_NET_SUPPORTING_WM_CHECK"
WM_CHECK_SET = "window id"


# A loaded CI runner is 3-5x slower than a dev box, so the fixed settle times
# between a synthetic keystroke and the screenshot flake ("screen barely
# changed" -- the dialog had not rendered yet). XWPE_TEST_WAIT_SCALE stretches
# every settle without slowing the local run (default 1.0; the Debian
# autopkgtest sets 3). _sleep() replaces _sleep() throughout this module.
_WAIT_SCALE = owner_api.wait_scale()
_real_sleep = time.sleep


def _sleep(seconds):
    _real_sleep(seconds * _WAIT_SCALE)


# The X display of this run: served by the xserver fixture once the server has
# said which number it took, and by serve_display() alone.
_SERVED = {"display": None, "row": None}

# The door of the row's cycle, by the X display the cycle served for the row.
# A row that serves a display of its own (it ends its X server itself) has
# none, and gets a door of its own in _door_of.
_ROW_DOORS = {}


@contextlib.contextmanager
def serve_display(display):
    """Serve @display to the rows that ask for it by name, and put the display
    served before it back when the caller is done.

    A restore and not a clear: the suite's display is served by a session
    fixture, and a module whose rows end their own X server serves a display
    of their own from a fixture of the same name.  That fixture shadows the
    session's one without running it again, so a row of that module that
    cleared the record left every later row of the session asking a display
    nobody serves."""
    before = _SERVED["display"]
    _SERVED["display"] = display
    try:
        yield display
    finally:
        _SERVED["display"] = before


def display_name():
    """The name of the display this run's X server serves (":N").

    A row that talks to the server itself (a query, a screenshot, a helper
    client) asks for it here, when it needs it: the server picks its own
    number, so there is no constant to import."""
    served = _SERVED["display"]
    if served is None:
        raise RuntimeError("no X display yet: ask for it from a row that "
                           "uses the xserver or xwpe fixture")
    return served.name


# The most a short X tool (xwd, xclip, xmodmap, a decoder of a capture) takes.
X_TOOL_S = 30


def xtool(argv, input=None):
    """Run a short X tool (xwd, xclip, xmodmap, xwininfo) to completion on
    this run's display, through the owner: bounded, on its ledger, with the
    owner's environment and never the machine's session.  Returns the
    CompletedProcess; stdout is bytes."""
    display_name()
    return owner_api.run_tool(argv, X_TOOL_S, display=_SERVED["display"],
                              input=input)


def xtool_env():
    """The owner's environment for a tool that stays behind on purpose (an
    xclip that keeps a selection), pointed at this run's display: the
    allow-list's, never the machine's."""
    display_name()
    return owner_api.tool_env(_SERVED["display"])


def _door_of(owner, x_display):
    """The door of the cycle that served @x_display, or a door of its own for
    a display a row started and serves itself."""
    door = _ROW_DOORS.get(x_display)
    if door is not None:
        return door
    return Door(owner, x_display)


def _served_door():
    """The door on the display this run serves now."""
    served = _SERVED["display"]
    if served is None:
        raise RuntimeError("no X display yet: ask for it from a row that "
                           "uses the xserver or xwpe fixture")
    return _door_of(owner_api.current(), served)


def _window_ids():
    """The ids of the xwpe windows on the display now (empty when none).

    Uses xdotool's --classname (XGetClassHint) rather than --name (a regex over
    WM_NAME): the Homebrew xdotool's name regex returns nothing even for
    `--name .` while xprop confirms WM_NAME is set, whereas --classname is
    reliable across builds."""
    return _served_door().window_ids("--classname", WINDOW_CLASS)


def _find_xwpe_window(timeout=WINDOW_S):
    """Wait for an xwpe window to appear and return its id, or None when
    none came within `timeout` seconds (before the wait scale)."""
    try:
        return wait_for(lambda: (_window_ids() or [None])[0],
                        "an xwpe window to appear on %s" % display_name(),
                        timeout)
    except owner_api.OwnerTimeout:
        return None


def _force_window_geometry(win, x=0, y=0, w=SCREEN_W, h=SCREEN_H):
    """Pin `win` at (x,y) with size (w,h) so screen-relative pixel scans match.

    matchbox (Debian/CI) honours xwpe's geometry hint and places it at +0+0
    full-screen; twm (the macOS fallback) uses RandomPlacement, leaving the
    window at roughly +50+50 a few pixels smaller -- which throws off every
    scrollbar/dialog coordinate scan and the bottom-strip status-bar diff.
    Forcing the geometry through the door makes both WMs equivalent for the
    suite.  It returns once the server reports the size."""
    _served_door().pin_window(win, x, y, w, h)


_FKEY_KEYCODE = {}


def _fkey_keycodes():
    """Map F1..F12 -> the live X keycode by parsing `xmodmap -pke`.

    WHY by keycode and not by name: xdotool resolves a keysym (e.g. "F3") to a
    keycode PLUS the modifiers needed to reach the level that keysym sits on.
    On xkeyboard-config >= 2.46 that resolver is buggy (xdotool issue #491) and
    emits the F-key with a phantom Alt modifier -- so `xdotool key F3` actually
    delivers Alt+F3.  xwpe decodes Alt+F3 as AF3, a DIFFERENT key from F3, so
    the bare accelerator looks dead.  Letters are unaffected (explicit level-1
    mapping).  Injecting the raw keycode skips the resolver entirely and lands
    the true function key.  Cached after the first lookup."""
    if _FKEY_KEYCODE:
        return _FKEY_KEYCODE
    out = xtool(["xmodmap", "-pke"]).stdout.decode()
    for line in out.splitlines():
        parts = line.split()
        # "keycode  69 = F3 F3 F3 F3 F3 F3 XF86Switch_VT_3"
        if len(parts) >= 4 and parts[0] == "keycode" and parts[2] == "=":
            sym = parts[3]
            if len(sym) >= 2 and sym[0] in "Ff" and sym[1:].isdigit():
                _FKEY_KEYCODE.setdefault(sym.upper(), parts[1])
    return _FKEY_KEYCODE


def _to_keycodes(keystroke):
    """Rewrite an xdotool keystroke so any function-key token is the keycode.

    Handles bare ("F3") and modifier combos ("ctrl+F9", "shift+F3"): each "+"-
    separated token that names a function key is swapped for its keycode, other
    tokens (ctrl/alt/shift/letters) pass through untouched.  See
    _fkey_keycodes() for why."""
    fk = _fkey_keycodes()
    return "+".join(fk.get(tok.upper(), tok) for tok in keystroke.split("+"))


# The X11 suite marks a known divergence with the driver's incoherence(): only a
# failed assertion counts, and a crash or an owner failure fails the run.
import wpe_driver  # noqa: E402
from wpe_driver import incoherence  # noqa: E402,F401  (rows import it from here)


def changed_pixels(img_a, img_b, thresh=40):
    """Number of pixels that differ by more than `thresh` (0..255 grey).
    Used to assert that an action opened/changed a window on screen."""
    from PIL import ImageChops
    diff = ImageChops.difference(img_a, img_b).convert("L")
    return diff.point(lambda p: 255 if p > thresh else 0).histogram()[255]


class XwpeSession(wpe_driver.HisPace, procinfo.ChildAsker):
    """A running xwpe instance under the headless display, with helpers
    to send input and screenshot the result.

    ``running(name)`` finds a child of the editor by the program it is (a
    list of pids; ``owned.running()`` is the owner's bool for whether a
    process is alive).  ``exec_path`` is the PATH the editor was started
    with.  ``door`` is the one sender of synthetic input on the editor's
    display: the row's cycle door, or a door on the display the row serves
    itself (a module that starts its own X server builds the session on it)."""

    def __init__(self, proc, win, owned=None, door=None):
        self.proc = proc
        self.win = win
        self.owned = owned
        self.door = door if door is not None else _served_door()
        if owned is not None and owned.env is not None:
            self.exec_path = owned.env.get("PATH")

    def _note_children(self):
        """Tell the owner what the editor has started so far.

        Called before each input, which is what makes the editor start a
        program or a language server: if the editor crashes later, the
        owner still knows its children, also those it moved to a session
        of their own, and ends them with the row."""
        if self.owned is not None:
            self.owned.reap_zombies()
            self.owned.refresh_tree()

    def reap_zombies(self):
        """Collect the editor's orphaned programs that have ended, so a
        check that a program is gone does not see its zombie."""
        if self.owned is not None:
            self.owned.reap_zombies()

    def focus(self):
        self.door.focus(self.win)
        _sleep(0.3)

    def key(self, *keys, delay=0.5):
        for k in keys:
            self._note_children()
            self.door.key(_to_keycodes(k), window=self.win)
            _sleep(delay)

    def type_now(self, text):
        """Type @text with no settle after it, for a caller that waits on the
        editor's own word (gui_owner.seed_text): xdotool's own pause between
        two keys is the only one."""
        self._note_children()
        self.door.type(text, window=self.win, delay_ms=TYPE_NOW_DELAY_MS)

    def key_now(self, key):
        """Send one key with no settle after it (see type_now)."""
        self._note_children()
        self.door.key(_to_keycodes(key), window=self.win)

    _press_alone = key_now      # wpe_driver.HisPace presses with it

    def click(self, px, py, delay=0.5, button=1, hold=None):
        """Click at (px,py) with `button` (1 left, 2 middle, 3 right).  `hold`
        names a modifier key (an xdotool key name such as "alt") kept down
        for the click, so a test can drive Alt-click."""
        self._note_children()
        self.door.pointer(px, py, window=self.win)
        _sleep(0.2)
        if hold:
            self._click_holding(hold, button)
        else:
            self.door.click(button)
        _sleep(delay)

    def _click_holding(self, modifier, button):
        """Click @button with @modifier held down for the click and let go
        of it afterwards, also when the click fails."""
        with self.door.held_key(modifier):
            _sleep(0.1)
            self.door.click(button)

    def drag(self, x1, y1, x2, y2, steps=12, delay=0.6):
        """Press button 1 at (x1,y1), move to (x2,y2) in steps, release.
        Drives the real X11 drag path (ButtonPress -> MotionNotify* ->
        ButtonRelease) -- e.g. a scrollbar-thumb drag."""
        self._note_children()
        self.door.pointer(x1, y1, window=self.win)
        _sleep(0.15)
        with self.door.held_button(1):
            _sleep(0.1)
            self._drag_moves(x1, y1, x2, y2, steps)
            _sleep(0.1)
        _sleep(delay)

    def _drag_moves(self, x1, y1, x2, y2, steps):
        """The pointer moves of a drag, in @steps equal steps from (x1,y1)
        to (x2,y2), with the button the caller holds."""
        for i in range(1, steps + 1):
            ix = x1 + (x2 - x1) * i // steps
            iy = y1 + (y2 - y1) * i // steps
            self.door.pointer(ix, iy, window=self.win)
            _sleep(0.03)

    def wheel(self, direction, count=3, px=None, py=None, delay=0.4):
        """Spin the mouse wheel (button 4 = up, 5 = down) `count` times, over
        (px,py) if given.  Drives WPE_SCROLL_UP/DOWN."""
        self._note_children()
        if px is not None:
            self.door.pointer(px, py, window=self.win)
            _sleep(0.1)
        for _ in range(count):
            self.door.wheel(direction)
            _sleep(0.1)
        _sleep(delay)

    def type(self, text, delay=0.4):
        """Type a literal string (into a focused text field) via XTEST."""
        self._note_children()
        self.door.type(text, window=self.win)
        _sleep(delay)
        return self

    def menu(self, alt_letter, item, delay=0.5):
        """Open a top-level menu (Alt-<letter>) and pick an item by its key."""
        self.key("alt+" + alt_letter, delay=delay)
        self.key(item, delay=delay)
        return self

    def esc_menu(self, menu_key, item, delay=0.5):
        """Open the leftmost '#' (System) menu and pick an item by its letter.

        The '#' menu has no Alt-<letter> hotkey.  In a real terminal it is
        reached with xwpe's ESC/Alt meta-prefix (Alt-# == the bytes ESC '#'),
        but under X11 there is no such prefix: ESC is a standalone keysym and
        the following '#' is simply typed into the buffer, while a synthetic
        Alt-# is unreliable (xdotool composes '#' as Shift+3, so the modifier
        state is Alt+Shift, not the bare Alt the menu code matches).  Open it
        the way a GUI user does instead -- click its title at the far left of
        the menu bar -- then press the item's letter.  (menu_key is kept for
        call-site readability; the '#' menu is the only caller.)"""
        self.click(15, 8, delay=delay)      # the '#' title, far left of the bar
        self.key(item, delay=delay)
        return self

    def save(self, delay=0.6, settle=4.0, lands=True):
        """File -> Save (Alt-F, s), then wait until the file is really
        rewritten (wpe_driver.await_rewrite_gui): a caller that reads
        saved_text() right after never sees the file from before the save.  A
        row that expects no write passes lands=False."""
        before = wpe_driver.file_identity(self.srcfile)
        self.key("alt+f", delay=delay)
        self.key("s", delay=delay)
        if lands:
            wpe_driver.await_rewrite_gui(self.proc.pid, before, self.srcfile, settle,
                                         lambda: "the file is now %r, was %r"
                                         % (wpe_driver.file_identity(self.srcfile), before))
        return self

    def saved_text(self):
        """The edited file as written to disk (call save() first)."""
        with open(self.srcfile) as fh:
            return fh.read()

    def screenshot(self):
        """Return the root window as a Pillow Image (RGB)."""
        return xwd_to_image(xtool(["xwd", "-root", "-silent"]).stdout)


def xwd_to_image(xwd_bytes):
    """Decode an xwd capture into a Pillow Image (RGB).

    The capture carries the colormap of the window it was taken from, so on
    a palette display the pixels decode to the colours that colormap holds,
    whichever colormap the screen happens to have installed."""
    from PIL import Image
    import io
    if _CONV_BIN == "convert":
        png = owner_api.run_tool(["convert", "xwd:-", "png:-"], X_TOOL_S,
                                 input=xwd_bytes).stdout
    else:
        # IM7 magick lost the xwd decode delegate, so route through netpbm.
        pnm = owner_api.run_tool(["xwdtopnm"], X_TOOL_S, input=xwd_bytes).stdout
        png = owner_api.run_tool(["magick", "ppm:-", "png:-"], X_TOOL_S,
                                 input=pnm).stdout
    return Image.open(io.BytesIO(png)).convert("RGB")


def _wm_argv(log_dir):
    """The window manager's command line for this platform."""
    if _WM_BIN == "matchbox-window-manager":
        # Use an empty kbdconfig: matchbox's default grabs <Alt>n/p/c/d/m, <Alt>Tab
        # etc. at the root, which are xwpe's own dialog/menu hotkeys -- the WM would
        # swallow them and fake an "Alt-hotkey broken" divergence.  See the file.
        kbd = os.path.join(HERE, "matchbox-kbdconfig")
        return [_WM_BIN, "-use_titlebar", "no", "-kbdconfig", kbd]
    # twm (the macOS fallback): a default install pops a startup menu and
    # grabs the X server for interactive window placement -- that locks out
    # xdotool and xwd.  RandomPlacement + NoGrabServer disables both;
    # NoTitle keeps the geometry the test suite expects.  twm has no Alt-
    # <letter> bindings in this minimal config, so xwpe's menu hotkeys
    # reach the application unmodified.
    twmrc = os.path.join(log_dir, "twmrc")
    with open(twmrc, "w") as fh:
        fh.write("NoTitle\nRandomPlacement\nNoGrabServer\n")
    return [_WM_BIN, "-f", twmrc]


def _check_window_named(display, *target):
    """The window id that `xprop <target>` says is the supporting window of
    the window manager, or None when the property is not set there (or the
    window is not on the server)."""
    out = owner_api.run_tool(["xprop", *target, WM_CHECK_PROPERTY],
                             WM_TOOL_S, display=display).stdout.decode()
    if WM_CHECK_SET not in out:
        return None
    return out.split()[-1]


def _wm_is_ready(display):
    """True once a window manager manages @display: the window the root
    window names as the manager's check window exists, and names itself.

    The root property outlives a manager that was killed, and a new matchbox
    gets the same window id back, so the property alone says nothing about
    the manager that runs now: its own check window must be there."""
    named = _check_window_named(display, "-root")
    if named is None:
        return False
    return _check_window_named(display, "-id", named) == named


def _wait_wm_ready(wm, display):
    """Wait until the window manager is managing @display.

    matchbox sets _NET_SUPPORTING_WM_CHECK on the root window when it is
    ready.  twm sets nothing, so it gets one scaled settle."""
    if _WM_BIN == "twm":
        _real_sleep(owner_api.scaled(TWM_SETTLE_S))
        return
    wait_for(lambda: _wm_is_ready(display),
             "the window manager to announce itself on %s" % display.name,
             WM_START_S, state_fn=wm.log_text)


def _start_window_manager(owner, request, display, log_dir):
    """Start the window manager on the owner's display and wait for it."""
    wm = owner.start_service(_wm_argv(log_dir), "window manager of the X11 "
                             "suite", log_dir, log_dir, kind="wm",
                             extra_env={"DISPLAY": display.name},
                             request=request)
    _wait_wm_ready(wm, display)
    return wm


# The window manager of the rows that need a window the manager can resize:
# matchbox keeps every window at the screen's size, xfwm4 honours a new size
# asked by xdotool (measured: 640x561 to 640x480).
XFWM4_BIN = "xfwm4"
# xfwm4 ends at once without a session bus (Xfconf cannot start), so it runs
# under its own private one, which ends with it.
DBUS_SESSION_BIN = "dbus-run-session"
XFWM4_ARGV = [DBUS_SESSION_BIN, "--", XFWM4_BIN, "--compositor=off",
              "--sm-client-disable"]
XFWM4_MARK = "window_manager_xfwm4"
# What xfwm4 and the private bus start and leave running until they end
# (the names the kernel gives them, 15 characters at most).  bwrap: where it
# is installed, the image loader of the theme icons keeps its sandbox open as
# long as xfwm4 runs.
XFWM4_DAEMONS = ["dbus-daemon", "xfwm4", "xfconfd", "bwrap"]
# No accessibility bridge and no virtual file system: neither is needed to
# place a window, and each would start more programs through the bus.
XFWM4_ENV = {"NO_AT_BRIDGE": "1", "GIO_USE_VFS": "local"}
# The programs xfwm4 and its private bus start by name; the tool farm gives a
# service only the programs the service declares.
# bwrap: the image loader of the theme icons runs in a sandbox it starts.
XFWM4_TOOLS = (XFWM4_BIN, DBUS_SESSION_BIN, "dbus-daemon", "bwrap")
# What the host must have for the session to start; bwrap is passed through
# XWPE_TEST_TOOLS where it exists and is not required.
XFWM4_REQUIRED = (XFWM4_BIN, DBUS_SESSION_BIN)


def _start_xfwm4(owner, request, display, log_dir):
    """Start xfwm4 on the owner's display and wait until it announces itself.

    Used by the rows that resize the editor's window while a button is held:
    a window manager that never resizes would skip them, and a skipped row
    guards nothing."""
    env = dict(XFWM4_ENV)
    env.update({"DISPLAY": display.name,
                "XWPE_TEST_TOOLS": " ".join(XFWM4_TOOLS)})
    wm = owner.start_service(list(XFWM4_ARGV), "xfwm4 of the X11 suite",
                             log_dir, log_dir, kind="wm", extra_env=env,
                             request=request, daemons=XFWM4_DAEMONS)
    wait_for(lambda: _wm_is_ready(display),
             "xfwm4 to announce itself on %s" % display.name,
             WM_START_S, state_fn=wm.log_text)
    return wm


@pytest.fixture(scope="session")
def x_session(gui_owner, tmp_path_factory, request):
    """The session's display state: Xvfb and the window manager, started once
    by the owner on a display number the server picked itself and held by the
    session, and the cycle each row runs on them (tests/display_state.py).

    The owner ends both when the session ends, so a failed start leaves
    nothing running and nothing of another run is touched.  A service that
    dies is replaced by the cycle, once, and the row that lost it is named."""
    log_dir = str(tmp_path_factory.mktemp("x11-session"))
    return DisplayState(gui_owner, request, log_dir, "x11",
                        start_wm=_start_window_manager,
                        window_class=WINDOW_CLASS)


@pytest.fixture(scope="session")
def x_session_xfwm4(gui_owner, tmp_path_factory, request):
    """The display state of the rows marked `window_manager_xfwm4`: the same
    as x_session, with xfwm4 instead of matchbox.  It starts only when such a
    row runs, so a run without one starts no second server.  The row is
    skipped, naming the reason, where xfwm4 is not installed."""
    unmet = host_tools.layer_unmet("X11 rows that resize under xfwm4",
                                   XFWM4_REQUIRED, declared=XFWM4_TOOLS)
    if unmet:
        pytest.skip("%s: the rows that resize the editor's window need a "
                    "window manager that resizes" % ", ".join(unmet))
    log_dir = str(tmp_path_factory.mktemp("x11-session-xfwm4"))
    return DisplayState(gui_owner, request, log_dir, "x11",
                        start_wm=_start_xfwm4, window_class=WINDOW_CLASS)


def _session_of(request):
    """The display state a row runs on: the xfwm4 one for a row marked
    `window_manager_xfwm4`, the session's matchbox one for every other."""
    if request.node.get_closest_marker(XFWM4_MARK) is not None:
        return request.getfixturevalue("x_session_xfwm4")
    return request.getfixturevalue("x_session")


@pytest.fixture
def display_row(request):
    """The cycle of one row: what the row starts from is proven, and what it
    leaves is judged (RowDisplay: .door, .x_display).

    The platform difference with the Wayland suite: there the window xdotool
    addresses is the compositor's output window, which would outlive the row,
    so the compositor is the row's too.  Here it is the editor's own window,
    which is born and ends with the row's editor, so the servers stay for the
    session and the cycle proves them idle instead.  The editor is ended
    before this fixture's end steps run, because the editor's fixture depends
    on this one and so is torn down first."""
    with _session_of(request).row(request) as row:
        with serve_display(row.x_display):
            _ROW_DOORS[row.x_display] = row.door
            try:
                yield row
            finally:
                _ROW_DOORS.pop(row.x_display, None)


@pytest.fixture
def xserver(display_row):
    """The name of the row's X display.  A module whose rows end their own X
    server shadows this fixture with one of its own."""
    return display_row.x_display.name


def pytest_configure(config):
    """Refuse --reruns: a row that fails under load must fail."""
    owner_api.reject_reruns(config)
    config.addinivalue_line(
        "markers", XFWM4_MARK + ": run the row under xfwm4, which resizes "
        "the editor's window, instead of matchbox")


def _running_editors(owner):
    """The editors the owner still has running."""
    return owner.running("xwpe")


def _previous_row():
    return _SERVED["row"] or "an earlier row"


def _let_go_of_held_keys(door):
    """Release every key the server shows held.

    A row that ends the editor with a key (Alt-X) has the chord's release
    sent to a window that is gone, so the server keeps Alt and x down: the
    next editor then gets Alt-x by auto-repeat and quits at once (its window
    never appears).  The cycle does this between rows; a row that starts a
    second editor itself needs it between the two.  The server is asked, no
    list of keys is kept."""
    door.release_keys(OuterX.read(door.x_display.name).keys)


def _require_clean_display(owner):
    """Check the display holds no editor before a row starts its own.

    A leftover window or editor of the row before is named, with that
    row's id, instead of letting this row find the old window by accident.

    Keys the server shows held are let go (see _let_go_of_held_keys); a
    pointer button is not: a button down is the row's own doing, and the
    cycle's end names it."""
    _let_go_of_held_keys(_served_door())
    running = _running_editors(owner)
    if running:
        raise PreviousRowLeft("%s left an editor running: %s"
                              % (_previous_row(),
                                 "; ".join(o.describe() for o in running)))
    try:
        wait_for(lambda: not _window_ids(),
                 "the xwpe window of the row before to leave %s" % display_name(),
                 WINDOW_GONE_S, state_fn=_window_ids)
    except owner_api.OwnerTimeout as error:
        raise PreviousRowLeft("%s left an xwpe window on the display: %s"
                              % (_previous_row(), error)) from error


def launch_editor(owner, workdir, request, args, extra_env=None,
                  detached_from_terminal=False, terminal_fd=None,
                  state_dump=False, state_pipe_bytes=None, expect_crash=None):
    """Start xwpe with `args` on the suite's display, in `workdir`, which is
    also its HOME, and return the owner's record of it.

    Its end is registered with the row before anything waits on it, so a
    row that fails to start it, or never sees its window, still ends it.
    The row's id is kept so the next row can name it if it leaves a
    window behind.  With state_dump the editor's state dump is read by the
    owner (gui_owner.Editor.start); state_pipe_bytes makes its pipe smaller
    than the host's."""
    _require_clean_display(owner)
    _SERVED["row"] = request.node.nodeid
    if extra_env is not None:
        extra_env = owner_api.answer_silence_seam(dict(extra_env))   # the second of silence only for the rows about it
    with _skipping_a_refused_pipe_size(state_pipe_bytes):
        return owner_api.Editor.start(
            owner, XWPE_BIN, args, "x11", _SERVED["display"], str(workdir),
            str(workdir), extra_env=extra_env, label=request.node.nodeid,
            request=request, dump=False,
            detached_from_terminal=detached_from_terminal,
            stdio=owner_api.LOG if terminal_fd is None else terminal_fd,
            state_dump=state_dump, state_pipe_bytes=state_pipe_bytes,
            expect_crash=expect_crash)


@contextlib.contextmanager
def _skipping_a_refused_pipe_size(state_pipe_bytes):
    """Skip the row, with the host's reason, when its small dump pipe was
    refused (a host that cannot set a pipe's size).  A row that asked for no
    pipe size sees every refusal as the error it is."""
    try:
        yield
    except owner_api.OwnerRefused as error:
        if state_pipe_bytes is None:
            raise
        pytest.skip(str(error))


def launch_client(owner, workdir, request, argv):
    """Start a helper client (xlogo, a probe) on the suite's display; the
    row's end ends it, and anything it leaves is reported."""
    return owner_api.Client.start(
        owner, argv, _SERVED["display"], str(workdir), str(workdir),
        label=request.node.nodeid, request=request)


def send_close_request(display, window):
    """Send @window the message a window manager sends when the user clicks its close button:
    WM_PROTOCOLS with WM_DELETE_WINDOW."""
    import ctypes
    import ctypes.util

    class Message(ctypes.Structure):
        _fields_ = [("type", ctypes.c_int), ("serial", ctypes.c_ulong), ("send_event", ctypes.c_int),
                    ("display", ctypes.c_void_p), ("window", ctypes.c_ulong), ("message_type", ctypes.c_ulong),
                    ("format", ctypes.c_int), ("data", ctypes.c_long * 5)]

    class Event(ctypes.Union):
        _fields_ = [("client", Message), ("pad", ctypes.c_long * 24)]

    name = ctypes.util.find_library("X11")
    if not name:
        pytest.skip("libX11 not found")
    xlib = ctypes.CDLL(name)
    xlib.XOpenDisplay.restype = ctypes.c_void_p
    xlib.XOpenDisplay.argtypes = [ctypes.c_char_p]
    xlib.XInternAtom.restype = ctypes.c_ulong
    xlib.XInternAtom.argtypes = [ctypes.c_void_p, ctypes.c_char_p, ctypes.c_int]
    xlib.XSendEvent.argtypes = [ctypes.c_void_p, ctypes.c_ulong, ctypes.c_int, ctypes.c_long, ctypes.c_void_p]
    xlib.XFlush.argtypes = [ctypes.c_void_p]
    xlib.XCloseDisplay.argtypes = [ctypes.c_void_p]
    dpy = xlib.XOpenDisplay(display.encode())
    assert dpy, "cannot open the display %s" % display
    try:
        event = Event()
        event.client.type = 33                     # X.h: ClientMessage
        event.client.display = dpy
        event.client.window = window
        event.client.message_type = xlib.XInternAtom(dpy, b"WM_PROTOCOLS", 0)
        event.client.format = 32
        event.client.data[0] = xlib.XInternAtom(dpy, b"WM_DELETE_WINDOW", 0)
        xlib.XSendEvent(dpy, window, 0, 0, ctypes.byref(event))
        xlib.XFlush(dpy)
    finally:
        xlib.XCloseDisplay(dpy)


@pytest.fixture
def window_closer(xserver):
    """The window manager's close of the editor's window, as a function of the session: close_window(xwpe)
    (the same name and shape as the Wayland suite's, so a row is written once)."""
    return lambda session: send_close_request(display_name(), int(session.win))


@pytest.fixture
def xwpe(xserver, gui_owner, tmp_path, request):
    """Launch a fresh xwpe editing a small C file; tear it down after.

    The editor is started by the owner, with its end registered before the
    first wait, so a row that fails to start never leaves it running; the
    display must be clean when the row starts (the cycle proves it) and the
    ended editor's window must be gone when it ends (the cycle waits for it)."""
    assert os.path.exists(XWPE_BIN), "xwpe binary not found at %s (set XWPE_BIN)" % XWPE_BIN
    src = tmp_path / "t.c"
    # Several lines so the block-marking tests have room to mark and re-mark.
    src.write_text(
        "int main(){\n"
        "  int a = 1;\n"
        "  int b = 2;\n"
        "  int c = 3;\n"
        "  int d = 4;\n"
        "  int e = 5;\n"
        "  int f = 6;\n"
        "  return 0;\n"
        "}\n")
    # Force xwpe.altMask: mod1.  The macOS build of xwpe (WeXterm.c:38) defaults
    # the Alt modifier mask to Mod4 (Cmd on real XQuartz), but xdotool under
    # Xvfb -- which is what the test harness uses on every platform -- delivers
    # the Alt_L keysym on Mod1, so Alt+<letter> menu accelerators never reach
    # the menu code without this override.  xwpe reads ~/.Xdefaults via
    # WpeXDefaults() when RESOURCE_MANAGER is unset, and the fixture already
    # sets HOME to tmp_path below, so a per-session resources file is enough.
    # XWPE_TEST_ALT_RESOURCE: the value of that resource ("mod4"), or "" for
    # no resource at all, so the editor finds Alt from the server itself
    # (tests/x11/test_alt_mask.py).
    alt_resource = dict(getattr(request, "param", None) or {}).get(
        "XWPE_TEST_ALT_RESOURCE", "mod1")
    if alt_resource:
        (tmp_path / ".Xdefaults").write_text(
            "xwpe.altMask: %s\n" % alt_resource)
    # XWPE_LSP_NO_EAGER: these are chrome/dialog/menu tests that compare
    # full-screen pixel deltas.  If a language server (clangd for the .c file)
    # is installed on the box, its eager start pops an asynchronous "Messages"
    # window ("Starting language server... ready.") at some point after the
    # baseline screenshot -- ~17k changed pixels that make a closed dialog look
    # un-closed and add a phantom scrollbar'd window to the overlap tests.  None
    # of the X11 tests exercise LSP, so opt out of the eager boot for a
    # deterministic screen (the opt-out the editor already exposes for exactly
    # this -- see e_lsp_open_eager).
    # XWPE_FONT_SIZE: pin the Xft point size so the cell grid is a known size.
    # xwpe now honours the desktop monospace-font-name size (or this override);
    # without pinning, the coordinate-based pixel scans below would shift with
    # whatever monospace size the test host happens to have configured (the
    # GNOME schema default is "Monospace 11", not the 10 these tests assume).
    # The launcher pins everything else: HOME is the row's folder, the
    # backend is x11 on this suite's display only (never the user's Wayland
    # session), the font size and the eager-server opt-out are set.
    param = dict(getattr(request, "param", None) or {})
    # XWPE_TEST_SOURCE: a test that needs its own program in t.c, not env.
    param.pop("XWPE_TEST_ALT_RESOURCE", None)
    source = param.pop("XWPE_TEST_SOURCE", None)
    # XWPE_TEST_GATE: the language of the program's gate lines (tests/
    # program_gate.py).  The gate's folder is the row's own, known only here,
    # so the lines of the source that stand for a hold, stay or ticker are
    # filled in now; the row opens the gate through session.gate.
    # XWPE_TEST_SOURCE may be a callable that receives the gate and returns
    # the program text; this is needed for tickers whose text depends on the
    # gate's folder before fill_markers runs.  Without a gate it receives
    # None, for a text that depends on the server the row runs on.
    gate_lang = param.pop("XWPE_TEST_GATE", None)
    gate = None
    if gate_lang is not None:
        import program_gate
        gate = program_gate.ProgramGate(tmp_path)
    if source is not None:
        if callable(source):
            source = source(gate)
        source = gate.fill_markers(source, gate_lang) if gate_lang is not None else source
        owner_api.write_source(src, source)
    # XWPE_TEST_FILE: the name the program is edited under, for a language
    # whose debugger is chosen by it (P.java for jdb).
    name = param.pop("XWPE_TEST_FILE", None)
    if name is not None:
        src = tmp_path / name
        owner_api.write_source(src, source or "")
    # XWPE_TEST_FILE_MODE: the permission bits of the program's file (a
    # read-only window); XWPE_TEST_XWPERC: the options file the editor starts
    # with; XWPE_TEST_UI_TRACE: the editor's own trace in the row's folder
    # (session.ui_trace).  The edit-model twins use all three.
    file_mode = param.pop("XWPE_TEST_FILE_MODE", None)
    if file_mode is not None:
        os.chmod(src, file_mode)
    if "XWPE_TEST_XWPERC" in param:
        owner_api.write_xwperc(tmp_path, param.pop("XWPE_TEST_XWPERC"))
    ui_trace = None
    if param.pop("XWPE_TEST_UI_TRACE", False):
        ui_trace = str(tmp_path / "ui.trace")
        param["XWPE_UI_TRACE"] = ui_trace
    # XWPE_TEST_ENV_FOR: a callable(tmp_path) returning the editor's
    # environment entries that need the row's own folder (a stand-in git
    # beside the workspace and the traces kept out of it).  A trace it names
    # as XWPE_UI_TRACE is the session's ui_trace.
    env_for = param.pop("XWPE_TEST_ENV_FOR", None)
    if env_for is not None:
        param.update(env_for(tmp_path))
        ui_trace = ui_trace or param.get("XWPE_UI_TRACE")
    # XWPE_TEST_ALSO: files of the user's, {name: text}, opened before the
    # program, so a row can name one after one of the editor's own windows.
    # They are window 1 up, and the program is on top of them.
    also = param.pop("XWPE_TEST_ALSO", None) or {}
    for also_name, also_text in also.items():
        also_file = tmp_path / also_name
        also_file.parent.mkdir(parents=True, exist_ok=True)
        also_file.write_text(also_text)
    also_args = ["./" + also_name for also_name in also]
    # XWPE_TEST_HELP: the help file F1 opens, which the editor finds in its
    # HOME (the row's folder) through XWPE_LIB.  XWPE_TEST_OPTIONS is the
    # xwperc that goes with it, so a long page row stays one row.
    help_text = param.pop("XWPE_TEST_HELP", None)
    options = param.pop("XWPE_TEST_OPTIONS", None)
    if help_text is not None:
        (tmp_path / "help.xwpe").write_text(help_text)
        (tmp_path / "xwperc").write_text(options or "[General]\n")
        param["XWPE_LIB"] = str(tmp_path)
    if gate is not None:
        import program_gate
        program_gate.widen_options(tmp_path)     # the gate's line is one row
    # XWPE_TEST_LONG_CONFIG: the byte length of the configuration folder the
    # row's own folder holds (XDG_CONFIG_HOME), for a row about a path far
    # longer than the screen.  The row skips where the system holds no path
    # that long.
    long_config = param.pop("XWPE_TEST_LONG_CONFIG", None)
    if long_config is not None:
        import deep_folder
        deep_folder.held(tmp_path, long_config)
        param["XDG_CONFIG_HOME"] = str(
            deep_folder.folder_of_length(tmp_path / "cfg", long_config))
    # XWPE_TEST_DETACHED: start the editor as a desktop launcher would, a
    # session leader with no controlling terminal.
    detached = param.pop("XWPE_TEST_DETACHED", None) is not None
    # XWPE_TEST_STATE_DUMP: the owner reads the editor's state dump, so the
    # row can seed text and wait on the editor's own count of the keys it
    # took (gui_owner.seed_text, keys_taken).
    state_dump = bool(param.pop("XWPE_TEST_STATE_DUMP", False))
    # XWPE_TEST_STATE_PIPE_BYTES: the dump pipe holds this many bytes, fewer
    # than the host's default, for a row that proves the editor is never held
    # in a dump write (gui_owner.Editor.start, state_pipe_bytes).
    state_pipe_bytes = param.pop("XWPE_TEST_STATE_PIPE_BYTES", None)
    # XWPE_TEST_PTY: the editor's standard streams are a pty the test reads,
    # as when xwpe is started from a terminal; every byte it writes to that
    # terminal is then visible (session.pty_master).
    on_pty = param.pop("XWPE_TEST_PTY", False)
    # XWPE_TEST_STREAMING: the row's program prints on purpose.  The Wayland
    # suite lets its settle run out for such a row; here no settle can, so
    # the parameter is only taken off the editor's environment.
    param.pop("XWPE_TEST_STREAMING", False)
    # XWPE_TEST_EXPECT_CRASH: the signal the row makes the editor die of,
    # declared at its start (gui_owner.Editor.start, expect_crash).
    expect_crash = param.pop("XWPE_TEST_EXPECT_CRASH", None)
    pty_master = pty_slave = None
    if on_pty:
        pty_master, pty_slave = pty.openpty()
        request.addfinalizer(lambda: os.close(pty_master))
    try:
        owned = launch_editor(gui_owner, tmp_path, request, also_args + [str(src)], param,
                              detached_from_terminal=detached,
                              terminal_fd=pty_slave, state_dump=state_dump,
                              state_pipe_bytes=state_pipe_bytes,
                              expect_crash=expect_crash)
    finally:
        if pty_slave is not None:
            os.close(pty_slave)
    win = _find_xwpe_window()
    assert win, "xwpe window did not appear"
    _force_window_geometry(win)
    _sleep(1.0)
    session = XwpeSession(owned.proc, win, owned,
                          _door_of(gui_owner, _SERVED["display"]))
    session.srcfile = str(src)
    session.ui_trace = ui_trace
    session.gate = gate
    session.pty_master = pty_master
    session.focus()
    yield session
