#!/usr/bin/env python3
"""Scenario harness: map spec scenarios to tests and report per-scenario verdicts.

Each capability has a manifest, ``tests/harness/<capability>/manifest.json``::

    {
      "capability": "ai-options-dialog",
      "scenarios": [
        {"id": "SC-ai-options-01",
         "requirement": "Field edits survive sibling pickers",
         "layer": "ncurses",
         "test": "tests/test_ai_provider_key.py::test_typed_key_survives_provider_switch",
         "status": "covered"},
        {"id": "SC-ai-options-11",
         "requirement": "A radio can be moved off its default by keyboard",
         "layer": "ncurses",
         "test": null,
         "status": "blocked",
         "reason": "tests/docs/picker-keyboard-investigation.md; x11 twin SC-ai-options-11x"}
      ]
    }

A row may also carry ``"variant"``: which graphical build it binds
(``libx11-compat``, ``xquartz``, or ``all``/``gui`` for every one).  Only the
macos-gui layer runs per variant; ``report ... --variant V`` reads the rows of
V and of every variant.  The macos and macos-gui layers run a standalone smoke
and read its lines through tests/harness/macos_junit.py; the files they
write, and where, are in tests/README.md ("The macos and macos-gui layers").

``status`` is ``covered`` (an existing test), ``new`` (written for the
scenario) or ``blocked`` (cannot be asserted in that layer; ``reason`` says
why).  ``layer`` is one of ncurses, x11, wayland, asan, config-file, c-unit,
live, console, macos, macos-gui (the last three run only on their hardware).  The test id uses pytest's node-id form for Python tests and the automake
test program name for C tests.

Tests that press a terminal function key run in the ``ncurses`` layer like any
other: measured on the hosted runner (2026-10-19), both the SS3 and the CSI
sequences reach the editor there, so the separate function-key layer that once
kept them out of the gate is gone.

Sub-commands (all stdlib, no third-party imports, so CI can run it bare):

    files  <capability> <layer>      print the test files to run
    report <capability> <layer> <junit.xml[,more.xml]|logdir>
                                     print a JSON object {scenario_id: verdict}
    missing <capability> <layer> <junit.xml[,more.xml]>
                                     print the mapped test ids the junit file(s)
                                     never ran (what a gate still has to run)
    layer-files <layer>              print the test files of a layer over every
                                     capability (what a job that runs a whole
                                     layer takes, not a list of names)
    layer-nodes <layer> K N          the rows of share K of N of those files,
                                     balanced by the record of timings (a
                                     job that runs a layer in shares)
    check                            drift guard: every manifest id resolves,
                                     the file, the function or the C source
                                     each row names is there (a script no
                                     collection reads included),
                                     every tests/**/test_ai_*.py is mapped or
                                     listed in tests/harness/UNMAPPED.txt,
                                     every scenario tag a row file carries is
                                     claimed by a manifest or counted in
                                     tests/harness/UNCLAIMED.txt, no id is held
                                     by two capabilities, the ids whose rows
                                     differ in text stay within the counts of
                                     tests/harness/SPLIT-TEXTS.txt, and the suite
                                     still fits in the jobs of the CI plan
                                     (tests/harness/suite_plan.py fit)

``report`` also takes ``--plan PLAN.json`` and ``--status DIR`` (anywhere on
the line): the plan the jobs of one CI run were made from and the folder that
holds each job's status file.  A mapped row the plan gave to a job and that no
junit holds is MISSING, and the line on stderr says why: the job was cut at N
min, ended before running it, or uploaded nothing.  A scenario of a layer the
plan only shows (the Wayland rows outside the resize and relayout gates) is
printed as ``SHOWN:`` and does not count in the exit status; the rule is the
plan's own, tests/harness/suite_plan.py gates().
    coverage edit-model <run.json|dir>
                                     the edit model's coverage matrix of one
                                     run (a coverage file, or the directory
                                     EDIT_MODEL_OUT collected): the actions
                                     against the option levels they never
                                     met, the option tuples no row whose
                                     sessions started with its labels
                                     covers, the levels not built yet, the
                                     disagreements by class; exit 1 while a
                                     cell or a tuple is empty

Verdicts are PASS, FAIL, BLOCKED (manifest says so), KNOWN (see below),
NOT_EXERCISED (a job switched the row's host tool off, XWPE_TEST_TOOLS_OFF;
the report fails on it, so a capability a job stopped checking never reads
green) or MISSING (the test did not run).  A skipped test counts as FAIL
unless its scenario is ``blocked``, its layer is ``live``, the row declares
what the test needs and the skip says that is what was missing, or the row
declares it ``known``: a silent skip must never read as coverage.  The report
passes (exit 0) on PASS, BLOCKED and KNOWN only.

A row may carry ``"known": "<text>"``: the recorded state of a row that does
not run clean and is not a tool missing from the host.  The text must be in
every skip message of the row.  ``INCOHERENCE: ...`` names an incoherence
(tests/wpe_driver.py incoherence(), an xfail that only an AssertionError
counts for: the junit type must be pytest.xfail); any other text must name the
approval an unapproved golden waits for (a pytest.skip).  An incoherence or a
golden the manifest does not declare is a FAIL, so a row cannot make its own
skip a reviewed state.  The report prints the KNOWN scenarios with their text
on stderr.

XWPE_TEST_TOOLS_EXPECTED (blank-separated, set by a job) lists the host tools
the job installed (tests/ci-tools.txt keeps it equal to the workflow).  A row
that declares one of them and skips for its absence is a FAIL there, with the
line "<tool> is installed by this job but not usable": on that job the tool is
meant to be there.  On a host without the variable the same skip is BLOCKED.

``check`` also reads, from the code of every collected row (the host tools it
declares with needs(), dumped by tests/conftest.py when XWPE_NEEDS_DUMP names a
file), that its manifest row declares each tool that is not one every host has
(kind ``base`` of tests/ci-tools.txt).

A row may carry ``"needs": ["clangd"]``: the host tools the test cannot run
without (a language server, a GPM daemon).  Where the tool is installed the
test runs and must pass.  Where it is not, the test skips itself, and the
skip reads as BLOCKED only when every skip message of that row names one of
the declared needs (case-insensitive); a skip for any other reason is still
a FAIL.  So a declared absence is reported as such, and an undeclared one
still turns the gate red.

``check`` collects with ``sys.executable``, so run it with the interpreter the
suite itself uses -- ``tests/.venv/bin/python tests/harness/harness.py check``.
Under a bare ``python3`` that has no pyte, nothing collects and every row is
reported as a problem, which reads like total drift and is only a missing
import.
"""
import ast
import functools
import json
import os
import re
import subprocess
import sys
import tempfile
import xml.etree.ElementTree as ET

HERE = os.path.dirname(os.path.abspath(__file__))
TOP = os.path.dirname(os.path.dirname(HERE))
# engine_guard.py is stdlib only: it names the live files.
sys.path.insert(0, os.path.dirname(HERE))
import engine_guard  # noqa: E402
sys.path.insert(0, HERE)
try:
    import suite_plan  # noqa: E402
finally:
    sys.path.pop(0)
