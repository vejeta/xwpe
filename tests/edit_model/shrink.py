#!/usr/bin/env python3
"""The shortest keys that show a disagreement, on the option row nearest the
defaults that still shows it.

A walk that found one is a row of the array, a seed and a step list.  This
module runs that list again in a session of its own, takes steps away while
the disagreement on the same field still comes (ddmin: each part of what is
left, then the rest of it without that part), and then moves the option
row's levels one at a time toward the array's defaults while it still comes.
Every candidate is a fresh session, so nothing is carried over from the run
before it and what is left is the shortest key sequence a user could type to
see the same thing: that is what becomes a row of the suite (rows.py).

The sessions are counted and bounded (``EDIT_MODEL_SHRINK_RUNS``, 80, or 8 for
each step of a longer list, so a long walk converges).  A
shrink that spends its bound writes its state in the run's own folder and
the next one continues from there; a candidate that does not reproduce is
counted and never tried again, so a disagreement that comes only now and
then is reported as the count of runs that did and did not show it, never
hidden by retrying until it does.

Nothing here writes inside the tree: the state and the result are files of
the run's folder, and a path inside the tree is refused.

Run as a script::

    tests/.venv/bin/python tests/edit_model/shrink.py --row r002 --seed 3 \
        --steps 300 --step 240 --field marks --action undo --tmp <run folder>
"""
import argparse
import hashlib
import json
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
TESTS = os.path.dirname(HERE)
TOP = os.path.dirname(TESTS)
if TESTS not in sys.path:
    sys.path.insert(0, TESTS)

from edit_model import covering, keymap, lockstep, option_row, walk  # noqa: E402

SHRINK_RUNS_ENV = "EDIT_MODEL_SHRINK_RUNS"
DEFAULT_SHRINK_RUNS = 80
SHRINK_RUNS_PER_STEP = 8
# The names the run's own folder holds: what a later run continues from, and
# what rows.py reads to write the row.
STATE_NAME = "shrink-state.json"
RESULT_NAME = "shrink-result.json"
SESSIONS_FOLDER = "sessions"
STATE_VERSION = 1
# ddmin starts by cutting the steps in two and doubles the parts while no
# part and no rest of a part reproduces.
DDMIN_FIRST_PARTS = 2
# The array's own defaults: the first level of every factor.  A shrunk row is
# the one nearest these that still shows the disagreement.
DEFAULT_LEVELS = dict((f, levels[0]) for f, levels in option_row.FACTORS.items())
# The order the factors are moved toward their defaults in: the ones a
# session's text and keys come from last, so a change of them is paid for
# only once the rest of the row is as plain as it can be.
FACTOR_ORDER = ("endmark", "trim", "ending", "numundo", "autosave", "tabn",
                "breakpoints", "clipboard", "alt_j", "ins", "window", "width",
                "block", "autoindent", "file", "keys", "windows")


def runs_bound(wanted=None):
    """How many sessions this shrink may start: @wanted, else
    EDIT_MODEL_SHRINK_RUNS, else the default."""
    if wanted is not None:
        return wanted
    text = os.environ.get(SHRINK_RUNS_ENV)
    if text:
        return int(text)
    return DEFAULT_SHRINK_RUNS


def bound_for_steps(runs, steps, wanted=None):
    """Give @runs the room a list of @steps needs when nobody named a bound:
    ddmin on a list of n steps starts about SHRINK_RUNS_PER_STEP * n
    sessions when most candidates do not show the disagreement (a step that
    goes changes the text the next ones act on), so a walk of 90 steps that
    got 80 sessions never converged.  A bound given with --runs or in
    EDIT_MODEL_SHRINK_RUNS is kept as it is."""
    if wanted is None and not os.environ.get(SHRINK_RUNS_ENV):
        runs.bound = max(runs.bound, SHRINK_RUNS_PER_STEP * len(steps))


def refuse_tree_path(path):
    """A path inside the tree, which a shrink never writes to."""
    where = os.path.abspath(path)
    if where == TOP or where.startswith(TOP + os.sep):
        raise ValueError("%s is inside the tree; a shrink writes only in its "
                         "own run folder" % where)
    return where


