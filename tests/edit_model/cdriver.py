#!/usr/bin/env python3
"""The line layer of the editor, the buffer owner, against a small model of it.

``tests/edit_driver.c`` is the owner (``we_buffer.c``) behind a line-by-line
protocol: no terminal, no editor, thousands of operations a second.  This
module starts it, runs seeded walks of owner operations on it and on
``OwnerModel`` side by side, and reports every difference in the rows and
their line ends, the breakpoint rows, the block marks and the undo depths.

The model is written from the compatibility chapter's account of the owner
(marks move with their lines, a breakpoint stays on its code and comes back
with Undo, a copy has none, one operation is one step) and from the file
reader's wrap, not from reading ``we_buffer.c``.  It reuses ``wrap_reader``
from ``blocks.py``, so a line of text becomes rows the same way for both
the block commands and the owner, and a difference there shows twice.

Run as a script::

    tests/.venv/bin/python tests/edit_model/cdriver.py --seed 1 --steps 5000
"""
import argparse
import fcntl
import os
import random
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
TESTS = os.path.dirname(HERE)
TOP = os.path.dirname(TESTS)
if TESTS not in sys.path:
    sys.path.insert(0, TESTS)

import gui_owner  # noqa: E402
from edit_model import blocks  # noqa: E402

HARD, SOFT = "H", "S"
# How long the driver, whose input is closed, has to end by itself before the
# owner ends it (before the scale).
DRIVER_END_S = 10
DRIVER_KIND = "edit_driver"
RC_OK = 0
RC_NOMEM = -1
RC_RANGE = -2
RC_NOTHING = -3
ROWS_FIT = -1        # the driver's K line: no row wider than the width
UNDO_EXTRA = 1
DEFAULT_WIDTH = 20
DEFAULT_NUMUNDO = 10
STEPS = 5000
ALLOCATIONS_MAX = 2000      # an operation still refused with this many allocations granted never fits
WORDS = [b"alpha", b"be", b"gamma-delta", b"x", b"epsilon", b"zeta", b"w00000000000000000000000"]
BUILD_TIMEOUT = 120
DRIVER_LOCK = "edit_driver.lock"      # held while one worker builds the driver


# What the driver is made of: when any of these is newer than a binary, that
# binary describes an owner that no longer exists.
DRIVER_SOURCES = ("tests/edit_driver.c", "we_buffer.c", "we_buffer.h", "edit.h")


def is_current(binary):
    """Is @binary at least as new as every source the driver is made of?
    A walk run against an older one would test the owner of the past."""
    try:
        made = os.path.getmtime(binary)
        return all(os.path.getmtime(os.path.join(TOP, s)) <= made for s in DRIVER_SOURCES)
    except OSError:
        return False


def build(dest_dir=None):
    """The driver's binary: the one beside the sources when it is newer than
    them, else the one ``make edit_driver`` builds there now (the Makefile
    knows every source and flag the owner needs); None when make could not
    build it.  An old binary is never returned, and a caller that gets None
    fails: a skipped row would hide the C half of the model.  @dest_dir is
    kept for callers that name one; the make target builds in the tree."""
    built = os.path.join(TOP, "edit_driver")
    if os.path.exists(built) and is_current(built):
        return built
    # Several test workers ask at once: one builds under the lock, the others
    # wait for it and find the driver current when they get in.
    with open(os.path.join(TOP, DRIVER_LOCK), "w") as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        if os.path.exists(built) and is_current(built):
            return built
        try:
            subprocess.run(["make", "-C", TOP, "edit_driver"], check=True,
                           timeout=BUILD_TIMEOUT, stdout=subprocess.DEVNULL,
                           stderr=subprocess.DEVNULL)
        except (OSError, subprocess.SubprocessError):
            return None
        return built if is_current(built) else None


def esc(data):
    """A string the driver reads back as @data: no blanks, \\n, \\xHH."""
    out = []
    for b in data:
        if b == 0x0A:
            out.append("\\n")
        elif b == 0x5C:
            out.append("\\\\")
        elif 0x20 < b < 0x7F:
            out.append(chr(b))
        else:
            out.append("\\x%02x" % b)
    return "".join(out)


