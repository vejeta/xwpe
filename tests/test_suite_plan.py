"""The plan of the Linux suite (tests/harness/suite_plan.py).

The suite no longer runs as one job: a record of how long each row took
places every collected row in one of a few jobs, gives each row a budget, and
fails a build when the suite stops fitting.  These rows pin each of those
with made-up records and ids, so they need no collection of the real suite
and no CI; the commands run as the workflow runs them, as child processes.
"""
import getpass
import importlib.util
import json
import os
import re
import shlex
import sys

import pytest

import gui_owner
from mode_premise import folder_mode_is_obeyed

HERE = os.path.dirname(os.path.abspath(__file__))
HARNESS = os.path.join(HERE, "harness")
SUITE_PLAN = os.path.join(HARNESS, "suite_plan.py")
sys.path.insert(0, HARNESS)
try:
    import suite_plan
finally:
    sys.path.pop(0)

RUN_TIMEOUT_S = 120
SECONDS_PER_MIN = 60
# The jobs of .github/workflows/linux.yml a row of this file reads: the one
# that runs the shards of the plan, and the one that judges them.
SUITE_JOB = "suite"
GATE_JOB = "gate"


def ids_of(*files, rows=3):
    """Node ids of @rows rows in each of @files."""
    return ["tests/%s.py::test_%d" % (name, n) for name in files for n in range(rows)]


def record_of(seconds_by_row, host_kind=suite_plan.HOST_RUNNER, scale=3):
    """A record holding @seconds_by_row (node id -> seconds), every layer's
    facts saying the same host kind and wait scale."""
    record = suite_plan.fake_record(seconds_by_row, host_kind)
    for facts in record["layers"].values():
        facts["scale"] = scale
    return record


def run_cli(tmp_path, *args):
    """Run suite_plan.py as the workflow does; returns (status, text)."""
    argv = [sys.executable, SUITE_PLAN] + [str(a) for a in args]
    done = gui_owner.run_nested(argv, RUN_TIMEOUT_S, cwd=str(tmp_path),
                                extra_env={"HOME": str(tmp_path)})
    return done.returncode, (done.stdout + done.stderr).decode("utf-8", "replace")


def junit_text(cases, host="runner-1"):
    """A pytest junit file with @cases: (classname, name, seconds, outcome)."""
    body = []
    for classname, name, seconds, outcome in cases:
        inner = {"passed": "", "failed": '<failure message="boom">x</failure>',
                 "skipped": '<skipped type="pytest.skip" message="no gdb"/>',
                 "cut": '<failure message="RowOverBudget: ran past">x</failure>'}[outcome]
        body.append('<testcase classname="%s" name="%s" time="%s">%s</testcase>'
                    % (classname, name, seconds, inner))
    return ('<?xml version="1.0"?><testsuites><testsuite name="pytest" hostname="%s">'
            '%s</testsuite></testsuites>' % (host, "".join(body)))


# @scenario SC-platform-suite-plan-01
def test_a_new_file_that_the_record_never_saw_lands_in_a_job(tmp_path):
    """A test file added tomorrow is collected, estimated and placed: nothing
    in the workflow names it."""
    known = ids_of("test_a", "test_b")
    record = record_of({node: 30 for node in known})
    ids = known + ids_of("test_brand_new")
    plan = suite_plan.make_plan(record, ids, 4, 60, 4)
    for node in ids:
        assert node in plan["assignment"], node
    placed = sorted(plan["assignment"])
    assert placed == sorted(ids), "a row was placed twice or dropped"


# @scenario SC-platform-suite-plan-02
def test_a_file_over_half_a_job_is_split_into_its_rows():
    """One huge file must not decide the largest job: its rows are dealt on."""
    big = ["tests/test_big.py::test_%d" % n for n in range(80)]
    record = record_of({node: 300 for node in big})   # 100 min of four workers
    plan = suite_plan.make_plan(record, big, 8, 60, 4)
    shards_with_big = {plan["assignment"][node] for node in big}
    assert len(shards_with_big) > 1, "the file was kept whole: %s" % [
        (s["index"], s["ids"], s["predicted_min"]) for s in plan["shards"]]
    assert plan["fits"]


def test_a_file_under_half_a_job_stays_whole():
    small = ids_of("test_small", rows=5)
    record = record_of({node: 10 for node in small})
    plan = suite_plan.make_plan(record, small + ids_of("test_other"), 4, 60, 4)
    assert len({plan["assignment"][node] for node in small}) == 1


def test_the_jobs_are_the_fewest_that_end_inside_the_target():
    ids = ids_of("test_a", "test_b", "test_c", "test_d", rows=4)
    # 16 rows of 15 min: 240 min of work in 4 workers is 60 min in one job.
    record = record_of({node: 15 * SECONDS_PER_MIN for node in ids})
    plan = suite_plan.make_plan(record, ids, 8, 60, 4)
    assert plan["jobs"] == 1 and plan["fits"], plan["shards"]
    record = record_of({node: 16 * SECONDS_PER_MIN for node in ids})
    plan = suite_plan.make_plan(record, ids, 8, 60, 4)
    assert plan["jobs"] == 2, plan["shards"]


def test_a_row_with_no_time_gets_the_median_of_its_file():
    ids = ids_of("test_a", rows=4) + ["tests/test_a.py::test_unrecorded"]
    record = record_of({ids[0]: 10, ids[1]: 20, ids[2]: 30, ids[3]: 40})
    estimate = suite_plan.Estimator(record, ids, 1.0)
    assert estimate.seconds("tests/test_a.py::test_unrecorded") == 25
    assert estimate.seconds("tests/test_new.py::test_x") == 25, "the median of the record"


# @scenario SC-platform-suite-plan-03
def test_a_seed_record_is_stretched_for_the_runner_and_a_runner_record_is_not():
    ids = ids_of("test_a", rows=4)
    seed = record_of({node: 60 for node in ids}, host_kind=suite_plan.HOST_SEED)
    runner = record_of({node: 60 for node in ids}, host_kind=suite_plan.HOST_RUNNER)
    seed_min = suite_plan.make_plan(seed, ids, 1, 600, 1)["shards"][0]["predicted_min"]
    runner_min = suite_plan.make_plan(runner, ids, 1, 600, 1)["shards"][0]["predicted_min"]
    assert runner_min == 4.0
    assert seed_min == runner_min * suite_plan.SEED_HOST_FACTOR


# @scenario SC-platform-suite-plan-04
def test_a_junit_classname_is_resolved_to_a_file_or_a_class_against_the_collection():
    known = {"tests/console/test_console_tty_predicate.py::test_a",
             "tests/test_dialog_resize.py::TestDialogResizeSurvival::test_b[x]"}
    assert suite_plan.resolve_id("tests.console.test_console_tty_predicate",
                                 "test_a", known) == "tests/console/test_console_tty_predicate.py::test_a"
    assert suite_plan.resolve_id("tests.test_dialog_resize.TestDialogResizeSurvival",
                                 "test_b[x]", known) == \
        "tests/test_dialog_resize.py::TestDialogResizeSurvival::test_b[x]"
    assert suite_plan.resolve_id("tests.test_gone", "test_c", known) is None


# @scenario SC-platform-suite-plan-05
def test_the_record_keeps_the_old_time_of_a_row_a_run_cut_failed_skipped_or_never_reached(tmp_path):
    """Learning from a cut would give the next run three times the budget the
    cut row had, up to the ceiling."""
    known = ["tests/test_x.py::test_%s" % n for n in ("pass", "cut", "fail", "skip", "gone")]
    old = run_record({node: 100 for node in known}, 1)
    previous = tmp_path / "old.json"
    suite_plan.save_record(old, str(previous))
    junit = tmp_path / "run.xml"
    junit.write_text(junit_text([
        ("tests.test_x", "test_pass", 7, "passed"),
        ("tests.test_x", "test_cut", 3000, "cut"),
        ("tests.test_x", "test_fail", 1, "failed"),
        ("tests.test_x", "test_skip", 0.01, "skipped")]))
    ids = tmp_path / "ids.txt"
    ids.write_text("\n".join(known) + "\n")
    out = tmp_path / "new.json"
    status, text = run_cli(tmp_path, "record", junit, out, "--previous", previous,
                           "--collected", ids, "--host-kind", "runner", "--source", "run-9")
    assert status == 0, text
    rows = suite_plan.load_record(str(out))["rows"]
    assert rows["tests/test_x.py::test_pass"] == [7, "run-9"]
    for kept in ("cut", "fail", "skip", "gone"):
        assert rows["tests/test_x.py::test_%s" % kept] == [100, "run-1"], kept


def test_a_row_that_was_never_recorded_is_not_made_up_by_a_cut(tmp_path):
    junit = tmp_path / "run.xml"
    junit.write_text(junit_text([("tests.test_x", "test_cut", 3000, "cut"),
                                 ("tests.test_x", "test_skip", 0.01, "skipped")]))
    out = tmp_path / "new.json"
    status, text = run_cli(tmp_path, "record", junit, out)
    assert status == 0, text
    assert suite_plan.load_record(str(out))["rows"] == {}


def test_the_record_says_what_host_and_scale_it_was_made_at(tmp_path):
    junit = tmp_path / "run.xml"
    junit.write_text(junit_text([("tests.test_x", "test_a", 5, "passed")], host="vm-7"))
    ids = tmp_path / "ids.txt"
    ids.write_text("tests/test_x.py::test_a\n")
    out = tmp_path / "new.json"
    status, text = run_cli(tmp_path, "record", junit, out, "--collected", ids,
                           "--scale", "3", "--settle-ms", "400",
                           "--host-kind", "runner")
    assert status == 0, text
    record = suite_plan.load_record(str(out))
    facts = record["layers"]["ncurses"]
    assert (facts["host"], facts["host_kind"], facts["scale"], facts["settle_ms"]) \
        == ("vm-7", "runner", 3, 400)
    # A layer this run passed no row of keeps the facts it had: a run of one
    # suite never says another was measured here.
    other = record["layers"]["x11"]
    assert (other["host"], other["host_kind"], other["scale"]) == ("", "seed", 1)


