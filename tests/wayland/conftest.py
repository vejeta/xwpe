"""Pytest fixtures for the xwpe NATIVE WAYLAND GUI test-suite.

This is the Wayland counterpart to tests/x11/.  The X11 suite proves the Xlib
backend; this one proves the native wl_surface backend (we_wayland.c) -- the
same SCREENCELL grid and Cairo renderer, but driven over wl_keyboard/wl_pointer
instead of Xlib, so a regression in the Wayland input/render path is caught.

Pipeline
--------
  Xvfb                    : headless X server (a real X display, no hardware)
  weston (x11-backend)    : a real Wayland compositor whose seat gets its
                            keyboard/pointer FROM the X server -- so xdotool's
                            XTEST events reach the wl client as wl_keyboard /
                            wl_pointer events.  (weston's headless backend has
                            NO input devices, hence the X11 backend on Xvfb.)
  xdotool                 : synthetic keyboard/mouse (same as the X11 suite)
  XWPE_WL_DUMP            : xwpe mirrors every painted frame to a PPM, giving an
                            exact, race-free screenshot of the wl_shm buffer with
                            no compositor screenshooter (weston-x11 renders via
                            GL, which `xwd -root` cannot read).
  Pillow                  : load the PPM and assert on pixels

Most tests assert on the file written to disk (ground truth); a few assert on
the dumped pixels.  If any binary is missing the whole module skips cleanly.
Set XWPE_BIN to point at the xwpe binary (defaults to ../../xwpe).

Every process of the suite (the X server, the compositor, each editor, each
xdotool call) is started and ended by the owner in tests/gui_owner.py, as in
the X11 suite: the X server takes a free display number by itself, the
compositor's socket lives in a folder the owner made, an editor gets a
whitelisted environment and only this suite's display and socket, each wait
is for an event, and an editor a failed row leaves behind is ended and
reported as an error of that row.  A row asks for the display by
display_name(), never by a constant.

What a row starts from is owned by tests/display_state.py: the X server
stays for the session, and weston is born with each row and ended with it,
so nothing inside the compositor (its output size, its pointer mapping, its
keyboard state) is ever inherited from the row before.  Every synthetic key
and pointer event of the session helpers goes through the owner's door.
"""
import contextlib
import os
import pty
import subprocess
import sys
import time

import pytest

TESTS_DIR = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
if TESTS_DIR not in sys.path:
    sys.path.insert(0, TESTS_DIR)

import gui_owner as owner_api  # noqa: E402
import host_tools  # noqa: E402
import procinfo  # noqa: E402
from gui_owner import gui_owner, trace_text, wait_for  # noqa: E402,F401  (the fixture)
from gui_owner import PreviousRowLeft  # noqa: E402,F401  (rows import it from here)
from display_state import DisplayState, Door  # noqa: E402

REQUIRED_BINS = ["Xvfb", "xdotool", "weston"]
# The tools the layer cannot use, each with its reason (the machine has none,
# the tool farm does not give it, it does not run).
_MISSING = host_tools.layer_unmet("Wayland GUI layer", REQUIRED_BINS)
try:
    import PIL  # noqa: F401
except ImportError:
    _MISSING.append("python3-pil (Pillow)")
# weston needs its x11-backend (to get input from Xvfb) and kiosk-shell (to
# fullscreen the app at (0,0) for exact click coords).  If either module is
# absent the compositor can't give the suite what it needs -> skip cleanly.
import glob as _glob


def _weston_has(module):
    """True if weston ships `module` in a standard (non-recursive) location.
    Bounded globs only -- a recursive /usr/lib/** walk is pathologically slow."""
    if host_tools.layer_reason("weston") is not None:
        return False
    for pat in ("/usr/lib/*/libweston-*/" + module,   # libweston-15 multiarch dir
                "/usr/lib/libweston-*/" + module,
                "/usr/lib/*/weston/" + module,         # Debian multiarch weston dir
                "/usr/lib/weston/" + module):
        if _glob.glob(pat):
            return True
    return False