# ---- a step list as data --------------------------------------------------------

def step_to_json(step):
    """One step (an action name and its argument) as JSON data: the argument
    is None, bytes, a tuple or a plain value."""
    name, arg = step
    return [name, _arg_to_json(arg)]


def _arg_to_json(arg):
    if arg is None:
        return None
    if isinstance(arg, bytes):
        return {"bytes": arg.hex()}
    if isinstance(arg, tuple):
        return {"tuple": [_arg_to_json(a) for a in arg]}
    return arg


def step_from_json(data):
    """The step @data (from step_to_json) is."""
    name, arg = data
    return (name, _arg_from_json(arg))


def _arg_from_json(data):
    if isinstance(data, dict) and "bytes" in data:
        return bytes.fromhex(data["bytes"])
    if isinstance(data, dict) and "tuple" in data:
        return tuple(_arg_from_json(a) for a in data["tuple"])
    return data


def steps_to_json(steps):
    """A step list as JSON data, for a state or a result file."""
    return [step_to_json(s) for s in steps]


def steps_from_json(data):
    """The step list @data (from steps_to_json) is."""
    return [step_from_json(s) for s in data]


# How many steps the console shows; the result file holds all of them.
PRINT_STEPS_MAX = 40


def steps_line(steps):
    """A step list as one line for the console: the first PRINT_STEPS_MAX of
    them, and how many the result file holds."""
    shown = [repr(step_from_json(s)) for s in steps[:PRINT_STEPS_MAX]]
    if len(steps) > PRINT_STEPS_MAX:
        shown.append("... (%d steps, all of them in the result)" % len(steps))
    return " ".join(shown)


def level_index(factor, level):
    """How far from its default @level of @factor is."""
    return option_row.FACTORS[factor].index(level)


def distance_from_defaults(levels):
    """How far an option row is from the defaults: the sum of its levels'
    distances, so one row can be told as near to the defaults as another."""
    return sum(level_index(f, lv) for f, lv in levels.items())


# ---- the disagreement to keep ---------------------------------------------------

class Target:
    """The disagreement a shrink keeps: its field, the action that showed it,
    the rules that predicted the field, and (with ``exact``) the two values
    that differed.

    The field is what the design names, and the rules are what make it the
    *same* disagreement: one walk shows several differences on one field for
    different reasons, and a candidate that differs for another reason is
    another finding, not a smaller form of this one.  A first reproduction
    pins whatever the caller did not name (``adopt``), so the search cannot
    wander onto a different bug that answers the same field.  ``field_only``
    is the design's literal minimum, for a disagreement whose rule is not
    known yet."""

    def __init__(self, field, action=None, rules=None, exact=False, model=None,
                 editor=None, field_only=False):
        self.field = field
        self.action = action
        self.rules = rules
        self.exact = exact
        self.model = model
        self.editor = editor
        self.field_only = field_only

    def matches(self, disagreement):
        """Is @disagreement the one this target names?"""
        if disagreement["field"] != self.field:
            return False
        if self.field_only:
            return True
        if self.action is not None and action_name(disagreement) != self.action:
            return False
        if self.rules is not None and rule_names(disagreement) != self.rules:
            return False
        if self.exact and self.model is not None:
            return (jsonable(disagreement["model"]) == self.model
                    and jsonable(disagreement["editor"]) == self.editor)
        return True

    def adopt(self, disagreement):
        """Pin what the caller left open to the disagreement found, so every
        candidate after it is held to the same action, the same rules and (with
        ``exact``) the same two values."""
        if self.action is None:
            self.action = action_name(disagreement)
        if self.rules is None:
            self.rules = rule_names(disagreement)
        if self.exact and self.model is None:
            self.model = jsonable(disagreement["model"])
            self.editor = jsonable(disagreement["editor"])

    def to_json(self):
        return {"field": self.field, "action": self.action, "rules": self.rules,
                "exact": self.exact, "field_only": self.field_only,
                "model": jsonable(self.model), "editor": jsonable(self.editor)}

    @classmethod
    def from_json(cls, data):
        return cls(data["field"], data.get("action"),
                   None if data.get("rules") is None else list(data["rules"]),
                   data.get("exact", False), data.get("model"), data.get("editor"),
                   data.get("field_only", False))

    def __repr__(self):
        return "Target(%s%s%s%s)" % (
            self.field,
            "" if self.action is None else ", " + self.action,
            "" if self.rules is None else ", " + "+".join(self.rules),
            ", exact" if self.exact else "")