def test_unmatched_cases_are_counted_and_printed(tmp_path):
    junit = tmp_path / "run.xml"
    junit.write_text(junit_text([("tests.test_x", "test_a", 5, "passed"),
                                 ("tests.test_gone", "test_b", 5, "passed")]))
    ids = tmp_path / "ids.txt"
    ids.write_text("tests/test_x.py::test_a\n")
    status, text = run_cli(tmp_path, "record", junit, tmp_path / "o.json", "--collected", ids)
    assert status == 0 and "1 unmatched" in text, text
    assert "tests.test_gone::test_b" in text


# @scenario SC-platform-suite-plan-06
def test_a_job_runs_node_ids_with_no_selection_and_every_row_once(tmp_path):
    """The selection is applied once, in the build job's collection; a job
    that applied it again would leave out the mapped rows the selection
    drops, and the gate would call them not run."""
    ids = ids_of("test_a", "test_b", "test_c", rows=4)
    ids += ["tests/test_a.py::TestK::test_p[a b]"]
    idfile = tmp_path / "ids.txt"
    idfile.write_text("\n".join(ids) + "\n")
    recfile = tmp_path / "rec.json"
    suite_plan.save_record(record_of({node: 100 for node in ids}), str(recfile))
    plan = tmp_path / "out" / "plan.json"
    status, text = run_cli(tmp_path, "plan", plan, "--record", recfile,
                           "--collected", idfile, "--jobs-max", "3", "--target-min", "1")
    assert status == 0, text
    listed = json.loads(plan.read_text())
    seen = []
    for shard in listed["shards"]:
        lines = (plan.parent / shard["args"]).read_text().splitlines()
        rows = [line for line in lines if "::" in line]
        options = suite_plan.layer_options(shard["layer"], shard["workers"])
        assert all(not line.startswith("-") for line in rows), lines
        assert lines == options + rows, lines
        assert len(rows) == shard["ids"], lines
        seen.extend(rows)
    assert sorted(seen) == sorted(ids)
    status, text = run_cli(tmp_path, "shards", plan)
    assert json.loads(text) == [{"shard": s["index"], "layer": s["layer"],
                                 "step_min": s["step_min"], "job_min": s["job_min"]}
                                for s in listed["shards"]], text


def test_pytest_reads_the_args_file_with_an_id_that_has_a_space(tmp_path):
    """`pytest @args` takes each line as one argument, a parametrized id with
    a blank in it included."""
    module = tmp_path / "test_spaced.py"
    module.write_text("import pytest\n\n"
                      "@pytest.mark.parametrize('v', ['a b', 'c'])\n"
                      "def test_p(v):\n    pass\n")
    args = tmp_path / "args.txt"
    args.write_text("%s::test_p[a b]\n" % module)
    done = gui_owner.run_nested(
        [sys.executable, "-m", "pytest", "-q", "-p", "no:cacheprovider",
         "--collect-only", "@%s" % args], RUN_TIMEOUT_S, cwd=str(tmp_path),
        extra_env={"HOME": str(tmp_path)})
    text = done.stdout.decode("utf-8", "replace")
    assert done.returncode == 0 and "test_p[a b]" in text and "test_p[c]" not in text, text


# @scenario SC-platform-suite-plan-07
def test_fit_refuses_an_over_full_record_and_a_four_hour_row_and_never_a_thin_record():
    """A record that names few of the rows is not a finding of `fit`: only a
    run can time a new row, so `fit` plans it at its estimate (the rule of the
    record is record_problems')."""
    ids = ids_of(*["test_f%d" % n for n in range(20)], rows=2)
    fits = record_of({node: 60 for node in ids})
    assert suite_plan.fit_problems(fits, ids) == []
    over_full = record_of({node: 3 * 3600 for node in ids})
    assert any("largest" in line for line in suite_plan.fit_problems(over_full, ids))
    one_long = record_of({node: 60 for node in ids})
    one_long["rows"][ids[0]] = [4 * 3600, "fake"]
    assert any("cannot fit" in line for line in suite_plan.fit_problems(one_long, ids))
    thin = record_of({node: 60 for node in ids[:20]})
    assert suite_plan.fit_problems(thin, ids) == []


def test_fit_names_its_numbers_on_the_command_line(tmp_path):
    ids = ids_of("test_a", rows=2)
    idfile = tmp_path / "ids.txt"
    idfile.write_text("\n".join(ids) + "\n")
    recfile = tmp_path / "rec.json"
    suite_plan.save_record(record_of({node: 5 * 3600 for node in ids}), str(recfile))
    status, text = run_cli(tmp_path, "fit", "--record", recfile, "--collected", idfile)
    assert status == 1 and "predicted at" in text and "60 min target" in text, text


def test_the_selftest_of_the_planner_passes():
    assert suite_plan.selftest()


def test_the_tracked_record_fits_the_ids_it_holds():
    """The record the tree carries is one `fit` accepts: it holds a time for
    every id it is asked about and no row longer than a job.  It is either a
    seed measured off the runner or a record a CI run measured and the tree
    took as its own; each layer says which, since the plan stretches only a
    seed by its factor."""
    record = suite_plan.load_record(suite_plan.TRACKED_RECORD)
    assert record["rows"], "the tracked record is empty"
    for layer in suite_plan.LAYER_ORDER:
        assert record["layers"][layer]["host_kind"] in (
            suite_plan.HOST_SEED, suite_plan.HOST_RUNNER), layer
    ids = sorted(record["rows"])
    assert suite_plan.fit_problems(record, ids) == []


# @scenario SC-platform-row-clock-03
def test_the_budget_of_a_row_is_a_few_times_its_record_with_a_floor_and_a_ceiling():
    record = record_of({"a": 100, "tiny": 0.5, "huge": 10 ** 6}, scale=3)
    scale = 3
    assert suite_plan.row_budget_s(record, "a", scale) == 300
    assert suite_plan.row_budget_s(record, "tiny", scale) == suite_plan.ROW_FLOOR_S * scale
    assert suite_plan.row_budget_s(record, "huge", scale) == suite_plan.ROW_CEILING_S
    assert suite_plan.row_budget_s(record, "unknown", scale) == suite_plan.ROW_UNRECORDED_S * scale


def test_a_sanitizer_scale_stretches_the_budget_and_the_floor_keeps_it_above_the_record():
    record = record_of({"a": 100, "tiny": 1}, scale=3)
    assert suite_plan.row_budget_s(record, "a", 5) == 3 * 100 * 5 / 3
    assert suite_plan.row_budget_s(record, "tiny", 5) == suite_plan.ROW_FLOOR_S * 5


def test_the_host_factor_of_the_plan_is_not_in_the_budget():
    seed = record_of({"a": 100}, host_kind=suite_plan.HOST_SEED, scale=3)
    runner = record_of({"a": 100}, host_kind=suite_plan.HOST_RUNNER, scale=3)
    assert suite_plan.row_budget_s(seed, "a", 3) == suite_plan.row_budget_s(runner, "a", 3)


# @scenario SC-platform-suite-plan-08
def test_a_shard_that_ended_without_a_result_is_named_for_its_state():
    statuses = {0: {"shard": 0, "exit": 124, "cut_min": 100},
                1: {"shard": 1, "exit": 2, "cut_min": 100},
                2: {"shard": 2, "exit": 1, "cut_min": 100},
                4: {"shard": 4, "exit": 137, "cut_min": 100}}
    assert suite_plan.shard_reason(0, statuses) == "not run: shard 0 was cut at 100 min"
    assert suite_plan.shard_reason(1, statuses) == "shard 1 ended (exit 2) before running it"
    assert suite_plan.shard_reason(3, statuses) == "shard 3 uploaded nothing"
    assert "finished (exit 1)" in suite_plan.shard_reason(2, statuses)
    # `timeout -k` kills a shard the interrupt did not end: that is a cut too,
    # not a shard that ended on its own before running the row.
    killed = suite_plan.shard_reason(4, statuses)
    assert killed.startswith("not run: shard 4 was cut at 100 min"), killed


def test_a_status_file_keeps_the_cut_exit_and_never_turns_it_into_success(tmp_path):
    out = tmp_path / "shard-4-status.json"
    status, text = run_cli(tmp_path, "status", out, "--shard", "4", "--exit", "124",
                           "--started", "a", "--ended", "b", "--ids", "12")
    assert status == 0, text
    written = json.loads(out.read_text())
    assert written["exit"] == 124 and written["cut"] and written["ids"] == 12
    assert suite_plan.read_statuses(str(tmp_path))[4]["exit"] == 124


# @scenario SC-platform-suite-plan-09
def test_the_newest_record_of_the_branch_that_has_not_expired_is_taken():
    listing = {"artifacts": [
        {"id": 1, "name": "suite-timings", "expired": False, "created_at": "2026-11-20T10:00:00Z",
         "workflow_run": {"id": 11, "head_branch": "main"}},
        {"id": 2, "name": "suite-timings", "expired": False, "created_at": "2026-11-22T10:00:00Z",
         "workflow_run": {"id": 12, "head_branch": "main"}},
        {"id": 3, "name": "suite-timings", "expired": True, "created_at": "2026-11-23T10:00:00Z",
         "workflow_run": {"id": 13, "head_branch": "main"}},
        {"id": 4, "name": "suite-timings", "expired": False, "created_at": "2026-11-23T11:00:00Z",
         "workflow_run": {"id": 14, "head_branch": "other"}},
        {"id": 5, "name": "linux-test-logs", "expired": False, "created_at": "2026-11-23T12:00:00Z",
         "workflow_run": {"id": 15, "head_branch": "main"}}]}
    assert suite_plan.newest_artifact(listing, "main")["id"] == 2
    assert suite_plan.newest_artifact(listing, "none") is None


GH_STUB = '''#!/bin/sh
# a stand-in for `gh api`: the artifact list, then the zip of the record
case "$2" in
  *artifacts?name=*) cat "$STUB_LISTING" ;;
  *zip) cat "$STUB_ZIP" ;;
  *) exit 1 ;;
esac
'''