if host_tools.layer_reason("weston") is None:
    if not _weston_has("x11-backend.so"):
        _MISSING.append("weston x11-backend.so")
    if not _weston_has("kiosk-shell.so"):
        _MISSING.append("weston kiosk-shell.so")


def pytest_collection_modifyitems(config, items):
    if not _MISSING:
        return
    # A job that installed one of the missing tools has a broken image: the
    # layer fails the session instead of skipping whole and reading as green.
    host_tools.fail_the_session_on_expected("Wayland GUI layer", _MISSING)
    here = os.path.dirname(os.path.abspath(__file__))
    skip = pytest.mark.skip(
        reason="Wayland GUI test dependencies missing: " + ", ".join(_MISSING))
    for item in items:
        if str(getattr(item, "fspath", "")).startswith(here):
            item.add_marker(skip)


HERE = os.path.dirname(os.path.abspath(__file__))
XWPE_BIN = os.environ.get("XWPE_BIN") or os.path.normpath(os.path.join(HERE, "..", "..", "xwpe"))
# The size of the X server's screen and of weston's output window.
SCREEN = owner_api.SCREEN
WL_WIDTH, WL_HEIGHT = int(owner_api.WL_WIDTH), int(owner_api.WL_HEIGHT)

# Deadlines, in seconds before XWPE_TEST_WAIT_SCALE, of the events the
# fixtures wait for.  Each is how long a loaded host may need, not how long
# the event takes: a wait ends the moment its event happens.
WINDOW_S = 20.0
TOOL_S = 30.0
KEYBOARD_BACK_S = 10.0          # wl-copy's window closes in some milliseconds
DUMP_STOP_S = 10.0
# xdotool's pause between two typed keys (milliseconds) when a row types for
# a seed: short, because the row waits on the editor's word, not on a time.
TYPE_NOW_DELAY_MS = "5"
# The grain of the painted-frame settle: one read of the frame per turn.
FRAME_POLL_S = 0.1

import hashlib

# A loaded CI runner is slower; stretch every settle without slowing local runs.
_WAIT_SCALE = owner_api.wait_scale()
_real_sleep = time.sleep


def _sleep(seconds):
    _real_sleep(seconds * _WAIT_SCALE)


# The compositor of this run (a WaylandDisplay of the owner) and the id of the
# row that last started an editor: served by the xserver fixture once the
# servers are up, and by serve_display() alone.
_SERVED = {"display": None, "row": None}

# The door of the row's cycle, by the compositor the cycle started for the
# row.  A row that serves a compositor of its own (it ends its weston itself)
# has none, and gets a door of its own in _door_of.
_ROW_DOORS = {}


@contextlib.contextmanager
def serve_display(compositor):
    """Serve @compositor to the rows that ask for it, and put the one served
    before it back when the caller is done.

    A restore and not a clear: the suite's compositor is served by a session
    fixture, and a module whose rows end their own weston serves a compositor
    of their own from a fixture of the same name.  That fixture shadows the
    session's one without running it again, so a row of that module that
    cleared the record left every later row of the session asking a display
    nobody serves."""
    before = _SERVED["display"]
    _SERVED["display"] = compositor
    try:
        yield compositor
    finally:
        _SERVED["display"] = before


def _served_display():
    """The compositor this run started, or an error naming what is missing."""
    served = _SERVED["display"]
    if served is None:
        raise RuntimeError("no Wayland display yet: ask for it from a row "
                           "that uses the xserver or xwpe fixture")
    return served


def display_name():
    """The X display this suite's weston runs on: the same accessor the X11
    suite has, so a module both suites run reads its display one way.  The
    X server picks its own number, so there is no constant to import."""
    return _served_display().x_display.name


def xtool_env():
    """The environment for a short tool a row runs: the whitelist, pointed at
    this run's X display and compositor.  Never a copy of the machine's."""
    return owner_api.tool_env(_served_display())


def _frame_digest(path):
    """Content hash of the current XWPE_WL_DUMP frame, or None if unreadable."""
    try:
        with open(path, "rb") as fh:
            return hashlib.md5(fh.read()).digest()
    except OSError:
        return None


