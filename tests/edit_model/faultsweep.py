#!/usr/bin/env python3
"""The fault sweep over walks: every block command, Undo and Redo of a seeded
walk runs out of memory at its own place in the walk, and is made whole or
not at all.

A walk on a row of the array is run once and its keys are kept, with the
state of the window after each step.  Then, for each step that enters one of
the owner's fault points (``POINTS``), its keys up to that step are typed in
a fresh session with ``XWPE_TEST_FAULT=<point>:<n>@<k>``: the k-th action
that enters the point has every allocation from its n-th on refused.  After
a refusal the window is what it was before the key, down to the records of
both undo lists, and the status row says so; the same key typed again then
does what it did in the walk.

How many allocations an action takes is found by doubling n until it goes
through and halving back.  Up to ``PER_ACTION`` of them each get a session;
of more, that many are taken evenly, the first and the last among them.

No model is asked: what is right is what the walk itself showed.

Run as a script::

    WPE_BIN=$PWD/wpe tests/.venv/bin/python tests/edit_model/faultsweep.py \\
        --row r003 --seed 1 --steps 150 --tmp <run folder>
"""
import argparse
import collections
import contextlib
import json
import os
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
if os.path.dirname(HERE) not in sys.path:
    sys.path.insert(0, os.path.dirname(HERE))

from edit_model import covering, keymap, lockstep, model  # noqa: E402
from edit_model.oracle import EditSession  # noqa: E402

BUDGET_ENV = "EDIT_MODEL_FAULT_BUDGET"
SHORT_BUDGET = (1, 1, 25)
# The points of the block commands, of the copy into the clipboard, of a paste
# over a selection, and of the two replays.
POINTS = ("block-move", "block-copy", "clipboard", "shift", "help-marks", "replace", "undo", "redo")
PER_ACTION = 12
# An action still refused with 2 to this power allocations granted never goes
# through.
DOUBLINGS_MAX = 16
# More entries of a point than a walk has: the fault never fires, and the
# trace counts the entries.  It is the most the seam takes
# (WPE_TEST_FAULT_COUNT_MAX).
NEVER = 1000000

Step = collections.namedtuple("Step", "name keys state")
Target = collections.namedtuple("Target", "step point entry")


def budget():
    """(rows, seeds, steps) of a run, from ``EDIT_MODEL_FAULT_BUDGET``."""
    text = os.environ.get(BUDGET_ENV, "")
    given = [int(x) for x in text.split(",") if x.strip()]
    return tuple(given + list(SHORT_BUDGET[len(given):]))


def state_of(d):
    """What the user has in the window: a refusal leaves all of it, and the
    records of both undo lists with it."""
    w = d.win
    if w is None or d.ctx != "edit":
        return None
    return {"text": list(w.lines), "line breaks": w.eol, "cursor": w.cursor, "block": (w.mb, w.me),
            "markers": list(w.pt), "breakpoints": sorted(w.brp), "undo steps": w.ud, "redo steps": w.rd,
            "undo records": list(w.recs_ud), "redo records": list(w.recs_rd),
            "clipboard": list(d.windows[0].lines) if 0 in d.windows else None}


def differs(want, got):
    """The names of what is not the same in two states."""
    if want is None or got is None:
        return ["the window"] if want is not got else []
    return [k for k in want if want[k] != got[k]]


def all_but_the_records(names):
    """Of what differs, all that the user can see: how a step is cut into records is not."""
    return [n for n in names if n not in ("undo records", "redo records")]


def _byte_of(lines, place):
    return None if place[0] < 0 else lockstep.logical_offset(lines, *place)


def _by_bytes(state):
    """A state with its places as bytes of the text and its breakpoints as lines of the file: what does not depend on
    the rows the editor wraps a line over."""
    lines = state["text"]
    out = {k: state[k] for k in ("line breaks", "undo steps", "redo steps", "clipboard")}
    out["text"] = b"".join(data + (b"\n" if end == model.HARD else b"") for end, data in lines)
    out["cursor"] = _byte_of(lines, state["cursor"])
    out["block"] = [_byte_of(lines, p) for p in state["block"]]
    out["markers"] = [_byte_of(lines, model._dump_marker(p)) for p in state["markers"]]
    out["breakpoints"] = [sum(end == model.HARD for end, _d in lines[:y]) for y in state["breakpoints"]]
    return out


def made_but_for_the_rows(want, got):
    """Is @got the state @want with a line wrapped over other rows?  A command that ran out of memory after it was made,
    when only the rows at its seams were left to fill (e_wrap_settle), leaves this: all of the user's text and
    everything that stands on it are right."""
    return (want is not None and got is not None and want["text"] != got["text"]
            and _by_bytes(want) == _by_bytes(got))


