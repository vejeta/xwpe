"""Graphical smoke for the macOS builds of xwpe (scenario SC-macos-28).

Standalone, like tests/test_macos_smoke.py: it prints one line per check,

      [PASS] item  -- note

and tests/harness/run.sh macos-platform macos-gui <variant> turns the lines
into a junit file for that variant.  The variant is the one argument:

    XWPE_BIN=/path/to/xwpe python3 tests/macos_gui_smoke.py libx11-compat
    XWPE_BIN=/path/to/xwpe python3 tests/macos_gui_smoke.py xquartz

XWPE_BIN names the xwpe of that build (default: ./xwpe).  The check the
scenario asks for is: a window appears, typed text and a UTF-8 line are
shown, Save writes them to disk, the menu bar opens by its Alt route, and
the editor quits with status 0.

How it drives the window, on a Mac session a user is logged in to:

  * keys go through System Events (osascript), as a user's typing does, so
    the terminal that runs the smoke needs Accessibility in System
    Settings > Privacy & Security; without it the check says SKIP and why;
  * the libx11-compat build is a window of the xwpe process itself, brought
    to the front by its pid; the XQuartz build is a window of XQuartz, found
    on $DISPLAY (or the one launchd hands out) with xwininfo, and given the
    X input focus with xdotool once XQuartz is the active application
    (XQuartz shows its windows to no accessibility client, so System Events
    cannot name them);
  * what the editor holds is read from its state dump ($XWPE_TEST_DUMP_FD,
    we_testdump.h): it is written each time the editor waits for a key, so
    every step waits for the editor to have taken its keys, never for a
    fixed time, and the text, the open dropdown and the place keys are read
    from are the editor's own;
  * what Save wrote is read from the disk.

The Alt route is pressed the way a Mac user presses Alt: Option with the
letter.  The editor is started with Borland keys (XWPE_KEYS=borland), so no
first-run question is put and F2 saves, F10 opens the menu bar.  When the
Alt route does not open the menu, the editor is still quit through F10 >
File > Quit, so its exit status is checked either way.

With MACOS_GUI_SHOTS naming a folder, a picture of the window after the
edit is left there, for the report: a PNG of the screen for libx11-compat,
an xwd dump of the X window for XQuartz.
"""
import os
import re
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
TOP = os.path.dirname(HERE)
sys.path.insert(0, HERE)
import gui_owner  # noqa: E402
from gui_owner import scaled  # noqa: E402
VARIANTS = ("libx11-compat", "xquartz")
EDIT_CHECK = "open, edit, save and quit"
# The reason a Linux host gives; it names the host, so the report may read
# the row as a declared absence.
NOT_DARWIN = "needs a Darwin host, this is %s"

OSASCRIPT = "/usr/bin/osascript"
SCREENCAPTURE = "/usr/sbin/screencapture"
XQUARTZ_BIN = "/opt/X11/bin"
XQUARTZ_APP_ID = "org.xquartz.X11"

# The file the editor opens: a UTF-8 line it must show and save unchanged.
UTF8_LINE = "Gr\u00fc\u00dfe, \u00f1and\u00fa \u2014 \u0395\u03bb\u03bb\u03ac\u03b4\u03b1"
TYPED = "smoke "
SOURCE_NAME = "smoke.txt"

# Mac virtual key codes of the keys the smoke presses.
KEY_F2 = 120
KEY_F10 = 109
KEY_ESCAPE = 53
# The letters of the menu routes: File, and Quit in it; Alt-X quits.
FILE_LETTER = "f"
QUIT_LETTER = "q"
ALT_QUIT_LETTER = "x"

# Deadlines in seconds; XWPE_TEST_WAIT_SCALE stretches them on a slow host.
WINDOW_S = 20.0
STATE_S = 8.0
SAVE_S = 6.0
QUIT_S = 10.0
POLL_S = 0.1
# The state dump's records (we_testdump.h).
DUMP_STATE = re.compile(r"^S (\d+) ctx=(\S+) top=(-?\d+)")
DUMP_LINE = re.compile(r"^L (\d+) [HS] (.*)$")
DUMP_MENU = re.compile(r"^M (\d+) ")
DUMP_END = re.compile(r"^E (\d+)$")
# xwininfo -root -tree: the editor's window and its geometry.
XWPE_WINDOW = re.compile(
    r'^\s*(0x[0-9a-f]+) .*\("xwpe" "Xwpe"\)\s+(\d+)x(\d+)\+-?\d+\+-?\d+\s+\+(-?\d+)\+(-?\d+)',
    re.M)