PYTHON_LAYERS = ("ncurses", "x11", "wayland", "asan", "config-file", "live")
# The file tests/conftest.py writes the host tools of every collected row to
# when this variable names one (see collect_suite).
NEEDS_DUMP_VARIABLE = "XWPE_NEEDS_DUMP"
# The most one collection-only run of a suite takes.
COLLECT_ONLY_S = 600
# The host tools the job installed (tests/ci-tools.txt keeps it equal to the
# workflow's apt-get list); a declared tool of the list that skips is a FAIL.
EXPECTED_VARIABLE = "XWPE_TEST_TOOLS_EXPECTED"
# The types pytest writes on a <skipped> element of the junit file.
XFAIL_TYPE = "pytest.xfail"
SKIP_TYPE = "pytest.skip"
# A manifest row's ``known`` names a recorded incoherence by this prefix (the
# text tests/wpe_driver.py incoherence() puts on its marker) or an unapproved
# golden by the approval text of tests/test_edit_model_golden.py.
KNOWN_XFAIL_PREFIX = "INCOHERENCE:"
KNOWN_APPROVAL_TEXT = "waits for the user's approval"
# Worst first: the verdict of a scenario pinned by several rows is the worst.
SEVERITY = {"FAIL": 0, "MISSING": 1, "NOT_EXERCISED": 2, "KNOWN": 3,
            "BLOCKED": 4, "PASS": 5}
# The verdicts that let the gate pass: a declared absence and a recorded
# known state are reviewed declarations of the manifest, nothing else is.
PASSING = ("PASS", "BLOCKED", "KNOWN")
# The record of the host tools (tests/ci-tools.txt) and the kind that needs no
# declaration: a tool every Linux host the suite runs on has.
CI_TOOLS_RECORD = os.path.join(os.path.dirname(HERE), "ci-tools.txt")
BASE_KIND = "base"


def manifest_path(capability):
    return os.path.join(HERE, capability, "manifest.json")


def load_manifest(capability):
    with open(manifest_path(capability), encoding="utf-8") as fh:
        return json.load(fh)


def row_is_of_variant(scenario, variant):
    """Does a run of @variant answer this row?

    A row with no ``variant`` field, or one that says ``all`` or ``gui``,
    belongs to every variant's run.  A row that names one (``libx11-compat``,
    ``xquartz``) belongs to that variant's run only.  With no variant given
    every row is answered, which is what every layer but macos-gui wants."""
    if variant is None:
        return True
    return scenario.get("variant", "all") in ("all", "gui", variant)


def scenarios_for_layer(manifest, layer, variant=None):
    """The scenarios a run of this layer is responsible for."""
    wanted = {layer}
    if layer in ("ncurses", "asan"):
        # config-file scenarios are pyte tests that seed xwperc before launch;
        # they run with the ncurses binary.  The sanitizer run re-executes the
        # same scenarios under we-asan.
        wanted.update(("ncurses", "config-file"))
    return [s for s in manifest["scenarios"]
            if s["layer"] in wanted and row_is_of_variant(s, variant)]


def test_file(test_id):
    """``tests/x.py::fn[param]`` -> ``tests/x.py``; C program names pass through."""
    return test_id.split("::", 1)[0]


def live_gated_test_exists(test_id):
    """True when @test_id names a test function of a live file (tests/conftest
    does not import a live file unless the run opened the gate, so pytest
    collects one skipping stand-in for it, never the functions).  The check
    reads the file as text, with ast, and never imports it."""
    path = test_file(test_id)
    if not engine_guard.is_live_file(path):
        return False
    name = test_id.split("::", 1)[1].split("[", 1)[0] if "::" in test_id else ""
    try:
        with open(os.path.join(TOP, path), encoding="utf-8") as fh:
            tree = ast.parse(fh.read(), filename=path)
    except (OSError, SyntaxError):
        return False
    return any(isinstance(node, (ast.FunctionDef, ast.AsyncFunctionDef))
               and node.name == name for node in ast.walk(tree))


def cmd_files(capability, layer):
    """The pytest arguments for this layer: the files the scenarios' tests live in."""
    manifest = load_manifest(capability)
    seen = []
    for scenario in scenarios_for_layer(manifest, layer):
        if not scenario.get("test"):
            continue
        item = test_file(scenario["test"])
        if item not in seen:
            seen.append(item)
    print("\n".join(seen))


def layer_test_files(layer):
    """The test files the scenarios of @layer name, over every manifest.

    A job that runs a whole layer asks this and not a list of file names, so
    a row added to the layer runs by itself."""
    seen = []
    for entry in sorted(os.listdir(HERE)):
        if not os.path.exists(manifest_path(entry)):
            continue
        for scenario in load_manifest(entry)["scenarios"]:
            if scenario["layer"] == layer and scenario.get("test"):
                item = test_file(scenario["test"])
                if item not in seen:
                    seen.append(item)
    return seen


def cmd_layer_files(layer):
    """Print the test files of @layer over every capability, one per line."""
    print("\n".join(layer_test_files(layer)))


# What a row weighs in a share when the record of timings has neither it nor a
# row of its file: one second.
UNTIMED_ROW_S = 1.0
TIMINGS_RECORD = os.path.join(HERE, "suite-timings.json")


def row_weights(node_ids, rows):
    """{node id: seconds the record gives it}, a row the record lacks taking the mean of its file's rows
    (UNTIMED_ROW_S when the file has none)."""
    seconds = {}
    for node, entry in rows.items():
        seconds[node] = float(entry[0]) if isinstance(entry, (list, tuple)) else float(entry)
    per_file = {}
    for node, took in seconds.items():
        per_file.setdefault(node.split("::", 1)[0], []).append(took)
    weights = {}
    for node in node_ids:
        known = per_file.get(node.split("::", 1)[0])
        fallback = sum(known) / len(known) if known else UNTIMED_ROW_S
        weights[node] = seconds.get(node, fallback)
    return weights


def shard_of(node_ids, rows, index, count):
    """The rows of share @index of @count, the heaviest first into the lightest share, so the shares take
    nearly the same time whatever file a row is in.  The same input gives the same shares on every machine:
    rows of equal weight keep the order they were collected in.

    @node_ids: the collected rows, in order; @rows: the record's {node id: [seconds, source]}.
    Return: the share's rows, in collection order."""
    weights = row_weights(node_ids, rows)
    order = sorted(range(len(node_ids)), key=lambda i: (-weights[node_ids[i]], i))
    load = [0.0] * count
    mine = []
    for i in order:
        lightest = min(range(count), key=lambda k: (load[k], k))
        load[lightest] += weights[node_ids[i]]
        if lightest == index:
            mine.append(i)
    return [node_ids[i] for i in sorted(mine)]


def cmd_layer_nodes(layer, index, count):
    """Print the rows of share @index of @count of every file of @layer, one node id per line."""
    files = layer_test_files(layer)
    out = subprocess.run([sys.executable, "-m", "pytest", "--collect-only", "-q", "-p", "no:cacheprovider"] + files,
                         cwd=TOP, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True,
                         timeout=COLLECT_ONLY_S).stdout
    node_ids = [line.strip() for line in out.splitlines() if "::" in line]
    with open(TIMINGS_RECORD, encoding="utf-8") as fh:
        rows = json.load(fh)["rows"]
    print("\n".join(shard_of(node_ids, rows, index, count)))