def unesc(text):
    out = bytearray()
    i = 0
    while i < len(text):
        if text[i] == "\\" and text[i + 1] == "x":
            out.append(int(text[i + 2:i + 4], 16))
            i += 4
        elif text[i] == "\\" and text[i + 1] == "n":
            out.append(0x0A)
            i += 2
        elif text[i] == "\\" and text[i + 1] == "\\":
            out.append(0x5C)
            i += 2
        else:
            out.append(ord(text[i]))
            i += 1
    return bytes(out)


class Result:
    """What the driver printed after one command."""

    def __init__(self, lines):
        self.rc = 0
        self.rows = []       # [(end, bytes)]
        self.rows2 = []
        self.brp = []
        self.marks = ((0, 0), (0, 0))
        self.ud = self.rd = self.save = 0
        self.rows_check = self.rows_check2 = ROWS_FIT
        self.lists = ""          # what the two undo lists hold, summed
        self.markers = ""        # where the ten markers stand
        for ln in lines:
            tag, _, rest = ln.partition(" ")
            if tag == "Q":
                self.lists = rest
            elif tag == "P":
                self.markers = rest
            elif tag in ("K", "K2"):
                n = int(rest.split("rows=")[1])
                if tag == "K":
                    self.rows_check = n
                else:
                    self.rows_check2 = n
            elif tag == "R":
                self.rc = int(rest.split("rc=")[1])
            elif tag in ("L", "L2"):
                _i, end, data = (rest.split(" ", 2) + [""])[:3]
                (self.rows if tag == "L" else self.rows2).append((end, unesc(data)))
            elif tag == "B":
                self.brp = [] if rest.strip() == "-" else [int(v) for v in rest.split()]
            elif tag == "M":
                a, b = rest.split()
                self.marks = (tuple(int(v) for v in a.split(",")),
                              tuple(int(v) for v in b.split(",")))
            elif tag == "U":
                kv = dict(f.split("=") for f in rest.split())
                self.ud, self.rd, self.save = int(kv["ud"]), int(kv["rd"]), int(kv["save"])

    def state(self):
        """All the buffer holds, in one value to compare."""
        return {"text": self.rows, "breakpoints": self.brp, "block": self.marks, "undo steps": self.ud,
                "redo steps": self.rd, "changed count": self.save, "undo records": self.lists,
                "markers": self.markers}


class Driver:
    """A running ``edit_driver``."""

    def __init__(self, binary):
        owner = gui_owner.current()
        # The owner starts it, with pipes the walk talks to, the allow-listed
        # environment and its end on the ledger.
        self.owned = owner.launch([binary], gui_owner.tool_env(),
                                  owner.tool_home(), owner.tool_home(),
                                  DRIVER_KIND, os.path.basename(binary),
                                  stdio=gui_owner.PIPES)
        self.proc = self.owned.proc
        self.sent = 0

    def run(self, line):
        self.proc.stdin.write((line + "\n").encode("utf-8"))
        self.proc.stdin.flush()
        self.sent += 1
        lines = []
        while True:
            raw = self.proc.stdout.readline()
            if raw == b"":
                raise EOFError("the driver ended after %r" % line)
            ln = raw.decode("utf-8").rstrip("\n")
            if ln == "E":
                return Result(lines)
            lines.append(ln)

    def close(self):
        """Close its input, give it DRIVER_END_S to end by itself, then let
        the owner end it and close its output."""
        try:
            self.proc.stdin.close()
        except OSError:
            pass
        self.owned.watch.wait(gui_owner.scaled(DRIVER_END_S))
        self.owned.end()
        self.proc.stdout.close()