class SmokeFailed(Exception):
    """A step the editor did not pass; the text says which and what was seen."""


class SmokeCannotRun(Exception):
    """The host cannot drive a window (no permission, no XQuartz); the text
    says what is missing."""


def report(status, item, note=""):
    """Print one check line in the form the smoke runner reads."""
    print("  [%-4s] %s  %s" % (status, item, ("-- " + note) if note else ""),
          flush=True)


def totals(results):
    """Print the totals line the runner looks for; return the exit status."""
    counts = {status: results.count(status) for status in ("PASS", "FAIL", "SKIP")}
    print("\n" + "=" * 72)
    print("  totals: PASS=%d  FAIL=%d  SKIP=%d"
          % (counts["PASS"], counts["FAIL"], counts["SKIP"]))
    return 1 if counts["FAIL"] else 0


def wait_for(probe, what, seconds):
    """Call probe through the suite's wait owner until it returns something
    true or the deadline (stretched by the owner) passes; return the answer,
    or None when the deadline passed.  The step that needs the answer says
    what was missing, so the owner's timeout is not the failure."""
    try:
        return gui_owner.wait_for(probe, what, seconds, poll=POLL_S)
    except gui_owner.OwnerTimeout:
        return None


def wait_saved(session, want):
    """Wait until the file the editor saves to holds exactly @want; return
    whether it did.  Used after F2, so the step goes on as soon as the write
    lands and never after a fixed time."""
    def saved():
        with open(session.source, encoding="utf-8", errors="replace") as fh:
            return fh.read() == want
    return wait_for(saved, "the file to hold the saved text", SAVE_S)


def run_osascript(script):
    """Run an AppleScript; return its output, or raise SmokeCannotRun when
    System Events refuses the terminal (no Accessibility permission)."""
    done = subprocess.run([OSASCRIPT, "-e", script], capture_output=True,
                          text=True, timeout=scaled(STATE_S))
    if done.returncode != 0:
        # -1719 alone is not a refusal: it is also "Invalid index", a process
        # or window System Events does not know yet.
        if "-25211" in done.stderr or "not allowed assistive access" in done.stderr:
            raise SmokeCannotRun("System Events refused to send keys: give the "
                                 "terminal Accessibility in System Settings")
        raise SmokeFailed("osascript failed: %s" % done.stderr.strip())
    return done.stdout.strip()


def press_key_code(code, modifiers=""):
    """Press one key by its Mac key code, as the keyboard does."""
    using = " using {%s}" % modifiers if modifiers else ""
    run_osascript('tell application "System Events" to key code %d%s'
                  % (code, using))


def type_text(text, modifiers=""):
    """Type text through System Events, as the user's keyboard does."""
    using = " using {%s}" % modifiers if modifiers else ""
    run_osascript('tell application "System Events" to keystroke "%s"%s'
                  % (text.replace("\\", "\\\\").replace('"', '\\"'), using))


def dump_escape(text):
    """@text the way the state dump writes it: bytes outside printable
    ASCII, and the backslash, as \\xHH."""
    out = []
    for byte in text.encode("utf-8"):
        if 0x20 <= byte <= 0x7e and byte != 0x5c:
            out.append(chr(byte))
        else:
            out.append("\\x%02x" % byte)
    return "".join(out)


class EditorState:
    """The last complete record of the editor's state dump."""

    def __init__(self, ctx, top, lines, menu_open):
        self.ctx = ctx
        self.top = top
        self.lines = lines
        self.menu_open = menu_open

    @classmethod
    def read(cls, path):
        """The last complete dump in the file at @path, or None."""
        try:
            with open(path, encoding="ascii", errors="replace") as fh:
                text = fh.read()
        except OSError:
            return None
        record, last = [], None
        for line in text.splitlines():
            if DUMP_STATE.match(line):
                record = [line]
            elif record:
                record.append(line)
                if DUMP_END.match(line):
                    last = record
                    record = []
        return cls.parse(last) if last else None

    @classmethod
    def parse(cls, record):
        """An EditorState from one S ... E record."""
        head = DUMP_STATE.match(record[0])
        top = int(head.group(3))
        lines = [m.group(2) for m in map(DUMP_LINE.match, record[1:])
                 if m and int(m.group(1)) == top]
        menu_open = any(DUMP_MENU.match(line) for line in record[1:])
        return cls(head.group(2), top, lines, menu_open)

    def first_line(self):
        """The top window's first line, as the dump writes it."""
        return self.lines[0] if self.lines else ""