def test_fetch_downloads_the_record_through_gh_and_falls_back_to_the_tracked_one(tmp_path):
    import zipfile
    record = record_of({"tests/test_x.py::test_a": 9}, scale=3)
    inner = tmp_path / "suite-timings.json"
    suite_plan.save_record(record, str(inner))
    archive = tmp_path / "a.zip"
    with zipfile.ZipFile(archive, "w") as bundle:
        bundle.write(inner, "suite-timings.json")
    listing = tmp_path / "list.json"
    listing.write_text(json.dumps({"artifacts": [
        {"id": 7, "name": "suite-timings", "expired": False,
         "created_at": "2026-11-22T10:00:00Z",
         "workflow_run": {"id": 21, "head_branch": "main"}}]}))
    bindir = tmp_path / "bin"
    bindir.mkdir()
    gh = bindir / "gh"
    gh.write_text(GH_STUB)
    gh.chmod(0o755)
    out = tmp_path / "fetched.json"
    env = {"HOME": str(tmp_path), "STUB_LISTING": str(listing), "STUB_ZIP": str(archive),
           "PATH": "%s:%s" % (bindir, os.environ["PATH"])}
    argv = [sys.executable, SUITE_PLAN, "fetch", "--repo", "o/r", "--branch", "main",
            "--out", str(out)]
    done = gui_owner.run_nested(argv, RUN_TIMEOUT_S, cwd=str(tmp_path), extra_env=env)
    assert done.returncode == 0, done.stdout + done.stderr
    assert suite_plan.load_record(str(out))["rows"]["tests/test_x.py::test_a"][0] == 9
    miss = tmp_path / "missing.json"
    argv[-1] = str(miss)
    argv[argv.index("main")] = "no-such-branch"
    done = gui_owner.run_nested(argv, RUN_TIMEOUT_S, cwd=str(tmp_path), extra_env=env)
    assert done.returncode == 0 and not miss.exists(), done.stdout


# @scenario SC-platform-suite-plan-24
def test_fetch_keeps_the_layers_the_newest_artifact_never_measured(tmp_path, monkeypatch):
    """Every record the branch holds today was written before the display
    layers existed, so it measured the ncurses layer alone.  Taking it whole
    would leave x11 and wayland with no row and no seed of their own, and `fit`
    would then refuse the plan for two suites the run never measured, so no
    display shard would run at all.  The fetched record gives the rows and the
    facts of the layers it measured; every other layer keeps the tracked
    record's."""
    import zipfile
    ncurses = ids_of("test_a", rows=2)
    display = ["tests/x11/test_grid.py::test_%d" % n for n in range(2)]
    display += ["tests/wayland/test_resize.py::test_%d" % n for n in range(2)]
    tracked = record_of({node: 60 for node in ncurses + display})
    tracked["layers"][suite_plan.X11]["source"] = "seed-x11"
    tracked["layers"][suite_plan.WAYLAND]["source"] = "seed-wayland"
    tracked_file = tmp_path / "tracked.json"
    suite_plan.save_record(tracked, str(tracked_file))
    # The newest artifact of the branch: a version 1 record, its facts at the
    # top and its rows the ncurses layer's alone.
    inner = tmp_path / "suite-timings.json"
    inner.write_text(json.dumps({
        "version": 1, "host": "runner-9", "host_kind": "runner", "scale": 3,
        "settle_ms": 400, "workers": 4, "source": "run-9",
        "rows": {node: [30, "run-9"] for node in ncurses}}))
    archive = tmp_path / "a.zip"
    with zipfile.ZipFile(archive, "w") as bundle:
        bundle.write(inner, "suite-timings.json")
    listing = tmp_path / "list.json"
    listing.write_text(json.dumps({"artifacts": [
        {"id": 9, "name": "suite-timings", "expired": False,
         "created_at": "2026-11-24T10:00:00Z",
         "workflow_run": {"id": 91, "head_branch": "main"}}]}))
    bindir = tmp_path / "bin"
    bindir.mkdir()
    gh = bindir / "gh"
    gh.write_text(GH_STUB)
    gh.chmod(0o755)
    out = tmp_path / "fetched.json"
    monkeypatch.setattr(suite_plan, "TRACKED_RECORD", str(tracked_file))
    monkeypatch.setenv("STUB_LISTING", str(listing))
    monkeypatch.setenv("STUB_ZIP", str(archive))
    monkeypatch.setenv("PATH", "%s:%s" % (bindir, os.environ["PATH"]))
    args = suite_plan.build_parser().parse_args(
        ["fetch", "--repo", "o/r", "--branch", "main", "--out", str(out)])
    assert suite_plan.cmd_fetch(args) == 0
    merged = suite_plan.load_record(str(out))
    assert merged["rows"][ncurses[0]] == [30, "run-9"], merged["rows"]
    assert merged["rows"][display[0]] == [60, "fake"], \
        "the fetch dropped a layer it never measured: %s" % sorted(merged["rows"])
    assert merged["layers"][suite_plan.NCURSES]["source"] == "run-9", merged["layers"]
    assert merged["layers"][suite_plan.X11]["source"] == "seed-x11", merged["layers"]
    assert merged["layers"][suite_plan.WAYLAND]["source"] == "seed-wayland", merged["layers"]
    problems = suite_plan.fit_problems(merged, ncurses + display)
    display_findings = [line for line in problems
                        if any(line.startswith("fit: %s" % name)
                               for name in suite_plan.DISPLAY_LAYERS)]
    assert not display_findings, display_findings


def collect_in(tmp_path, monkeypatch, files, *arguments):
    """suite_plan.run_collect over a tree of @files {name: text} in tmp_path."""
    for name, text in files.items():
        (tmp_path / name).write_text(text)
    monkeypatch.setattr(suite_plan, "TOP", str(tmp_path))
    return suite_plan.run_collect(list(arguments) or ["."])


def test_a_file_that_does_not_collect_fails_the_collection_and_says_why(tmp_path, monkeypatch):
    """A file that cannot be imported drops all its rows from the plan; the
    plan would then look smaller and green.  pytest's exit 2 and its words
    must reach the person who ran the collection."""
    files = {"test_good.py": "def test_a():\n    pass\n",
             "test_bad.py": "import no_such_module_for_the_plan\n"
                            "def test_b():\n    pass\n"}
    with pytest.raises(suite_plan.CollectionError) as err:
        collect_in(tmp_path, monkeypatch, files)
    assert "exit 2" in str(err.value) and "no_such_module_for_the_plan" in str(err.value)


def test_a_collection_with_no_match_is_empty_and_a_good_one_lists_its_rows(tmp_path, monkeypatch):
    files = {"test_good.py": "def test_a():\n    pass\n"}
    assert collect_in(tmp_path, monkeypatch, files) == ["test_good.py::test_a"]
    assert collect_in(tmp_path, monkeypatch, {}, ".", "-k", "no_row_has_this_name") == []


def test_what_other_sessions_left_in_the_shared_folder_is_no_row(tmp_path, monkeypatch):
    """pytest prints the path of a left folder it cannot remove; one with "::" in it read as a row."""
    folder_mode_is_obeyed(str(tmp_path), 0)
    shared = tmp_path / "shared"
    left = shared / ("pytest-of-" + getpass.getuser()) / "garbage-1" / "a::b" / "closed"
    left.mkdir(parents=True)
    left.parents[2].chmod(0o700)
    (left / "f").write_text("x")
    left.chmod(0)
    (tmp_path / "tree").mkdir()
    monkeypatch.setenv("PYTEST_DEBUG_TEMPROOT", str(shared))
    try:
        found = collect_in(tmp_path / "tree", monkeypatch, {"test_good.py": "def test_a():\n    pass\n"})
    finally:
        for closed in shared.glob("*/garbage-*/a::b/closed"):
            closed.chmod(0o700)
    assert found == ["test_good.py::test_a"]


def test_the_collect_command_exits_1_naming_the_error_when_a_file_does_not_collect(tmp_path, monkeypatch):
    """The command the build job runs: a non-zero status and the error on stderr."""
    (tmp_path / "tests").mkdir()
    (tmp_path / "tests" / "test_bad.py").write_text(
        "raise RuntimeError('planted collection error')\n")
    monkeypatch.setattr(suite_plan, "TOP", str(tmp_path))
    monkeypatch.setattr(suite_plan, "SELECTION", "not x")
    monkeypatch.setattr(suite_plan, "SUITE_IGNORES", ())
    monkeypatch.setattr(suite_plan, "mapped_ncurses_ids", lambda: [])
    assert suite_plan.main(["collect", str(tmp_path / "ids.txt")]) == 1
    assert not (tmp_path / "ids.txt").exists()


def test_the_tool_children_file_collects_with_no_binary_built(tmp_path):
    """Collecting a tree before the build must not open ./wpe: the drift guard
    and the plan read the collection."""
    done = gui_owner.run_nested(
        [sys.executable, "-m", "pytest", "--collect-only", "-q", "-p", "no:cacheprovider",
         os.path.join(HERE, "test_ai_tool_children.py")],
        RUN_TIMEOUT_S, cwd=os.path.dirname(HERE),
        extra_env={"WPE_BIN": str(tmp_path / "no-such-wpe")})
    shown = (done.stdout + done.stderr).decode()
    assert done.returncode == 0, shown[-1500:]
    assert "::" in done.stdout.decode()


def junit_with_reruns():
    """A junit as pytest-rerunfailures writes it: every attempt is a testcase,
    and the attempts it retried carry no child."""
    return ('<?xml version="1.0"?><testsuites><testsuite name="pytest" hostname="r">'
            '<testcase classname="tests.test_x" name="test_always" time="1.5"/>'
            '<testcase classname="tests.test_x" name="test_always" time="1.5"/>'
            '<testcase classname="tests.test_x" name="test_always" time="1.501">'
            '<failure message="boom">x</failure></testcase>'
            '<testcase classname="tests.test_x" name="test_flaky" time="9"/>'
            '<testcase classname="tests.test_x" name="test_flaky" time="4"/>'
            '<testcase classname="tests.test_x" name="test_xfail" time="1.2"/>'
            '<testcase classname="tests.test_x" name="test_xfail" time="1.2"/>'
            '<testcase classname="tests.test_x" name="test_xfail" time="60">'
            '<failure message="RowOverBudget: ran past">x</failure></testcase>'
            '</testsuite></testsuites>')


