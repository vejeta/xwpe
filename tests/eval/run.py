#!/usr/bin/env python3
"""The evaluation runner: tasks x lanes x models x runs, serial, one row each.

    tests/.venv/bin/python tests/eval/run.py --lanes mock --tasks E03
    tests/.venv/bin/python tests/eval/run.py --lanes local --tasks E01,E02,E03 \
        --models <ollama-model> --runs 1

``--lanes mock``   the scripted backend only: the suite's own self-test.
``--lanes local``  the self-test, then xwpe against the local Ollama server.
                   The model comes from ``--models`` or ``XWPE_AI_MODEL``.
``--lanes <name>`` the self-test, then a lane loaded from ``--lane-dir`` (or
                   ``XWPE_EVAL_LANE_DIR``): each ``*.py`` file there exposes
                   ``LANE`` and ``run(driver, ctx, model, endpoint)`` like
                   ``lanes/xwpe_ollama.py``.  Several lanes: a comma list.
``--lanes all``    the self-test, the local lanes and every lane of the lane
                   directory.  Refused without ``--lane-dir`` and
                   ``--budget-usd``.

A lane file may set ``LOCAL = True`` (it uses the local model server: it runs
with ``local``, on the same loaded model and window as the editor's lane) or
``HOSTED = "usd"`` / ``"requests"`` (it spends money or requests: refused
without ``--budget-usd``, one run per task whatever ``--models`` says, started
only while the running sum plus the task's own cap fits the budget).

Each run gets one scratch folder under /var/tmp holding ``repo/`` (the copy
the editor works in) and ``home/`` (its HOME and XDG roots).  The path is
printed when it is made and removed by exactly that path when the run is
scored; a copy that did not fully pass is first saved under
``out/<stamp>/keep/``.  Results go to ``out/<stamp>.jsonl`` (one row per
task, lane, model, run) and ``out/<stamp>.md`` (the table).

The runner unloads only a model it loaded itself.  If another model it did not
load is resident, it waits (at most 30 minutes, looking every minute) for the
server to be free of it, and skips the lane with a note otherwise.

A server that cannot be reached gives one row per task with ``end_reason``
``server-unreachable``.  An exception inside one run gives a row with
``end_reason`` ``exception`` and the suite goes on with the next run.
"""
import argparse
import json
import os
import shutil
import signal
import sys
import tempfile
import time
import urllib.error
import urllib.request

HERE = os.path.dirname(os.path.abspath(__file__))
TESTS_DIR = os.path.dirname(HERE)
REPO_ROOT = os.path.dirname(TESTS_DIR)
sys.path.insert(0, HERE)

import relay  # noqa: E402
import score  # noqa: E402
from lanes import external, xwpe_common, xwpe_mock, xwpe_ollama, xwpe_openai  # noqa: E402

SCRATCH_ROOT = "/var/tmp"
SCRATCH_PREFIX = "xwpe-eval-"
# The editor's own variable for its model: the runner's fallback for --models.
MODEL_ENV = "XWPE_AI_MODEL"
LANE_DIR_ENV = "XWPE_EVAL_LANE_DIR"
LANE_MOCK = "mock"
LANE_LOCAL = "local"
# The editor against a model server of the OpenAI shape (llama.cpp's): the endpoint names it.
LANE_OPENAI = "openai"
LANE_ALL = "all"
BUILTIN_LANES = (LANE_MOCK, LANE_LOCAL, LANE_OPENAI, LANE_ALL)
DEFAULT_TASK_CAP_USD = 0.50
DEFAULT_BUDGET_REQUESTS = 400
DEFAULT_TASK_MAX_REQUESTS = 80
LOCAL_DEADLINE_S = 25 * 60
MOCK_DEADLINE_S = 120
# Not copied into the editor's folder: the answer key must not be readable.
HIDDEN_FROM_COPY = ("checks.json", "expected", "hidden", "session.json")
SESSION_FILE = "session.json"
# Waiting for a model the runner did not load.
BUSY_WAIT_MAX_S = 30 * 60
BUSY_LOOK_S = 60
HTTP_TIMEOUT_S = 10
UNLOAD_TIMEOUT_S = 60
# The value of a row's ``window`` when the server reported none.
WINDOW_UNKNOWN = "window-unknown"