class Session:
    """One xwpe of a variant, started in a folder of its own."""

    def __init__(self, variant, binary):
        self.variant = variant
        self.binary = binary
        self.folder = tempfile.mkdtemp(prefix="xwpe-gui-smoke-")
        self.source = os.path.join(self.folder, SOURCE_NAME)
        self.dump_path = os.path.join(self.folder, "state.dump")
        self.display = None
        self.proc = None
        self.window = None

    def start(self):
        """Write the file, start the editor on it, and wait for its window."""
        with open(self.source, "w", encoding="utf-8") as fh:
            fh.write(UTF8_LINE + "\n")
        home = os.path.join(self.folder, "home")
        os.mkdir(home)
        if self.variant == "xquartz":
            self.display = xquartz_display()
        env = self.editor_env(home)
        dump_fd = os.open(self.dump_path, os.O_WRONLY | os.O_CREAT | os.O_APPEND, 0o600)
        env["XWPE_TEST_DUMP_FD"] = str(dump_fd)
        with open(os.path.join(self.folder, "editor.log"), "wb") as log:
            self.proc = subprocess.Popen([self.binary, self.source], env=env,
                                         cwd=self.folder, stdout=log,
                                         stderr=subprocess.STDOUT,
                                         stdin=subprocess.DEVNULL,
                                         pass_fds=(dump_fd,))
        os.close(dump_fd)
        self.window = wait_for(self.find_window, "the editor's window", WINDOW_S)
        if not self.window:
            raise SmokeFailed("no window appeared (editor %s)" % self.exit_word())
        self.wait_state(lambda s: s.ctx == "edit", "the editor to wait for keys")

    def editor_env(self, home):
        """The editor's environment: its own HOME, Borland keys, no language
        server, the data files beside the binary, and the display of the
        variant (none for libx11-compat, which opens a Mac window)."""
        env = dict(os.environ)
        env.update({"HOME": home, "XWPE_KEYS": "borland",
                    "XWPE_LSP_NO_EAGER": "1",
                    "XWPE_LIB": os.path.dirname(os.path.abspath(self.binary))})
        env.pop("XWPE_BACKEND", None)
        if self.display:
            env["DISPLAY"] = self.display
        else:
            env.pop("DISPLAY", None)
        return env

    def exit_word(self):
        """The editor's state in words, for a failure line."""
        code = self.proc.poll() if self.proc else None
        return "still running" if code is None else "ended with status %d" % code

    def find_window(self):
        """The editor's window: its X id for XQuartz, its place on the
        screen in points (x, y, w, h) for libx11-compat; None while there
        is none."""
        if self.proc.poll() is not None:
            return None
        if self.variant == "xquartz":
            return xquartz_window(self.display)
        return shim_window(self.proc.pid)

    def focus(self):
        """Bring the editor's window to the front so keys go to it."""
        if self.variant == "xquartz":
            # By process, not "activate": after XQuartz updates itself the
            # application id names the new bundle, and activating it leaves
            # the X server that is still running behind the terminal.
            run_osascript('tell application "System Events" to set frontmost of '
                          '(first process whose bundle identifier is "%s") to true'
                          % XQUARTZ_APP_ID)
            x_focus(self.display, self.window)
        else:
            run_osascript('tell application "System Events" to set frontmost of '
                          '(first process whose unix id is %d) to true' % self.proc.pid)

    def state(self):
        """The editor's last complete state, or None."""
        return EditorState.read(self.dump_path)

    def wait_state(self, holds, what, seconds=STATE_S):
        """Wait for a state that @holds; return it, or fail naming @what."""
        found = wait_for(lambda: self.matching_state(holds), what, seconds)
        if not found:
            last = self.state()
            raise SmokeFailed("waited for %s; last state ctx=%s line 1=%r (editor %s)"
                              % (what, last.ctx if last else "none",
                                 last.first_line() if last else "",
                                 self.exit_word()))
        return found

    def matching_state(self, holds):
        """The editor's state when it @holds, else None."""
        current = self.state()
        return current if current is not None and holds(current) else None

    def shoot(self):
        """Leave a screenshot of the window in MACOS_GUI_SHOTS, when named."""
        shots = os.environ.get("MACOS_GUI_SHOTS")
        if not shots or not self.window:
            return
        os.makedirs(shots, exist_ok=True)
        if self.variant == "xquartz":
            path = os.path.join(shots, "macos-gui-%s.xwd" % self.variant)
            subprocess.run([os.path.join(XQUARTZ_BIN, "xwd"), "-id", self.window,
                            "-out", path],
                           env=dict(os.environ, DISPLAY=self.display),
                           capture_output=True, timeout=scaled(STATE_S))
            return
        x, y, w, h = self.window
        path = os.path.join(shots, "macos-gui-%s.png" % self.variant)
        subprocess.run([SCREENCAPTURE, "-x", "-R%d,%d,%d,%d" % (x, y, w, h), path],
                       capture_output=True, timeout=scaled(STATE_S))

    def end(self):
        """End the editor if it still runs (its own pid only) and remove the
        folder."""
        if self.proc is not None and self.proc.poll() is None:
            self.proc.terminate()
            try:
                self.proc.wait(timeout=scaled(QUIT_S))
            except subprocess.TimeoutExpired:
                self.proc.kill()
                self.proc.wait()
        shutil.rmtree(self.folder, ignore_errors=True)