def made_with_its_rows_filled_later(want, got):
    """Is @got the state @want, all the user has of it, with only the records of its Undo step cut otherwise?  The command
    ran out of memory at the rows of its seams, and the end of the key, which is no part of the command, filled them
    (e_buffer_key_settle): they went into the command's record and are no record of their own."""
    return (want is not None and got is not None and want["undo records"] != got["undo records"]
            and all(want[k] == got[k] for k in want if k != "undo records"))


class _Recorder(lockstep.Walk):
    """A walk that keeps the keys it typed, step by step."""

    def open_session(self, wd, rc, mode):
        session = super().open_session(wd, rc, mode)
        self.setup = {"seed": self.seed_text, "filename": self.filename, "xwperc": rc, "file_mode": mode}
        self.sent = []
        real = session.send

        def send(keys, *args, **kwargs):
            self.sent.append([keys] if isinstance(keys, str) else list(keys))
            return real(keys, *args, **kwargs)

        session.send = send
        return session

    def step(self, s, st, i, forced=None):
        if i == 0:
            self.steps = []
        self.sent = []
        ok = super().step(s, st, i, forced)
        if ok:
            self.steps.append(Step(self.history[-1], self.sent, state_of(s.last)))
        return ok


class Sweep:
    """The sweep of one walk."""

    def __init__(self, base, row, seed, n_steps, binary=None):
        self.base, self.binary = base, binary
        self.name = "%s-s%d" % (row.name, seed)
        walk = _Recorder(base, None, seed, n_steps, binary=binary, row=row)
        walk.run()
        self.lost = walk.lost
        self.steps, self.setup = walk.steps, walk.setup
        self.sessions = 0
        self.refusals = 0
        self.actions = collections.Counter()     # (point, action) -> how many were swept
        self.sampled = 0                         # actions with more allocations than PER_ACTION
        self.most = 0
        self.style = row.style
        self.whole = False                       # the last try made the action whole, its rows filled
        self.rows_left = 0                       # tries where only the rows were left (made_but_for_the_rows)
        self.rows_later = 0                      # tries where the end of the key filled them (made_with_its_rows_filled_later)
        self.known = {}                          # step -> what Undo and Redo leave there (undisturbed)
        self.wrong = []

    @contextlib.contextmanager
    def session(self, point, n, k):
        """A fresh editor on the walk's file with the refusal armed, in a folder that goes with it."""
        self.sessions += 1
        with tempfile.TemporaryDirectory(dir=self.base) as folder, EditSession(
                folder, self.setup["seed"], filename=self.setup["filename"], xwperc=self.setup["xwperc"],
                binary=self.binary, file_mode=self.setup["file_mode"],
                env_extra={"XWPE_TEST_FAULT": "%s:%d@%d" % (point, n, k)}) as s:
            yield s

    @staticmethod
    def type(s, step):
        for keys in step.keys:
            d = s.send(keys)
        return d

    def targets(self):
        """Each entry of a fault point in the walk: its step, and which entry
        of that point it is.  A step that enters a point more than once is
        one action, taken at its first entry."""
        found = []
        for point in POINTS:
            with self.session(point, 1, NEVER) as s:
                entries = 0
                for i, step in enumerate(self.steps):
                    self.type(s, step)
                    here = sum("buffer fault %s passed" % point in line for line in s.trace_since_last())
                    if here:
                        found.append(Target(i, point, entries + 1))
                    entries += here
        return sorted(found)

    def refused(self, t, n):
        """Run the walk up to @t with its allocations from the @n-th on
        refused.  True when the action was refused, False when it was made;
        what is wrong goes to ``wrong``."""
        step = self.steps[t.step]
        with self.session(t.point, n, t.entry) as s:
            for before in self.steps[:t.step]:
                self.type(s, before)
            start = state_of(s.last)
            s.trace_since_last()
            got = self.type(s, step)
            fired = any("buffer fault %s armed" % t.point in line for line in s.trace_since_last())
            if not fired:
                self.note(t, n, "the refusal did not reach the action", [])
                return False
            state = state_of(got)
            if t.point != "clipboard" and start and state:
                # a Cut whose delete is refused has copied already: the clipboard may hold the block
                start["clipboard"] = state["clipboard"]
            if not differs(step.state, state) and differs(start, state):
                self.whole = True
                return False                     # made, whole
            if made_but_for_the_rows(step.state, state):
                self.rows_left += 1
                self.undo_and_redo_are_right(s, t, n, start, rows_filled=False)
                return False                     # made; only its rows were not filled
            if differs(start, state) and made_with_its_rows_filled_later(step.state, state):
                self.rows_later += 1
                self.undo_and_redo_are_right(s, t, n, start, rows_filled=True)
                return False                     # made, and its rows filled as the key ended
            said = model.STATUS_NOMEM in "\n".join(s.display()[-2:])
            bad = differs(start, state)
            if not said and not bad and not differs(step.state, start):
                return False                     # a key that changes nothing has nothing to refuse
            if not said:
                self.note(t, n, "neither made nor told as refused", bad)
                return bool(not bad)
            self.refusals += 1
            if bad:
                self.note(t, n, "told as refused, but changed", bad)
                return True
            bad = differs(step.state, state_of(self.type(s, step)))
            if bad:
                self.note(t, n, "the same key after the refusal gave another", bad)
            return True

    def undisturbed(self, t):
        """What an Undo, and then a Redo, leave after the command of @t with all the memory it wants."""
        if t.step not in self.known:
            with self.session(t.point, 1, NEVER) as s:
                for step in self.steps[:t.step + 1]:
                    self.type(s, step)
                self.known[t.step] = [state_of(s.send(keymap.keys_for(self.style, name))) for name in ("undo", "redo")]
        return self.known[t.step]

    def undo_and_redo_are_right(self, s, t, n, start, rows_filled):
        """The command was made though it ran out of memory at its rows.  One Undo gives back the text it found, and it and
        one Redo leave all the user has as they leave it after the command with its memory; without @rows_filled a line
        may stand on other rows after the Redo."""
        undone, redone = self.undisturbed(t)
        got = state_of(s.send(keymap.keys_for(self.style, "undo")))
        bad = all_but_the_records(differs(undone, got))
        if got is not None and got["text"] != start["text"] and "text" not in bad:
            bad.append("text")
        if not bad:
            got = state_of(s.send(keymap.keys_for(self.style, "redo")))
            if rows_filled or redone is None or got is None:
                bad = all_but_the_records(differs(redone, got))
            else:
                bad = differs(_by_bytes(redone), _by_bytes(got))
            name = "redo"
        else:
            name = "undo"
        if bad:
            self.note(t, n, "made without memory for its rows, and then the %s is wrong" % name, bad)

    def note(self, t, n, what, fields):
        self.wrong.append({"walk": self.name, "step": t.step, "action": self.steps[t.step].name, "point": t.point,
                           "entry": t.entry, "n": n, "what": what, "fields": fields})

    def sweep(self, t):
        """Every refusal of the action @t, or PER_ACTION of them taken evenly."""
        self.actions[t.point, self.steps[t.step].name.split()[0]] += 1
        seen = {}

        def refused(n):
            if n not in seen:
                seen[n] = self.refused(t, n)
            return seen[n]

        doublings = next((e for e in range(DOUBLINGS_MAX + 1) if not refused(1 << e)), None)
        if doublings is None:
            self.note(t, 1 << DOUBLINGS_MAX, "it is refused however much memory it gets", [])
            return
        low = (1 << doublings) // 2              # refused there (or 0), made at twice that
        for e in range(doublings - 2, -1, -1):   # each half the step of the one before
            if refused(low + (1 << e)):
                low += 1 << e
        self.most = max(self.most, low)
        wanted = range(1, low + 1)
        if low > PER_ACTION:
            self.sampled += 1
            wanted = sorted({1 + round(i * (low - 1) / (PER_ACTION - 1)) for i in range(PER_ACTION)})
        for n in wanted:
            if not refused(n):
                self.note(t, n, "made with less memory than it was refused with", [])
        # it is made with one allocation more: from there on each of those that fill its rows is refused in turn
        for n in range(low + 1, low + 1 + PER_ACTION):
            self.whole = False
            self.refused(t, n)
            if self.whole:
                break

    def run(self):
        for t in self.targets():
            self.sweep(t)
        return self

    def result(self):
        return {"walk": self.name, "steps": len(self.steps), "sessions": self.sessions, "refusals": self.refusals,
                "actions": sorted([p, a, n] for (p, a), n in self.actions.items()), "sampled": self.sampled,
                "made, rows not filled": self.rows_left, "made, rows filled at the key's end": self.rows_later, "most allocations": self.most, "lost": [list(x) for x in self.lost], "wrong": self.wrong}


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--row", required=True)
    ap.add_argument("--seed", type=int, default=1)
    ap.add_argument("--steps", type=int, default=150)
    ap.add_argument("--tmp", required=True, help="the run's folder, outside the tree")
    args = ap.parse_args()
    row = next(r for r in covering.load() if r.name == args.row)
    result = Sweep(args.tmp, row, args.seed, args.steps).run().result()
    print(json.dumps(result, indent=1))
    return 1 if result["wrong"] else 0


if __name__ == "__main__":
    sys.exit(main())