class OwnerModel:
    """Rows with identities, breakpoints by identity, marks, undo as snapshots."""

    def __init__(self, width=DEFAULT_WIDTH, numundo=DEFAULT_NUMUNDO):
        self.width = width
        self.numundo = numundo
        self.next_id = 0
        self.rows = [[SOFT, b"", self.new_id()]]
        self.brp = set()
        self.marks = [[0, 0], [0, 0]]
        self.marks_known = True
        self.undo = []
        self.redo = []
        self.second = None

    def new_id(self):
        self.next_id += 1
        return self.next_id

    # -- snapshots
    def snap(self):
        return ([list(r) for r in self.rows], set(self.brp), [list(m) for m in self.marks])

    def restore(self, s):
        """Give back rows and marks.  The breakpoints are by identity and
        stay as they are: a row's breakpoint left with the row and comes
        back with it, and one set since is not undone."""
        self.rows = [list(r) for r in s[0]]
        self.marks = [list(m) for m in s[2]]

    def push(self, before):
        self.undo.append(before)
        self.redo = []
        while len(self.undo) > self.numundo + UNDO_EXTRA:
            self.undo.pop(0)

    # -- reading
    def lines(self):
        return [(r[0], r[1]) for r in self.rows]

    def brp_rows(self):
        return [i for i, r in enumerate(self.rows) if r[2] in self.brp]

    def wrap(self, text, width):
        """The rows the file reader makes of @text (lines_from_text): every
        logical line wrapped, every last row hard."""
        rows = []
        pos = 0
        while pos < len(text):
            nl = text.find(b"\n", pos)
            piece = text[pos:nl] if nl >= 0 else text[pos:]
            pos = (nl + 1) if nl >= 0 else len(text)
            rows.extend(blocks.wrap_reader(piece, width, True))
        return rows

    def clamp_marks(self):
        for m in self.marks:
            m[0] = max(0, min(m[0], len(self.rows) - 1))
            m[1] = max(0, min(m[1], len(self.rows[m[0]][1])))

    def move_marks(self, y, n_del, n_ins):
        """The marks after n_del rows from y were replaced by n_ins rows:
        a mark on a removed row goes to the start of the row that took its
        place, or to the end of the text; rows below shift."""
        stay = min(n_del, n_ins)
        for m in self.marks:
            if y <= m[0] < y + stay:
                continue                    # the row is still there, changed
            if m[0] < y + n_del and m[0] >= y:
                if y + n_ins < len(self.rows):
                    m[0], m[1] = y + n_ins, 0
                else:
                    m[0] = len(self.rows) - 1
                    m[1] = len(self.rows[-1][1])
            elif m[0] >= y + n_del:
                m[0] += n_ins - n_del
        self.clamp_marks()

    # -- operations: each returns the owner's return code
    def op_text(self, text):
        rows = self.wrap(text, self.width)
        self.rows = [[e, d, self.new_id()] for d, e in rows] or [[SOFT, b"", self.new_id()]]
        self.undo, self.redo = [], []
        self.clamp_marks()
        return RC_OK

    def op_splice(self, y, n_del, text):
        if y < 0 or y > len(self.rows) or n_del < 0 or y + n_del > len(self.rows):
            return RC_RANGE
        new = self.wrap(text, self.width)
        old = self.rows[y:y + n_del]
        if [(e, d) for d, e in new] == [(r[0], r[1]) for r in old]:
            return RC_OK            # the same rows again: nothing changes, nothing to undo
        before = self.snap()
        # a row put where a row stood is that row changed: it keeps its
        # identity, so its breakpoint and the marks in it stay; a row that was
        # a line and now goes on the row above is a line no more, and its
        # breakpoint is away until Undo brings the line back
        def stays(k):
            joined = 0 < k <= len(old) and old[k - 1][0] == HARD and new[k - 1][1] == SOFT
            return k < len(old) and not joined
        built = [[e, d, old[k][2] if stays(k) else self.new_id()]
                 for k, (d, e) in enumerate(new)]
        below = self.row_below_goes_on(y, old, new)
        self.rows[y:y + n_del] = built
        if not self.rows:
            self.rows = [[HARD, b"", self.new_id()]]
            built = list(self.rows)
        if below and y + len(built) < len(self.rows):
            self.rows[y + len(built)][2] = self.new_id()
        self.move_marks(y, n_del, len(built))
        self.push(before)
        return RC_OK

    def row_below_goes_on(self, y, old, new):
        """Does the row just below the rows @old replaced by @new (as
        (data, end) pairs) stop being a line: the last of the rows that stood
        above it ended a line and the last of the rows that stand there now
        goes on (a row with nothing in it is a blank the caller fills)?"""
        above = self.rows[y - 1][0] if y > 0 else HARD
        was = old[-1][0] if old else above
        now = above
        if new:
            now = new[-1][1] if new[-1][0] else HARD
        return was == HARD and now == SOFT

    def op_delete(self, y, n):
        if y < 0 or y >= len(self.rows) or n <= 0:
            return RC_RANGE
        n = min(n, len(self.rows) - y)
        if len(self.rows) == 1 and self.rows[0][1] == b"" and self.rows[0][2] not in self.brp:
            return RC_OK            # the only line, and empty: nothing goes, nothing to undo
        before = self.snap()
        below = self.row_below_goes_on(y, self.rows[y:y + n], [])
        del self.rows[y:y + n]
        ins = 0
        if not self.rows:
            self.rows = [[HARD, b"", self.new_id()]]       # the owner's one empty line
            ins = 1
        elif below and y < len(self.rows):
            self.rows[y][2] = self.new_id()
        self.move_marks(y, n, ins)
        self.push(before)
        return RC_OK

    def op_blank(self, y):
        if y < 0 or y > len(self.rows):
            return RC_RANGE
        before = self.snap()
        self.rows.insert(y, [SOFT, b"", self.new_id()])
        self.move_marks(y, 0, 1)
        self.push(before)
        return RC_OK

    def op_split(self, y, x):
        if y < 0 or y >= len(self.rows):
            return RC_RANGE
        before = self.snap()
        end, data, ident = self.rows[y]
        x = min(x, len(data))
        if end == SOFT and x == len(data):
            # Enter at the end of a row without a break: the row takes one,
            # and the row below already is the rest of its line
            self.rows[y] = [HARD, data, ident]
            self.move_marks(y, 1, 1)
        elif x == 0:
            self.rows.insert(y, [HARD, b"", self.new_id()])
            self.move_marks(y, 0, 1)
        else:
            moved = [None, None]
            for k, m in enumerate(self.marks):
                if m[0] == y and m[1] > x:
                    moved[k] = [y + 1, m[1] - x]
            self.rows[y:y + 1] = [[HARD, data[:x], ident], [end, data[x:], self.new_id()]]
            self.move_marks(y, 1, 2)
            for k in range(2):
                if moved[k] is not None:
                    self.marks[k] = moved[k]
            self.clamp_marks()
        self.push(before)
        return RC_OK

    def op_move(self, y_from, n, y_to):
        if y_from < 0 or y_from >= len(self.rows) or n <= 0:
            return RC_RANGE
        n = min(n, len(self.rows) - y_from)
        if y_to < 0 or y_to > len(self.rows) - n:
            return RC_RANGE
        moved = self.rows[y_from:y_from + n]
        del self.rows[y_from:y_from + n]
        self.rows[y_to:y_to] = moved
        self.marks_known = False
        # the owner's move makes no record of its own: the editor's block
        # command reserves one ('v') and pushes it, so here Ctrl-U has
        # nothing to take back
        return RC_OK

    def op_copy(self, y_from, n, y_to):
        if y_from < 0 or y_from >= len(self.rows) or n <= 0:
            return RC_RANGE
        n = min(n, len(self.rows) - y_from)
        if y_to < 0 or y_to > len(self.rows):
            return RC_RANGE
        before = self.snap()
        copies = [[e, d, self.new_id()] for e, d, _i in self.rows[y_from:y_from + n]]
        below = self.row_below_goes_on(y_to, [], [(d, e) for e, d, _i in copies])
        self.rows[y_to:y_to] = copies
        if below and y_to + len(copies) < len(self.rows):
            self.rows[y_to + len(copies)][2] = self.new_id()
        self.marks_known = False
        self.push(before)
        return RC_OK

    def op_undo(self):
        if not self.undo:
            return RC_NOTHING
        self.redo.append(self.snap())
        self.restore(self.undo.pop())
        self.marks_known = False
        return RC_OK

    def op_redo(self):
        if not self.redo:
            return RC_NOTHING
        self.undo.append(self.snap())
        self.restore(self.redo.pop())
        self.marks_known = False
        return RC_OK

    def op_mark(self, y1, x1, y2, x2):
        self.marks = [[y1, x1], [y2, x2]]
        self.marks_known = True
        return RC_OK

    def op_brp(self, rows):
        """The breakpoint rows become @rows; those parked with removed rows
        stay parked."""
        here = set(r[2] for r in self.rows)
        self.brp = (self.brp - here) | set(self.rows[r][2] for r in rows
                                           if 0 <= r < len(self.rows))
        return RC_OK


