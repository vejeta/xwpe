"""The shares a job takes of a layer's rows (tests/harness/harness.py shard_of).

The sanitizer layer is about an hour of rows, more than one runner's job may take, so a job runs one share of
it.  A share must hold every row exactly once between the shares, take nearly the same time as the others
whatever file a row is in, and be the same on every machine, or a row would run twice, never, or a job would
end past its cut.
"""
import os
import sys

HARNESS = os.path.join(os.path.dirname(os.path.abspath(__file__)), "harness")
sys.path.insert(0, HARNESS)
try:
    import harness
finally:
    sys.path.pop(0)

SHARES = 4
# One file with a few long rows and one with many short ones, a record that lacks a row of each file, and a
# file the record has never seen.
RECORD = {"tests/a.py::long%d" % i: [300.0 + i, "run-1"] for i in range(6)}
RECORD.update({"tests/b.py::short%d" % i: [2.0, "run-1"] for i in range(60)})
NODES = (["tests/a.py::long%d" % i for i in range(6)] + ["tests/a.py::new_in_a"] +
         ["tests/b.py::short%d" % i for i in range(60)] + ["tests/b.py::new_in_b", "tests/c.py::unseen"])


def _shares():
    return [harness.shard_of(NODES, RECORD, k, SHARES) for k in range(SHARES)]


def _load(share):
    weights = harness.row_weights(NODES, RECORD)
    return sum(weights[n] for n in share)


def test_every_row_is_in_exactly_one_share():
    taken = [n for share in _shares() for n in share]
    assert sorted(taken) == sorted(NODES), "a row was run twice or never"


def test_the_shares_take_nearly_the_same_time():
    loads = [_load(s) for s in _shares()]
    heaviest_row = max(harness.row_weights(NODES, RECORD).values())
    assert max(loads) - min(loads) <= heaviest_row, loads


def test_a_row_the_record_lacks_weighs_the_mean_of_its_file_and_an_unseen_file_one_second():
    weights = harness.row_weights(NODES, RECORD)
    assert weights["tests/a.py::new_in_a"] == sum(300.0 + i for i in range(6)) / 6
    assert weights["tests/b.py::new_in_b"] == 2.0
    assert weights["tests/c.py::unseen"] == harness.UNTIMED_ROW_S


def test_the_same_rows_give_the_same_shares_and_each_share_keeps_the_collection_order():
    again = _shares()
    assert again == _shares()
    for share in again:
        assert share == [n for n in NODES if n in set(share)]