class TaskContext:
    """Everything one lane run needs about its scratch folder and task."""

    def __init__(self, task, scratch, deadline_s):
        self.task = task
        self.scratch = scratch
        self.repo = os.path.join(scratch, "repo")
        self.home = os.path.join(scratch, "home")
        self.trace_path = os.path.join(scratch, "trace")
        self.deadline_s = deadline_s
        with open(os.path.join(self.repo, "TASK.md")) as fh:
            self.task_text = fh.read()
        self.session = load_session(task)
        # Limits a hosted lane reads (per-task cost cap, request cap).
        self.options = dict(RUN_OPTIONS)


# Set by main(): the per-task limits handed to every lane through its context.
RUN_OPTIONS = {}


def load_session(task):
    """The fixture's ``session.json`` (the steps of a multi-step task and the
    answers to approval boxes), or {} for a task that is one goal."""
    path = os.path.join(score.fixture_dir(task), SESSION_FILE)
    if not os.path.isfile(path):
        return {}
    with open(path) as fh:
        return json.load(fh)


def copy_fixture_entry(source, name, repo):
    """Copy one file or one folder of the fixture into the editor's copy."""
    path = os.path.join(source, name)
    if os.path.isdir(path):
        shutil.copytree(path, os.path.join(repo, name))
    else:
        shutil.copy2(path, os.path.join(repo, name))


def make_scratch(task, deadline_s):
    """A fresh scratch folder holding the task's copy and an empty HOME."""
    scratch = tempfile.mkdtemp(prefix=SCRATCH_PREFIX, dir=SCRATCH_ROOT)
    print("scratch: %s" % scratch, flush=True)
    repo = os.path.join(scratch, "repo")
    os.makedirs(repo)
    source = score.fixture_dir(task)
    for name in sorted(os.listdir(source)):
        if name in HIDDEN_FROM_COPY:
            continue
        copy_fixture_entry(source, name, repo)
    home = os.path.join(scratch, "home")
    os.makedirs(os.path.join(home, ".config"))
    os.makedirs(os.path.join(home, ".local", "state"))
    return TaskContext(task, scratch, deadline_s)


def remove_scratch(scratch):
    """Remove exactly the folder this run made, nothing else."""
    shutil.rmtree(scratch)
    print("removed: %s" % scratch, flush=True)


# -- the local model server --------------------------------------------------

class OllamaGuard:
    """Who is loaded on the local server, and what the runner may unload."""

    def __init__(self, endpoint):
        self.endpoint = endpoint.rstrip("/")
        self.loaded_by_us = set()
        # The first window the server reported for each model.
        self.windows = {}

    def _call(self, path, body=None, timeout=HTTP_TIMEOUT_S):
        data = None if body is None else json.dumps(body).encode()
        req = urllib.request.Request(self.endpoint + path, data=data)
        if data is not None:
            req.add_header("Content-Type", "application/json")
        with urllib.request.urlopen(req, timeout=timeout) as resp:
            return json.loads(resp.read().decode() or "{}")

    def resident(self):
        """The models now loaded: a list of the server's /api/ps entries."""
        return self._call("/api/ps").get("models", [])

    @staticmethod
    def same_model(name, wanted):
        return name == wanted or name == wanted + ":latest"

    def others_resident(self, model):
        return [m["name"] for m in self.resident()
                if not self.same_model(m["name"], model)]

    def wait_until_free(self, model):
        """None when the server holds no other model, else a skip note.

        Never unloads a model the runner did not load: it waits."""
        waited = 0
        while True:
            others = self.others_resident(model)
            if not others:
                return None
            if waited >= BUSY_WAIT_MAX_S:
                return "server busy with %s; lane skipped" % ",".join(others)
            print("waiting: %s is loaded by someone else (%ds)"
                  % (",".join(others), waited), flush=True)
            time.sleep(BUSY_LOOK_S)
            waited += BUSY_LOOK_S

    def was_loaded(self, model):
        return any(self.same_model(m["name"], model) for m in self.resident())

    def note_loaded(self, model, was_loaded_before):
        """Remember a model the runner brought in; return its window, if any."""
        window = None
        for entry in self.resident():
            if self.same_model(entry["name"], model):
                window = entry.get("context_length")
                if not was_loaded_before:
                    self.loaded_by_us.add(model)
        return window

    def unload_ours(self, model):
        """Unload ``model`` only when this runner loaded it."""
        if model not in self.loaded_by_us:
            return
        self._call("/api/generate", {"model": model, "keep_alive": 0},
                   timeout=UNLOAD_TIMEOUT_S)
        self.loaded_by_us.discard(model)
        print("unloaded: %s" % model, flush=True)