# When a frame that should come to rest is given up.  It costs nothing while the
# frame rests: a software compositor on a machine with other work took more than
# three seconds for a large window.
FRAME_QUIET_CAP_S = 12.0
# ... and how long a row is held whose frame never rests on purpose.
FRAME_STREAMING_CAP_S = 3.0


def wait_frame_quiet(dump, floor, quiet=0.3, streaming=False):
    """Adaptive settle: let xwpe begin reacting (the `floor`), then return once
    the painted frame has stopped changing for `quiet` seconds, up to a cap.

    This replaces a fixed post-key sleep.  On a CPU-starved CI runner xwpe paints
    late, so a flat wait samples the screen before the paint ("0 px" / "dialog
    did not appear") or fires the next key while the editor is mid-update (which
    can drive it into an unexpected state); waiting for the frame to settle makes
    the harness adapt to however long the paint actually takes, while a fast
    machine still returns promptly.  All durations scale with WAIT_SCALE.

    Raises OwnerTimeout, naming the wait, when the frame never goes quiet.
    Only a row that says it streams on purpose (@streaming, the
    XWPE_TEST_STREAMING fixture parameter: a build or a program that keeps
    printing never lets the frame rest) is let off: it asserts what it came
    to see itself."""
    _real_sleep(floor * _WAIT_SCALE)
    cap = FRAME_STREAMING_CAP_S if streaming else FRAME_QUIET_CAP_S
    try:
        wait_for(_frame_quiet_probe(dump, quiet), "the painted frame to stop changing", cap,
                 poll=FRAME_POLL_S)
    except owner_api.OwnerTimeout:
        if not streaming:
            raise


def _frame_quiet_probe(dump, quiet):
    """A predicate for the owner's waits: true once the frame at @dump has been the same for @quiet seconds."""
    quiet_reads = max(1, round(owner_api.scaled(quiet) / FRAME_POLL_S))
    seen = {"digest": _frame_digest(dump), "same": 0}

    def frame_has_settled():
        """One read of the frame; true after quiet_reads equal reads."""
        digest = _frame_digest(dump)
        seen["same"] = seen["same"] + 1 if digest == seen["digest"] else 0
        seen["digest"] = digest
        return seen["same"] >= quiet_reads

    return frame_has_settled


_FKEY_KEYCODE = {}


def _fkey_keycodes():
    """Map F1..F12 -> the live X keycode by parsing `xmodmap -pke`.

    `xdotool key F3` resolves the keysym to a keycode PLUS the modifiers to reach
    its level; on xkeyboard-config >= 2.46 that resolver (xdotool #491) adds a
    phantom Alt, so xwpe sees Alt+F3 (AF3), a different key -- the bare
    accelerator looks dead.  Even under weston's x11-backend the injection goes
    through the Xvfb keymap, so the bug applies; injecting the raw keycode skips
    the resolver and lands the true function key.  Cached after first lookup."""
    if _FKEY_KEYCODE:
        return _FKEY_KEYCODE
    out = owner_api.run_tool(["xmodmap", "-pke"], TOOL_S,
                             display=_served_display()).stdout.decode()
    for line in out.splitlines():
        parts = line.split()
        if len(parts) >= 4 and parts[0] == "keycode" and parts[2] == "=":
            sym = parts[3]
            if len(sym) >= 2 and sym[0] in "Ff" and sym[1:].isdigit():
                _FKEY_KEYCODE.setdefault(sym.upper(), parts[1])
    return _FKEY_KEYCODE


def _to_keycodes(keystroke):
    """Rewrite an xdotool keystroke so any function-key token is its keycode
    (bare 'F3' or combos like 'ctrl+F9'); other tokens pass through."""
    fk = _fkey_keycodes()
    return "+".join(fk.get(tok.upper(), tok) for tok in keystroke.split("+"))


def changed_pixels(img_a, img_b, thresh=40):
    """Number of pixels that differ by more than `thresh` (0..255 grey)."""
    from PIL import ImageChops
    diff = ImageChops.difference(img_a, img_b).convert("L")
    return diff.point(lambda p: 255 if p > thresh else 0).histogram()[255]