def action_name(disagreement):
    """The name of the action a disagreement's ``action`` field shows."""
    return disagreement["action"].split("(")[0]


def rule_names(disagreement):
    """The names of the rules that predicted the field, without their source
    and reference: what tells one disagreement on a field from another."""
    return sorted(str(rule).split(" (")[0] for rule in disagreement["rules"] or ())


def jsonable(value):
    """A disagreement's value as JSON data, in the words the walk's own
    result file has them: bytes as Latin-1 text, a tuple as a list."""
    if isinstance(value, bytes):
        return value.decode("latin-1")
    if isinstance(value, (list, tuple)):
        return [jsonable(v) for v in value]
    if isinstance(value, dict):
        return dict((str(k), jsonable(v)) for k, v in value.items())
    if isinstance(value, (int, float, str, bool)) or value is None:
        return value
    return repr(value)


# ---- the sessions ---------------------------------------------------------------

class Runs:
    """The sessions a shrink has spent, its bound, and what each candidate
    answered: a candidate asked twice is answered from the record, and a
    bound spent stops the search where it is."""

    def __init__(self, bound, spent=0, cache=None):
        self.bound = bound
        self.spent = spent
        self.cache = dict(cache or {})
        self.refused = 0
        self.lost_sessions = 0

    def take(self):
        """May one more session start?  It is counted here."""
        if self.spent >= self.bound:
            self.refused += 1
            return False
        self.spent += 1
        return True

    def exhausted(self):
        """Is the bound spent, so no further session may start?"""
        return self.spent >= self.bound

    def left(self):
        """How many sessions the bound still allows."""
        return max(0, self.bound - self.spent)

    def to_json(self):
        """The count and the record, as data for a state file."""
        return {"bound": self.bound, "spent": self.spent, "cache": self.cache,
                "refused": self.refused, "lost_sessions": self.lost_sessions}

    @classmethod
    def from_json(cls, data):
        """The counter a state file holds."""
        out = cls(data["bound"], data.get("spent", 0), data.get("cache"))
        out.refused = data.get("refused", 0)
        out.lost_sessions = data.get("lost_sessions", 0)
        return out


def candidate_key(steps, levels):
    """The name of a candidate in the record: its step list and its option
    levels, so the same pair is never run twice."""
    text = json.dumps([steps_to_json(steps), sorted(levels.items())], sort_keys=True)
    return hashlib.sha256(text.encode("utf-8")).hexdigest()[:32]


def fresh_session(row, seed, steps, base, binary=None):
    """One session of its own that runs @steps on @row and nothing else: the
    walk of a seed and a step list."""
    w = lockstep.Walk(base, None, seed, len(steps), row=row, binary=binary)
    w.drawer = walk.replay(w.rng, steps)
    return w.run()


def first_match(walked, target):
    """The first disagreement of @walked that @target names, or None."""
    for disagreement in walked.disagreements:
        if target.matches(disagreement):
            return disagreement
    return None


def buildable(levels, steps):
    """Can a session of these option levels run these steps at all?  A pair
    of levels no session can have cannot, and neither can a key style with no
    key for one of the steps' actions."""
    if option_row.violates(levels):
        return False
    style = levels["keys"]
    return (all(keymap.available(style, name) for name, _arg in steps)
            and literal_mode_keeps_to_typing(levels, steps))


# The only actions a walk draws while Alt-J's mode is on: the mode types a
# control key as a character, so Undo there types ^U and is not Undo.
LITERAL_MODE_ACTIONS = ("type", "literal_toggle")