# The layer that only a workflow step runs, with the words that step must
# contain to take its files from the manifests (a layer no step runs is a
# set of rows nobody sees fail).
STEP_RUNS_LAYER = {"asan": "harness.py layer-nodes asan"}
WORKFLOW_FILE = os.path.join(os.path.dirname(os.path.dirname(HERE)), ".github", "workflows", "linux.yml")


def layer_without_runner_problems(manifests):
    """One problem for each layer of STEP_RUNS_LAYER that has rows in a
    manifest and that the Linux workflow does not run by asking the manifests."""
    used = {s["layer"] for m in manifests.values() for s in m["scenarios"]}
    if not os.path.exists(WORKFLOW_FILE):
        return []
    with open(WORKFLOW_FILE, encoding="utf-8") as fh:
        text = fh.read()
    return ["layer %s has rows in the manifests and %s runs none of them (a step must contain `%s`)"
            % (layer, os.path.relpath(WORKFLOW_FILE, os.path.dirname(os.path.dirname(HERE))), words)
            for layer, words in STEP_RUNS_LAYER.items() if layer in used and words not in text]


def junit_results(xml_path, skip_reasons=None, skip_kinds=None):
    """{(classname, name): 'PASS'|'FAIL'|'SKIP'} from a pytest junit file.

    When ``skip_reasons`` is a dict it also receives, per skipped case, the
    skip message, so a row's declared needs can be matched against it.
    ``skip_kinds`` receives the type pytest wrote on the skip: XFAIL_TYPE
    for a row that failed as it is expected to (an xfail), SKIP_TYPE for a
    row that did not run.  The two are not the same thing, and a row that
    did not run must never read like one that ran and failed as expected.
    """
    results = {}
    for case in ET.parse(xml_path).iter("testcase"):
        key = (case.get("classname", ""), case.get("name", ""))
        skipped = case.find("skipped")
        if case.find("failure") is not None or case.find("error") is not None:
            results[key] = "FAIL"
        elif skipped is not None:
            results[key] = "SKIP"
            if skip_reasons is not None:
                skip_reasons[key] = (skipped.get("message") or "") + " " + (skipped.text or "")
            if skip_kinds is not None:
                skip_kinds[key] = skipped.get("type") or SKIP_TYPE
        else:
            results[key] = "PASS"
    return results


def junit_key(test_id):
    """pytest node id -> the (classname, name) pair pytest writes to junit.

    ``tests/x.py::test_a`` -> ("tests.x", "test_a");
    ``tests/x.py::TestY::test_a`` -> ("tests.x.TestY", "test_a").
    A parameter may hold ``::`` (an IPv6 address), so the id is cut before it.
    """
    node, bracket, parameter = test_id.partition("[")
    parts = node.split("::")
    path, classes, name = parts[0], parts[1:-1], parts[-1] + bracket + parameter
    module = path[:-3] if path.endswith(".py") else path
    return ".".join([module.replace("/", ".")] + classes), name


def whole_file_module(test_id):
    """The junit classname of the file @test_id names, or None when @test_id
    names a test or one case of one.

    A manifest row may name a whole file (``tests/x.py``, with no ``::test``),
    which is every row of it.  junit_key has nothing to put in the name slot
    then and returns the path there, which no testcase carries."""
    if "::" in test_id or not test_id.endswith(".py"):
        return None
    return test_id[:-3].replace("/", ".")


def junit_keys(raw, test_id):
    """The keys of @raw that @test_id names: the one case of a parametrized
    test, every case of a test, or every case of a whole file (a class of the
    file included, its classname being the module's plus the class)."""
    module = whole_file_module(test_id)
    if module is not None:
        return [key for key in raw
                if key[0] == module or key[0].startswith(module + ".")]
    classname, name = junit_key(test_id)
    if "[" in name:
        return [(classname, name)] if (classname, name) in raw else []
    return [key for key in raw
            if key[0] == classname
            and (key[1] == name or key[1].startswith(name + "["))]


def automake_results(logdir):
    """{program: 'PASS'|'FAIL'|'SKIP'} from automake ``*.trs`` files."""
    results = {}
    for entry in os.listdir(logdir):
        if not entry.endswith(".trs"):
            continue
        with open(os.path.join(logdir, entry), encoding="utf-8") as fh:
            for line in fh:
                if line.startswith(":test-result:"):
                    results[entry[:-4]] = line.split(":", 2)[2].strip()
    return results


def skip_names_a_need(scenario, reasons):
    """Did the test skip because a tool the row declares it needs is absent?

    True only when the row has ``needs`` and every skip message of the row's
    cases names one of them; an empty or unrelated message is not enough.
    """
    needs = [n.lower() for n in scenario.get("needs") or []]
    if not needs or not reasons:
        return False
    return all(any(n in r.lower() for n in needs) for r in reasons)


def expected_tools():
    """The host tools this job installed, from XWPE_TEST_TOOLS_EXPECTED
    (blank-separated, the same names the manifests' ``needs`` use)."""
    return os.environ.get(EXPECTED_VARIABLE, "").split()


def skip_names_an_expected_need(scenario, reasons, expected):
    """The declared tools a skip names that the job says it installed.

    A row that declares a tool and skips for its absence reads BLOCKED on a
    host that never had the tool.  On a job that installed it, the same skip
    means the tool is there and does not work, which is a failure of the
    image the report must not hide behind the declaration."""
    named = []
    wanted = {e.lower() for e in expected}
    for need in scenario.get("needs") or []:
        if need.lower() in wanted and any(need.lower() in r.lower() for r in reasons or []):
            named.append(need)
    return named


def skip_is_known(scenario, reasons, kinds):
    """Is every skip of the row the incoherence or unapproved golden the
    manifest row declares in ``known``?

    ``known`` is text the skip message must contain, so a row cannot become
    a known one by writing a marker of its own.  A row whose ``known`` starts
    with KNOWN_XFAIL_PREFIX must have failed as an xfail: a row that did not
    run, or one that ended on a crash, is not a recorded incoherence.  Any
    other ``known`` must name the approval a golden waits for (checked by
    ``check``) and must be a skip, not an xfail.
    """
    known = (scenario.get("known") or "").lower()
    if not known or not reasons:
        return False
    if not all(known in r.lower() for r in reasons):
        return False
    wanted_kind = XFAIL_TYPE if scenario["known"].startswith(KNOWN_XFAIL_PREFIX) else SKIP_TYPE
    return all(kind == wanted_kind for kind in kinds or [])


# The tail of the skip a job gives a row whose host tool it switched off
# (tests/host_tools.py, NOT_EXERCISED; tests/test_host_tools.py keeps the two
# equal).  This file takes no third-party import, so it repeats the text.
NOT_EXERCISED = "not exercised by this job"


def skip_says_not_exercised(reasons):
    """Did a job switch the row's tool off (the row never ran on purpose)?

    That is not an absence of the tool and it is not a block: the capability
    went unchecked because the job chose not to check it, and the report must
    say so, so that a job cannot turn a capability off and still read green.
    """
    return any(NOT_EXERCISED in r.lower() for r in reasons or [])