class ServerGuard:
    """The guard of a server that speaks the OpenAI shape (llama.cpp's).

    Such a server holds the model it was started with: there is no list of
    resident models to wait on, nothing the runner loads and so nothing it may
    unload.  It does report its window, and the runner reads it once for each
    lane and model so that two lanes on one server are compared only at the
    same window (``check_window``): the same fields the editor reads
    (``meta.n_ctx`` of llama.cpp, ``max_model_len`` of vLLM,
    ``loaded_context_length`` of LM Studio) in the list of models, and
    llama-server's ``/props`` when the list gives none."""

    def __init__(self, endpoint):
        self.endpoint = endpoint.rstrip("/")
        self.windows = {}

    def wait_until_free(self, model):
        return None

    def was_loaded(self, model):
        return True

    def _get(self, url):
        with urllib.request.urlopen(urllib.request.Request(url), timeout=HTTP_TIMEOUT_S) as resp:
            return json.loads(resp.read().decode() or "{}")

    @staticmethod
    def window_of_entry(entry):
        """The window one entry of the list of models reports, or None."""
        meta = entry.get("meta") if isinstance(entry.get("meta"), dict) else {}
        for value in (meta.get("n_ctx"), entry.get("max_model_len"), entry.get("loaded_context_length")):
            if isinstance(value, int) and not isinstance(value, bool) and value > 0:
                return value
        return None

    def note_loaded(self, model, was_loaded_before):
        """The window the server reports for ``model`` now, None when it reports none."""
        listing = self._get(self.endpoint + "/models").get("data", [])
        entries = [e for e in listing if isinstance(e, dict)]
        chosen = [e for e in entries if e.get("id") == model] or entries[:1]
        window = self.window_of_entry(chosen[0]) if chosen else None
        if window:
            return window
        root = self.endpoint[:-len("/v1")] if self.endpoint.endswith("/v1") else self.endpoint
        try:
            settings = self._get(root + "/props").get("default_generation_settings", {})
        except (urllib.error.URLError, OSError, ValueError):
            return None
        value = settings.get("n_ctx") if isinstance(settings, dict) else None
        return value if isinstance(value, int) and not isinstance(value, bool) and value > 0 else None

    def unload_ours(self, model):
        return None


# -- one run -----------------------------------------------------------------

def passed_everything(row):
    return bool(row["done"] and row["files_ok"] and row["build_ok"]
                and row["test_ok"])


def keep_failed_copy(ctx, out_dir, label):
    """Save the copy and its trace under out/<stamp>/keep/ before removal."""
    keep = os.path.join(out_dir, "keep", label)
    shutil.copytree(ctx.repo, keep)
    if os.path.exists(ctx.trace_path):
        shutil.copy2(ctx.trace_path, os.path.join(keep, "..", label + ".trace"))
    return keep


def save_answer(out_dir, label, answer_text, pane_text):
    """The reply the scorer read the answer from (``.answer``) and the whole
    pane it was taken from (``.pane``), kept beside the trace."""
    folder = os.path.join(out_dir, "traces")
    os.makedirs(folder, exist_ok=True)
    with open(os.path.join(folder, label + ".answer"), "w") as fh:
        fh.write(answer_text)
    with open(os.path.join(folder, label + ".pane"), "w") as fh:
        fh.write(pane_text)


def save_trace(ctx, out_dir, label):
    folder = os.path.join(out_dir, "traces")
    os.makedirs(folder, exist_ok=True)
    if os.path.exists(ctx.trace_path):
        shutil.copy2(ctx.trace_path, os.path.join(folder, label + ".trace"))


def failure_row(task, lane, model, run, end_reason, note):
    """A row for a run that produced nothing to score: the outcome columns are
    empty (not measured) and ``notes`` says why."""
    outcome = {"files_ok": None, "build_ok": None, "test_ok": None,
               "notes": [note]}
    return score.make_row(task, lane, model, run, end_reason, 0.0, "",
                          outcome, 0.0)


