"""The search that turns a long walk into the shortest keys that show a
disagreement, run against a planted failure and no editor.

A walk of a few hundred steps is no reproduction a user can read, so the
shrinker takes steps away while the disagreement still comes, and then moves
the option row toward the defaults.  These rows hold it to that: the planted
minimum is found, a spent bound leaves a list that still shows the failure,
the state of a run survives a trip through its file, a key style with no key
for a step is refused before a session is started for it, and the option row
ends as near the defaults as the failure allows.
"""
import json
import random

import pytest

pytest.importorskip("pyte")

from edit_model import model, option_row, shrink, walk  # noqa: E402

# A walk of this many steps whose failure needs two of them, far apart: no
# part of a fine cut holds both, so only the rest of a part finds it.
PLANTED_STEPS = 30
PLANTED_FIRST = 4
PLANTED_LAST = 25
PLANTED_PAIR = (("block_begin", None), ("block_end", None))
# How many candidates the search may ask for a list this size before it is
# trying them all: ddmin is logarithmic in the good case, and this bound is
# what a reader can check the cost against.
PLANTED_CALL_BOUND = 4 * PLANTED_STEPS
# A bound this small cannot finish the search, so what it leaves is the
# shortest list the search had accepted, and that list still shows the
# failure.
PLANTED_RUNS = 8
# The sessions the option descent may start in the planted row.
LEVEL_RUNS = 60
# The step list the planted option rows are asked about: two steps every key
# style has a key for.
LEVEL_STEPS = (("type", b"x"), ("undo", None))
# An option row far from the defaults (the levels of a row of the array), and
# the one level of it the planted failure needs.
FAR_LEVELS = {
    "keys": "modern", "block": "wordstar", "ins": "overwrite", "autoindent": "always",
    "width": "40", "tabn": "1", "numundo": "0", "autosave": "off", "endmark": "off",
    "file": "mixed.c", "breakpoints": "two", "clipboard": "oneline", "alt_j": "off",
    "window": "file", "windows": "one", "trim": "on", "ending": "keep",
}
NEEDED_TABN = "4"
UNUSED_BASE = "unused"
PLANTED_SEED = 1
# A walk of this many steps, drawn with the seed a row of the array gives it,
# and the cut of it a replay is asked to stop at.
REPLAY_SEED = "r000-modern-1"
REPLAY_STEPS = 60
REPLAY_SHORT = 7


def planted_walk():
    """The steps of a walk whose failure needs the two of PLANTED_PAIR."""
    steps = [("type", b"x")] * PLANTED_STEPS
    steps[PLANTED_FIRST] = PLANTED_PAIR[0]
    steps[PLANTED_LAST] = PLANTED_PAIR[1]
    return steps


def shows_planted(steps):
    """Does this step list still show the planted failure?"""
    names = [name for name, _arg in steps]
    return PLANTED_PAIR[0][0] in names and PLANTED_PAIR[1][0] in names


def needs_tabn(levels):
    """The planted option-row failure: one level of one factor, which the
    defaults do not have."""
    return levels["tabn"] == NEEDED_TABN


class PlantedShrink(shrink.Shrink):
    """A shrink whose disagreement is a predicate over the option levels, so
    the descent toward the defaults runs with no editor and no session."""

    def __init__(self, levels, steps, needs, bound):
        shrink.Shrink.__init__(self, PLANTED_SEED, shrink.Target(model.F_MARKS),
                               UNUSED_BASE, shrink.Runs(bound), steps=steps,
                               levels=levels)
        self.needs = needs
        self.asked = []

    def shows(self, steps, levels=None):
        """The planted answer for these levels; the candidate is counted, so
        a row can say how many the descent asked."""
        self.asked.append(dict(levels or self.levels))
        return self.needs(dict(levels or self.levels))


# @scenario SC-edit-model-72
def test_the_smallest_step_list_of_a_failure_two_steps_apart_is_found():
    """A failure that needs two steps of the walk, twenty of them apart, is
    shrunk to those two and to nothing else: the search tries the rest of the
    list beside every part of it, which is the only way to keep two steps
    that no part of a fine cut holds together."""
    calls = []

    def shows(steps):
        calls.append(steps)
        return shows_planted(steps)

    got = shrink.ddmin(planted_walk(), shows)
    assert got == list(PLANTED_PAIR), got
    assert shows_planted(got)
    for i in range(len(got)):
        assert not shows_planted(got[:i] + got[i + 1:]), "a step of it can go"
    assert len(calls) <= PLANTED_CALL_BOUND, len(calls)


