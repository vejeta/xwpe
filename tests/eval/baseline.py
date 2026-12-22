#!/usr/bin/env python3
"""One command: the editor's agent on a local model, every task, one table.

    tests/.venv/bin/python tests/eval/baseline.py MODEL [--dry-run]
        [--tasks E01,E02] [--runs N] [--deadline-s S] [--endpoint URL]

Before any model is asked for anything it checks what a run needs and says
what is missing: the terminal binary `wpe`, the model server answering at the
endpoint, and MODEL among the models the server holds.  It then prints the
plan (tasks, runs, the longest the run can take) and the exact `run.py` line,
and, unless `--dry-run`, runs it: the suite's self-test with the scripted
backend first, then the local lane.  The table has one row per task, model and
run, in `tests/eval/out/<stamp>.md`; its path is the last line printed.

`--dry-run` stops after the plan.  Neither the preflight nor the plan loads a
model: the server is asked for its list of models and nothing else.
"""
import argparse
import json
import os
import subprocess
import sys
import urllib.error
import urllib.request

HERE = os.path.dirname(os.path.abspath(__file__))
TESTS_DIR = os.path.dirname(HERE)
REPO_ROOT = os.path.dirname(TESTS_DIR)
sys.path.insert(0, HERE)

import run as runner  # noqa: E402
from lanes import xwpe_ollama  # noqa: E402

BIN_NAME = "wpe"
TAGS_PATH = "/api/tags"
ASK_S = 5
# The scripted self-test the runner makes first: measured at about a minute and a half.
SELFTEST_S = 120
EXIT_PROBLEM = 2


def models_of(endpoint):
    """(names the server holds, None) or (None, why it could not be asked)."""
    try:
        with urllib.request.urlopen(endpoint.rstrip("/") + TAGS_PATH, timeout=ASK_S) as answer:
            body = json.loads(answer.read().decode("utf-8", "replace"))
    except (urllib.error.URLError, OSError, ValueError) as exc:
        return None, "no model server answers at %s (%s)" % (endpoint, exc)
    return [m.get("name", "") for m in body.get("models", [])], None


def holds(names, model):
    """Does the server hold MODEL: its exact name, or its name without a tag when the tag is `latest`."""
    return model in names or (":" not in model and model + ":latest" in names)


def problem_of(args):
    """The first thing that makes a run pointless, or None."""
    binary = os.path.abspath(args.bin)
    if os.path.basename(binary) != BIN_NAME or not os.access(binary, os.X_OK):
        return "the terminal binary %s is not built (configure --enable-ai, make, and it must be named wpe)" % binary
    names, why = models_of(args.endpoint)
    if why:
        return why
    if not holds(names, args.model):
        have = ", ".join(sorted(names)) or "none"
        return ("the server holds no model called %s (it holds: %s); pull it first, for example `ollama pull %s`"
                % (args.model, have, args.model))
    return None


def run_line(args):
    """The words of the run.py command this plan stands for."""
    words = [sys.executable, os.path.join(HERE, "run.py"), "--lanes", "local", "--models", args.model,
             "--runs", str(args.runs), "--endpoint", args.endpoint, "--bin", os.path.abspath(args.bin)]
    if args.tasks:
        words += ["--tasks", args.tasks]
    if args.deadline_s:
        words += ["--deadline-s", str(args.deadline_s)]
    return words


def plan_of(args):
    """(number of tasks, the longest the run can take in seconds)."""
    tasks = [t for t in args.tasks.split(",") if t] or runner.all_tasks()
    deadline = args.deadline_s or runner.LOCAL_DEADLINE_S
    return len(tasks), SELFTEST_S + len(tasks) * args.runs * deadline


def tables_in(folder):
    """The names of the tables a run leaves in @folder (none when it is not there yet)."""
    if not os.path.isdir(folder):
        return set()
    return {n for n in os.listdir(folder) if n.endswith(".md")}


def hours(seconds):
    return "%dh%02d" % (seconds // 3600, seconds % 3600 // 60)


def parse(argv):
    p = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    p.add_argument("model", help="the name the server knows the model by")
    p.add_argument("--tasks", default="", help="comma list of fixture ids (default: all)")
    p.add_argument("--runs", type=int, default=1)
    p.add_argument("--deadline-s", type=int, default=0, help="per run (default %d)" % runner.LOCAL_DEADLINE_S)
    p.add_argument("--endpoint", default=xwpe_ollama.DEFAULT_ENDPOINT)
    p.add_argument("--bin", default=os.path.join(REPO_ROOT, BIN_NAME))
    p.add_argument("--dry-run", action="store_true", help="check and print the plan; start nothing")
    return p.parse_args(argv)


def main(argv):
    args = parse(argv)
    why = problem_of(args)
    if why:
        sys.stderr.write("baseline: %s\n" % why)
        return EXIT_PROBLEM
    count, longest = plan_of(args)
    line = run_line(args)
    print("baseline: %d task(s), %d run(s) each, model %s at %s" % (count, args.runs, args.model, args.endpoint))
    print("baseline: at most %s (self-test %d s, then up to %d s a run)"
          % (hours(longest), SELFTEST_S, args.deadline_s or runner.LOCAL_DEADLINE_S))
    print("baseline: " + " ".join(line))
    if args.dry_run:
        return 0
    out = os.path.join(HERE, "out")
    before = tables_in(out)
    status = subprocess.call(line, cwd=REPO_ROOT)
    made = sorted(tables_in(out) - before)
    if made:
        print("baseline: table " + os.path.join(out, made[-1]))
    return status


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