def test_a_row_rerun_and_failed_in_the_end_keeps_its_old_time_and_a_flaky_one_learns_the_last(tmp_path):
    """The retried attempts of a row that always fails read as passed and
    taught the record 1.5 s for a row that never passes."""
    known = ["tests/test_x.py::test_%s" % n for n in ("always", "flaky", "xfail")]
    old = run_record({node: 100 for node in known}, 1)
    previous = tmp_path / "old.json"
    suite_plan.save_record(old, str(previous))
    junit = tmp_path / "run.xml"
    junit.write_text(junit_with_reruns())
    ids = tmp_path / "ids.txt"
    ids.write_text("\n".join(known) + "\n")
    out = tmp_path / "new.json"
    status, text = run_cli(tmp_path, "record", junit, out, "--previous", previous,
                           "--collected", ids, "--host-kind", "runner", "--source", "run-9")
    assert status == 0, text
    rows = suite_plan.load_record(str(out))["rows"]
    assert rows["tests/test_x.py::test_always"] == [100, "run-1"]
    assert rows["tests/test_x.py::test_xfail"] == [100, "run-1"]
    assert rows["tests/test_x.py::test_flaky"] == [4, "run-9"]


def test_fetch_stretches_a_record_made_at_a_shorter_settle_and_leaves_the_rest():
    record = record_of({"tests/test_x.py::test_a": 10, "tests/x11/test_x.py::test_a": 10})
    record["layers"]["ncurses"]["settle_ms"] = 200
    stretched = suite_plan.normalise_settle(record, 400)
    assert stretched["rows"]["tests/test_x.py::test_a"][0] == 20
    assert stretched["layers"]["ncurses"]["settle_ms"] == 400
    # A layer whose rows never read the settle (a display layer) keeps its
    # seconds and its own facts.
    assert stretched["rows"]["tests/x11/test_x.py::test_a"][0] == 10
    assert stretched["layers"]["x11"]["settle_ms"] == 0
    assert suite_plan.normalise_settle(record, 100)["rows"]["tests/test_x.py::test_a"][0] == 10
    record["layers"]["ncurses"]["settle_ms"] = 0
    assert suite_plan.normalise_settle(record, 400)["rows"]["tests/test_x.py::test_a"][0] == 10


def test_the_drift_guard_runs_in_the_job_that_built_the_tree():
    """On an unbuilt checkout rows fail to collect and read as drift."""
    with open(os.path.join(os.path.dirname(HERE), ".github", "workflows", "linux.yml"),
              encoding="utf-8") as fh:
        jobs = fh.read().split("\njobs:", 1)[1]
    for job in (SUITE_JOB, GATE_JOB):
        assert "\n  %s:" % job in jobs, "the workflow has no job %s" % job
    build = jobs.split("\n  %s:" % SUITE_JOB, 1)[0]
    gate = jobs.split("\n  %s:" % GATE_JOB, 1)[1]
    assert "harness.py check" in build and "harness.py check" not in gate


# ---------------------------------------------------------------------------
# The layers: one plan of the ncurses selection and of the two display suites


def ids_of_layers():
    """Node ids of all three layers: two files of each."""
    return (ids_of("test_a", "test_b")
            + ["tests/x11/test_%s.py::test_%d" % (name, n)
               for name in ("grid", "expose") for n in range(2)]
            + ["tests/wayland/test_%s.py::test_%d" % (name, n)
               for name in ("grid", "help_paint") for n in range(2)])


def write_a_plan(tmp_path, ids, seconds=30, name="plan/plan.json"):
    """Write a plan of @ids (every row @seconds long, on a runner record) and
    its args files; returns (the plan's path, the plan)."""
    record = record_of({node: seconds for node in ids})
    plan = suite_plan.make_plan(record, ids)
    out = tmp_path / name
    suite_plan.write_plan(plan, str(out))
    return out, plan


def write_a_planted_plan(tmp_path, layer, ids, name="plan/plan.json"):
    """Write a plan whose shards are all of @layer and hold @ids, whatever the
    paths of those ids are: the layer's options, limits and workers are the
    planner's own, and the rows are the ones the caller planted."""
    plan = suite_plan.empty_plan()
    suite_plan.plan_layer(plan, suite_plan.empty_record(), layer, list(ids))
    plan["jobs"] = len(plan["shards"])
    out = tmp_path / name
    suite_plan.write_plan(plan, str(out))
    return out, plan


def args_of(plan_path, plan, shard=0):
    """The lines of one shard's args file."""
    return (plan_path.parent / plan["shards"][shard]["args"]).read_text().splitlines()


def rows_of(lines):
    """The node ids of an args file's lines (its options left out)."""
    return [line for line in lines if "::" in line]


def predicted_total(plan):
    """The minutes the plan predicts for the whole run of its shards."""
    return round(sum(shard["predicted_min"] for shard in plan["shards"]), 1)


# @scenario SC-platform-suite-plan-12
def test_a_plan_of_mixed_ids_gives_every_shard_one_layer_and_every_id_one_shard():
    """A shard runs one pytest process, and a display shard's is the process
    that started its Xvfb or weston: no shard may hold rows of two layers."""
    ids = ids_of_layers()
    plan = suite_plan.make_plan(record_of({node: 30 for node in ids}), ids)
    assert sorted(plan["assignment"]) == sorted(ids), "a row was dropped"
    assert len(plan["assignment"]) == len(ids), "a row was placed twice"
    layer_of_shard = {shard["index"]: shard["layer"] for shard in plan["shards"]}
    for node, shard in plan["assignment"].items():
        assert layer_of_shard[shard] == suite_plan.layer_of(node), node
    assert sorted(layer_of_shard.values()) == sorted(suite_plan.LAYER_ORDER)
    assert [shard["index"] for shard in plan["shards"]] == list(range(plan["jobs"])), \
        "the shards of the layers are not numbered in one sequence"


# @scenario SC-platform-suite-plan-13
def test_a_display_layer_plans_one_worker_no_rerun_and_its_own_target_and_cut(tmp_path):
    """A display shard is one pytest process, so the session's one Xvfb or
    weston serves every row of it, and it runs every row once: a retry turns a
    row that fails under load into a pass.  It is cut sooner than a ncurses
    one, and its step's and job's limits sit above that cut."""
    x11 = ["tests/x11/test_grid.py::test_%d" % n for n in range(2)]
    ncurses = ids_of("test_a", rows=2)
    plan_path, plan = write_a_plan(tmp_path, ncurses + x11)
    display = plan["shards"][1]
    assert display["layer"] == "x11" and display["logs"], display
    assert display["workers"] == suite_plan.DISPLAY_WORKERS == 1, display
    assert display["cut_min"] == suite_plan.DISPLAY_CUT_MIN == 75, display
    assert display["step_min"] == 85 and display["job_min"] == 105, display
    assert plan["layers"]["x11"]["target_min"] == 45, plan["layers"]
    lines = args_of(plan_path, plan, 1)
    assert rows_of(lines) == x11, lines
    assert "-n" not in lines and "--reruns" not in lines, lines
    assert lines[:4] == ["-rf", "--durations=40", "-o",
                         "faulthandler_timeout=300"], lines
    # The ncurses shard of the same plan keeps its own numbers.
    plain = plan["shards"][0]
    assert plain["workers"] == 4 and plain["cut_min"] == 100 and not plain["logs"]
    assert plain["step_min"] == 110 and plain["job_min"] == 130, plain
    assert "--rerun-except" in args_of(plan_path, plan, 0)


# @scenario SC-platform-suite-plan-14
def test_a_version_1_record_loads_as_the_ncurses_facts_alone(tmp_path):
    """The record a checkout carries today holds its facts at the top: they are
    the ncurses layer's, and a display layer keeps its own defaults, so a
    record made before the layers existed says nothing about a suite it never
    ran."""
    old = tmp_path / "v1.json"
    old.write_text(json.dumps({
        "version": 1, "host": "rdaneel", "host_kind": "runner", "scale": 3,
        "settle_ms": 400, "workers": 4, "source": "run-1",
        "rows": {"tests/test_a.py::t": [10, "run-1"]}}))
    record = suite_plan.load_record(str(old))
    assert record["version"] == suite_plan.RECORD_VERSION == 3
    assert record["untimed"] == {}
    assert record["rows"] == {"tests/test_a.py::t": [10, "run-1"]}
    facts = record["layers"]["ncurses"]
    assert (facts["host"], facts["host_kind"], facts["scale"], facts["settle_ms"],
            facts["workers"], facts["source"]) == ("rdaneel", "runner", 3, 400, 4, "run-1")
    display = record["layers"]["x11"]
    assert display["host_kind"] == suite_plan.HOST_SEED and display["workers"] == 1
    # The runner's own ncurses times turn that layer's factor off and leave the
    # x11 one at the seed's: a layer is measured apart.
    assert suite_plan.host_factor(record, "ncurses") == 1.0
    assert suite_plan.host_factor(record, "x11") == suite_plan.UNMEASURED_SEED_FACTOR


# @scenario SC-platform-suite-plan-15
def test_the_seed_factor_of_a_display_layer_is_the_runners_minutes_over_its_own_seed():
    """The factor is a quotient of two measurements of the same suite, so the
    wait scale the seed was recorded at is in it once: what moves a record to
    this run's scale is the plan's own stretch, never the factor too."""
    ids = ["tests/x11/test_a.py::test_%d" % n for n in range(4)]
    at_scale_three = record_of({node: 15 * SECONDS_PER_MIN for node in ids},
                               host_kind=suite_plan.HOST_SEED, scale=3)
    # 60 min of seed at scale 3, and the runner needed 104 min for the layer:
    # 104/60 rounded up to a half is 2.0, and a run at the seed's own scale
    # stretches no further, so the plan predicts 120 min and not 360.
    assert suite_plan.seed_factor(at_scale_three, "x11") == 2.0
    plan = suite_plan.make_plan(at_scale_three, ids, scale=3)
    assert plan["layers"]["x11"]["factor"] == 2.0, plan["layers"]
    assert predicted_total(plan) == 120.0, plan["shards"]
    # A seed recorded at scale 1 is stretched once, by the plan: 80 min of seed
    # at scale 1, 104 min on a runner at scale 3, so 1.5 times 3.
    at_scale_one = record_of({node: 20 * SECONDS_PER_MIN for node in ids},
                             host_kind=suite_plan.HOST_SEED, scale=1)
    assert suite_plan.seed_factor(at_scale_one, "x11") == 1.5
    plan = suite_plan.make_plan(at_scale_one, ids, scale=3)
    assert plan["layers"]["x11"]["factor"] == 4.5, plan["layers"]
    assert predicted_total(plan) == 360.0, plan["shards"]
    # The layer the runner measured itself needs no factor at all.
    measured = record_of({node: 15 * SECONDS_PER_MIN for node in ids},
                         host_kind=suite_plan.HOST_RUNNER, scale=3)
    assert suite_plan.host_factor(measured, "x11") == 1.0
    assert predicted_total(suite_plan.make_plan(measured, ids, scale=3)) == 60.0