def verdict(scenario, raw, reasons=None, kinds=None, expected=()):
    """Fold a raw test result into the scenario's verdict.

    The one place a skip becomes a verdict.  In this order: a skip of a live
    row or a switched-off tool is BLOCKED or NOT_EXERCISED; a skip that names
    a declared tool the job installed is FAIL (the tool is there and does not
    work); a skip the manifest row declares as ``known`` is KNOWN; a skip that
    names a declared tool is BLOCKED; any other skip is FAIL."""
    if scenario["status"] == "blocked":
        return "BLOCKED"
    if raw is None:
        return "MISSING"
    if raw == "PASS":
        return "PASS"
    if raw == "SKIP" and scenario["layer"] == "live":
        return "BLOCKED"
    if raw == "SKIP" and skip_says_not_exercised(reasons):
        return "NOT_EXERCISED"
    if raw == "SKIP" and skip_names_an_expected_need(scenario, reasons, expected):
        return "FAIL"
    if raw == "SKIP" and skip_is_known(scenario, reasons, kinds):
        return "KNOWN"
    if raw == "SKIP" and skip_names_a_need(scenario, reasons):
        return "BLOCKED"
    return "FAIL"


def fold_results(results):
    """Combine several raw results into one: any FAIL fails, any SKIP skips."""
    if not results:
        return None
    if "FAIL" in results:
        return "FAIL"
    if "SKIP" in results:
        return "SKIP"
    return "PASS"


def junit_lookup(raw, test_id):
    """Result for a node id or a whole test file, folded over its cases.

    ``tests/x.py::test_a`` matches junit names ``test_a`` and ``test_a[...]``;
    a node id that already names one case matches that case only; ``tests/x.py``
    matches every case of that file.  The fold is fold_results, so a whole
    file passes only when every case of it did, fails when any one failed, and
    is None (MISSING) when none of them ran.
    """
    return fold_results([raw[key] for key in junit_keys(raw, test_id)])


def junit_skip_reasons(skip_reasons, test_id):
    """The skip messages of a node id's cases, folded like junit_lookup."""
    return [skip_reasons[key] for key in junit_keys(skip_reasons, test_id)]


def junit_results_of(sources, skip_reasons=None, skip_kinds=None):
    """Merged results of one or more junit files, given comma-separated.

    The CI suite writes one junit for the whole run, and the gate tops it up
    with a second one for the few manifest tests the suite does not select;
    the verdicts are read from both together.
    """
    raw = {}
    for path in sources.split(","):
        # A suite that died before writing its junit leaves no file: read it
        # as "nothing ran", so the gate falls back to running every test.
        if path and os.path.exists(path):
            raw.update(junit_results(path, skip_reasons, skip_kinds))
    return raw


def cmd_missing(capability, layer, sources):
    """Print the mapped test ids that the given junit file(s) never ran.

    Lets a gate run only what is left after a suite run, instead of running
    every mapped test a second time.  A blocked row has nothing to run.
    """
    raw = junit_results_of(sources)
    seen = set()
    for scenario in scenarios_for_layer(load_manifest(capability), layer):
        test_id = scenario.get("test")
        if scenario["status"] == "blocked" or not test_id or test_id in seen:
            continue
        seen.add(test_id)
        if junit_lookup(raw, test_id) is None:
            print(test_id)
    return 0


def junit_skip_kinds(skip_kinds, test_id):
    """The skip types of a node id's cases, folded like junit_lookup."""
    return junit_skip_reasons(skip_kinds, test_id)


def say_why(this, scenario, reasons, expected):
    """The line, on stderr, that says why a scenario read FAIL or KNOWN when
    the JSON verdict alone cannot: a tool the job installed that its row
    could not use, or the declared text of a known row."""
    if this == "FAIL":
        for tool in skip_names_an_expected_need(scenario, reasons, expected):
            sys.stderr.write("%s: %s is installed by this job but not usable\n"
                             % (scenario["id"], tool))
    elif this == "KNOWN":
        sys.stderr.write("%s: KNOWN, %s\n" % (scenario["id"], scenario["known"]))


class PlanUnreadable(Exception):
    """The --plan file of a report is missing or is not JSON."""


def load_plan(path):
    """The plan of a CI run (tests/harness/suite_plan.py plan), or None when
    the report is read without one."""
    if not path:
        return None
    try:
        with open(path, encoding="utf-8") as fh:
            return json.load(fh)
    except (OSError, ValueError) as err:
        raise PlanUnreadable("report: the plan file %s cannot be read (%s)"
                             % (path, err))


def rows_the_plan_gave_but_no_junit_holds(test_id, raw, plan):
    """The collected rows that @test_id names (a file, a test, one case), that
    the plan gave to a job, and that no junit file ran, as [node id]."""
    absent = []
    for node, _shard in sorted(plan["assignment"].items()):
        if row_covers(test_id, node) and junit_key(node) not in raw:
            absent.append(node)
    return absent


def not_run_reasons(absent, plan, statuses):
    """Why each shard that held a row of @absent produced no result for it,
    one line a shard: cut at N min, ended before running it, uploaded
    nothing."""
    shards = sorted({plan["assignment"][node] for node in absent})
    return [suite_plan.shard_reason(shard, statuses) for shard in shards]


def folded_with_the_plan(scenario, result, raw, plan, statuses):
    """(result, reasons): the junit's result of the scenario's row, made None
    (MISSING) when the plan gave a row of it to a job whose junit lacks it,
    with the lines that say why."""
    test_id = scenario.get("test")
    if plan is None or not test_id or result == "FAIL":
        return result, []
    absent = rows_the_plan_gave_but_no_junit_holds(test_id, raw, plan)
    if not absent:
        return result, []
    return None, not_run_reasons(absent, plan, statuses)


def gates_the_run(scenario):
    """True when this scenario's verdict decides whether the run passed: the
    plan's own rule for the row the scenario maps (suite_plan.gates).

    A layer the plan only shows keeps its scenarios in the report, so a
    regression in them is still read, but a failure of one does not fail the
    run: the Wayland rows outside the resize and relayout gates run on a shared
    runner that fails them on timing alone."""
    test_id = scenario.get("test")
    return not test_id or suite_plan.gates(test_id)