def literal_mode_keeps_to_typing(levels, steps):
    """Does the list draw only typing, and the key that leaves the mode,
    while Alt-J's mode is on?  A shrunk list that asks for Undo in that mode
    is no walk of the editor: its keys are typed, so the disagreement it shows
    is another one's than the walk's."""
    literal = levels.get("alt_j") == "on"
    for name, _arg in steps:
        if literal and name not in LITERAL_MODE_ACTIONS:
            return False
        if name == "literal_toggle":
            literal = not literal
    return True


class Oracle:
    """The question the search asks of one candidate: does this step list on
    these option levels still show the disagreement?

    Each new candidate is a session of its own; a candidate asked before is
    answered from the record without one.  When the bound is spent the answer
    is "not shown" and the candidate is refused, which is counted: the search
    then stops with the smallest list it had."""

    def __init__(self, seed, target, base, runs, binary=None):
        self.seed = seed
        self.target = target
        self.base = base
        self.runs = runs
        self.binary = binary
        self.reproductions = 0
        self.nots = 0

    def shows(self, row, steps):
        """(does it show the disagreement, the disagreement it showed)."""
        levels = row.levels()
        key = candidate_key(steps, levels)
        if key in self.runs.cache:
            return self.runs.cache[key], None
        if not buildable(levels, steps):
            self.runs.cache[key] = False
            return False, None
        if not self.runs.take():
            return False, None
        walked = fresh_session(row, self.seed, steps, self.base, self.binary)
        found = first_match(walked, self.target)
        self.runs.cache[key] = found is not None
        if found is None:
            self.nots += 1
            if walked.lost:
                self.runs.lost_sessions += 1
            return False, None
        self.reproductions += 1
        self.target.adopt(found)
        return True, found


# ---- ddmin ----------------------------------------------------------------------

def parts_of(items, n):
    """@items cut into @n contiguous parts, as equal as they can be."""
    n = max(1, min(n, len(items)))
    size, rest = divmod(len(items), n)
    out, at = [], 0
    for i in range(n):
        take = size + (1 if i < rest else 0)
        out.append(items[at:at + take])
        at += take
    return [p for p in out if p]


def without_part(groups, i):
    """Every part of @groups but the @i-th, in their order: the rest of the
    list ddmin tries beside each part."""
    kept = []
    for j, part in enumerate(groups):
        if j != i:
            kept.extend(part)
    return kept


def ddmin(items, shows, stop=None):
    """The shortest sublist of @items that @shows still says yes to.

    ddmin (Zeller): while two steps or more are left, cut the list in parts
    and try each part, and beside each part the rest of the list without it.
    A part that shows the failure replaces the list and the cut starts at two
    again; a rest that shows it replaces the list and the cut keeps its size;
    when neither does, the cut is doubled.  With no part left to try, no one
    step of the list can go.  The rest of a part is what finds a failure
    whose steps are far apart in the walk, which no part of a fine cut holds
    on its own.

    @shows takes a list and answers True for one that shows the failure;
    @stop, when given, ends the search early (a spent bound) with the
    shortest list found so far."""
    best = list(items)
    n = DDMIN_FIRST_PARTS
    while len(best) >= 2:
        if stop is not None and stop():
            return best
        groups = parts_of(best, n)
        smaller = None
        for i, part in enumerate(groups):
            if shows(part):
                smaller, n = part, DDMIN_FIRST_PARTS
                break
            rest = without_part(groups, i)
            if shows(rest):
                smaller, n = rest, max(n - 1, DDMIN_FIRST_PARTS)
                break
        if smaller is not None:
            best = smaller
            continue
        if n >= len(best):
            break
        n = min(len(best), n * 2)
    return best


def closer_levels(factor, level):
    """The levels of @factor nearer its default than @level is, the default
    itself first: what a row shrink tries, in order."""
    levels = option_row.FACTORS[factor]
    here = levels.index(level)
    return [levels[0]] + [levels[i] for i in range(here - 1, 0, -1)]


# ---- the shrink -----------------------------------------------------------------