def xquartz_display():
    """The X display XQuartz serves: $DISPLAY, or the one launchd hands out;
    SmokeCannotRun when XQuartz is not installed."""
    if not os.access(os.path.join(XQUARTZ_BIN, "xwininfo"), os.X_OK):
        raise SmokeCannotRun("XQuartz is not installed (%s/xwininfo)" % XQUARTZ_BIN)
    display = os.environ.get("DISPLAY")
    if not display:
        display = subprocess.run(["launchctl", "getenv", "DISPLAY"],
                                 capture_output=True, text=True,
                                 timeout=scaled(STATE_S)).stdout.strip()
    if not display:
        raise SmokeCannotRun("no X display: XQuartz's launchd socket is not set")
    return display


def xquartz_window(display):
    """The X id of the editor's window on @display, or None."""
    done = subprocess.run([os.path.join(XQUARTZ_BIN, "xwininfo"), "-root", "-tree"],
                          env=dict(os.environ, DISPLAY=display),
                          capture_output=True, text=True, timeout=scaled(STATE_S))
    found = XWPE_WINDOW.search(done.stdout)
    return found.group(1) if found else None


def x_focus(display, window):
    """Give @window the X input focus (xdotool), where XQuartz then sends
    the keys typed while it is the active application."""
    xdotool = shutil.which("xdotool")
    if not xdotool:
        raise SmokeCannotRun("xdotool is not installed (brew install xdotool); "
                             "it gives the XQuartz window the keyboard")
    subprocess.run([xdotool, "windowfocus", "--sync", window], check=True,
                   env=dict(os.environ, DISPLAY=display),
                   capture_output=True, timeout=scaled(STATE_S))


def shim_window(pid):
    """The first window of process @pid as (x, y, w, h) in points, or None,
    also while System Events does not list the process yet (a slow start,
    such as a sanitizer build's)."""
    answer = run_osascript(
        'tell application "System Events"\n'
        ' if not (exists (first process whose unix id is %d)) then return ""\n'
        ' tell (first process whose unix id is %d)\n'
        '  if (count of windows) is 0 then return ""\n'
        '  set {x, y} to position of window 1\n'
        '  set {w, h} to size of window 1\n'
        '  return (x as text) & "," & (y as text) & "," & (w as text) & "," & (h as text)\n'
        ' end tell\n'
        'end tell' % (pid, pid))
    if not answer:
        return None
    return tuple(int(float(v)) for v in answer.split(","))


def step_type(session):
    """Type text at the start of the file; the editor's first line must
    then hold it, before the UTF-8 line it opened with."""
    want = dump_escape(TYPED + UTF8_LINE)
    type_text(TYPED)
    session.wait_state(lambda s: s.first_line() == want,
                       "line 1 to read %r" % (TYPED + UTF8_LINE))
    return "typed text and the UTF-8 line are in the window"


def step_save(session):
    """Press F2; the file on disk must then hold what the window holds."""
    want = TYPED + UTF8_LINE + "\n"
    press_key_code(KEY_F2)
    if not wait_saved(session, want):
        with open(session.source, encoding="utf-8", errors="replace") as fh:
            raise SmokeFailed("F2 did not save: the file holds %r" % fh.read())
    return "F2 saved it to disk"