def scored_row(ctx, task, lane, model, run, out_dir, label, execute,
               extra_notes):
    """Run the lane, score the copy and keep what the run left; the row."""
    result = execute(ctx)
    outcome = score.score_repo(ctx.repo, task, result.answer_text)
    row = score.make_row(task, lane, model, run, result.end_reason,
                         result.wall_s, result.trace_text, outcome,
                         result.cost_usd, list(extra_notes) + result.notes)
    row["requests"] = result.requests
    save_trace(ctx, out_dir, label)
    save_answer(out_dir, label, result.answer_text, result.pane_text)
    if not passed_everything(row):
        keep_failed_copy(ctx, out_dir, label)
    return row


def exception_row(ctx, task, lane, model, run, out_dir, label, exc):
    """The row of a run that raised: what was left of it is kept if it can be."""
    note = "%s: %s" % (type(exc).__name__, exc)
    print("run failed: %s" % note, flush=True)
    for keep in (lambda: save_trace(ctx, out_dir, label),
                 lambda: keep_failed_copy(ctx, out_dir, label)):
        try:
            keep()
        except OSError:
            pass
    return failure_row(task, lane, model, run, xwpe_common.END_EXCEPTION, note)


def run_one(driver, lane, task, model, run, deadline_s, out_dir, execute,
            extra_notes=()):
    """Make the scratch, run the lane through ``execute(ctx)``, score, clean.

    Returns the row.  An exception in the run (not a stop request) becomes a
    row with end_reason ``exception``, so the suite goes on.  The scratch
    folder is removed by its exact path in every case."""
    ctx = make_scratch(task, deadline_s)
    label = "%s-%s-%s-r%d" % (task, lane, (model or "default").replace(":", "_"),
                              run)
    try:
        try:
            return scored_row(ctx, task, lane, model, run, out_dir, label,
                              execute, extra_notes)
        except Exception as exc:
            return exception_row(ctx, task, lane, model, run, out_dir, label,
                                 exc)
    finally:
        remove_scratch(ctx.scratch)


class Results:
    """Rows appended to the stamp's .jsonl as they come, table at the end."""

    def __init__(self, out_root, stamp):
        os.makedirs(out_root, exist_ok=True)
        self.out_dir = os.path.join(out_root, stamp)
        os.makedirs(self.out_dir, exist_ok=True)
        self.jsonl = os.path.join(out_root, stamp + ".jsonl")
        self.markdown = os.path.join(out_root, stamp + ".md")
        self.rows = []
        self.note = ""                  # a line the table starts with (the deadline's rule)

    def add(self, row):
        self.rows.append(row)
        with open(self.jsonl, "a") as fh:
            fh.write(json.dumps(row) + "\n")
        print("row: %s %s %s r%s done=%s files_ok=%s build_ok=%s test_ok=%s "
              "end=%s wall=%ss" % (
                  row["task"], row["lane"], row["model"], row["run"],
                  row["done"], row["files_ok"], row["build_ok"],
                  row["test_ok"], row["end_reason"], row["wall_s"]),
              flush=True)

    def finish(self):
        table = score.render_table(self.rows)
        if self.note:
            table = self.note + "\n\n" + table
        with open(self.markdown, "w") as fh:
            fh.write(table)
        print()
        print(table)
        print("rows: %s" % self.jsonl)


# -- the lanes ---------------------------------------------------------------

def run_mock_lane(driver, tasks, deadline_s, results):
    """Self-test: every task with scripts, each variant. Returns failures."""
    failures = []
    for task in tasks:
        for variant in xwpe_mock.VARIANTS:
            if not xwpe_mock.has_script(task, variant):
                continue
            row = run_one(driver, xwpe_mock.LANE, task, "mock:" + variant, 1,
                          deadline_s, results.out_dir,
                          lambda ctx, v=variant: xwpe_mock.run(driver, ctx, v))
            results.add(row)
            problem = selftest_problem(row, variant)
            if problem:
                failures.append("%s %s: %s" % (task, variant, problem))
    return failures