class Shrink:
    """One disagreement shrunk: its step list, its option levels and what the
    run spent, kept so a bound spent here is picked up by the next run."""

    def __init__(self, seed, target, base, runs, binary=None, steps=None,
                 levels=None, found=None, phase="steps", origin=None):
        self.seed = seed
        self.target = target
        self.base = base
        self.runs = runs
        self.binary = binary
        self.steps = list(steps or ())
        self.levels = dict(levels or DEFAULT_LEVELS)
        self.found = found
        self.phase = phase
        self.origin = origin or {}
        self.oracle = Oracle(seed, target, base, runs, binary)

    # -- the row the levels name
    def row(self, levels=None, name="shrunk"):
        return option_row.Row(dict(levels or self.levels), name)

    def shows(self, steps, levels=None):
        """Does this candidate still show the disagreement?  The disagreement
        it showed is kept for the report and the row."""
        yes, found = self.oracle.shows(self.row(levels), steps)
        if found is not None:
            self.found = found
        return yes

    # -- phase 1: the steps
    def shrink_steps(self):
        """The shortest step list that still shows the disagreement."""
        self.phase = "steps"
        self.steps = ddmin(self.steps, self.shows, stop=self.runs.exhausted)

    # -- phase 2: the option row
    def shrink_options(self):
        """The option levels nearest the defaults that still show it, one
        factor at a time until a whole pass changes nothing."""
        self.phase = "options"
        changed = True
        while changed and not self.runs.exhausted():
            changed = False
            for factor in FACTOR_ORDER:
                if level_index(factor, self.levels[factor]) == 0:
                    continue
                for level in closer_levels(factor, self.levels[factor]):
                    trial = dict(self.levels)
                    trial[factor] = level
                    if not buildable(trial, self.steps):
                        continue
                    if self.shows(self.steps, trial):
                        self.levels = trial
                        changed = True
                        break
                if self.runs.exhausted():
                    break
        if not self.runs.exhausted():
            self.phase = "done"

    def run(self):
        """Both phases, in order: the steps first, because a shorter list
        makes every option candidate cheaper."""
        if self.phase == "steps":
            self.shrink_steps()
        if self.phase in ("steps", "options") and not self.runs.exhausted():
            self.shrink_options()
        return self

    # -- the record
    def to_json(self):
        """The result, as data: what to replay, what it showed, and what the
        run cost.  rows.py reads this to write the row."""
        row = self.row()
        found = self.found or {}
        return {
            "version": STATE_VERSION,
            "seed": self.seed,
            "field": self.target.field,
            "action": self.target.action,
            "target": self.target.to_json(),
            "levels": dict(self.levels),
            "row_name": row.name,
            "steps": steps_to_json(self.steps),
            "found": dict((k, jsonable(found.get(k))) for k in
                          ("step", "action", "field", "model", "editor", "cls",
                           "rules", "keys", "cursor_before", "expected")),
            "runs": self.runs.to_json(),
            "origin": dict(self.origin),
            "exhausted": self.runs.exhausted(),
            "phase": self.phase,
            "steps_before": self.origin.get("steps_before"),
            "steps_after": len(self.steps),
            "distance_before": self.origin.get("distance_before"),
            "distance_after": distance_from_defaults(self.levels),
            "xwperc": row.xwperc(),
            "filename": row.filename,
        }

    def state_json(self):
        """What a later run continues from."""
        data = self.to_json()
        data["kind"] = "state"
        return data

    # -- the words for a report
    def summary(self):
        found = self.found or {}
        before = self.origin.get("runs_before", 0)
        out = ["target %r" % (self.target,),
               "steps %s -> %d   option row distance %s -> %d"
               % (self.origin.get("steps_before"), len(self.steps),
                  self.origin.get("distance_before"),
                  distance_from_defaults(self.levels)),
               "levels %s" % " ".join("%s=%s" % (f, self.levels[f])
                                      for f in FACTOR_ORDER if f in self.levels),
               "field %s   action %s   model %s   editor %s   class %s"
               % (found.get("field"), action_name(found) if found else None,
                  found.get("model"), found.get("editor"), found.get("cls")),
               "keys %s" % " ".join(repr(k) for k in (found.get("keys") or ())),
               "rules %s" % "; ".join(found.get("rules") or ()),
               "sessions this run %d of %d (reproduced %d, not shown %d, "
               "refused %d); %d before it"
               % (self.runs.spent, self.runs.bound, self.oracle.reproductions,
                  self.oracle.nots, self.runs.refused, before)]
        if self.runs.exhausted():
            out.append("the bound is spent: the state is resumable")
        return "\n".join(out)