# The same driver helper as the X11 suite: only a failed assertion is a known
# divergence, a crash or an owner failure fails the run.
import wpe_driver  # noqa: E402
from wpe_driver import incoherence  # noqa: E402,F401  (rows import it from here)


def run_x11_module(caller_name, modname):
    """Execute the body of tests/x11/<modname>.py inside the CALLER module's
    namespace, compiled under the CALLER's filename so pytest collects its
    test_* functions HERE -- bound to this directory's native-Wayland `xwpe`
    fixture.  Zero duplication: the X11 module is the single source of truth, so
    the two suites can never drift; only the fixture (Xlib vs wl_surface)
    differs.  (Importing the X11 module instead fails: pytest keys collection
    off the function's code filename, which would still be the x11 file.)  The
    x11 dir is never put on sys.path, so the body's `from conftest import ...`
    resolves to THIS conftest at runtime."""
    caller = sys.modules[caller_name]
    x11_path = os.path.normpath(
        os.path.join(os.path.dirname(__file__), "..", "x11", modname + ".py"))
    with open(x11_path) as fh:
        src = fh.read()
    code = compile(src, caller.__file__, "exec")
    exec(code, caller.__dict__)


def _load_ppm(path):
    """Load a binary PPM (what xwpe writes via XWPE_WL_DUMP) as a Pillow RGB."""
    from PIL import Image
    with open(path, "rb") as fh:
        data = fh.read()
    assert data[:2] == b"P6", "not a P6 PPM"
    i, nums, tok = 2, [], b""
    while len(nums) < 3:
        c = data[i:i + 1]
        i += 1
        if c.isspace():
            if tok:
                nums.append(int(tok))
                tok = b""
        else:
            tok += c
    w, h, _ = nums
    return Image.frombytes("RGB", (w, h), data[i:])