def selftest_problem(row, variant):
    """Why a mock row is not what its script promises, or None."""
    if variant == "reply" and not passed_everything(row):
        return "the solving script did not score done+files_ok+build_ok+test_ok"
    if variant == "wrong" and row["done"]:
        return "the failing script scored done"
    if variant in ("wrong", "wrong_done") and passed_everything(row):
        return "the failing script scored a full pass"
    if variant == "wrong_done" and not row["done"]:
        return "the script that claims DONE did not end done"
    return None


def unreachable_rows(tasks, lane, model, runs, note, results):
    """One row per task and run for a server that cannot be reached."""
    for task in tasks:
        for run in range(1, runs + 1):
            results.add(failure_row(task, lane, model, run,
                                    xwpe_common.END_SERVER_UNREACHABLE, note))


def server_down_note(exc):
    return "model server unreachable: %s: %s" % (type(exc).__name__, exc)


def run_local_lanes(driver, lanes, tasks, models, runs, deadline_s, endpoint,
                    results, guard_class=OllamaGuard):
    """The lanes that use the local model server, model by model.

    ``lanes`` is a list of ``(name, run)`` pairs; every lane runs a model
    before the next model is loaded, so its weights are loaded once and the
    lanes see the same window (see ``check_window``)."""
    guard = guard_class(endpoint)
    lanes, bridge = relayed_lanes(lanes, endpoint)
    try:
        for model in models:
            run_local_model(driver, guard, lanes, tasks, model, runs, deadline_s, endpoint, results)
    finally:
        if bridge is not None:
            bridge.stop()


def run_local_model(driver, guard, lanes, tasks, model, runs, deadline_s, endpoint, results):
    """Every lane on one model, one after the other, on one load of its weights."""
    try:
        busy = guard.wait_until_free(model)
        before = None if busy else guard.was_loaded(model)
    except (urllib.error.URLError, OSError, ValueError) as exc:
        print("server unreachable: %s" % exc, flush=True)
        for name, _ in lanes:
            unreachable_rows(tasks, name, model, runs, server_down_note(exc), results)
        return
    if busy:
        print("skip %s: %s" % (model, busy), flush=True)
        return
    try:
        for name, lane_run in lanes:
            run_model_tasks(driver, guard, name, lane_run, tasks, model, runs, deadline_s, endpoint, before, results)
            before = True
    finally:
        unload_quietly(guard, model)


def unload_quietly(guard, model):
    """Unload the runner's own model; a server that went away is reported."""
    try:
        guard.unload_ours(model)
    except (urllib.error.URLError, OSError, ValueError) as exc:
        print("unload failed: %s" % exc, flush=True)


def window_of(guard, model, was_loaded):
    """The window (``context_length``) the server reports for ``model`` now,
    or None when it cannot be asked or the model is not loaded."""
    try:
        return guard.note_loaded(model, was_loaded)
    except (urllib.error.URLError, OSError, ValueError):
        return None


def append_note(row, note):
    row["notes"] = (row["notes"] + "; " if row["notes"] else "") + note


def check_window(guard, model, window, row):
    """Two lanes on one model must run at the same window (the arbiter is
    meaningless otherwise).  The first window the server reports for a model
    is the reference; a row at a different one is refused: its outcome columns
    are emptied and ``end_reason`` says why.  When the server reports no window
    (``/api/ps`` lists no entry, or none with a length) nothing can be compared:
    the row says so in ``notes`` and ``window`` is ``window-unknown``, so a
    comparison of two lanes does not rest on a check that never ran."""
    if not window:
        row["window"] = WINDOW_UNKNOWN
        append_note(row, "%s: the server reported no window, the two lanes were "
                    "not compared" % WINDOW_UNKNOWN)
        return
    row["window"] = window
    append_note(row, "server ctx=%s" % window)
    seen = guard.windows.setdefault(model, window)
    if seen == window:
        return
    row["done"] = False
    row["files_ok"] = row["build_ok"] = row["test_ok"] = None
    row["end_reason"] = xwpe_common.END_WINDOW_MISMATCH
    append_note(row, "window %s differs from %s of the first lane" % (window,
                                                                      seen))