def cmd_report(capability, layer, source, plan_path=None, status_dir=None,
               variant=None):
    manifest = load_manifest(capability)
    skip_reasons = {}
    skip_kinds = {}
    expected = expected_tools()
    plan = load_plan(plan_path) if layer != "c-unit" else None
    statuses = suite_plan.read_statuses(status_dir)
    if layer == "c-unit":
        raw = automake_results(source)
        lookup = lambda test_id: raw.get(test_id)
    else:
        raw = junit_results_of(source, skip_reasons, skip_kinds)
        lookup = lambda test_id: junit_lookup(raw, test_id)
    # A scenario may be pinned by several tests (several rows with one id);
    # the scenario's verdict is the worst of them, never the last one listed.
    report = {}
    gating = set()
    for scenario in scenarios_for_layer(manifest, layer, variant):
        result = lookup(scenario["test"]) if scenario.get("test") else None
        reasons = junit_skip_reasons(skip_reasons, scenario["test"]) if scenario.get("test") else []
        kinds = junit_skip_kinds(skip_kinds, scenario["test"]) if scenario.get("test") else []
        result, not_run = folded_with_the_plan(scenario, result, raw, plan, statuses)
        this = verdict(scenario, result, reasons, kinds, expected)
        say_why(this, scenario, reasons, expected)
        for line in not_run:
            sys.stderr.write("%s: MISSING, %s\n" % (scenario["id"], line))
        if gates_the_run(scenario):
            gating.add(scenario["id"])
        elif this not in PASSING:
            sys.stderr.write("SHOWN: %s: %s (the plan shows this row, it does "
                             "not gate the run on it)\n" % (scenario["id"], this))
        seen = report.get(scenario["id"])
        if seen is None or SEVERITY[this] < SEVERITY[seen]:
            report[scenario["id"]] = this
    json.dump(report, sys.stdout, indent=1, sort_keys=True)
    print()
    return 0 if all(this in PASSING or name not in gating
                    for name, this in report.items()) else 1


def collect_suite(suite):
    """(node ids, {node id: [tool, ...]}) of one suite, via --collect-only.

    The second part is what tests/conftest.py dumps when XWPE_NEEDS_DUMP
    names a file: the host tools each collected row declares with needs().
    """
    with tempfile.TemporaryDirectory(prefix="needs-dump.") as scratch:
        dump = os.path.join(scratch, "needs.json")
        env = dict(os.environ, **{NEEDS_DUMP_VARIABLE: dump})
        out = subprocess.run(
            [sys.executable, "-m", "pytest", "--collect-only", "-q", suite,
             "-p", "no:cacheprovider"],
            cwd=TOP, env=env, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL,
            text=True, timeout=COLLECT_ONLY_S,
        ).stdout
        ids = {line.strip() for line in out.splitlines() if "::" in line}
        needs = {}
        if os.path.exists(dump):
            with open(dump, encoding="utf-8") as fh:
                needs = json.load(fh)
    return ids, needs


def collected_items():
    """Every pytest node id of the three suites, and the host tools each one
    declares, via --collect-only.

    The GUI suites are collected on their own: their conftest files keep
    them out of a whole-tree ``pytest tests`` run so the default suite stays
    green on a machine without an X server or a compositor.
    """
    ids = set()
    needs = {}
    for suite in ("tests", "tests/x11", "tests/wayland"):
        suite_ids, suite_needs = collect_suite(suite)
        ids.update(suite_ids)
        needs.update(suite_needs)
    return ids, needs


def row_covers(row_test, node_id):
    """Does a manifest row's test id name this collected node?

    A row names a file, a test, or one case of a parametrized test."""
    if node_id == row_test or node_id.startswith(row_test + "[") \
            or node_id.startswith(row_test + "::"):
        return True
    return "::" not in row_test and node_id.split("::", 1)[0] == row_test


def tool_declared(spec, declared):
    """Is a code-side need ("gdb", or "a|b" for alternatives) named by the
    row's declared needs: the whole spec, or any one alternative."""
    return spec in declared or any(alt in declared for alt in spec.split("|"))


def known_incoherence_text(known):
    """True for an INCOHERENCE: text that says something after the prefix: a
    bare prefix would match every incoherence of the row."""
    return known.startswith(KNOWN_XFAIL_PREFIX) and bool(known[len(KNOWN_XFAIL_PREFIX):].strip())


def extract_scenario_tags(path):
    """The scenario ids one row file tags itself with, as a set.

    A C unit, a Python row and a shell checker each name the scenario it
    asserts in a comment; the tag is the same in all three, and a file that
    is not there carries none.
    """
    tags = set()
    if not os.path.exists(path):
        return tags
    with open(path, encoding="utf-8") as fh:
        content = fh.read()
    # A tag is "@scenario SC-<name>-<nn>", alone in its comment, followed by
    # a colon and a sentence, or inside a block comment's " * " lines.
    for match in re.finditer(r'@scenario\s+(SC-[A-Za-z0-9-]*[A-Za-z0-9])', content):
        tags.add(match.group(1))
    return tags


def c_unit_scenario_tag_problems(manifests, root=TOP):
    """Check that every c-unit scenario id appears as an @scenario tag in its C test file.

    For every c-unit entry in a manifest, its id must appear as an @scenario
    tag in tests/<test>.c. Report 'scenario id <id> of <test> has no @scenario
    tag in tests/<test>.c' as a problem when mismatched.

    Only applies to C test files (not shell scripts which don't have @scenario tags).
    """
    problems = []
    # Group c-unit scenarios by test name to avoid reading the same C file multiple times
    test_to_scenarios = {}
    for capability, manifest in sorted(manifests.items()):
        for scenario in manifest["scenarios"]:
            if scenario["layer"] == "c-unit":
                test_name = scenario.get("test")
                if test_name:
                    if test_name not in test_to_scenarios:
                        test_to_scenarios[test_name] = []
                    test_to_scenarios[test_name].append((capability, scenario["id"]))

    for test_name, scenarios in sorted(test_to_scenarios.items()):
        # Skip shell scripts - they don't have @scenario tags in C files
        if test_name.startswith("tests/") or test_name.endswith(".sh"):
            continue
        source = c_unit_test_source(test_name, root)
        scenario_tags = extract_scenario_tags(os.path.join(root, source))
        for capability, scenario_id in scenarios:
            if scenario_id not in scenario_tags:
                problems.append(
                    "scenario id %s of %s has no @scenario tag in %s"
                    % (scenario_id, test_name, source)
                )
    return problems


def c_unit_test_source(test_name, root=TOP):
    """The C file that holds a c-unit test's cases: the first tests/ source
    Makefile.am lists for it, so a program built twice from one file (the
    copy and refuse variants of the row finder, the loop variant of the
    descriptor test) is read where its cases are; tests/<test>.c when
    Makefile.am names none."""
    sources = re.compile(r"^%s_SOURCES\s*=\s*(.*)$" % re.escape(test_name))
    with open(os.path.join(root, "Makefile.am"), encoding="utf-8") as fh:
        for line in fh:
            match = sources.match(line)
            if match:
                for word in match.group(1).split():
                    if word.startswith("tests/") and word.endswith(".c"):
                        return word
    return os.path.join("tests", test_name + ".c")


# The record of the scenario tags no manifest claims yet: one line a row file,
# `file SC=count`, and a count may only fall (the file's own header says why).
UNCLAIMED_RECORD = os.path.join(HERE, "UNCLAIMED.txt")
# The rule letter the record counts a tag under.
UNCLAIMED_RULE = "SC"
# The kinds of file that carry tags: a row of any Python layer, a C unit and
# a shell checker (a manifest maps some c-unit rows to tests/check-*.sh).
TAG_FILE_KINDS = (".py", ".c", ".sh")
# The folders below tests/ that hold no row: an interpreter of the suite's own
# and the caches Python leaves beside it.
UNTAGGED_FOLDERS = (".venv", "__pycache__")
# How many tags a problem line names before it says how many are left.
NAMED_TAGS = 6


