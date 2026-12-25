"""The fault sweep over walks (edit_model/faultsweep.py): each block command,
Undo and Redo of a seeded walk runs out of memory where it stands in the walk,
at every allocation it takes, and is made whole or not at all.

``EDIT_MODEL_FAULT_BUDGET=rows,seeds,steps`` sets the size (rows 0 is all of
the array); without it one short walk runs.  ``EDIT_MODEL_OUT`` names a
folder for one JSON of each walk.
"""
import json
import os

import pytest

pytest.importorskip("pyte")

from edit_model import covering, faultsweep, walk  # noqa: E402

N_ROWS, N_SEEDS, N_STEPS = faultsweep.budget()
CASES = [(row, seed) for row in walk.pick_rows(covering.load(), N_ROWS) for seed in range(1, N_SEEDS + 1)]
SECONDS_A_STEP = 12         # a walk of 150 steps types its prefix some hundred times


def _leave(result):
    out = os.environ.get("EDIT_MODEL_OUT")
    if out:
        with open(os.path.join(out, "fault-%s.json" % result["walk"]), "w", encoding="utf-8") as fh:
            json.dump(result, fh)


# @scenario SC-edit-model-33
@pytest.mark.wpe_row_budget(max(120, N_STEPS * SECONDS_A_STEP))
@pytest.mark.parametrize("row,seed", CASES, ids=["%s-s%d" % (r.name, s) for r, s in CASES])
def test_a_command_of_a_walk_that_runs_out_of_memory_is_made_whole_or_not_at_all(tmp_path, row, seed):
    result = faultsweep.Sweep(str(tmp_path), row, seed, N_STEPS).run().result()
    _leave(result)
    assert not result["lost"], result["lost"]
    assert not result["wrong"], "%d wrong; the first: %r" % (len(result["wrong"]), result["wrong"][0])


# @scenario SC-edit-model-33
def test_the_sweep_names_what_a_refusal_changed():
    """The comparison itself: a state is the same only when the text, the
    block, the markers and the records of both lists are."""
    state = {"text": [("H", b"ab")], "markers": [(0, 1)], "undo records": ["R"]}
    assert faultsweep.differs(state, dict(state)) == []
    for field, other in (("text", [("S", b"ab")]), ("markers", [(1, 0)]), ("undo records", [])):
        assert faultsweep.differs(state, dict(state, **{field: other})) == [field]
    assert faultsweep.differs(state, None) == ["the window"]


STATE = {"text": [("S", b"alpha "), ("H", b"beta")], "line breaks": 0, "cursor": (1, 2), "block": ((0, 0), (1, 2)),
         "markers": [(0, 1)], "breakpoints": [0], "undo steps": 2, "redo steps": 0, "undo records": ["a", "b"],
         "redo records": [], "clipboard": [("H", b"beta")]}


# @scenario SC-edit-model-33
def test_only_the_cut_of_the_records_may_differ_when_the_end_of_the_key_filled_the_rows():
    """A command whose rows were filled as the key ended is right with one record less in its step; with anything else of
    what the user has changed as well, a letter or a place, it is a loss and stays one."""
    one_record = dict(STATE, **{"undo records": ["a"]})
    assert faultsweep.made_with_its_rows_filled_later(STATE, one_record)
    changed = {"text": [("S", b"alpha "), ("H", b"betA")], "line breaks": 1, "cursor": (1, 1), "block": ((0, 0), (1, 1)),
               "markers": [(0, 2)], "breakpoints": [], "undo steps": 1, "redo steps": 1, "redo records": ["r"],
               "clipboard": []}
    assert set(changed) == set(STATE) - {"undo records"}, "every field has its loss here"
    for field, other in changed.items():
        assert not faultsweep.made_with_its_rows_filled_later(STATE, dict(one_record, **{field: other})), field
    assert not faultsweep.made_with_its_rows_filled_later(STATE, dict(STATE)), "that is made whole"
    assert not faultsweep.made_with_its_rows_filled_later(STATE, None)