class Budget:
    """What hosted lanes may still spend.

    A hosted task starts only when the running sum plus that task's own cap
    still fits the budget, so the last task cannot overshoot by its cap.  A
    lane declares ``HOSTED = "usd"`` (the service reports dollars) or
    ``HOSTED = "requests"`` (it reports none, so requests are counted)."""

    def __init__(self, usd, requests, task_cap_usd, task_max_requests):
        self.usd = usd
        self.requests = requests
        self.task_cap_usd = task_cap_usd
        self.task_max_requests = task_max_requests
        self.spent_usd = 0.0
        self.spent_requests = 0

    def refusal(self, module):
        """Why the next task of a hosted lane may not start, or None."""
        kind = getattr(module, "HOSTED", None)
        if kind == "usd" and self.usd is not None and \
                self.spent_usd + self.task_cap_usd > self.usd:
            return ("budget: %.2f spent of %.2f, next task may cost up to "
                    "%.2f" % (self.spent_usd, self.usd, self.task_cap_usd))
        if kind == "requests" and \
                self.spent_requests + self.task_max_requests > self.requests:
            return ("budget: %d requests used of %d, next task may use up to "
                    "%d" % (self.spent_requests, self.requests,
                            self.task_max_requests))
        return None

    def charge(self, row, kind=None):
        """Add one finished row to the running sums.

        A dollar lane's run that reported no cost (killed at the deadline,
        stopped at a refused start, an exception) may still have spent: it is
        charged its whole cap, so the sum never counts it as free."""
        cost = row.get("cost_usd") or 0.0
        if kind == "usd" and not cost and \
                row.get("end_reason") != xwpe_common.END_BUDGET:
            cost = self.task_cap_usd
        self.spent_usd += cost
        self.spent_requests += row.get("requests") or 0

    def options(self):
        """The per-task limits a hosted lane reads from its context."""
        return {"task_cap_usd": self.task_cap_usd,
                "task_max_requests": self.task_max_requests}


def run_external_lane(driver, module, tasks, models, runs, deadline_s,
                      endpoint, results, budget):
    """Every task and run of a lane loaded from the lane directory.

    A hosted lane runs once per task whatever ``models`` says (it chooses its
    own model) and stops being started when the budget would be passed."""
    hosted = getattr(module, "HOSTED", None)
    lane_models = [getattr(module, "MODEL_LABEL", "")] if hosted else models
    for model in lane_models:
        for task in tasks:
            for run in range(1, runs + 1):
                why = budget.refusal(module) if hosted else None
                if why:
                    print("skip %s %s: %s" % (module.LANE, task, why),
                          flush=True)
                    results.add(failure_row(task, module.LANE, model, run,
                                            xwpe_common.END_BUDGET, why))
                    continue
                row = run_one(driver, module.LANE, task, model, run,
                              deadline_s, results.out_dir,
                              lambda ctx, m=model: module.run(driver, ctx, m,
                                                              endpoint))
                if hosted:
                    budget.charge(row, hosted)
                results.add(row)


def run_model_tasks(driver, guard, lane, lane_run, tasks, model, runs,
                    deadline_s, endpoint, was_loaded, results):
    for task in tasks:
        for run in range(1, runs + 1):
            row = run_one(driver, lane, task, model, run, deadline_s,
                          results.out_dir,
                          lambda ctx: lane_run(driver, ctx, model, endpoint))
            window = window_of(guard, model, was_loaded)
            was_loaded = True
            check_window(guard, model, window, row)
            results.add(row)


# -- command line ------------------------------------------------------------

def all_tasks():
    names = []
    for name in sorted(os.listdir(score.FIXTURES)):
        if os.path.isfile(os.path.join(score.FIXTURES, name, "checks.json")):
            names.append(name)
    return names