def dump_unescape(text):
    """The text the state dump wrote as @text, back to a str."""
    raw = bytearray()
    i = 0
    while i < len(text):
        if text.startswith("\\x", i) and i + 4 <= len(text):
            raw.append(int(text[i + 2:i + 4], 16))
            i += 4
        else:
            raw.append(ord(text[i]))
            i += 1
    return raw.decode("utf-8", errors="replace")


def step_alt_menu(session):
    """Press Option-F, the Alt route to the File menu.  Return whether the
    editor then reads keys in the menu, and what the key did when it did
    not (the text it put in the window, if any)."""
    before = session.state().first_line()
    type_text(FILE_LETTER, "option down")
    opened = wait_for(lambda: session.matching_state(lambda s: s.ctx == "menu"),
                      "Option-F to open the File menu", STATE_S)
    if opened:
        press_key_code(KEY_ESCAPE)
        press_key_code(KEY_ESCAPE)
        session.wait_state(lambda s: s.ctx == "edit", "Escape to close the menu")
        return True, "Option-F opened the File menu"
    after = session.state().first_line()
    if after == before:
        return False, "Option-F (the Alt route) did nothing"
    resave(session, dump_unescape(after))
    return False, "Option-F (the Alt route) typed %r instead of opening the menu" \
        % inserted_text(dump_unescape(before), dump_unescape(after))


def inserted_text(before, after):
    """What was put into the line @before to make it @after."""
    common = 0
    while common < min(len(before), len(after)) and before[common] == after[common]:
        common += 1
    return after[common:common + len(after) - len(before)]


def resave(session, first_line):
    """Save again what a key that should not type put in the window, so the
    quit that follows meets no question about unsaved changes."""
    want = first_line + "\n"
    press_key_code(KEY_F2)
    if not wait_saved(session, want):
        raise SmokeFailed("F2 did not save the text Option-F typed")


def step_quit(session, alt_works):
    """Quit by Alt-X when the Alt route works, else by F10 > File > Quit;
    the editor must end with status 0."""
    if alt_works:
        type_text(ALT_QUIT_LETTER, "option down")
        route = "Alt-X"
    else:
        press_key_code(KEY_F10)
        session.wait_state(lambda s: s.ctx == "menu", "F10 to open the menu bar")
        type_text(FILE_LETTER)
        session.wait_state(lambda s: s.menu_open, "F to open the File menu")
        type_text(QUIT_LETTER)
        route = "F10 > File > Quit"
    try:
        code = session.proc.wait(timeout=scaled(QUIT_S))
    except subprocess.TimeoutExpired:
        raise SmokeFailed("%s did not end the editor" % route)
    if code != 0:
        raise SmokeFailed("%s ended the editor with status %d" % (route, code))
    return "%s quit with status 0" % route


def drive(session):
    """Run every step on a started editor; return the notes of the steps
    and whether the Alt route opened the menu."""
    session.focus()
    notes = [step_type(session)]
    session.shoot()
    notes.append(step_save(session))
    alt_works, alt_note = step_alt_menu(session)
    notes.append(alt_note)
    notes.append(step_quit(session, alt_works))
    return notes, alt_works


def run(variant):
    """The checks of one variant; the list of their statuses."""
    if os.uname().sysname != "Darwin":
        report("SKIP", EDIT_CHECK, NOT_DARWIN % os.uname().sysname)
        return ["SKIP"]
    binary = os.environ.get("XWPE_BIN") or os.path.join(TOP, "xwpe")
    if not os.access(binary, os.X_OK):
        report("FAIL", EDIT_CHECK, "no xwpe for %s at %s" % (variant, binary))
        return ["FAIL"]
    session = Session(variant, binary)
    try:
        session.start()
        notes, alt_works = drive(session)
    except SmokeCannotRun as why:
        report("SKIP", EDIT_CHECK, str(why))
        return ["SKIP"]
    except SmokeFailed as why:
        report("FAIL", EDIT_CHECK, str(why))
        return ["FAIL"]
    finally:
        session.end()
    if alt_works:
        report("PASS", EDIT_CHECK, "; ".join(notes))
        return ["PASS"]
    report("FAIL", EDIT_CHECK, "; ".join(notes))
    return ["FAIL"]


def main(argv):
    if len(argv) != 2 or argv[1] not in VARIANTS:
        sys.stderr.write("usage: macos_gui_smoke.py %s\n" % "|".join(VARIANTS))
        return 2
    return totals(run(argv[1]))


if __name__ == "__main__":
    sys.exit(main(sys.argv))