# @scenario SC-platform-suite-plan-16
def test_fit_names_the_layer_that_does_not_fit_and_the_record_a_display_layer_with_no_times():
    ncurses = ids_of("test_a", rows=2)
    # One row more than the layer has jobs: one job gets two, of 25 minutes each below.
    display = ["tests/x11/test_f%d.py::test_0" % n for n in range(suite_plan.DISPLAY_JOBS_MAX + 1)]
    no_times = record_of({node: 60 for node in ncurses})
    assert suite_plan.fit_problems(no_times, ncurses + display) == []
    found = suite_plan.record_problems(no_times, ncurses + display)
    assert any("x11" in line and "never measured" in line for line in found), found
    heavy = record_of({node: 60 for node in ncurses})
    heavy["rows"].update({node: [25 * SECONDS_PER_MIN, "fake"] for node in display})
    problems = suite_plan.fit_problems(heavy, ncurses + display)
    assert any("x11" in line and "largest" in line for line in problems), problems
    assert not any("ncurses" in line and "largest" in line for line in problems), problems
    # A row no layer holds is refused too: no shard would ever run it.
    problems = suite_plan.fit_problems(no_times, ncurses + ["wpe.c::a_case"])
    assert any("wpe.c::a_case" in line and "no layer" in line for line in problems), problems


# @scenario SC-platform-suite-plan-17
def test_the_wayland_gate_files_come_first_in_their_shard(tmp_path):
    """A compositor that dies part way through a shard must not take a gating
    row down with it: the rows of the layer's gate files run first."""
    shown = ["tests/wayland/test_grid.py::test_%d" % n for n in range(3)]
    gating = ["tests/wayland/test_resize.py::test_a",
              "tests/wayland/test_resize_mouse.py::test_b"]
    plan_path, plan = write_a_plan(tmp_path, shown + gating)
    assert len(plan["shards"]) == 1, plan["shards"]
    rows = rows_of(args_of(plan_path, plan))
    assert rows[:2] == sorted(gating), rows
    assert sorted(rows[2:]) == rows[2:] == sorted(shown), rows


needs_the_job_plugins = pytest.mark.skipif(
    importlib.util.find_spec("xdist") is None
    or importlib.util.find_spec("pytest_rerunfailures") is None,
    reason="pytest-xdist and pytest-rerunfailures are not installed here "
           "(the Linux job pins both)")

# A probe run that says what its own run was given: the ini an `-o` of the args
# file set, the workers an `-n` of it started, the reruns a `--reruns` of it
# asked for.  pytest reads an @file one argument to a line, so an option and
# its value on one line become an ini key with a leading blank, which pytest
# only warns about: the option is silently lost.  The probe writes from
# pytest_configure, which sees the controller's own numbers (a worker is told
# nothing about the workers of its run).
PROBE_CONFTEST = """import json
import os


def pytest_configure(config):
    seen = {"faulthandler_timeout": config.getini("faulthandler_timeout"),
            "workers": config.option.numprocesses,
            "reruns": getattr(config.option, "reruns", None),
            "controller": not hasattr(config, "workerinput")}
    with open(os.environ["PROBE_OUT"], "a", encoding="utf-8") as fh:
        fh.write(json.dumps(seen) + "\\n")
"""
PROBE_ROW = "def test_the_args_file_reached_the_run():\n    pass\n"


def run_the_args_file(tmp_path, plan_path, plan, shard=0):
    """Run a pytest on the options of one shard's args file, plus a planted
    probe that says what its run was given, with a config warning as an error
    so a broken line fails; returns (the status, what the probe's controller
    saw, the output)."""
    probe = tmp_path / "probe"
    probe.mkdir()
    (probe / "conftest.py").write_text(PROBE_CONFTEST)
    (probe / "test_probe.py").write_text(PROBE_ROW)
    seen = tmp_path / "seen.jsonl"
    options = [line for line in args_of(plan_path, plan, shard) if "::" not in line]
    args = tmp_path / "probe-args.txt"
    args.write_text("\n".join(
        options + ["%s::test_the_args_file_reached_the_run"
                   % (probe / "test_probe.py")]) + "\n")
    done = gui_owner.run_nested(
        [sys.executable, "-m", "pytest", "-q", "-p", "no:cacheprovider",
         "-W", "error::pytest.PytestConfigWarning", "@%s" % args],
        RUN_TIMEOUT_S, cwd=str(tmp_path),
        extra_env={"HOME": str(tmp_path), "PROBE_OUT": str(seen)})
    text = done.stdout.decode("utf-8", "replace")
    lines = ([json.loads(line) for line in seen.read_text().splitlines()]
             if seen.exists() else [])
    controller = [entry for entry in lines if entry["controller"]]
    return done.returncode, controller[0] if controller else None, text


# @scenario SC-platform-suite-plan-18
@needs_the_job_plugins
def test_a_display_args_file_reaches_pytest_as_options_and_not_as_ini_keys(tmp_path):
    """`-o faulthandler_timeout=300` on one line of an args file becomes the
    ini key ` faulthandler_timeout`, which pytest only warns about, and a row
    that stops moving then never prints its stacks."""
    plan_path, plan = write_a_planted_plan(tmp_path, suite_plan.X11, ["tests/x11/t.py::t"])
    lines = args_of(plan_path, plan)
    assert all(" " not in line for line in lines), "an option and its value share a line"
    status, seen, text = run_the_args_file(tmp_path, plan_path, plan)
    assert status == 0, text[-1500:]
    # pytest 9 reads the ini key as a number (300.0), older ones as text ("300").
    assert float(seen["faulthandler_timeout"]) == suite_plan.FAULTHANDLER_TIMEOUT_S, seen
    # A display shard runs one pytest process and every row once.
    assert seen["workers"] is None, seen
    assert seen["reruns"] is None, seen


# @scenario SC-platform-suite-plan-19
@needs_the_job_plugins
def test_a_ncurses_args_file_reaches_pytest_with_its_workers_and_its_reruns(tmp_path):
    plan_path, plan = write_a_planted_plan(tmp_path, suite_plan.NCURSES,
                                           ["tests/test_t.py::t"])
    lines = args_of(plan_path, plan)
    assert all(" " not in line for line in lines), "an option and its value share a line"
    assert lines[:10] == ["-rf", "--durations=40", "-n", "4", "--reruns", "2",
                          "--reruns-delay", "3", "--rerun-except",
                          "RowOverBudget"], lines
    status, seen, text = run_the_args_file(tmp_path, plan_path, plan)
    assert status == 0, text[-1500:]
    assert seen["workers"] == suite_plan.SHARD_WORKERS, seen
    assert seen["reruns"] == 2, seen


# @scenario SC-platform-suite-plan-20
def test_verdict_gates_a_failed_x11_row_and_shows_a_wayland_row_outside_its_gates(tmp_path):
    failed_x11 = "tests/x11/test_grid.py::test_failed"
    shown_wayland = "tests/wayland/test_grid.py::test_failed"
    gating_wayland = "tests/wayland/test_resize.py::test_failed"
    ids = [failed_x11, shown_wayland, gating_wayland]
    plan_path, plan = write_a_plan(tmp_path, ids)
    junit = tmp_path / "j.xml"
    junit.write_text(junit_text([
        ("tests.x11.test_grid", "test_failed", 1, "failed"),
        ("tests.wayland.test_grid", "test_failed", 1, "failed"),
        ("tests.wayland.test_resize", "test_failed", 1, "failed")]))
    status_dir = tmp_path / "status"
    status_dir.mkdir()
    for shard in plan["shards"]:
        (status_dir / ("shard-%d-status.json" % shard["index"])).write_text(
            json.dumps({"shard": shard["index"], "exit": 1,
                        "cut_min": shard["cut_min"]}))
    status, text = run_cli(tmp_path, "verdict", plan_path, "--status", status_dir,
                           "--junit", junit)
    assert status == 1, text
    said = text.splitlines()
    assert any(line.startswith("verdict: x11 shard") and failed_x11 in line
               for line in said), text
    assert any(line.startswith("verdict: wayland shard") and gating_wayland in line
               for line in said), text
    warnings = [line for line in said if line.startswith("::warning::")]
    assert any(shown_wayland in line for line in warnings), text
    assert not any(gating_wayland in line for line in warnings), text
    assert not any(failed_x11 in line for line in warnings), text
    assert "3 row(s) failed or never ran, 2 of them gate the run, 1 are shown" in text, text


# @scenario SC-platform-suite-plan-21
def test_verdict_names_the_shard_and_the_reason_of_a_row_that_never_ran(tmp_path):
    missing = "tests/x11/test_grid.py::test_never_ran"
    plan_path, _plan = write_a_plan(tmp_path, [missing])
    status_dir = tmp_path / "status"
    status_dir.mkdir()
    (status_dir / "shard-0-status.json").write_text(json.dumps(
        {"shard": 0, "exit": 124, "cut": True, "cut_min": suite_plan.DISPLAY_CUT_MIN}))
    junit = tmp_path / "j.xml"
    junit.write_text(junit_text([]))
    status, text = run_cli(tmp_path, "verdict", plan_path, "--status", status_dir,
                           "--junit", junit)
    assert status == 1, text
    assert "verdict: x11 shard 0: MISSING %s, not run: shard 0 was cut at %d min" \
        % (missing, suite_plan.DISPLAY_CUT_MIN) in text, text