def differences(model, res):
    """[(field, model's value, driver's value)] for one result."""
    out = []
    if (res.rows_check, res.rows_check2) != (ROWS_FIT, ROWS_FIT):
        out.append(("row width", (ROWS_FIT, ROWS_FIT), (res.rows_check, res.rows_check2)))
    if model.lines() != res.rows:
        out.append(("text", model.lines(), res.rows))
    if sorted(model.brp_rows()) != sorted(res.brp):
        out.append(("breakpoints", model.brp_rows(), res.brp))
    if model.marks_known and [tuple(m) for m in model.marks] != list(res.marks):
        out.append(("marks", [tuple(m) for m in model.marks], list(res.marks)))
    if (len(model.undo), len(model.redo)) != (res.ud, res.rd):
        out.append(("steps", (len(model.undo), len(model.redo)), (res.ud, res.rd)))
    return out


def model_call(model, name, args):
    """Run command @name on the model; its return code."""
    table = {
        "text": lambda: model.op_text(unesc(args[0])),
        "splice": lambda: model.op_splice(int(args[0]), int(args[1]), unesc(args[2])),
        "delete": lambda: model.op_delete(int(args[0]), int(args[1])),
        "blank": lambda: model.op_blank(int(args[0])),
        "split": lambda: model.op_split(int(args[0]), int(args[1])),
        "move": lambda: model.op_move(int(args[0]), int(args[1]), int(args[2])),
        "copy": lambda: model.op_copy(int(args[0]), int(args[1]), int(args[2])),
        "undo": model.op_undo,
        "redo": model.op_redo,
        "mark": lambda: model.op_mark(*[int(a) for a in args]),
        "brp": lambda: model.op_brp([int(a) for a in args]),
    }
    return table[name]()


