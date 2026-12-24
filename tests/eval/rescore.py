#!/usr/bin/env python3
"""Score the answers a run kept again, with the scorer as it is now, without asking the model.

    tests/.venv/bin/python tests/eval/rescore.py out/<stamp>.jsonl [--out PREFIX] [--panes]

``--panes`` reads each answer again from the screen the run kept (``<label>.pane``) with the runner's present
reader of the pane, and not from the kept answer.

A run keeps, for every row, the model's last reply (``out/<stamp>/traces/<label>.answer``) and, for a row that
did not pass, the folder it worked in (``out/<stamp>/keep/<label>``).  The rows are read from the ``.jsonl``;
nothing of the first table or the first ``.jsonl`` is changed.  For each row:

* a row that did not pass is scored again from its kept folder with its kept answer (the whole of ``score_repo``,
  the files, the answer, the build and the test);
* a row that passed has its answer matched again by the checks' present patterns, so a pattern made stricter
  shows as a row that no longer holds.

Writes ``<PREFIX>.jsonl`` and ``<PREFIX>.md`` (default ``out/<stamp>.rescored``) and prints, for each lane, the
rows right and the tasks right by majority before and after.  A row's outcome is ``done`` and the three checks.
"""
import json
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

import score  # noqa: E402


def right(row):
    return bool(row["done"] and row["files_ok"] and row["build_ok"] and row["test_ok"])


def label_of(row):
    return "%s-%s-%s-r%s" % (row["task"], row["lane"], row["model"].replace(":", "-"), row["run"])


def read_text(path):
    try:
        with open(path, encoding="utf-8", errors="replace") as fh:
            return fh.read()
    except OSError:
        return None


def answer_from_pane(pane_text):
    """The final reply of a kept screen (``.pane``), read as the runner reads it today: the pane's mark taken off
    each line, the reply the lines around the last DONE line up to the editor's own lines."""
    import lanes.xwpe_common as common
    driver = common.import_driver(os.path.join(os.path.dirname(HERE), ""), os.path.join(HERE, "wpe"))
    lines = [driver.strip_row_mark(line) for line in pane_text.split("\n")]
    text, complete = common.final_reply(lines)
    return text if complete else ""


def rescored_row(row, run_dir, from_pane=False):
    """The row as the scorer of today reads it; the row itself when its answer or folder was not kept.
    With ``from_pane`` the answer is read again from the kept screen, not taken from the kept answer."""
    label = label_of(row)
    answer = read_text(os.path.join(run_dir, "traces", label + ".answer"))
    if from_pane:
        pane = read_text(os.path.join(run_dir, "traces", label + ".pane"))
        if pane is not None:
            answer = answer_from_pane(pane)
    kept = os.path.join(run_dir, "keep", label)
    if answer is None or row["lane"] == "xwpe-mock" or not row["task"].startswith("E"):
        return row
    new = dict(row)
    if not right(row) and os.path.isdir(kept):
        result = score.score_repo(kept, row["task"], answer)
        for key in ("files_ok", "build_ok", "test_ok"):
            new[key] = result[key]
        new["notes"] = (row.get("notes") or "") + "; rescored: " + ("; ".join(result["notes"]) or "ok")
    elif right(row):
        why = score.check_answer(answer, score.load_checks(row["task"]))
        if why:
            new["files_ok"] = False
            new["notes"] = (row.get("notes") or "") + "; rescored: " + why
    return new


def majority(rows):
    by = {}
    for row in rows:
        by.setdefault(row["task"], []).append(right(row))
    return sum(1 for runs in by.values() if sum(runs) * 2 > len(runs)), len(by)


def summary(before, after):
    """The lines that compare the two scorings, a lane at a time."""
    lines = []
    for lane in sorted({r["lane"] for r in before}):
        old = [r for r in before if r["lane"] == lane]
        new = [r for r in after if r["lane"] == lane]
        lines.append("%s: rows right %d -> %d of %d; tasks right by majority %d -> %d of %d" % (
            lane, sum(map(right, old)), sum(map(right, new)), len(old),
            majority(old)[0], majority(new)[0], majority(new)[1]))
        for a, b in zip(old, new):
            if right(a) != right(b):
                lines.append("  %s run %s: %s -> %s" % (a["task"], a["run"], "right" if right(a) else "wrong",
                                                       "right" if right(b) else "wrong"))
    return lines


def main(argv):
    if not argv or argv[0].startswith("-"):
        sys.stderr.write(__doc__)
        return 2
    jsonl = argv[0]
    prefix = argv[argv.index("--out") + 1] if "--out" in argv else os.path.splitext(jsonl)[0] + ".rescored"
    run_dir = os.path.splitext(jsonl)[0]
    with open(jsonl) as fh:
        before = [json.loads(line) for line in fh if line.strip()]
    after = [rescored_row(row, run_dir, "--panes" in argv) for row in before]
    with open(prefix + ".jsonl", "w") as fh:
        for row in after:
            fh.write(json.dumps(row) + "\n")
    with open(prefix + ".md", "w") as fh:
        fh.write(score.render_table(after))
    for line in summary(before, after):
        print(line)
    print("written: %s.jsonl, %s.md" % (prefix, prefix))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