# @scenario SC-platform-suite-plan-22
def test_a_display_shard_that_uploaded_nothing_gates_only_on_its_gate_files(tmp_path):
    """A shard that left no status and no junit is MISSING for every row it
    held.  A wayland shard that held no gate file is a warning and the run
    goes on; one that held a gate file fails it."""
    shown = ["tests/wayland/test_grid.py::test_%d" % n for n in range(2)]
    plan_path, _plan = write_a_plan(tmp_path, shown, name="shown/plan.json")
    status, text = run_cli(tmp_path, "verdict", plan_path)
    assert status == 0, text
    assert text.count("::warning::") == 2, text
    assert "shard 0 uploaded nothing" in text, text
    gating = shown + ["tests/wayland/test_resize.py::test_a"]
    plan_path, _plan = write_a_plan(tmp_path, gating, name="gating/plan.json")
    status, text = run_cli(tmp_path, "verdict", plan_path)
    assert status == 1, text
    assert "verdict: wayland shard 0: MISSING tests/wayland/test_resize.py::test_a" in text, text


def test_verdict_of_a_plan_that_is_not_there_is_a_bad_command_line(tmp_path):
    status, text = run_cli(tmp_path, "verdict", tmp_path / "no-plan.json")
    assert status == 2 and "holds no plan" in text, text


# @scenario SC-platform-suite-plan-23
def test_a_display_row_the_record_never_saw_is_planned_at_its_estimate_not_refused():
    """`harness.py check` runs the fitness check over the tree: a file added to
    a display layer tomorrow is a new row of the record, estimated from the
    layer's rows and placed in a shard; it is no finding, because only a run
    can time it.  A layer the record never measured is the record's finding."""
    record = suite_plan.load_record(suite_plan.TRACKED_RECORD)
    for layer in ("x11", "wayland"):
        ids = ["tests/%s/test_brand_new.py::test_a" % layer]
        assert suite_plan.fit_problems(record, ids) == [], layer
        plan = suite_plan.make_plan(record, ids)
        assert plan["layers"][layer]["new_rows"] == 1, layer


# ---------------------------------------------------------------------------
# The writer of the tracked record: version 3 and `refresh`


def run_record(seconds_by_row, run, untimed=None):
    """A runner record of @seconds_by_row: every row and every layer says
    `run-<run>`, @untimed (node -> outcome) are rows the run ran and timed
    not."""
    record = record_of(seconds_by_row)
    for facts in record["layers"].values():
        facts["source"] = "run-%d" % run
    record["rows"] = {node: [seconds, "run-%d" % run]
                      for node, seconds in seconds_by_row.items()}
    record["untimed"] = dict(untimed or {})
    return record


def make_tree(tmp_path, ids):
    """A tree under tmp_path/tree holding the file of every id of @ids, so
    refresh does not prune them as rows of files that are gone."""
    root = tmp_path / "tree"
    for node in ids:
        path = root / suite_plan.file_of(node)
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text("")
    return str(root)


def refresh_in(tmp_path, tracked, candidate, *extra, tracked_text=None):
    """Run `suite_plan.py refresh --from` over a candidate record and a tracked
    one in tmp_path; returns (status, output, tracked path, tracked bytes
    before).  The tree holds the file of every row either record names."""
    ids = sorted(suite_plan.named_rows(suite_plan.upgraded_record(tracked))
                 | suite_plan.named_rows(suite_plan.upgraded_record(candidate)))
    root = make_tree(tmp_path, ids)
    tracked_path = tmp_path / "tracked.json"
    if tracked_text is None:
        suite_plan.save_record(tracked, str(tracked_path))
    else:
        tracked_path.write_text(tracked_text)
    candidate_path = tmp_path / "candidate.json"
    candidate_path.write_text(json.dumps(candidate))
    before = tracked_path.read_bytes()
    status, text = run_cli(tmp_path, "refresh", "--from", candidate_path,
                           "--tracked", tracked_path, "--root", root, *extra)
    return status, text, tracked_path, before


def new_rows_beyond(count, first=0):
    """@count node ids of a file the record does not hold yet."""
    return {"tests/test_new.py::n%d" % n: 5.0 for n in range(first, first + count)}


def test_a_record_keeps_its_untimed_rows_and_its_heads_on_every_path(tmp_path):
    """Row T10: `untimed` and each layer's `head` survive load, save, the fetch
    merge, normalise_settle and `record --previous`.  A path that rebuilt the
    record from the fields it knew would lose a row a run ran and could not
    time, and the next run would plan it as new."""
    node = "tests/test_u.py::skipped_here"
    record = run_record({"tests/test_a.py::t0": 10.0, "tests/x11/test_g.py::x": 8.0},
                        100, {node: "skipped"})
    record["layers"]["ncurses"]["head"] = "abc123"
    record["layers"]["ncurses"]["settle_ms"] = 200
    record["layers"]["x11"]["head"] = "def456"
    path = tmp_path / "r.json"
    suite_plan.save_record(record, str(path))
    loaded = suite_plan.load_record(str(path))
    assert loaded == record, loaded
    merged = suite_plan.merge_fetched(loaded, suite_plan.empty_record())
    assert merged["untimed"] == {node: "skipped"}
    assert merged["layers"]["ncurses"]["head"] == "abc123"
    settled = suite_plan.normalise_settle(merged, 400)
    assert settled["untimed"] == {node: "skipped"}
    assert settled["layers"]["ncurses"]["head"] == "abc123"
    suite_plan.save_record(settled, str(path))
    (tmp_path / "run.xml").write_text(junit_text(
        [("tests.test_a", "t0", 7.0, "passed")]))
    ids = tmp_path / "ids.txt"
    ids.write_text("tests/test_a.py::t0\n%s\n" % node)
    out = tmp_path / "out.json"
    status, text = run_cli(tmp_path, "record", tmp_path / "run.xml", out,
                           "--previous", path, "--collected", ids,
                           "--host-kind", "runner", "--source", "run-101")
    assert status == 0, text
    kept = suite_plan.load_record(str(out))
    assert kept["untimed"] == {node: "skipped"}, "a row the run did not reach was lost"
    assert kept["layers"]["x11"]["head"] == "def456", "a layer the run never measured lost its head"
    assert kept["rows"]["tests/test_a.py::t0"] == [7.0, "run-101"]
    # A row a later run passes leaves `untimed`: it is never in both.
    (tmp_path / "run2.xml").write_text(junit_text(
        [("tests.test_u", "skipped_here", 3.0, "passed")]))
    ids.write_text("tests/test_a.py::t0\n%s\n" % node)
    status, text = run_cli(tmp_path, "record", tmp_path / "run2.xml", out,
                           "--previous", out, "--collected", ids,
                           "--host-kind", "runner", "--source", "run-102")
    assert status == 0, text
    again = suite_plan.load_record(str(out))
    assert node in again["rows"] and node not in again["untimed"], again["untimed"]


def test_a_fetch_replaces_a_layer_it_measured_and_never_updates_it():
    """Row T11: a seed, a stale row and an untimed row of a layer the newest
    artifact measured are NOT carried over from the tracked record, and a row
    the run timed is not left in the tracked record's untimed rows.  An update
    would bring the pruned rows back on every fetch and leave a row in both
    maps."""
    seed = "tests/test_a.py::a_seed_nobody_ran"
    stale = "tests/test_a.py::gone_since"
    was_untimed = "tests/test_a.py::timed_now"
    tracked = run_record({"tests/test_a.py::kept": 10.0, seed: 0.0, stale: 4.0}, 100,
                         {was_untimed: "skipped"})
    tracked["rows"]["tests/x11/test_g.py::x"] = [8.0, "run-100"]
    fetched = run_record({"tests/test_a.py::kept": 11.0, was_untimed: 2.0}, 200)
    merged = suite_plan.merge_fetched(fetched, tracked)
    assert set(merged["rows"]) == {"tests/test_a.py::kept", was_untimed,
                                   "tests/x11/test_g.py::x"}, merged["rows"]
    assert merged["untimed"] == {}, merged["untimed"]
    assert not set(merged["rows"]) & set(merged["untimed"])
    assert merged["layers"]["ncurses"]["source"] == "run-200"
    assert merged["layers"]["x11"]["source"] == "run-100", "an unmeasured layer kept its own facts"


def test_refresh_brings_new_rows_keeps_a_steady_line_and_replaces_a_moved_one(tmp_path):
    """Row T7: with enough new rows a refresh is written; a row whose time
    moved less than max(1 s, 25 %) keeps its tracked line byte for byte, a row
    that moved more takes the new line, and the file is what save_record
    writes."""
    old = {"tests/test_a.py::steady": 10.0, "tests/test_a.py::moved": 10.0,
           "tests/test_a.py::tiny": 0.2}
    tracked = run_record(old, 100)
    new = dict(old)
    new["tests/test_a.py::steady"] = 12.4
    new["tests/test_a.py::moved"] = 20.0
    new["tests/test_a.py::tiny"] = 0.9
    new.update(new_rows_beyond(suite_plan.REFRESH_MIN_ROWS + 5))
    status, text, path, _before = refresh_in(tmp_path, tracked, run_record(new, 200))
    assert status == 0 and "refresh: wrote" in text, text
    lines = path.read_text().splitlines()
    assert '"tests/test_a.py::steady": [10.0, "run-100"],' in lines, lines[:6]
    assert '"tests/test_a.py::tiny": [0.2, "run-100"],' in lines, "under a second is steady"
    assert any(line.startswith('"tests/test_a.py::moved": [20.0, "run-200"]')
               for line in lines), lines[:6]
    written = suite_plan.load_record(str(path))
    assert len(written["rows"]) == len(new), len(written["rows"])
    assert written["layers"]["ncurses"]["source"] == "run-200"
    assert suite_plan.record_problems(written, None, str(path)) == []