class WaylandSession(wpe_driver.HisPace, procinfo.ChildAsker):
    """A native-Wayland xwpe instance under headless weston, with the same
    helper API as the X11 suite's XwpeSession (key/click/type/menu/save/
    screenshot/saved_text), so test bodies can be shared.

    ``running(name)`` finds a child of the editor by the program it is (a
    list of pids; ``owned.running()`` is the owner's bool for whether a
    process is alive).  ``exec_path`` is the PATH the editor was started
    with."""

    def __init__(self, proc, env, wid, dump, owned=None, door=None):
        self.proc = proc
        self.env = env
        if env is not None:
            self.exec_path = env.get("PATH")
        self.wid = wid          # the weston X11 window (xdotool target)
        self.dump = dump        # XWPE_WL_DUMP path (continuously refreshed PPM)
        self.owned = owned      # the owner's record of the editor
        self.door = door        # the one sender of synthetic input
        self.streaming = False  # True: the row's program prints on purpose (XWPE_TEST_STREAMING)

    def _settle(self, delay):
        """Wait for the frame to rest after an input.  A settle that runs
        out raises, unless the row declared that its program streams."""
        wait_frame_quiet(self.dump, floor=delay, streaming=self.streaming)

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

    def _key(self, k):
        self.door.key(_to_keycodes(k), window=self.wid)

    def focus(self):
        self.door.focus(self.wid)
        self.door.tool("windowactivate", self.wid)
        _sleep(0.3)

    def _keyboard_turns(self):
        """How often the editor's window has lost the keyboard and how often it got it, by its trace."""
        said = trace_text(self.ui_trace)
        return said.count("wl keyboard away"), said.count("wl keyboard here")

    def clipboard_tool(self, *argv):
        """Run wl-copy or wl-paste as another client and return its process, ended, once the editor has the keyboard
        again.

        A client may take or read the selection only while it has the keyboard, so the tool opens a window for a moment.
        wl-copy is back before the compositor has given the keyboard to the editor again, and a key pressed then goes
        nowhere: on a busy machine the first key of a row was lost.  A call that fails (this compositor has no primary
        selection) may have taken no keyboard.

        Its error output is not kept: the process wl-copy leaves behind, which holds the selection, keeps it open."""
        before, _here = self._keyboard_turns()
        done = subprocess.run(list(argv), env=self.env, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, timeout=TOOL_S)

        def back():
            away, here = self._keyboard_turns()
            return here > away and (away > before or done.returncode != 0)
        wait_for(back, "the editor to have the keyboard again after %s" % argv[0], KEYBOARD_BACK_S,
                 state_fn=lambda: "lost and got %s times, lost %d before" % (self._keyboard_turns(), before))
        return done

    def key(self, *keys, delay=0.5):
        for k in keys:
            self._note_children()
            self._key(k)
            self._settle(delay)
        return self

    def type(self, text, delay=0.4):
        self._note_children()
        self.door.type(text, window=self.wid)
        self._settle(delay)
        return self

    def type_now(self, text):
        """Type @text with no settle after it, for a caller that waits on the
        editor's own word (gui_owner.seed_text): xdotool's own pause between
        two keys is the only one."""
        self._note_children()
        self.door.type(text, window=self.wid, delay_ms=TYPE_NOW_DELAY_MS)

    def key_now(self, key):
        """Send one key with no settle after it (see type_now)."""
        self._note_children()
        self._key(key)

    _press_alone = key_now      # wpe_driver.HisPace presses with it

    def click(self, px, py, delay=0.5, button=1, hold=None):
        """Click at (px,py) with `button` (1 left, 2 middle, 3 right).  `hold`
        names a modifier key (an xdotool key name such as "alt") kept down
        for the click, so a test can drive Alt-click."""
        self._note_children()
        self.door.pointer(px, py, window=self.wid)
        _sleep(0.15)
        self.door.pointer(px + 1, py, window=self.wid)  # real motion
        _sleep(0.1)
        if hold:
            self._click_holding(hold, button)
        else:
            self.door.click(button)
        self._settle(delay)
        return self

    def _click_holding(self, modifier, button):
        """Click @button with @modifier held down for the click and let go
        of it afterwards, also when the click fails."""
        with self.door.held_key(modifier):
            _sleep(0.1)
            self.door.click(button)

    def drag(self, x1, y1, x2, y2, steps=12, delay=0.6):
        """Press button 1 at (x1,y1), move to (x2,y2) over `steps`, release.

        Drives the real Wayland pointer path (wl_pointer button PRESS ->
        motion* -> RELEASE) so the scrollbar-thumb drag (e_scroll_drag_v/h)
        runs end to end -- the mirror of the X11 suite's drag()."""
        self._note_children()
        self.door.pointer(x1, y1, window=self.wid)
        _sleep(0.15)
        with self.door.held_button(1):
            _sleep(0.1)
            self._drag_moves(x1, y1, x2, y2, steps)
            _sleep(0.1)
        self._settle(delay)
        return self

    def _drag_moves(self, x1, y1, x2, y2, steps):
        """The pointer moves of a drag, in @steps equal steps from (x1,y1)
        to (x2,y2), with the button the caller holds."""
        for i in range(1, steps + 1):
            ix = x1 + (x2 - x1) * i // steps
            iy = y1 + (y2 - y1) * i // steps
            self.door.pointer(ix, iy, window=self.wid)
            _sleep(0.03)

    def wheel(self, direction, count=3, px=512, py=300, delay=0.4):
        """Scroll the wheel `count` steps at (px,py). button 4 = up, 5 = down."""
        self._note_children()
        self.door.pointer(px, py, window=self.wid)
        _sleep(0.1)
        for _ in range(count):
            self.door.wheel(direction)
            _sleep(0.05)
        self._settle(delay)
        return self

    def menu(self, alt_letter, item, delay=0.5):
        """Open a top-level menu (Alt-<letter>) and pick an item by its key."""
        self.key("alt+" + alt_letter, delay=delay)
        self.key(item, delay=delay)
        return self

    def esc_menu(self, menu_key, item, delay=0.5):
        """Open the leftmost '#' (System) menu and pick an item by its letter.

        The '#' menu has no Alt-<letter> hotkey, so a GUI user clicks its title
        at the far left of the menu bar; do the same (kiosk-shell puts the
        surface at the window origin, so this pixel maps to the '#' cell), then
        press the item's letter.  (menu_key kept for call-site readability.)"""
        self.click(15, 8, delay=delay)      # the '#' title, far left of the bar
        self.key(item, delay=delay)
        return self

    def save(self, delay=0.6, settle=4.0, lands=True):
        """File -> Save (Alt-F, s), then wait until the file is really rewritten.

        The Wayland input path is asynchronous: under load the Alt-F/s keystrokes
        and the disk write they trigger can land a little after the fixed key
        delays.  The owner's wait (wpe_driver.await_rewrite_gui) holds until the
        file's identity changed and the editor let go of it, so a caller that reads
        saved_text() right after never observes the pre-save file.  A row that
        expects no write (a refusal, a question) passes lands=False and proves
        the key was handled by what it shows."""
        before = wpe_driver.file_identity(self.srcfile)
        self.key("alt+f", delay=delay)
        self.key("s", delay=delay)
        if lands:
            wpe_driver.await_rewrite_gui(self.proc.pid, before, self.srcfile, settle,
                                         lambda: self._save_state(before))
        return self

    def _save_state(self, before):
        """What a save that never landed left: the file's mtime against the one before the keys, its size and
        first bytes, and whether the editor was still running, so a red run says whether the editor took the
        keys (it ended or the file changed) or never saw them."""
        try:
            with open(self.srcfile) as fh:
                body = fh.read()
        except OSError as err:
            return "the file cannot be read: %s" % err
        return ("identity before %r, now %r; the file holds %d bytes, starting %r; editor running: %s"
                % (before, wpe_driver.file_identity(self.srcfile), len(body), body[:60],
                   self.proc.poll() is None))

    def saved_text(self):
        with open(self.srcfile) as fh:
            return fh.read()

    def screenshot(self):
        """The current wl_shm frame xwpe last painted, as a Pillow RGB image."""
        return _load_ppm(self.dump)