# @scenario SC-edit-model-73
def test_a_spent_bound_leaves_the_shortest_list_that_still_shows_the_failure():
    """A shrink whose sessions run out stops where it is: the list it leaves
    is shorter than the walk it started from and still shows the failure, the
    bound says how many sessions were spent, and a candidate refused for the
    bound starts none."""
    runs = shrink.Runs(PLANTED_RUNS)
    asked = []

    def shows(steps):
        asked.append(steps)
        if not runs.take():
            return False
        return shows_planted(steps)

    got = shrink.ddmin(planted_walk(), shows, stop=runs.exhausted)
    assert runs.exhausted() and runs.spent == PLANTED_RUNS
    assert runs.left() == 0
    assert shows_planted(got), got
    assert len(got) < PLANTED_STEPS, got
    assert len(asked) >= runs.spent


# @scenario SC-edit-model-74
def test_a_candidate_that_presses_undo_in_alt_js_mode_is_never_run():
    """While Alt-J's mode is on a control key is typed, so a candidate list
    with Undo in it is no walk: the shrink of a disagreement found by a walk
    once ended on "literal_toggle, type q, undo", where Ctrl-U was typed."""
    levels = dict((f, lv[0]) for f, lv in option_row.FACTORS.items())
    levels["alt_j"] = "on"
    typing = [("type", b"q"), ("type", b"x")]
    assert shrink.literal_mode_keeps_to_typing(levels, typing)
    assert not shrink.literal_mode_keeps_to_typing(levels, typing + [("undo", None)])
    assert shrink.literal_mode_keeps_to_typing(
        levels, typing + [("literal_toggle", None), ("undo", None)])
    levels["alt_j"] = "off"
    assert shrink.literal_mode_keeps_to_typing(levels, [("undo", None)])
    assert not shrink.literal_mode_keeps_to_typing(
        levels, [("literal_toggle", None), ("undo", None)])


# @scenario SC-edit-model-74
def test_a_long_list_gets_sessions_in_proportion_to_its_steps(monkeypatch):
    """A walk of 90 steps shrunk with 80 sessions never converged (most
    candidates do not show the failure, so ddmin tries many parts).  With no
    bound named, the room grows with the list; a bound named is kept."""
    monkeypatch.delenv(shrink.SHRINK_RUNS_ENV, raising=False)
    steps = [("down", None)] * 90
    runs = shrink.Runs(shrink.DEFAULT_SHRINK_RUNS)
    shrink.bound_for_steps(runs, steps)
    assert runs.bound == 90 * shrink.SHRINK_RUNS_PER_STEP
    short = shrink.Runs(shrink.DEFAULT_SHRINK_RUNS)
    shrink.bound_for_steps(short, steps[:5])
    assert short.bound == shrink.DEFAULT_SHRINK_RUNS
    named = shrink.Runs(40)
    shrink.bound_for_steps(named, steps, wanted=40)
    assert named.bound == 40
    monkeypatch.setenv(shrink.SHRINK_RUNS_ENV, "55")
    from_env = shrink.Runs(55)
    shrink.bound_for_steps(from_env, steps)
    assert from_env.bound == 55