def test_refresh_refuses_an_older_run_and_a_bad_record_and_check_says_when_it_is_due(tmp_path):
    """Row T8: a candidate of an older run, of the same run, or one that fails
    the record rules leaves the tracked file as it was.  --check exits 1 when a
    refresh is due and 0 when the record is fresh, and writes nothing."""
    old = {"tests/test_a.py::t%d" % n: 10.0 for n in range(10)}
    tracked = run_record(old, 100)
    many = dict(old, **new_rows_beyond(suite_plan.REFRESH_MIN_ROWS + 5))
    status, text, path, before = refresh_in(tmp_path, tracked, run_record(many, 50))
    assert status == 0 and "refused" in text and "goes back" in text, text
    assert path.read_bytes() == before
    status, text, path, before = refresh_in(tmp_path, tracked, run_record(many, 100))
    assert status == 0 and "refused" in text and "no layer moves forward" in text, text
    assert path.read_bytes() == before
    # A run whose rows are more than a tenth untimed fails the cover rule.
    thin = dict(old, **new_rows_beyond(26))
    untimed = {"tests/test_new.py::u%d" % n: "skipped" for n in range(5)}
    status, text, path, before = refresh_in(tmp_path, tracked, run_record(thin, 200, untimed))
    assert status == 0 and "refused" in text and "hold a time" in text, text
    assert path.read_bytes() == before
    # --check: due is 1, fresh is 0, neither writes.
    status, text, path, before = refresh_in(tmp_path, tracked, run_record(many, 200), "--check")
    assert status == 1 and "refresh: due" in text, text
    assert path.read_bytes() == before
    few = dict(old, **new_rows_beyond(suite_plan.REFRESH_MIN_ROWS - 1))
    status, text, path, before = refresh_in(tmp_path, tracked, run_record(few, 200), "--check")
    assert status == 0 and "refresh: fresh" in text, text
    assert path.read_bytes() == before


def test_refresh_migrates_a_version_2_record_with_a_version_2_candidate(tmp_path):
    """Row T12: the newest artifact and the tracked file are both version 2
    today.  The version and byte checks hold the tracked file only, so a
    candidate of version 2 is brought, even of the run the tracked file already
    holds (the same measurement written in the canonical shape), and the file
    comes out version 3 and byte-identical to save_record."""
    ids = {"tests/test_a.py::t%d" % n: 10.0 for n in range(10)}
    seed = "tests/test_a.py::hand_seed"
    record = run_record(ids, 100)
    record["rows"][seed] = [0.0, ""]
    record["version"] = 2
    del record["untimed"]
    for facts in record["layers"].values():
        del facts["head"]
    text_v2 = json.dumps(record, indent=1)
    status, text, path, _before = refresh_in(tmp_path, record, record, tracked_text=text_v2)
    assert status == 0 and "refresh: wrote" in text, text
    raw = json.loads(path.read_text())
    assert raw["version"] == 3 and "untimed" in raw
    written = suite_plan.load_record(str(path))
    assert seed not in written["rows"], "the hand seed of a runner layer stays"
    assert suite_plan.record_problems(written, None, str(path)) == []
    status, text, path, before = refresh_in(tmp_path, written, record, "--check")
    assert status == 0 and "no layer moves forward" in text, "a canonical record is not rewritten: " + text


def test_refresh_without_a_network_says_it_did_not_check_and_exits_0(tmp_path):
    """No gh, no artifact: nothing blocks, and the line says why."""
    empty = tmp_path / "bin"
    empty.mkdir()
    argv = [sys.executable, SUITE_PLAN, "refresh", "--repo", "o/r", "--branch", "main",
            "--check", "--tracked", str(tmp_path / "t.json")]
    done = gui_owner.run_nested(argv, RUN_TIMEOUT_S, cwd=str(tmp_path),
                                extra_env={"HOME": str(tmp_path), "PATH": str(empty)})
    text = (done.stdout + done.stderr).decode("utf-8", "replace")
    assert done.returncode == 0 and "refresh: not checked (" in text, text


def test_the_record_rules_name_a_hand_seed_a_double_entry_and_a_hand_edited_file(tmp_path):
    """record_problems: a layer with rows and no timed row, timed rows under 90
    % of the named ones, a runner-layer row whose source is not a run (named
    with its row), a row timed and untimed, and a file that is not what
    save_record writes."""
    rows = {"tests/test_a.py::t%d" % n: 10.0 for n in range(10)}
    good = run_record(rows, 100)
    assert suite_plan.record_problems(good) == []
    seeded = run_record(rows, 100)
    seeded["rows"]["tests/test_a.py::t3"] = [0.0, ""]
    found = suite_plan.record_problems(seeded)
    assert len(found) == 1 and "tests/test_a.py::t3" in found[0], found
    local = run_record(rows, 100)
    local["rows"]["tests/test_a.py::t4"] = [3.0, "rdaneel-1"]
    assert any("tests/test_a.py::t4" in line for line in suite_plan.record_problems(local))
    both = run_record(rows, 100, {"tests/test_a.py::t0": "failed"})
    assert any("both timed and untimed" in line for line in suite_plan.record_problems(both))
    untimed = {"tests/test_u.py::u%d" % n: "skipped" for n in range(2)}
    assert any("hold a time" in line
               for line in suite_plan.record_problems(run_record(rows, 100, untimed)))
    unmeasured = run_record({}, 100, {"tests/test_u.py::u": "skipped"})
    assert any("never measured" in line for line in suite_plan.record_problems(unmeasured))
    path = tmp_path / "r.json"
    suite_plan.save_record(good, str(path))
    assert suite_plan.record_problems(good, None, str(path)) == []
    path.write_text(json.dumps(json.loads(path.read_text()), indent=1))
    assert any("byte-identical" in line for line in suite_plan.record_problems(good, None, str(path)))
    old = json.loads(path.read_text())
    old["version"] = 2
    path.write_text(json.dumps(old))
    assert any("version 2" in line for line in suite_plan.record_problems(good, None, str(path)))


def test_the_prune_drops_the_rows_of_gone_files_and_the_seeds_of_a_runner_layer(tmp_path):
    """prune_record: a row of a file no longer in the tree and a runner-layer
    row that no run measured both go; a seed layer keeps its seeds."""
    rows = {"tests/test_a.py::t": 10.0, "tests/test_gone.py::t": 4.0,
            "tests/test_a.py::seed": 1.0, "tests/x11/test_x.py::t": 2.0}
    record = run_record(rows, 100, {"tests/test_gone.py::u": "failed",
                                    "tests/test_a.py::u": "skipped"})
    record["rows"]["tests/test_a.py::seed"] = [1.0, "rdaneel-4"]
    record["rows"]["tests/x11/test_x.py::t"] = [2.0, "rdaneel-4"]
    record["layers"]["x11"]["host_kind"] = suite_plan.HOST_SEED
    root = make_tree(tmp_path, ["tests/test_a.py::t", "tests/x11/test_x.py::t"])
    pruned = suite_plan.prune_record(record, root)
    assert sorted(pruned["rows"]) == ["tests/test_a.py::t", "tests/x11/test_x.py::t"], pruned["rows"]
    assert pruned["untimed"] == {"tests/test_a.py::u": "skipped"}, pruned["untimed"]


def test_refresh_refuses_a_layer_going_back_even_beside_a_layer_moving_forward(tmp_path):
    """A candidate whose ncurses layer is a newer run but whose x11 layer is an
    older one is refused, whatever order the layers are read in: bringing it
    would put an older measurement of x11 in place of a newer one."""
    old = {"tests/test_a.py::t%d" % n: 10.0 for n in range(10)}
    old.update({"tests/x11/test_g.py::x%d" % n: 8.0 for n in range(10)})
    tracked = run_record(old, 100)
    many = dict(old, **new_rows_beyond(suite_plan.REFRESH_MIN_ROWS + 5))
    candidate = run_record(many, 200)
    candidate["layers"]["x11"]["source"] = "run-50"
    for node in candidate["rows"]:
        if suite_plan.layer_of(node) == "x11":
            candidate["rows"][node] = [8.0, "run-50"]
    status, text, path, before = refresh_in(tmp_path, tracked, candidate)
    assert status == 0 and "refused" in text and "x11 goes back" in text, text
    assert path.read_bytes() == before


def test_the_record_rules_leave_the_local_rows_of_a_seed_layer_alone():
    """A layer a local run seeded (host kind seed) holds local sources by
    design: the first times of a layer no runner has measured yet.  Only a
    runner layer is held to run sources, so such a record has no finding."""
    rows = {"tests/x11/test_g.py::x%d" % n: 8.0 for n in range(10)}
    record = run_record(rows, 100)
    record["layers"]["x11"]["host_kind"] = suite_plan.HOST_SEED
    record["layers"]["x11"]["source"] = "local-1"
    record["rows"] = {node: [8.0, "local-1"] for node in rows}
    assert suite_plan.record_problems(record) == []


def test_refresh_is_due_once_the_candidate_names_the_minimum_of_new_rows(tmp_path):
    """Exactly REFRESH_MIN_ROWS rows new to the record make a refresh due:
    the minimum counts, it is not a bound to pass."""
    old = {"tests/test_a.py::t%d" % n: 10.0 for n in range(10)}
    tracked = run_record(old, 100)
    exact = dict(old, **new_rows_beyond(suite_plan.REFRESH_MIN_ROWS))
    status, text, path, before = refresh_in(tmp_path, tracked, run_record(exact, 200), "--check")
    assert status == 1 and "refresh: due" in text, text
    assert path.read_bytes() == before


def gh_stub_with_a_bad_zip(tmp_path):
    """A `gh` on PATH whose artifact listing names one record of branch main
    and whose download is not a zip: the answer a cut transfer gives."""
    stub_dir = tmp_path / "bin"
    stub_dir.mkdir()
    listing = json.dumps({"artifacts": [{
        "id": 7, "name": suite_plan.ARTIFACT_NAME, "expired": False,
        "created_at": "2026-12-01T00:00:00Z",
        "workflow_run": {"id": 99, "head_branch": "main"}}]})
    stub = stub_dir / "gh"
    stub.write_text("#!/bin/sh\ncase \"$2\" in\n*/zip) echo 'not a zip' ;;\n"
                    "*) echo '%s' ;;\nesac\n" % listing)
    stub.chmod(0o755)
    return "%s:/usr/bin:/bin" % stub_dir