@pytest.fixture(scope="session")
def x_session(gui_owner, tmp_path_factory, request):
    """The session's display state: Xvfb, started once by the owner on a
    display number it picked itself and kept for every row, and the cycle
    each row runs on it (tests/display_state.py).

    The owner ends the server when the session ends, so a failed start
    leaves nothing running and nothing of another run, or of the desktop,
    is touched.  The compositor is not started here: it is born with each
    row (display_row)."""
    log_dir = str(tmp_path_factory.mktemp("wayland-session"))
    return DisplayState(gui_owner, request, log_dir, "wayland")


@pytest.fixture
def display_row(x_session, request):
    """The cycle of one row: what the row starts from is proven, and what it
    leaves is judged (RowDisplay: .wayland, .door, .window, .x_display).

    The platform difference with the X11 suite: there the window xdotool
    addresses is the editor's own and is born with the row; here it is
    weston's output window, which would outlive the row.  So weston is the
    row's too: its output size, pointer mapping and keyboard state cannot be
    read from outside, so none of it is inherited.  The editor is ended
    before this fixture ends the compositor, because the editor's fixture
    depends on this one and so is torn down first."""
    with x_session.row(request) as row:
        with serve_display(row.wayland):
            _ROW_DOORS[row.wayland] = row.door
            try:
                yield row
            finally:
                _ROW_DOORS.pop(row.wayland, None)


@pytest.fixture
def xserver(display_row):
    """The row's compositor (the owner's WaylandDisplay).  A module whose
    rows end their own weston shadows this fixture with one of its own."""
    return display_row.wayland


def _door_of(owner, compositor):
    """The door of the cycle that started @compositor, or a door of its own
    for a compositor a row started and serves itself."""
    door = _ROW_DOORS.get(compositor)
    if door is not None:
        return door
    return Door(owner, compositor.x_display, wayland=True)


def pytest_configure(config):
    """Refuse --reruns: a row that fails under load must fail."""
    owner_api.reject_reruns(config)
    config.addinivalue_line(
        "markers", "window_manager_xfwm4: a row of the X11 suite that needs "
        "a window manager that resizes; the compositor resizes here, so the "
        "mark changes nothing")


def _require_clean_compositor(owner):
    """Check no editor of the row before is still running when a row starts
    its own, and name that row when one is, instead of letting this row
    talk to the old surface by accident."""
    running = owner.running("xwpe")
    if running:
        raise PreviousRowLeft("%s left an editor running: %s"
                              % (_SERVED["row"] or "an earlier row",
                                 "; ".join(o.describe() for o in running)))