# @scenario SC-edit-model-74
def test_a_state_file_carries_the_step_list_the_target_and_the_record():
    """What a run leaves behind is what the next one continues from: the step
    list with the bytes an action typed and the tuple it took, the
    disagreement the search is held to, the levels it had reached, and the
    answer of every candidate it asked, so no session is started twice for
    one candidate."""
    steps = [("type", "é".encode()), ("replace_all", (b"a", b"ZZ")),
             ("option_set", ("tabn", 4)), ("marker_set", 7), ("undo", None)]
    text = json.dumps(shrink.steps_to_json(steps))
    assert shrink.steps_from_json(json.loads(text)) == steps

    found = {"field": model.F_MARKS, "action": "undo",
             "rules": ["undo_line_cursor (manual, docs/chapters/editor.texi:64-65)"],
             "model": ((1, 0), (1, 0)), "editor": ((0, 0), (1, 0))}
    target = shrink.Target(model.F_MARKS, exact=True)
    target.adopt(found)
    assert (target.action, target.rules, target.model) == \
        ("undo", ["undo_line_cursor"], [[1, 0], [1, 0]])
    again = shrink.Target.from_json(json.loads(json.dumps(target.to_json())))
    assert again.to_json() == target.to_json() and again.matches(found)
    other = dict(found, rules=["undo_marks_span (code, we_buffer.c)"])
    assert target.matches(found) and not target.matches(other)
    assert not target.matches(dict(found, field=model.F_CURSOR))
    assert not target.matches(dict(found, model=((2, 0), (2, 0))))
    loose = shrink.Target(model.F_MARKS, field_only=True)
    assert loose.matches(other) and loose.matches(found)

    runs = shrink.Runs(5)
    assert runs.take() and runs.spent == 1
    runs.cache[shrink.candidate_key(steps, FAR_LEVELS)] = True
    back = shrink.Runs.from_json(json.loads(json.dumps(runs.to_json())))
    assert back.spent == 1 and back.bound == 5 and back.cache == runs.cache
    assert shrink.candidate_key(steps, FAR_LEVELS) == \
        shrink.candidate_key(list(steps), dict(FAR_LEVELS))
    assert shrink.candidate_key(steps, FAR_LEVELS) != \
        shrink.candidate_key(steps[:-1], FAR_LEVELS)


# @scenario SC-edit-model-75
def test_a_step_the_key_style_has_no_key_for_is_never_replayed():
    """A candidate whose option row changed the key style to one with no key
    for a step of the walk is refused before a session is started for it:
    replaying it would send a key that means something else in that style,
    and the shrink would keep a candidate showing another disagreement.  So
    is a pair of levels no session can have."""
    modern = dict(shrink.DEFAULT_LEVELS, keys="modern")
    old = dict(shrink.DEFAULT_LEVELS, keys="old")
    line_command = [("comment_toggle", None)]
    assert shrink.buildable(modern, line_command)
    assert not shrink.buildable(old, line_command)
    assert shrink.buildable(old, [("undo", None), ("type", b"x")])
    impossible = dict(shrink.DEFAULT_LEVELS, breakpoints="two", file="empty.txt")
    assert not shrink.buildable(impossible, [("undo", None)])


# @scenario SC-edit-model-76
def test_the_option_row_moves_toward_the_defaults_while_the_disagreement_stays():
    """An option row far from the defaults ends as near them as the failure
    allows: every factor the disagreement does not need takes its default
    level, the one it needs keeps the nearest level that still shows it, and
    a pass that changes nothing ends the search."""
    out = PlantedShrink(FAR_LEVELS, LEVEL_STEPS, needs_tabn, LEVEL_RUNS)
    assert shrink.distance_from_defaults(FAR_LEVELS) > 1
    out.shrink_options()
    assert out.levels["tabn"] == NEEDED_TABN
    assert shrink.distance_from_defaults(out.levels) == \
        shrink.level_index("tabn", NEEDED_TABN)
    for factor, level in out.levels.items():
        if factor != "tabn":
            assert level == shrink.DEFAULT_LEVELS[factor], factor
    assert out.phase == "done"
    assert out.asked, "the descent asked nothing"
    assert all(not option_row.violates(levels) for levels in out.asked)


# @scenario SC-edit-model-79
def test_a_walk_runs_again_from_the_step_list_it_was_drawn_as():
    """The steps a walk drew are kept in the order they were handed out, and
    a drawer given that list runs them again and draws nothing else: a
    shrunk list is the walk it came from, and a row can be written from it
    without the seed that drew it."""
    drew = walk.Drawer(random.Random(REPLAY_SEED))
    state = model.State()
    steps = [drew.next(state) for _ in range(REPLAY_STEPS)]
    assert drew.drawn == steps
    again = walk.replay(random.Random(REPLAY_SEED), steps)
    assert [again.next(state) for _ in range(REPLAY_STEPS)] == steps
    assert again.queue == [] and again.drawn == steps
    # a shorter list stops where the list ends, and never draws past it
    short = walk.replay(random.Random(REPLAY_SEED), steps[:REPLAY_SHORT])
    assert [short.next(state) for _ in range(REPLAY_SHORT)] == steps[:REPLAY_SHORT]
    assert short.drawn == steps[:REPLAY_SHORT]