def failing_steps(row, seed, n_steps, step_index, base, runs, binary=None):
    """The step list of the walk that failed, up to and including the step
    that disagreed, the disagreements at that step, and the walk: one
    session, the walk the report named.  The list is None when the walk has
    no step of that index.

    This session is counted but not refused by the bound: without the walk's
    own step list there is nothing to shrink."""
    walked = lockstep.Walk(base, None, seed, n_steps, row=row, binary=binary).run()
    runs.spent += 1
    drawn = list(walked.drawer.drawn)
    prelude = len(row.prelude())
    at = step_index - prelude
    if at < 0 or at >= len(drawn):
        return None, None, walked
    here = [x for x in walked.disagreements if x["step"] == step_index]
    return drawn[:at + 1], here, walked


def load_state(path):
    """The state a later run continues from, or None."""
    if not os.path.exists(path):
        return None
    with open(path, encoding="utf-8") as fh:
        return json.load(fh)


def write_json(path, data):
    """The run's own file (its state or its result): never inside the tree."""
    with open(refuse_tree_path(path), "w", encoding="utf-8") as fh:
        json.dump(data, fh, indent=1, sort_keys=True)
        fh.write("\n")


def shrink_from(target, seed, levels, steps, tmp, runs, found=None, phase="steps",
                origin=None, binary=None):
    """A shrink of these steps on these levels, in the run folder @tmp."""
    base = os.path.join(tmp, SESSIONS_FOLDER)
    os.makedirs(base, exist_ok=True)
    return Shrink(seed, target, base, runs, binary, steps, levels, found, phase, origin)


def main(argv):
    """Shrink the disagreement the arguments name, or continue the one whose
    state is in the run's folder, and leave the state and the result there."""
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--row", help="the row of option_rows.tsv the walk ran on")
    ap.add_argument("--seed", type=int, help="the walk's seed")
    ap.add_argument("--steps", type=int, default=300,
                    help="how many steps the failing walk drew")
    ap.add_argument("--step", type=int, help="the index of the step that disagreed")
    ap.add_argument("--field", help="the field that disagreed")
    ap.add_argument("--action", default=None, help="the action that showed it")
    ap.add_argument("--rule", action="append", default=None,
                    help="a rule that predicted the field; the first "
                         "reproduction pins them when none is given")
    ap.add_argument("--field-only", action="store_true",
                    help="keep any disagreement on the field, whatever predicted it")
    ap.add_argument("--exact", action="store_true",
                    help="keep the two values that differed, not only the field")
    ap.add_argument("--runs", type=int, default=None,
                    help="the bound of this run (%s, default %d)"
                         % (SHRINK_RUNS_ENV, DEFAULT_SHRINK_RUNS))
    ap.add_argument("--tmp", required=True,
                    help="the run's own folder: its state, its result and its "
                         "sessions live there, and it is the caller's to remove")
    ap.add_argument("--state", default=None, help="where the resumable state goes")
    ap.add_argument("--out", default=None, help="where the result for rows.py goes")
    ap.add_argument("--binary", default=None, help="the editor to run")
    args = ap.parse_args(argv)

    try:
        tmp = refuse_tree_path(args.tmp)
        os.makedirs(tmp, exist_ok=True)
        state_path = refuse_tree_path(args.state or os.path.join(tmp, STATE_NAME))
        out_path = refuse_tree_path(args.out or os.path.join(tmp, RESULT_NAME))
    except ValueError as e:
        sys.stderr.write("%s\n" % e)
        return 2
    state = load_state(state_path)
    bound = runs_bound(args.runs)

    if state is not None:
        if names_another_disagreement(state, args):
            sys.stderr.write("%s holds the shrink of %s seed %s field %s; give "
                             "another --tmp for this one\n"
                             % (state_path, state.get("origin", {}).get("row"),
                                state.get("seed"), state.get("field")))
            return 2
        shrink = resumed(state, tmp, bound, args)
    else:
        shrink = started(args, tmp, bound, state_path)
        if shrink is None:
            return 2
    shrink.run()
    result = shrink.to_json()
    write_json(state_path, shrink.state_json())
    write_json(out_path, result)
    print(shrink.summary())
    print("steps   %s" % steps_line(result["steps"]))
    print("state   %s\nresult  %s" % (state_path, out_path))
    return 0