def parse_args(argv):
    p = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    p.add_argument("--lanes", required=True,
                   help="comma list: mock, local, or the name of a lane "
                   "loaded from --lane-dir")
    p.add_argument("--lane-dir", default=os.environ.get(LANE_DIR_ENV, ""),
                   help="folder of extra lane modules (default: $%s)"
                   % LANE_DIR_ENV)
    p.add_argument("--tasks", default="",
                   help="comma list of fixture ids (default: all)")
    p.add_argument("--models", default=os.environ.get(MODEL_ENV, ""),
                   help="comma list of models for the local lane and the "
                   "lane-dir lanes (default: $%s; required for local)"
                   % MODEL_ENV)
    p.add_argument("--runs", type=int, default=1,
                   help="runs per task and model (3 for a parity call)")
    p.add_argument("--deadline-s", type=int, default=0,
                   help="per-run deadline (default %ds local, %ds mock)"
                   % (LOCAL_DEADLINE_S, MOCK_DEADLINE_S))
    p.add_argument("--budget-usd", type=float, default=None,
                   help="total dollars hosted lanes may spend; hosted lanes "
                   "(and --lanes all) are refused without it")
    p.add_argument("--task-cap-usd", type=float, default=DEFAULT_TASK_CAP_USD,
                   help="dollar cap of one hosted task (default %.2f)"
                   % DEFAULT_TASK_CAP_USD)
    p.add_argument("--budget-requests", type=int,
                   default=DEFAULT_BUDGET_REQUESTS,
                   help="total requests a hosted lane that reports no dollars "
                   "may make (default %d)" % DEFAULT_BUDGET_REQUESTS)
    p.add_argument("--task-max-requests", type=int,
                   default=DEFAULT_TASK_MAX_REQUESTS,
                   help="request cap of one such task (default %d)"
                   % DEFAULT_TASK_MAX_REQUESTS)
    p.add_argument("--endpoint", default=xwpe_ollama.DEFAULT_ENDPOINT)
    p.add_argument("--bin", default=os.path.join(REPO_ROOT, "wpe"),
                   help="the terminal binary, named wpe")
    p.add_argument("--out", default=os.path.join(HERE, "out"))
    return p.parse_args(argv)


def on_terminate(signum, frame):
    """Turn SIGTERM into an exit that runs the cleanup in finally blocks."""
    raise SystemExit(128 + signum)


def load_extra_lanes(lane_dir):
    """{name: module} of the lane directory; {} when none is given."""
    if not lane_dir:
        return {}
    return external.load_lane_dir(lane_dir, taken=BUILTIN_LANES)


def expand_lanes(wanted, extra):
    """``all`` becomes the self-test, the local lanes and every lane of the
    lane directory."""
    names = []
    for name in wanted:
        if name == LANE_ALL:
            names += [LANE_MOCK, LANE_LOCAL] + sorted(extra)
        else:
            names.append(name)
    return names


def hosted_names(wanted, extra):
    return [n for n in wanted if getattr(extra.get(n), "HOSTED", None)]


def lane_problem(wanted, extra, models, args):
    """Why the requested lanes cannot run, or None."""
    for name in wanted:
        if name not in BUILTIN_LANES and name not in extra:
            return ("unknown lane %s (built in: %s; from the lane directory: "
                    "%s)" % (name, ", ".join(BUILTIN_LANES),
                             ", ".join(sorted(extra)) or "none given"))
    if LANE_ALL in wanted and not args.lane_dir:
        return "--lanes all needs --lane-dir (the hosted lanes live there)"
    if (LANE_ALL in wanted or hosted_names(wanted, extra)) \
            and args.budget_usd is None:
        return "hosted lanes (and --lanes all) need --budget-usd"
    expanded = expand_lanes(wanted, extra)
    if LANE_OPENAI in expanded and LANE_LOCAL in expanded:
        return "the openai and local lanes talk to different servers: run them apart"
    if LANE_OPENAI in expanded and not models:
        return ("the openai lane needs a model: pass --models or set %s"
                % MODEL_ENV)
    if LANE_LOCAL in expanded and not models:
        return ("the local lane needs a model: pass --models or set %s"
                % MODEL_ENV)
    if local_extra(expanded, extra) and not models:
        return "a local lane needs a model: pass --models or set %s" % MODEL_ENV
    return None


def local_extra(wanted, extra):
    """The lane-directory lanes that use the local model server, and are
    wanted by name or by ``local``."""
    return [m for n, m in sorted(extra.items())
            if getattr(m, "LOCAL", False)
            and (n in wanted or LANE_LOCAL in wanted)]


def local_lane_list(wanted, extra):
    """(name, run) pairs for run_local_lanes: the editor first, then the
    lane-directory lanes on the same server."""
    lanes = []
    if LANE_LOCAL in wanted:
        lanes.append((xwpe_ollama.LANE, xwpe_ollama.run))
    if LANE_OPENAI in wanted:
        lanes.append((xwpe_openai.LANE, xwpe_openai.run))
    lanes += [(m.LANE, loopback_only(m.run)) for m in local_extra(wanted, extra)]
    return lanes


