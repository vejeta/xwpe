"""The edit model's session on the graphical editor (X11 and Wayland).

``oracle.EditSession`` starts ``wpe`` on a pty, sends the keys a terminal
sends and reads the editor's dump (``we_testdump.c``) and the pyte screen.
The graphical editor writes the same dump to the same kind of pipe, whatever
the display (the dump wraps the key reader every display installs), so the
model, the walk, the comparison and the classes are the ones of the terminal
rows.  What changes is only the two ends of the session:

* the keys: the model speaks in the bytes a terminal sends, and
  ``gui_key`` turns each one into the key a user presses on the keyboard
  (an xdotool key name, or the text to type);
* the screen: a graphical window has no cell grid a test can read without a
  screenshot, so ``display()`` is empty and ``has_screen`` is False.  The
  walk then leaves out what only the screen says (the status row, the box
  over the window, the visible rows).  Everything the dump says (the text,
  the cursor, the marks, the modes, the undo depth, the breakpoints, the
  clipboard) is compared as in the terminal rows.

The editor itself is started by the ``xwpe`` fixture of tests/x11 or
tests/wayland (the owner, tests/gui_owner.py): ``row_params`` is the
parameter that fixture takes to start it on a row's file and options.
"""
import os
import re

from .oracle import (ANSWER_TIMEOUT_S, CTX_WAIT, ESC, START_TIMEOUT_S,  # noqa: I001
                     ChannelMiscount, ChannelTimeout, Dump)

import gui_owner  # noqa: E402  (oracle puts tests/ on the path)

# The CSI sequences a terminal sends: the key each final letter is, and for a
# sequence that ends in ~ the key each number is.
CSI_FINAL = {"A": "Up", "B": "Down", "C": "Right", "D": "Left",
             "H": "Home", "F": "End", "Q": "F2"}
CSI_TILDE = {"1": "Home", "2": "Insert", "3": "Delete", "4": "End",
             "5": "Prior", "6": "Next",
             "11": "F1", "12": "F2", "13": "F3", "14": "F4", "15": "F5",
             "17": "F6", "18": "F7", "19": "F8", "20": "F9", "21": "F10",
             "23": "F11", "24": "F12"}
SS3_FINAL = {"P": "F1", "Q": "F2", "R": "F3", "S": "F4"}
# The modifier number of a CSI sequence is 1 + these bits.
MOD_SHIFT, MOD_ALT, MOD_CTRL = 1, 2, 4
CSI = re.compile(r"^\x1b\[(\d*)(?:;(\d+))?([A-Za-z~])$")
SS3 = re.compile(r"^\x1bO([PQRS])$")
# How long a key may stay uncounted before the session wakes the editor with
# a key of no effect (see _press_and_wait), and the key it wakes it with.
NUDGE_AFTER_S = 2.0
NUDGE_KEY = "shift"
BACKEND_X11 = "x11"
# The finding every nudge is an instance of (FINDINGS-open.md).
STRANDED_FINDING = "X11-KEY-STRANDED"
# The terminal grid that gives the file's window the view a graphical window
# has: the editor's window is two thirds of the rows (measured: 30 rows give
# a view ending at row 20, 45 give 30, 24 give 16, 40 give 26) and as wide as
# the terminal (view column = columns - 1).
VIEW_ROWS_NUM, VIEW_ROWS_DEN = 2, 3