def names_another_disagreement(state, args):
    """Do the arguments name a different disagreement than the state holds?
    A state is one shrink's, so a second one needs a folder of its own."""
    origin = state.get("origin") or {}
    if args.row is not None and args.row != origin.get("row"):
        return True
    if args.seed is not None and args.seed != state.get("seed"):
        return True
    if args.field is not None and args.field != state.get("field"):
        return True
    return False


def resumed(state, tmp, bound, args):
    """The shrink a state file continues, with this run's own bound and the
    record of what the candidates before it answered."""
    target = Target.from_json(state["target"])
    if args.exact:
        target.exact = True
    if args.field_only:
        target.field_only = True
    spent_before = state.get("runs", {}).get("spent", 0)
    origin = dict(state.get("origin") or {})
    origin["runs_before"] = origin.get("runs_before", 0) + spent_before
    runs = Runs(bound, 0, state.get("runs", {}).get("cache"))
    steps = steps_from_json(state["steps"])
    bound_for_steps(runs, steps, args.runs)
    return shrink_from(target, state["seed"], state["levels"],
                       steps, tmp, runs,
                       found=state.get("found"), phase=state.get("phase", "steps"),
                       origin=origin, binary=args.binary)


def started(args, tmp, bound, state_path):
    """The shrink of a disagreement a report named: the walk is run once to
    get its step list, and the first candidate is the list up to the step
    that disagreed."""
    if not (args.row and args.seed is not None and args.step is not None
            and args.field):
        sys.stderr.write("a first run needs --row, --seed, --step and --field "
                         "(or --state %s to continue one)\n" % state_path)
        return None
    rows = dict((r.name, r) for r in covering.load())
    row = rows[args.row]
    runs = Runs(bound)
    base = os.path.join(tmp, SESSIONS_FOLDER)
    os.makedirs(base, exist_ok=True)
    target = Target(args.field, args.action,
                    None if args.rule is None else sorted(args.rule),
                    args.exact, field_only=args.field_only)
    steps, here, walked = failing_steps(row, args.seed, args.steps, args.step,
                                        base, runs, args.binary)
    if steps is None:
        sys.stderr.write("the walk of %s seed %d has no step %d\n"
                         % (args.row, args.seed, args.step))
        return None
    bound_for_steps(runs, steps, args.runs)
    print("the walk shows %d disagreement(s) at step %d; %d step(s) drawn before it"
          % (len(here), args.step, len(steps)))
    if walked.lost:
        print("the walk lost the editor at: %s" % walked.lost)
    for x in here:
        print("  %-16s %-9s model %s editor %s (%s)"
              % (action_name(x), x["field"], x["model"], x["editor"], x["cls"]))
    shrink = shrink_from(target, args.seed, row.levels(), steps, tmp, runs,
                         origin={"row": args.row, "seed": args.seed,
                                 "step_index": args.step, "walk_steps": args.steps,
                                 "steps_before": len(steps),
                                 "distance_before": distance_from_defaults(row.levels())},
                         binary=args.binary)
    if not shrink.shows(shrink.steps):
        sys.stderr.write("the step list up to step %d does not show a %s "
                         "disagreement in a fresh session\n" % (args.step, args.field))
        write_json(state_path, shrink.state_json())
        return None
    return shrink


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
