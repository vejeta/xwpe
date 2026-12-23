"""The wpe_row_budget mark: a row asks the row clock for more seconds than its record would give it.

A row whose steps are many git reads is timed on an idle machine and cut by its own record on a busy one.  The
mark raises the budget to its seconds times the wait scale and never lowers one the record gives.
"""
import conftest
import gui_owner


class _Mark:
    def __init__(self, *args):
        self.args = args


class _Item:
    def __init__(self, mark):
        self._mark = mark

    def get_closest_marker(self, name):
        return self._mark if name == "wpe_row_budget" else None


def test_a_row_without_the_mark_asks_for_nothing():
    assert conftest.marked_budget_s(_Item(None)) == 0.0


def test_a_row_with_the_mark_asks_for_its_seconds():
    assert conftest.marked_budget_s(_Item(_Mark(300))) == 300.0


def test_the_mark_raises_the_budget_and_never_lowers_it(monkeypatch):
    monkeypatch.delenv(gui_owner.ROW_BUDGET_VAR, raising=False)
    known = conftest.row_budget_s("tests/test_unknown_row.py::row")
    scale = gui_owner.wait_scale()
    assert conftest.row_budget_s("tests/test_unknown_row.py::row", 10) == known
    above = known + 100            # seconds at scale 1, more than the recorded budget at any scale
    assert conftest.row_budget_s("tests/test_unknown_row.py::row", above) == above * scale


def test_a_budget_named_by_the_run_is_not_changed_by_the_mark(monkeypatch):
    monkeypatch.setenv(gui_owner.ROW_BUDGET_VAR, "7")
    assert conftest.row_budget_s("tests/test_unknown_row.py::row", 300) == 7.0