def test_a_bad_download_is_named_and_blocks_neither_refresh_nor_fetch(tmp_path):
    """A download that is not a zip is a record that could not be brought:
    refresh says it did not check and exits 0 (a gate then reads "not checked",
    not "due"), and fetch falls back to the tracked record, exactly as when
    the network is down."""
    path = gh_stub_with_a_bad_zip(tmp_path)
    argv = [sys.executable, SUITE_PLAN, "refresh", "--repo", "o/r", "--branch", "main",
            "--check", "--tracked", str(tmp_path / "t.json")]
    done = gui_owner.run_nested(argv, RUN_TIMEOUT_S, cwd=str(tmp_path),
                                extra_env={"HOME": str(tmp_path), "PATH": path})
    text = (done.stdout + done.stderr).decode("utf-8", "replace")
    assert done.returncode == 0 and "refresh: not checked (" in text, text
    argv = [sys.executable, SUITE_PLAN, "fetch", "--repo", "o/r", "--branch", "main",
            "--out", str(tmp_path / "out.json")]
    done = gui_owner.run_nested(argv, RUN_TIMEOUT_S, cwd=str(tmp_path),
                                extra_env={"HOME": str(tmp_path), "PATH": path})
    text = (done.stdout + done.stderr).decode("utf-8", "replace")
    assert done.returncode == 0 and "fetch: no record fetched (" in text, text


# ---------------------------------------------------------------------------
# The rule of the record: new rows are no finding, `record` writes untimed


NEW_HEAD = "0123456789abcdef0123456789abcdef01234567"


def record_cli(tmp_path, cases, collected, previous, *extra, name="new"):
    """Run `suite_plan.py record` as the workflow does over @cases (junit
    tuples), the @collected ids and the @previous record; returns (status,
    output, the record written)."""
    junit = tmp_path / ("%s.xml" % name)
    junit.write_text(junit_text(cases))
    idfile = tmp_path / ("%s-ids.txt" % name)
    idfile.write_text("\n".join(collected) + "\n")
    before = tmp_path / ("%s-previous.json" % name)
    suite_plan.save_record(previous, str(before))
    out = tmp_path / ("%s.json" % name)
    status, text = run_cli(tmp_path, "record", junit, out, "--previous", before,
                           "--collected", idfile, "--host-kind", "runner",
                           "--source", "run-9", *extra)
    return status, text, suite_plan.load_record(str(out))


# @scenario SC-platform-suite-plan-25
def test_new_rows_beside_measured_ones_are_no_finding_and_one_line(tmp_path):
    """Row T1.  A tree whose tenth part is rows the record never named is a
    tree no run has measured yet, not a stale record: `fit` and the record's
    rules give no finding, and the plan says how many rows are new and what
    they are estimated at."""
    timed = {"tests/test_t%d.py::a" % n: 30.0 for n in range(70)}
    new = ["tests/test_n%d.py::a" % n for n in range(30)]
    # Rows the run ran and timed not are named by the record: never new.
    untimed = {"tests/test_u%d.py::a" % n: "skipped" for n in range(5)}
    record = run_record(timed, 7, untimed)
    ids = sorted(timed) + sorted(untimed) + new
    assert suite_plan.fit_problems(record, ids) == []
    assert suite_plan.record_problems(record, ids) == []
    plan = suite_plan.make_plan(record, ids)
    lines = suite_plan.new_row_lines(plan)
    assert len(lines) == 1 and "ncurses: 30 rows new to the record, estimated at 15.0 min" \
        in lines[0], lines
    assert lines[0] in suite_plan.plan_summary(plan)


# @scenario SC-platform-suite-plan-26
def test_the_estimate_share_of_each_shard_is_in_the_plan_and_its_summary():
    """The share of a shard's predicted minutes that came from estimates: the
    number that says whether a cut shard was cut by a guess."""
    timed = {"tests/test_t%d.py::a" % n: 60.0 for n in range(10)}
    ids = sorted(timed) + ["tests/test_n%d.py::a" % n for n in range(10)]
    plan = suite_plan.make_plan(run_record(timed, 7), ids)
    assert [shard["estimated_pct"] for shard in plan["shards"]] == [50]
    assert "(50% of it estimated)" in suite_plan.plan_summary(plan)
    whole = suite_plan.make_plan(run_record(timed, 7), sorted(timed))
    assert [shard["estimated_pct"] for shard in whole["shards"]] == [0]


# @scenario SC-platform-suite-plan-27
def test_a_record_run_writes_untimed_rows_drops_the_gone_and_the_hand_seeds(tmp_path):
    """Row T6.  The run's rows that were skipped, failed or cut and that no run
    timed are written as untimed (the worst outcome of a rerun row); a row a
    cut shard never reached is not written; a row or an untimed entry no
    longer collected goes;
    a hand seed of a layer the run measured goes (and is untimed when the run
    ran it) while a layer the run measured nothing of keeps its rows; the
    commit the run built is each measured layer's head."""
    pre = "tests/test_x.py::test_"
    collected = [pre + n for n in ("pass", "skip", "fail", "cut", "mixed",
                                   "unreached", "keepold")]
    collected.append("tests/x11/test_d.py::test_seed")
    previous = run_record({pre + "keepold": 5.0, "tests/test_gone.py::test_g": 5.0}, 1,
                          {"tests/test_gone.py::test_u": "skipped"})
    previous["rows"][pre + "skip"] = [0.0, ""]
    previous["rows"][pre + "fail"] = [9.0, "rdaneel-1"]
    previous["rows"]["tests/x11/test_d.py::test_seed"] = [3.0, ""]
    cases = [("tests.test_x", "test_pass", 7, "passed"),
             ("tests.test_x", "test_skip", 0.01, "skipped"),
             ("tests.test_x", "test_fail", 1, "failed"),
             ("tests.test_x", "test_cut", 3000, "cut"),
             ("tests.test_x", "test_mixed", 1, "failed"),
             ("tests.test_x", "test_mixed", 1, "skipped")]
    status, text, found = record_cli(tmp_path, cases, collected, previous,
                                     "--head", NEW_HEAD)
    assert status == 0, text
    assert found["rows"] == {pre + "pass": [7, "run-9"], pre + "keepold": [5.0, "run-1"],
                             "tests/x11/test_d.py::test_seed": [3.0, ""]}, found["rows"]
    assert found["untimed"] == {pre + "skip": "skipped", pre + "fail": "failed",
                                pre + "cut": "cut", pre + "mixed": "failed"}, found["untimed"]
    assert found["layers"]["ncurses"]["head"] == NEW_HEAD
    assert found["layers"]["x11"]["head"] == ""
    assert "3 of the 8 collected rows hold a time, 4 are untimed" in text, text


# @scenario SC-platform-suite-plan-28
def test_a_record_run_that_passes_an_untimed_row_moves_it_to_rows(tmp_path):
    pre = "tests/test_x.py::test_"
    previous = run_record({pre + "old": 5.0}, 8, {pre + "late": "skipped",
                                                   pre + "still": "failed"})
    cases = [("tests.test_x", "test_late", 4, "passed"),
             ("tests.test_x", "test_still", 1, "skipped")]
    status, text, found = record_cli(tmp_path, cases, [pre + n for n in
                                     ("old", "late", "still")], previous)
    assert status == 0, text
    assert found["rows"][pre + "late"] == [4, "run-9"], found["rows"]
    assert found["untimed"] == {pre + "still": "skipped"}, found["untimed"]


# @scenario SC-platform-suite-plan-29
def test_fit_exits_0_when_half_the_rows_are_new_to_the_record(tmp_path):
    """Row T9.  The CI plan step runs `fit`: rows no run has timed must never
    stop the run that would time them."""
    ids = ids_of(*["test_f%d" % n for n in range(20)], rows=2)
    idfile = tmp_path / "ids.txt"
    idfile.write_text("\n".join(ids) + "\n")
    recfile = tmp_path / "rec.json"
    suite_plan.save_record(run_record({node: 60.0 for node in ids[:20]}, 7), str(recfile))
    status, text = run_cli(tmp_path, "fit", "--record", recfile, "--collected", idfile)
    assert status == 0 and "every layer fits" in text, text


def planner_commands(text):
    """The argument lists a workflow's steps give the planner, its shell variables read as 1."""
    lines = [line for line in text.splitlines() if not line.lstrip().startswith("#")]
    joined = re.sub(r"\\\n\s*", " ", "\n".join(lines))
    found = []
    for line in joined.splitlines():
        call = re.search(r"(?:suite_plan\.py|\$PLAN) +([a-z].*)", line)
        if call is None:
            continue
        words = re.sub(r"\$\{\{.*?\}\}|\$\{?\w+\}?", "1", call.group(1))
        lexer = shlex.shlex(words, posix=True, punctuation_chars=True)
        lexer.whitespace_split = True
        arguments = []
        for word in lexer:
            if word[0] in "();<>|&":
                break
            arguments.append(word)
        found.append(arguments)
    return found


@pytest.mark.parametrize("workflow, commands", [("linux.yml", {"plan", "verdict", "record"}),
                                                ("macos.yml", {"plan"})])
def test_the_planner_takes_every_command_line_a_workflow_gives_it(workflow, commands):
    """A word the planner refuses ends every shard of the run before its first row."""
    with open(os.path.join(os.path.dirname(HERE), ".github", "workflows", workflow),
              encoding="utf-8") as fh:
        calls = planner_commands(fh.read())
    assert commands <= {call[0] for call in calls}, calls
    for call in calls:
        try:
            suite_plan.build_parser().parse_args(call)
        except SystemExit:
            pytest.fail("%s: the planner refuses: %s" % (workflow, " ".join(call)))


def test_the_record_step_gives_the_run_the_commit_it_built():
    with open(os.path.join(os.path.dirname(HERE), ".github", "workflows", "linux.yml"),
              encoding="utf-8") as fh:
        step = fh.read().split("name: Record the time of each row", 1)[1].split(
            "name: Upload the record", 1)[0]
    assert '--head "$GITHUB_SHA"' in step, step