MARKERS = 10


class OwnerWalk:
    """One seeded walk of owner operations on the driver and the model."""

    def __init__(self, driver, seed, steps=STEPS, width=DEFAULT_WIDTH, numundo=DEFAULT_NUMUNDO, starve=False):
        self.drv = driver
        self.starve = starve            # refuse every allocation of every step before it is made
        self.refusals = {}              # command -> how many were refused
        self.half_made = []             # (step, command, allocation, what a refusal changed)
        self.rng = random.Random("owner-%d-%d-%d" % (seed, width, numundo))
        self.marker_rng = random.Random("markers-%d" % seed)     # its own, so the walks stay the same
        self.steps = steps
        self.model = OwnerModel(width, numundo)
        self.width, self.numundo = width, numundo
        self.history = []
        self.findings = []

    def text(self):
        rng = self.rng
        lines = []
        for _ in range(rng.randint(1, 3)):
            lines.append(b" ".join(rng.choice(WORDS) for _ in range(rng.randint(0, 6))))
        return b"\n".join(lines) + b"\n"

    def draw(self):
        rng, m = self.rng, self.model
        n = len(m.rows)
        # No move here: the owner's move leaves nothing for Ctrl-U (see
        # OwnerModel.op_move), so it is tried on its own, in the test file.
        kind = rng.choices(["splice", "delete", "blank", "split", "copy", "undo",
                            "redo", "mark", "brp"], [5, 4, 2, 4, 3, 4, 2, 2, 1])[0]
        if kind == "splice":
            y = rng.randint(0, n)
            return ["splice", str(y), str(rng.randint(0, min(2, n - y))), esc(self.text())]
        if kind == "delete":
            y = rng.randrange(n)
            return ["delete", str(y), str(rng.randint(1, min(2, n - y)))]
        if kind == "blank":
            return ["blank", str(rng.randint(0, n))]
        if kind == "split":
            y = rng.randrange(n)
            return ["split", str(y), str(rng.randint(0, len(m.rows[y][1]) + 1))]
        if kind == "move":
            y = rng.randrange(n)
            k = rng.randint(1, min(2, n - y))
            return ["move", str(y), str(k), str(rng.randint(0, n - k))]
        if kind == "copy":
            y = rng.randrange(n)
            return ["copy", str(y), str(rng.randint(1, min(2, n - y))), str(rng.randint(0, n))]
        if kind == "mark":
            a, b = rng.randrange(n), rng.randrange(n)
            return ["mark", str(a), str(rng.randint(0, len(m.rows[a][1]))),
                    str(b), str(rng.randint(0, len(m.rows[b][1])))]
        if kind == "brp":
            # a breakpoint is on a line, never on a row that goes on the one above
            lines = [r for r in range(n) if r == 0 or m.rows[r - 1][0] == HARD]
            return ["brp"] + [str(r) for r in sorted(rng.sample(lines, rng.randint(0, min(3, len(lines)))))]
        return [kind]

    def make(self, i, cmd):
        """Run command @cmd, step @i.  With @starve its first allocation is refused, then its second, and so on until
        it is made: each refusal says so and leaves all the buffer holds as it was, both undo lists included.  The
        result is the one of the run that was made, with memory for just what it takes."""
        line = " ".join(cmd)
        if not self.starve:
            return self.drv.run(line)
        # the user sets a marker now and then, so that steps take text with one on it
        rows = self.model.rows
        y = self.marker_rng.randrange(len(rows))
        self.drv.run("marker %d %d %d" % (self.marker_rng.randrange(MARKERS), y,
                                          self.marker_rng.randint(0, len(rows[y][1]))))
        before = self.drv.run("dump").state()
        for k in range(1, ALLOCATIONS_MAX):
            self.drv.run("fail %d" % k)
            res = self.drv.run(line)
            now = self.drv.run("fail 0").state()
            if res.rc != RC_NOMEM:
                return res
            self.refusals[cmd[0]] = self.refusals.get(cmd[0], 0) + 1
            changed = [what for what in before if before[what] != now[what]]
            if changed:
                self.half_made.append((i, line, k, changed))
                return res
        self.half_made.append((i, line, ALLOCATIONS_MAX, ["still refused"]))
        return res

    def run(self):
        self.drv.run("open %d %d" % (self.width, self.numundo))
        self.drv.run("text " + esc(self.text()))
        model_call(self.model, "text", [esc(self.text())])
        res = self.drv.run("dump")
        # start both from the driver's own first text
        self.model.rows = [[e, d, self.model.new_id()] for e, d in res.rows]
        for i in range(self.steps):
            cmd = self.draw()
            self.history.append(" ".join(cmd))
            res = self.make(i, cmd)
            if self.half_made:
                return self             # nothing after it means anything
            rc = model_call(self.model, cmd[0], cmd[1:])
            if rc != res.rc:
                self.findings.append((i, " ".join(cmd), "rc", rc, res.rc))
                self.model.rows = [[e, d, self.model.new_id()] for e, d in res.rows]
                continue
            for field, mine, theirs in differences(self.model, res):
                self.findings.append((i, " ".join(cmd), field, mine, theirs))
            if self.findings and self.findings[-1][0] == i:
                # take the driver's rows, keep the walk going
                self.model.rows = [[e, d, self.model.new_id()] for e, d in res.rows]
                self.model.brp = set(self.model.rows[r][2] for r in res.brp)
                self.model.marks = [list(m) for m in res.marks]
                self.model.undo = self.model.undo[-res.ud:] if res.ud else []
                self.model.redo = self.model.redo[-res.rd:] if res.rd else []
        return self


def first_diff(a, b):
    """Where two lists of rows first differ, as text."""
    for k in range(max(len(a), len(b))):
        x = a[k] if k < len(a) else None
        y = b[k] if k < len(b) else None
        if x != y:
            return "row %d model %r driver %r (%d and %d rows)" % (k, x, y, len(a), len(b))
    return "none"


def main(argv):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--seed", type=int, action="append", default=None)
    ap.add_argument("--steps", type=int, default=STEPS)
    ap.add_argument("--width", type=int, default=DEFAULT_WIDTH)
    args = ap.parse_args(argv)
    with tempfile.TemporaryDirectory() as tmp:
        binary = build(tmp)
        if binary is None:
            print("no compiler: the driver was not built")
            return 77
        for seed in args.seed or [1]:
            drv = Driver(binary)
            w = OwnerWalk(drv, seed, args.steps, args.width).run()
            drv.close()
            print("seed %d steps %d findings %d" % (seed, args.steps, len(w.findings)))
            for f in w.findings[:10]:
                print("  step %d %s: %s model %r driver %r" % (f[0], f[1][:60], f[2],
                                                               str(f[3])[:80], str(f[4])[:80]))
                if f[2] == "text":
                    print("     first different row: %s" % first_diff(f[3], f[4]))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