def terminal_size_of_view(view):
    """(columns, rows) of the terminal whose first dump holds the file's
    window at @view, the (cy, cx, ay, ax, ey, ex) of a graphical window's
    first dump."""
    ey, ex = view[4], view[5]
    rows = -(-ey * VIEW_ROWS_DEN // VIEW_ROWS_NUM)       # ceiling
    return ex + 1, rows
PLAIN_KEYS = {"\r": "Return", "\t": "Tab", "\x7f": "BackSpace", ESC: "Escape"}
FIRST_PRINTABLE = 0x20
CTRL_LETTER_BASE = ord("@")
LAST_CTRL_LETTER = 0x1a


class UntranslatedKey(ValueError):
    """The terminal key has no keyboard key in the table: a hole in
    ``gui_key``, never an editor finding."""


def _with_modifiers(name, bits):
    """The xdotool key ``name`` with the modifiers of ``bits``."""
    mods = []
    if bits & MOD_CTRL:
        mods.append("ctrl")
    if bits & MOD_SHIFT:
        mods.append("shift")
    if bits & MOD_ALT:
        mods.append("alt")
    return "+".join(mods + [name])


def _csi_key(key):
    """(key name, modifier bits) of a CSI sequence, or None."""
    m = CSI.match(key)
    if m is None:
        return None
    number, mod, final = m.groups()
    bits = int(mod) - 1 if mod else 0
    if final == "~":
        name = CSI_TILDE.get(number)
    else:
        name = CSI_FINAL.get(final)
    if name is None:
        return None
    return name, bits


def _plain_key(key):
    """The xdotool key of one byte a terminal sends, or None for a byte that
    is text."""
    if key in PLAIN_KEYS:
        return PLAIN_KEYS[key]
    if len(key) == 1 and 0 < ord(key) <= LAST_CTRL_LETTER:
        return "ctrl+" + chr(ord(key) + CTRL_LETTER_BASE).lower()
    return None


def _alt_key(key):
    """The xdotool key of Esc followed by what Alt adds it to, or None."""
    rest = key[1:]
    if not key.startswith(ESC) or not rest:
        return None
    inner = _csi_key(rest)
    if inner is not None:
        return _with_modifiers(inner[0], inner[1] | MOD_ALT)
    plain = _plain_key(rest)
    if plain is not None and rest != ESC:
        return "alt+" + plain
    if len(rest) == 1:
        return "alt+" + rest
    return None


def gui_key(key):
    """("key", xdotool key) or ("text", text) for one key of the model.

    What the model's tables write as the bytes of a terminal (Esc then a
    letter for Alt, ``\\x1b[1;5D`` for Ctrl-Left, ``\\x14`` for Ctrl-T) is the
    key a user presses on a keyboard: Alt-letter, Ctrl-Left, Ctrl-T.  A
    character is typed as text.  Raises UntranslatedKey for a key the table
    does not know, so a hole is a failure of the adapter, not a finding."""
    ss3 = SS3.match(key)
    if ss3:
        return "key", SS3_FINAL[ss3.group(1)]
    csi = _csi_key(key)
    if csi is not None:
        return "key", _with_modifiers(csi[0], csi[1])
    if key == ESC:
        return "key", "Escape"
    alt = _alt_key(key)
    if alt is not None:
        return "key", alt
    plain = _plain_key(key)
    if plain is not None:
        return "key", plain
    if len(key) == 1 and ord(key) >= FIRST_PRINTABLE and key != "\x7f":
        return "text", key
    raise UntranslatedKey(repr(key))


def row_params(row, seed_bytes):
    """The ``xwpe`` fixture's parameter that starts the editor on @row: the
    row's file (as the terminal rows' ``EditSession`` seeds it), its options
    file, its file mode, and the trace."""
    # XWPE_KEYS is removed as the terminal session removes it: the owner runs
    # the Borland keys by default, which would override the row's xwperc and
    # run every "cua" row as Borland.
    param = {
        "XWPE_KEYS": None,
        "XWPE_TEST_SOURCE": seed_bytes,
        "XWPE_TEST_FILE": row.filename,
        "XWPE_TEST_XWPERC": row.xwperc(),
        "XWPE_TEST_STATE_DUMP": True,
        "XWPE_TEST_UI_TRACE": True,
    }
    if row.file_mode is not None:
        param["XWPE_TEST_FILE_MODE"] = row.file_mode
    return param


def golden_params(script):
    """The ``xwpe`` fixture's parameter that starts the editor on a golden
    script's file and options."""
    return {
        "XWPE_KEYS": None,
        "XWPE_TEST_SOURCE": script.seed,
        "XWPE_TEST_FILE": script.filename,
        "XWPE_TEST_XWPERC": script.rc,
        "XWPE_TEST_STATE_DUMP": True,
        "XWPE_TEST_UI_TRACE": True,
    }


# The fields of a window's W line that say where the window is on the
# display (its place and size in cells, its name as the editor was given
# it): a golden recorded on a terminal and a replay on a graphical window
# differ in them and in nothing the user sees of the text.
DISPLAY_FIELDS = ("view=",)


def without_display_fields(lines, filename):
    """@lines (the W and L lines of one window) with the fields of
    DISPLAY_FIELDS left out and the window's name as @filename."""
    out = []
    for line in lines:
        if line.startswith("W "):
            fields = line.split(" ")
            fields[2] = filename
            line = " ".join(f for f in fields if not f.startswith(DISPLAY_FIELDS))
        out.append(line)
    return out


def replay_golden(session, script, held=None):
    """Press a golden script's keys on the graphical editor: [(label, lines)]
    in the golden's own form, where ``lines`` are the W and L lines of the
    file's window after each action (and before the first).  The keys the
    X11 editor held (see GuiEditSession._press_and_wait) are added to the
    list @held when one is given."""
    from . import golden, keymap
    ses = GuiEditSession(session, script.filename)
    # the name the editor gives the window: as it was started with the file
    path = ses.last.win.name
    steps = [("start", golden.window_lines(ses.last, path))]
    for name, arg in script.actions:
        d = ses.send(keymap.keys_for(keymap.STYLE_OLD, name, arg))
        label = name if arg is None else "type %r" % arg
        steps.append((label, golden.window_lines(d, path)))
    if held is not None:
        held.extend(ses.nudged)
    return steps


class GuiEditSession:
    """The ``EditSession`` interface over a started graphical editor.

    @session is the fixture's ``XwpeSession`` or ``WaylandSession`` (both
    have ``key_now`` and ``type_now`` and the owner's record in ``owned``).
    Every answer is a whole dump, taken from the owner's pipe reader; no
    wait is for a time."""

    has_screen = False

    def __init__(self, session, filename):
        self.session = session
        self.filename = filename
        self.workdir = os.path.dirname(session.srcfile)
        self.path = os.path.join(self.workdir, filename)
        self.state = session.owned.state
        self.state.keep_whole()
        self.keys_sent = 0
        self.backend = getattr(session.owned, "backend", None)
        self.nudged = []          # (key number, key) the editor held: see _press_and_wait
        self.says = 0             # status lines the editor said since send() began
        self.answers_ms = []
        self.trace_offset = 0
        self.last = self._wait_for(0, START_TIMEOUT_S)
        # where the file's window is on the display, as the editor first says
        # it: the terminal grid with the same view is the twin's grid
        self.start_view = self.last.win.view if self.last.win is not None else None

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        return False        # the fixture ends the editor with its row

    # -- reading -----------------------------------------------------------
    def _take_answer(self, seq):
        """The first whole dump counting @seq keys that is an answer."""
        self.state.pump()
        while self.state.whole:
            d = Dump(self.state.whole.pop(0))
            self.says += d.says
            if d.seq > seq:
                raise ChannelMiscount("the editor counted %d keys, %d were sent"
                                      % (d.seq, seq))
            if d.seq == seq and d.ctx != CTX_WAIT:
                return d
        return None

    def _wait_for(self, seq, timeout):
        """Wait on the editor's dump pipe until the dump for @seq."""
        found = []

        def answered():
            d = self._take_answer(seq)
            if d is not None:
                found.append(d)
            return bool(found)

        try:
            gui_owner.wait_for(answered, "the editor's dump for key %d" % seq, timeout,
                               state_fn=lambda: "the editor counted %d keys in %d dumps"
                               % (self.state.keys, self.state.dumps))
        except gui_owner.OwnerTimeout as error:
            raise ChannelTimeout("no answer for key %d within %.0f s: %s"
                                 % (seq, timeout, error)) from error
        return found[0]

    # -- writing -----------------------------------------------------------
    def _press(self, key):
        """Deliver one key of the model as the keyboard key it stands for."""
        kind, value = gui_key(key)
        if kind == "text":
            self.session.type_now(value)
        else:
            self.session.key_now(value)

    def _press_and_wait(self, key, timeout):
        """Press @key and wait for the dump that counts it.

        X11-KEY-STRANDED (a product defect, FINDINGS-open.md): the X11 key
        reader flushes after it has looked for events, and the flush can read
        a key into Xlib's own queue; the editor then sleeps on a socket with
        nothing left, holding the key until another event arrives.  About
        one shifted letter in twenty.  The editor has the key and gives
        nothing back: no dump, no change of its count.

        So that the walk can go on, on X11 only, the session wakes the editor
        with a press of the Shift key alone (read and ignored) and lists the
        key in ``nudged``.  Every user of ``nudged`` ends its row as an
        incoherence that names the finding (``X11-KEY-STRANDED``), and the
        row of tests/x11/test_edit_model.py that types uppercase letters
        without help is strict, so the day the editor is fixed that row
        fails and this wake-up is removed.  On Wayland a held key is the
        editor's own timeout and raises ChannelTimeout, like on a terminal."""
        self._press(key)
        self.keys_sent += 1
        try:
            return self._wait_for(self.keys_sent, NUDGE_AFTER_S)
        except ChannelTimeout:
            if self.backend != BACKEND_X11:
                raise
            self.nudged.append((self.keys_sent, key))
        self.session.key_now(NUDGE_KEY)
        return self._wait_for(self.keys_sent, timeout)

    def send(self, keys, timeout=ANSWER_TIMEOUT_S):
        """Press @keys (a list, one entry per key) and return the dump that
        answers the last of them.  ``says`` is how many status lines the
        editor said while it took them."""
        if isinstance(keys, str):
            keys = [keys]
        self.says = 0
        for key in keys:
            self.last = self._press_and_wait(key, timeout)
        return self.last

    # -- what else there is to read ------------------------------------------
    def display(self):
        """No text screen: see the module's text."""
        return []

    def disk(self, name=None):
        path = self.path if name is None else os.path.join(self.workdir, name)
        try:
            with open(path, "rb") as fh:
                return fh.read()
        except OSError:
            return None

    def trace_since_last(self):
        """The trace lines the editor wrote since the previous call."""
        trace = getattr(self.session, "ui_trace", None)
        if not trace:
            return []
        try:
            with open(trace, "rb") as fh:
                fh.seek(self.trace_offset)
                data = fh.read()
        except OSError:
            return []
        self.trace_offset += len(data)
        return data.decode("utf-8", "replace").splitlines()

    def alive(self):
        return self.session.proc.poll() is None
