"""The parts of a long test file are the whole file, once (tests/rows_part.py)."""
import os
import subprocess
import sys

import pytest

import rows_part

HERE = os.path.dirname(os.path.abspath(__file__))
THIS = "tests/test_rows_part.py"
COLLECT_S = 60             # pytest's own start and the collection of this file


# @scenario SC-child-wait-17
@pytest.mark.parametrize("count", [0, 1, 2, 7, 86])
@pytest.mark.parametrize("parts", [1, 2, 3, 5])
def test_the_parts_together_are_every_row_once(count, parts):
    rows = ["row %d" % n for n in range(count)]
    split = [rows_part.kept_and_left(rows, "%d/%d" % (k, parts)) for k in range(1, parts + 1)]
    assert sorted(row for kept, _ in split for row in kept) == sorted(rows)
    for kept, left in split:
        assert sorted(kept + left) == sorted(rows)
    assert rows_part.kept_and_left(rows, "") == (rows, [])


# @scenario SC-child-wait-17
@pytest.mark.parametrize("word", ["0/3", "4/3", "1/0", "3", "a/b", "1/3 ", "-1/3"])
def test_a_word_that_is_no_part_is_refused(word):
    with pytest.raises(ValueError, match="a part is K/N"):
        rows_part.kept_and_left(["a", "b"], word)


def _collected(word):
    """The rows pytest collects of this file when it is asked for the part @word, and its exit status."""
    done = subprocess.run([sys.executable, "-m", "pytest", "--collect-only", "-q", "-p", "no:cacheprovider", THIS],
                          cwd=os.path.dirname(HERE), env=dict(os.environ, **{rows_part.VARIABLE: word}),
                          stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, timeout=COLLECT_S)
    return [line for line in done.stdout.split("\n") if line.startswith(THIS + "::")], done


# @scenario SC-child-wait-17
def test_pytest_runs_the_part_it_is_asked_for():
    whole, done = _collected("")
    assert done.returncode == 0 and len(whole) > 3, done.stdout
    parts = [_collected("%d/3" % k)[0] for k in (1, 2, 3)]
    assert sorted(sum(parts, [])) == sorted(whole), parts
    _, done = _collected("4/3")
    assert done.returncode != 0 and "a part is K/N" in done.stdout, done.stdout