def frame_dump_path(workdir):
    """The path of the frame dump of a row started in `workdir`: a folder of
    its own beside the row's folder, under the same tmp root.

    The row's folder is the workspace: the editor is started in it, the
    assistant checkpoints it and lists what is in it.  A file the harness
    writes there is then named in the review of the row's own work, and the
    box that asks about it takes the keys the row sends next.  The dump is
    the harness's, so it stays out of the workspace."""
    folder = os.path.join(os.path.dirname(str(workdir)),
                          os.path.basename(str(workdir)) + "-frames")
    os.makedirs(folder, exist_ok=True)
    return os.path.join(folder, "frame.ppm")


def launch_editor(owner, workdir, request, args, extra_env=None,
                  detached_from_terminal=False, terminal_fd=None,
                  state_dump=False, state_pipe_bytes=None, expect_crash=None):
    """Start the native-Wayland xwpe with `args` on this run's compositor,
    in `workdir`, which is also its HOME, and return the owner's record.

    Its end is registered with the row before anything waits on it, so a row
    that fails to start it, or never sees its first frame, still ends it.
    The row's id is kept so the next row can name it if it leaves an editor
    behind.  The owner sets the window size; the frame dump goes beside the
    workspace, not into it.  With state_dump the editor's state dump is read
    by the owner (gui_owner.Editor.start); state_pipe_bytes makes its pipe
    smaller than the host's."""
    _require_clean_compositor(owner)
    _SERVED["row"] = request.node.nodeid
    if extra_env is not None:
        extra_env = owner_api.answer_silence_seam(dict(extra_env))   # the second of silence only for the rows about it
    with _skipping_a_refused_pipe_size(state_pipe_bytes):
        return owner_api.Editor.start(
            owner, XWPE_BIN, args, "wayland", _SERVED["display"], str(workdir),
            str(workdir), extra_env=extra_env, label=request.node.nodeid,
            request=request, dump=frame_dump_path(workdir),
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
    """Start a helper client (xlogo, a probe) on the X server behind this
    run's compositor, so a row can move the keyboard to another window; the
    row's end ends it, and anything it leaves is reported."""
    return owner_api.Client.start(
        owner, argv, _SERVED["display"], str(workdir), str(workdir),
        label=request.node.nodeid, request=request, backend="wayland")


def _dump_has_stopped(dump):
    """An event function: true once the frame dump is the same as it was at
    the previous poll.  It observes only the dump file: that the ended
    editor writes no more frames.  It does not observe the compositor
    dropping the surface."""
    last = [_frame_digest(dump)]

    def stopped():
        now = _frame_digest(dump)
        same = now == last[0]
        last[0] = now
        return same
    return stopped


def _wait_dump_stopped(dump):
    """Wait, after a row's editor has ended, for its frame dump to stop
    changing, so the row's last frame is the file the next row finds gone or
    rewritten, never one still being written."""
    wait_for(_dump_has_stopped(dump), "the ended editor's frame dump to stop "
             "changing", DUMP_STOP_S)


@pytest.fixture
def window_closer(xserver, gui_owner):
    """The compositor's close of the editor's window, as a function of the session: close_window(xwpe).

    No compositor of the harness closes a window, so the editor of the row connects to a proxy
    (close_proxy.py) in front of the suite's compositor, which sends xdg_toplevel.close when asked.
    A row asks for it before `xwpe`."""
    import close_proxy
    served = _served_display()
    runtime = gui_owner.make_runtime_dir()
    name = "wlclose"
    proxy = close_proxy.CloseProxy(os.path.join(runtime, name), served.socket_path())
    shown = gui_owner.register_wayland(runtime, name, served.compositor, served.x_display)
    try:
        with serve_display(shown):
            yield lambda _xwpe: proxy.close_window()
    finally:
        proxy.stop()


@pytest.fixture
def xwpe(xserver, gui_owner, tmp_path, request):
    """Launch a fresh NATIVE-WAYLAND xwpe editing a small C file; tear down after.

    The editor is started by the owner with its end registered before the
    first wait, so a row that fails to start never leaves it running, and the
    compositor must hold no editor of an earlier row when it starts."""
    assert os.path.exists(XWPE_BIN), "xwpe binary not found at %s (set XWPE_BIN)" % XWPE_BIN
    src = tmp_path / "t.c"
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
    # The launcher pins everything else: HOME is the row's folder, the
    # backend is wayland on this suite's compositor only (never the user's
    # session), the font size, the eager-server opt-out and the 1024x768
    # window size the X11 suite also forces (so centered dialogs land at the
    # same window fraction and coordinate-based pixel scans stay calibrated)
    # are set, and the frame dump is the row's frame.ppm in a folder beside
    # the workspace, where the editor's own view of its files does not reach.
    dump = frame_dump_path(tmp_path)
    param = dict(getattr(request, "param", None) or {})
    # XWPE_TEST_SOURCE: a test that needs its own program in t.c, not env.
    source = param.pop("XWPE_TEST_SOURCE", None)
    # XWPE_TEST_GATE: the language of the program's gate lines (tests/
    # program_gate.py).  The gate's folder is the row's own, known only here,
    # so the lines of the source that stand for a hold, stay or ticker are
    # filled in now; the row opens the gate through session.gate.
    # XWPE_TEST_SOURCE may be a callable that receives the gate and returns
    # the program text; this is needed for tickers whose text depends on the
    # gate's folder before fill_markers runs.
    gate_lang = param.pop("XWPE_TEST_GATE", None)
    gate = None
    if gate_lang is not None:
        import program_gate
        gate = program_gate.ProgramGate(tmp_path)
    if source is not None:
        if callable(source):
            assert gate is not None, "callable XWPE_TEST_SOURCE requires XWPE_TEST_GATE"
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
    if gate is not None:
        import program_gate
        program_gate.widen_options(tmp_path)     # the gate's line is one row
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
    # Every row has a trace, beside its folder and not in it (a row may read the
    # folder whole): clipboard_tool waits on it.
    if ui_trace is None:
        ui_trace = param.setdefault("XWPE_UI_TRACE", str(tmp_path.parent / (tmp_path.name + ".wl.trace")))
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
    # session leader with no controlling terminal (present means detached).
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
    # XWPE_TEST_STREAMING: the row's program prints on purpose, so the frame
    # never rests; the settle after an input then does not raise.
    streaming = bool(param.pop("XWPE_TEST_STREAMING", False))
    pty_master = pty_slave = None
    if on_pty:
        pty_master, pty_slave = pty.openpty()
        request.addfinalizer(lambda: os.close(pty_master))
    # Registered before the editor, so it runs after the owner has ended it
    # (and so fully reaped it): the last frame is complete before the row
    # is over.
    request.addfinalizer(lambda: _wait_dump_stopped(dump))
    door = _door_of(gui_owner, xserver)
    # XWPE_TEST_EXPECT_CRASH: as in the X11 suite's fixture.
    expect_crash = param.pop("XWPE_TEST_EXPECT_CRASH", None)
    try:
        owned = launch_editor(gui_owner, tmp_path, request, also_args + [str(src)], param,
                              detached_from_terminal=detached,
                              terminal_fd=pty_slave, state_dump=state_dump,
                              state_pipe_bytes=state_pipe_bytes,
                              expect_crash=expect_crash)
    finally:
        if pty_slave is not None:
            os.close(pty_slave)
    # Wait for the weston X window (the xdotool target) and the first frame
    # dump, then for the first paint to settle.
    wid = wait_for(lambda: door.weston_window() if os.path.exists(dump) else None,
                   "weston's window and the first frame of the editor",
                   WINDOW_S, state_fn=owned.log_text)
    wait_frame_quiet(dump, floor=0.1)
    session = WaylandSession(owned.proc, owned.env, wid, dump, owned, door)
    session.srcfile = str(src)
    session.ui_trace = ui_trace
    session.gate = gate
    session.pty_master = pty_master
    session.streaming = streaming
    session.focus()
    yield session