def tag_files(root=TOP):
    """Every file below tests/ that may carry a scenario tag, as its path
    relative to @root."""
    found = []
    for folder, dirs, files in os.walk(os.path.join(root, "tests")):
        dirs[:] = [d for d in dirs if d not in UNTAGGED_FOLDERS]
        for name in files:
            if name.endswith(TAG_FILE_KINDS):
                found.append(os.path.relpath(os.path.join(folder, name), root))
    return sorted(found)


def claimed_ids(manifests):
    """Every scenario id the manifests claim."""
    return {scenario["id"] for manifest in manifests.values()
            for scenario in manifest["scenarios"]}


def unclaimed_tags(path, claimed, root=TOP):
    """The scenario tags of one row file that no manifest claims, sorted."""
    return sorted(tag for tag in extract_scenario_tags(os.path.join(root, path))
                  if tag not in claimed)


def unclaimed_by_file(manifests, root=TOP):
    """{row file: [tag, ...]} of the files that carry a tag no manifest
    claims.  A file whose tags are all claimed is absent, not empty."""
    claimed = claimed_ids(manifests)
    found = {}
    for path in tag_files(root):
        tags = unclaimed_tags(path, claimed, root)
        if tags:
            found[path] = tags
    return found


def read_unclaimed(path=UNCLAIMED_RECORD):
    """{row file: count} from the record of the tags no manifest claims yet.

    A line is `file SC=count`; a comment and a blank line are nothing, and a
    pair whose rule is not SC belongs to another record."""
    allowed = {}
    if not os.path.exists(path):
        return allowed
    with open(path, encoding="utf-8") as fh:
        for line in fh:
            words = line.split()
            if not words or words[0].startswith("#"):
                continue
            for pair in words[1:]:
                rule, _, count = pair.partition("=")
                if rule == UNCLAIMED_RULE:
                    allowed[words[0]] = int(count)
    return allowed


def named_tags(tags):
    """The tags a problem line names: every one of them, or the first few and
    how many are left."""
    if len(tags) <= NAMED_TAGS:
        return ", ".join(tags)
    return "%s, and %d more" % (", ".join(tags[:NAMED_TAGS]), len(tags) - NAMED_TAGS)


def unclaimed_tag_problems(manifests, allowed=None, root=TOP):
    """The row files whose scenario tags no manifest claims, past their count.

    A tag no manifest names is a behaviour the suite asserts and no capability
    documents: the report of that capability says nothing about it, a gate
    that runs the capability never runs it on purpose, and an id nothing holds
    can be given to a second row without the check seeing it.  The record
    counts what a sweep has not claimed yet, per file, and a count may only
    fall, so a file that grew a tag is named with its tags and a line the tree
    no longer needs is named too."""
    found = unclaimed_by_file(manifests, root)
    if allowed is None:
        allowed = read_unclaimed()
    problems = []
    for path, tags in sorted(found.items()):
        allowance = allowed.get(path, 0)
        if len(tags) > allowance:
            problems.append("%s: %d scenario tag(s) no manifest claims (%s), allowed %d; "
                            "claim them in a manifest or count them in %s"
                            % (path, len(tags), named_tags(tags), allowance,
                               os.path.relpath(UNCLAIMED_RECORD, TOP)))
    for path, count in sorted(allowed.items()):
        have = len(found.get(path, []))
        if have < count:
            problems.append("%s: allowed %d unclaimed scenario tag(s) but the tree has %d; "
                            "lower the count in %s"
                            % (path, count, have, os.path.relpath(UNCLAIMED_RECORD, TOP)))
    return problems


# The record of the ids whose rows carry different requirement texts, counted
# per capability: `capability TX=count`.  A count may only fall.
SPLIT_TEXTS_RECORD = os.path.join(HERE, "SPLIT-TEXTS.txt")
# The rule letters the record counts an id under.
SPLIT_TEXTS_RULE = "TX"


def requirement_text(scenario):
    """The requirement words of one manifest row, its blanks folded, so a
    line break in the file is not a different text."""
    return " ".join(scenario.get("requirement", "").split())


def capabilities_by_id(manifests):
    """{scenario id: [capability, ...]} of every id a manifest holds, each
    capability once and in name order."""
    holders = {}
    for capability, manifest in sorted(manifests.items()):
        for scenario in manifest["scenarios"]:
            names = holders.setdefault(scenario["id"], [])
            if capability not in names:
                names.append(capability)
    return holders


def split_text_ids(manifests):
    """{capability: [id, ...]} of the ids whose rows, inside that capability,
    carry more than one requirement text."""
    found = {}
    for capability, manifest in sorted(manifests.items()):
        texts = {}
        for scenario in manifest["scenarios"]:
            texts.setdefault(scenario["id"], set()).add(requirement_text(scenario))
        split = sorted(one for one, words in texts.items() if len(words) > 1)
        if split:
            found[capability] = split
    return found


def read_split_texts(path=SPLIT_TEXTS_RECORD):
    """{capability: count} from the record of the ids with several texts.

    A line is `capability TX=count`; a comment and a blank line are nothing,
    and a pair whose rule is not TX belongs to another record."""
    allowed = {}
    if not os.path.exists(path):
        return allowed
    with open(path, encoding="utf-8") as fh:
        for line in fh:
            words = line.split()
            if not words or words[0].startswith("#"):
                continue
            for pair in words[1:]:
                rule, _, count = pair.partition("=")
                if rule == SPLIT_TEXTS_RULE:
                    allowed[words[0]] = int(count)
    return allowed


def shared_id_problems(manifests):
    """The ids two capabilities both hold.  One id names one scenario, and a
    scenario belongs to one capability, so there is no allowance: the report
    of one capability would answer for the other's row."""
    problems = []
    for one, holders in sorted(capabilities_by_id(manifests).items()):
        if len(holders) > 1:
            problems.append("%s is held by %s: one id names one scenario of one "
                            "capability, give one of them a new id"
                            % (one, " and ".join(holders)))
    return problems


def split_text_problems(manifests, allowed=None):
    """The capabilities with more ids of several texts than their count.

    Rows may share an id when they are cases of one requirement: the same
    scenario on another layer, or one case each of a list, and then the texts
    may differ.  One id for two different scenarios is refused, and a machine
    cannot judge that from the words, so the record counts, per capability, the
    ids whose rows differ in their text.  A count may only fall: give the rows
    one wording, or a new id when they are different scenarios, and lower the
    count.  A line the tree no longer needs is a problem too."""
    found = split_text_ids(manifests)
    if allowed is None:
        allowed = read_split_texts()
    record = os.path.relpath(SPLIT_TEXTS_RECORD, TOP)
    problems = []
    for capability, ids in sorted(found.items()):
        allowance = allowed.get(capability, 0)
        if len(ids) > allowance:
            problems.append("%s: %d id(s) with rows of different requirement texts (%s), "
                            "allowed %d; give the rows one wording, or a new id if they "
                            "are different scenarios, or count them in %s"
                            % (capability, len(ids), named_tags(ids), allowance, record))
    for capability, count in sorted(allowed.items()):
        have = len(found.get(capability, []))
        if have < count:
            problems.append("%s: allowed %d id(s) with different requirement texts but "
                            "the tree has %d; lower the count in %s"
                            % (capability, count, have, record))
    return problems