def loopback_only(run):
    """``run`` marked as a lane whose sandbox reaches the machine's loopback only: its model server's
    address is relayed there for the length of its runs (see ``relay.py``)."""
    def lane_run(driver, ctx, model, endpoint):
        return run(driver, ctx, model, endpoint)
    lane_run.loopback_only = True
    return lane_run


def relayed_lanes(lanes, endpoint):
    """``(lanes, relay)``: the lanes that reach only the loopback are given the address of a relay to the
    server when it listens elsewhere (172.17.0.1:8089); the relay is None when no lane needs one.  The caller
    stops it.  The relay forwards to that one address and port and to nothing else."""
    if relay.is_loopback(endpoint) or not any(getattr(r, "loopback_only", False) for _, r in lanes):
        return lanes, None
    host, port = relay.endpoint_target(endpoint)
    bridge = relay.Relay(host, port).start()
    print("relay: 127.0.0.1:%d -> %s:%d for the lanes that reach only the loopback" % (bridge.port, host, port),
          flush=True)
    given = []
    for name, lane_run in lanes:
        if getattr(lane_run, "loopback_only", False):
            lane_run = relayed_run(lane_run, bridge.endpoint(endpoint))
        given.append((name, lane_run))
    return given, bridge


def relayed_run(lane_run, address):
    """``lane_run`` called with the relay's ``address`` in place of the server's."""
    def run_on_relay(driver, ctx, model, endpoint):
        return lane_run(driver, ctx, model, address)
    return run_on_relay


def main(argv):
    args = parse_args(argv)
    signal.signal(signal.SIGTERM, on_terminate)
    if os.path.basename(args.bin) != "wpe":
        sys.stderr.write("the binary must be named wpe, not %s\n"
                         % os.path.basename(args.bin))
        return 2
    tasks = [t for t in args.tasks.split(",") if t] or all_tasks()
    for task in tasks:
        if task not in all_tasks():
            sys.stderr.write("no fixture %s\n" % task)
            return 2
    models = [m for m in args.models.split(",") if m]
    wanted = [n for n in args.lanes.split(",") if n]
    try:
        extra = load_extra_lanes(args.lane_dir)
    except external.LaneLoadError as exc:
        sys.stderr.write("%s\n" % exc)
        return 2
    problem = lane_problem(wanted, extra, models, args)
    if problem:
        sys.stderr.write(problem + "\n")
        return 2
    wanted = expand_lanes(wanted, extra)
    budget = Budget(args.budget_usd, args.budget_requests,
                    args.task_cap_usd, args.task_max_requests)
    RUN_OPTIONS.update(budget.options())
    driver = xwpe_common.import_driver(TESTS_DIR, os.path.abspath(args.bin))
    results = Results(args.out, time.strftime("%Y%m%d-%H%M%S"))
    failures = []
    try:
        failures = run_mock_lane(driver, tasks, args.deadline_s
                                 or MOCK_DEADLINE_S, results)
        deadline = args.deadline_s or LOCAL_DEADLINE_S
        results.note = ("Deadline: %d s for each step of a task, the same for every lane (a task with one step: "
                        "%d s in all)." % (deadline, deadline))
        local_lanes = local_lane_list(wanted, extra)
        if local_lanes:
            guard_class = ServerGuard if LANE_OPENAI in wanted else OllamaGuard
            run_local_lanes(driver, local_lanes, tasks, models, args.runs,
                            deadline, args.endpoint, results, guard_class)
        for name in wanted:
            module = extra.get(name)
            if module is not None and not getattr(module, "LOCAL", False):
                run_external_lane(driver, module, tasks, models or [""],
                                  args.runs, deadline, args.endpoint, results,
                                  budget)
    finally:
        results.finish()
    for line in failures:
        print("SELFTEST FAIL: " + line)
    mock_rows = [r for r in results.rows if r["lane"] == xwpe_mock.LANE]
    if failures:
        pass
    elif mock_rows:
        print("selftest: ok (%d mock rows)" % len(mock_rows))
    else:
        print("selftest: not run (no mock script for the chosen tasks)")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