def scenario_id_problems(manifests, allowed=None):
    """Every problem of the ids the manifests hold: an id in two capabilities
    and an id whose rows differ in text past the record."""
    return shared_id_problems(manifests) + split_text_problems(manifests, allowed)


# The kinds of file a row's test id may name by path.  A prose ``test`` of a
# doc row starts with its own words, and only a first word of one of these
# kinds is read as a path.
TEST_PATH_KINDS = (".py", ".sh", ".c", ".md", ".json")


# The layers whose ``test`` is a label the standalone smoke prints, not a
# function: only the file of it is there to find.
SMOKE_LAYERS = ("macos", "macos-gui")
# A Wayland module that runs the body of an X11 module: the functions it
# collects are that module's.
TWIN_CALL = re.compile(r"run_x11_module\(\s*__name__\s*,\s*[\"']([A-Za-z0-9_]+)[\"']\s*\)")


@functools.lru_cache(maxsize=None)
def python_function_names(path):
    """The names of every function a Python file defines, read as text with
    ast and never imported; those of the X11 module a Wayland twin runs are
    added.  None when the file cannot be read or parsed."""
    try:
        with open(path, encoding="utf-8") as fh:
            text = fh.read()
        tree = ast.parse(text, filename=path)
    except (OSError, SyntaxError):
        return None
    names = {node.name for node in ast.walk(tree)
             if isinstance(node, (ast.FunctionDef, ast.AsyncFunctionDef))}
    for twin in TWIN_CALL.findall(text):
        body = python_function_names(os.path.join(os.path.dirname(path), "..", "x11", twin + ".py"))
        names |= body or set()
    return names


def node_function_name(test_id):
    """``tests/x.py::Class::fn[a::b]`` -> ``fn``: the function of a node id,
    without its class and without its parameters."""
    node = test_id.split("[", 1)[0]
    return node.split("::")[-1] if "::" in node else ""


def row_test_problem(root, layer, test_id):
    """What is missing for one row's @test_id, or "" when its file, its
    function or its program is there.

    A path names a file that must exist.  A ``file.py::fn`` must also define
    ``fn``.  A bare c-unit name must have its C source.  Prose of a doc row
    is not read."""
    first = test_id.split(None, 1)[0]
    if layer == "doc" and not first.endswith(TEST_PATH_KINDS):
        return ""
    if "/" in first and first.endswith(TEST_PATH_KINDS) or "::" in test_id:
        path = test_file(first)
        if not os.path.isfile(os.path.join(root, path)):
            return "names %s, which is not there" % path
        function = node_function_name(first)
        if function and path.endswith(".py") and layer not in SMOKE_LAYERS:
            names = python_function_names(os.path.join(root, path))
            if names is None:
                return "names %s, which cannot be read" % path
            if function not in names:
                return "names %s, which has no function %s" % (path, function)
        return ""
    if layer == "c-unit" and "/" not in test_id and " " not in test_id:
        source = c_unit_test_source(test_id, root)
        if not os.path.isfile(os.path.join(root, source)):
            return "names the program %s, whose source %s is not there" % (test_id, source)
    return ""


def missing_test_problems(manifests, root=TOP):
    """The rows whose test file, test function or C source does not exist.

    The collection reads a Python row only in the layers it runs, and a
    script or a C program is never collected at all, so a manifest could
    name a file that was never written and still read as covered."""
    problems = []
    for capability, manifest in sorted(manifests.items()):
        for scenario in manifest["scenarios"]:
            test_id = scenario.get("test")
            if not test_id:
                continue
            what = row_test_problem(root, scenario["layer"], test_id)
            if what:
                problems.append("%s: %s -> %s %s" % (capability, scenario["id"], test_id, what))
    return problems


def known_problems(manifests):
    """The rows whose ``known`` text is not one a skip may carry.

    A ``known`` is an incoherence (INCOHERENCE:, an xfail) or an unapproved
    golden (the approval text).  Anything else would let a row declare its
    own skip a reviewed state."""
    problems = []
    for capability, manifest in sorted(manifests.items()):
        for scenario in manifest["scenarios"]:
            known = scenario.get("known")
            if known is None:
                continue
            if scenario["status"] == "blocked" or not scenario.get("test"):
                problems.append("%s: %s has known and no test to run" % (capability, scenario["id"]))
            elif not (known_incoherence_text(known) or KNOWN_APPROVAL_TEXT in known):
                problems.append("%s: %s known must start with '%s' and say what, or name '%s'"
                                % (capability, scenario["id"], KNOWN_XFAIL_PREFIX,
                                   KNOWN_APPROVAL_TEXT))
    return problems


def read_ci_tools(path=CI_TOOLS_RECORD):
    """{need: kind} from the record of host tools; the kind is the word
    before any ':' (absent:no package -> absent)."""
    kinds = {}
    with open(path, encoding="utf-8") as fh:
        for line in fh:
            line = line.rstrip("\n")
            if not line.strip() or line.startswith("#"):
                continue
            fields = line.split("|")
            if len(fields) >= 3:
                kinds[fields[0]] = fields[2].split(":", 1)[0]
    return kinds


def base_tools(path=CI_TOOLS_RECORD):
    """The tools every Linux host the suite runs on has: a row that needs
    only these need not declare them."""
    return {need for need, kind in read_ci_tools(path).items() if kind == BASE_KIND}


def needs_drift(manifests, node_needs, exempt=()):
    """The rows whose code declares a host tool its manifest row does not.

    A row that needs a tool and does not say so skips, on a host without the
    tool, for a reason the harness cannot read as a declared absence, and the
    scenario reads FAIL.  ``manifests`` is {capability: manifest}; ``exempt``
    are the tools every host has (base_tools()), which no row declares."""
    problems = []
    for capability, manifest in sorted(manifests.items()):
        for scenario in manifest["scenarios"]:
            test_id = scenario.get("test")
            if not test_id or scenario["status"] == "blocked":
                continue
            declared = scenario.get("needs") or []
            for node, tools in sorted(node_needs.items()):
                if not row_covers(test_id, node):
                    continue
                lacking = [t for t in tools
                           if not tool_declared(t, declared)
                           and not tool_declared(t, exempt)]
                if lacking:
                    problems.append(
                        "%s: %s -> %s uses needs(%s) and the row's needs lack it"
                        % (capability, scenario["id"], node, ", ".join(lacking)))
    return problems


def needs_stale(manifests, node_needs):
    """The rows whose manifest lists a host fact the code no longer declares.

    The other direction of needs_drift, for facts only: a row that still
    names ``fact:namespaces`` after its tests stopped declaring it would read
    BLOCKED for a skip that has another cause.  A fact need is stale when the
    row covers collected tests and none of them declares it."""
    problems = []
    for capability, manifest in sorted(manifests.items()):
        for scenario in manifest["scenarios"]:
            test_id = scenario.get("test")
            if not test_id or scenario["status"] == "blocked":
                continue
            covered = [tools for node, tools in node_needs.items() if row_covers(test_id, node)]
            if not covered:
                continue
            declared = {tool for tools in covered for tool in tools}
            for need in scenario.get("needs") or []:
                if need.startswith("fact:") and need not in declared:
                    problems.append("%s: %s -> %s lists %s and none of its tests declares it"
                                    % (capability, scenario["id"], test_id, need))
    return problems


def ai_test_files():
    found = []
    for root, _dirs, files in os.walk(os.path.join(TOP, "tests")):
        for name in files:
            if name.startswith("test_ai_") and name.endswith(".py"):
                found.append(os.path.relpath(os.path.join(root, name), TOP))
    return sorted(found)


def unmapped_allowed():
    path = os.path.join(HERE, "UNMAPPED.txt")
    if not os.path.exists(path):
        return set()
    with open(path, encoding="utf-8") as fh:
        return {line.strip() for line in fh if line.strip() and not line.startswith("#")}


def tree_fit_report(record_path=None, ids=None):
    """(findings, notes) of the suite's fitness check for this tree.

    The findings: whether the suite still fits the shards it may have, with
    the rows the record never saw planned at their estimate (a new row is
    never a finding, only a run can time it), and whether the tracked record
    is a runner's measurement (record_problems, over the collected rows and the
    file's own bytes).  A tree whose suite no longer fits fails here, in
    minutes, instead of a CI job being cut after hours.  The notes: per layer,
    how many rows are new to the record and what they are estimated at."""
    path = record_path or suite_plan.TRACKED_RECORD
    record = suite_plan.load_record(path)
    try:
        found = ids if ids is not None else suite_plan.collect_ids()
    except suite_plan.CollectionError as err:
        return ["suite fit: %s" % err], []
    problems = suite_plan.fit_problems(record, found)
    problems.extend(suite_plan.record_problems(record, found, path))
    notes = suite_plan.new_row_lines(suite_plan.make_plan(record, found))
    return problems, notes


def tree_fit_problems(record_path=None, ids=None):
    """The findings of tree_fit_report, without its notes."""
    return tree_fit_report(record_path, ids)[0]


def cmd_check():
    problems = []
    mapped_files = set()
    node_ids, node_needs = collected_items()
    manifests = {}
    for entry in sorted(os.listdir(HERE)):
        if not os.path.exists(manifest_path(entry)):
            continue
        manifest = load_manifest(entry)
        manifests[entry] = manifest
        for scenario in manifest["scenarios"]:
            test_id = scenario.get("test")
            if not test_id:
                if scenario["status"] != "blocked":
                    problems.append("%s: %s has no test and is not blocked" % (entry, scenario["id"]))
                continue
            if scenario["layer"] in PYTHON_LAYERS:
                mapped_files.add(test_file(test_id))
                base = test_id.split("[", 1)[0]
                collects = any(n == test_id or n.startswith(base) for n in node_ids)
                if not collects and not live_gated_test_exists(test_id):
                    problems.append("%s: %s -> %s does not collect" % (entry, scenario["id"], test_id))
    problems.extend(needs_drift(manifests, node_needs, base_tools()))
    problems.extend(needs_stale(manifests, node_needs))
    problems.extend(known_problems(manifests))
    problems.extend(missing_test_problems(manifests))
    problems.extend(layer_without_runner_problems(manifests))
    problems.extend(c_unit_scenario_tag_problems(manifests))
    problems.extend(unclaimed_tag_problems(manifests))
    problems.extend(scenario_id_problems(manifests))
    fit_found, fit_notes = tree_fit_report()
    problems.extend(fit_found)
    allowed = unmapped_allowed()
    for path in ai_test_files():
        if path not in mapped_files and path not in allowed:
            problems.append("unmapped test file: %s (map it or list it in tests/harness/UNMAPPED.txt)" % path)
    for note in fit_notes:
        print(note)
    for problem in problems:
        print(problem)
    print("harness check: %d problem(s)" % len(problems))
    return 1 if problems else 0


def edit_model_runs(source):
    """The files of an edit-model run: one coverage file, or every JSON file
    of a directory (one per case)."""
    if os.path.isdir(source):
        return sorted(os.path.join(source, n) for n in os.listdir(source) if n.endswith(".json"))
    return [source]


def cmd_coverage(capability, source):
    """Print the coverage matrix and the disagreement classes of an
    edit-model run; the exit status is 1 while some action never met some
    level of some factor."""
    if capability != "edit-model":
        sys.stderr.write("coverage is written for edit-model only\n")
        return 2
    sys.path.insert(0, os.path.join(TOP, "tests"))
    from edit_model import covering, option_row, walk
    cov = walk.Coverage()
    classes = {}
    walks = []
    cases = 0
    for path in edit_model_runs(source):
        with open(path, encoding="utf-8") as fh:
            data = json.load(fh)
        cases += 1
        cov.merge(walk.Coverage.from_json(data.get("coverage", data)))
        if "walk" in data:
            walks.append(data["walk"])
        for x in data.get("walk", {}).get("disagreements", []):
            key = (x.get("cls"), "known" if x.get("expected") else "new")
            classes[key] = classes.get(key, 0) + 1
    text, holes = walk.report(cov)
    print("cases %d" % cases)
    print(text)
    uncovered, bad_rows = covering.effective_missing(walks)
    print("effective tuples (rows whose sessions started with their labels): "
          "%d uncovered of %d required" % (len(uncovered), len(covering.required())))
    print("taken on the row's label, not read back: %s" % option_row.trusted_text())
    if bad_rows:
        print("rows that did not get their labels: %s" % " ".join(bad_rows))
    for tup in sorted(uncovered)[:5]:
        print("  uncovered  %s" % " ".join("%s=%s" % fl for fl in tup))
    for (cls, kind), n in sorted(classes.items()):
        print("disagreements  %-12s %-6s %d" % (cls, kind, n))
    return 1 if (holes or uncovered or bad_rows) else 0


def take_option(argv, name):
    """(value, the rest of @argv) for an option written `name value`; the
    value is None when the option is not there."""
    if name not in argv:
        return None, argv
    at = argv.index(name)
    return argv[at + 1], argv[:at] + argv[at + 2:]


def main(argv):
    plan_path, argv = take_option(argv, "--plan")
    status_dir, argv = take_option(argv, "--status")
    variant, argv = take_option(argv, "--variant")
    if len(argv) >= 3 and argv[0] == "coverage":
        return cmd_coverage(argv[1], argv[2])
    if len(argv) >= 4 and argv[0] == "layer-nodes":
        return cmd_layer_nodes(argv[1], int(argv[2]), int(argv[3])) or 0
    if len(argv) >= 2 and argv[0] == "layer-files":
        return cmd_layer_files(argv[1]) or 0
    if len(argv) >= 3 and argv[0] == "files":
        return cmd_files(argv[1], argv[2]) or 0
    if len(argv) >= 4 and argv[0] == "report":
        try:
            return cmd_report(argv[1], argv[2], argv[3], plan_path, status_dir,
                              variant)
        except PlanUnreadable as err:
            sys.stderr.write("%s\n" % err)
            return 2
    if len(argv) >= 4 and argv[0] == "missing":
        return cmd_missing(argv[1], argv[2], argv[3])
    if argv and argv[0] == "check":
        return cmd_check()
    sys.stderr.write(__doc__)
    return 2


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
