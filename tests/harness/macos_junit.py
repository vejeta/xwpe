#!/usr/bin/env python3
"""macos_junit.py -- junit files for the `macos` and `macos-gui` layers.

The two layers run a standalone smoke script, not pytest, because the pytest
and pyte harness has a macOS-only pty race.  The script prints one line per
check::

      [PASS] some check  -- note
      [FAIL] another check  -- why
      [SKIP] a third check  -- why

tests/harness/run.sh turns those lines into the junit file harness.py report
reads, with this helper (stdlib only, so a Mac without the test venv can run
it).  Two sub-commands:

    from-smoke <classname> <variant|-> <smoke.log> <smoke-exit> <out.xml>
        one junit case per smoke line, and one case, ``smoke-ran-to-completion``,
        that is a failure when the script died before its totals line.
    skipped <capability> <layer> <variant|-> <reason> <out.xml>
        one skipped junit case for every row of the manifest that the layer
        would have run, each carrying <reason>.  What a host does when it
        cannot run the layer at all (a Linux host has no Darwin to run on):
        the rows read BLOCKED where they declare that need, never PASS.

A case name is the check's text in lower case with every run of characters
other than a-z and 0-9 turned into one hyphen (slug).  The manifest row
names the case the same way, so a check that is renamed in the script turns
its row MISSING, not green.  For a graphical variant the name ends in
``[<variant>]``, so one smoke run per variant gives one case per variant.

Where the files go and who reads them: tests/README.md, "The macos and
macos-gui layers".
"""
import os
import re
import sys
import xml.etree.ElementTree as ET

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import harness  # noqa: E402

# One line of the smoke: "  [PASS] item  -- note" (the status is padded to 4).
SMOKE_LINE = re.compile(r"^\s*\[(PASS|FAIL|SKIP)\s*\]\s+(.*?)(?:\s+--\s?(.*))?$")
# The line the smoke prints after its last check.
TOTALS_LINE = re.compile(r"^\s*totals: PASS=\d+\s+FAIL=\d+\s+SKIP=\d+")
RAN_TO_COMPLETION = "smoke-ran-to-completion"
# How much of a log a failure message carries.
TAIL_LINES = 12


def slug(text):
    """The junit case name of a check: lower case, [a-z0-9] runs joined by -."""
    return re.sub(r"[^a-z0-9]+", "-", text.lower()).strip("-")


def case_name(text, variant):
    """The name of a check's case, with the graphical variant when there is one."""
    name = slug(text)
    return "%s[%s]" % (name, variant) if variant else name


def parse_smoke(lines):
    """[(status, text, note)] for every check line of the smoke's output."""
    found = []
    for line in lines:
        hit = SMOKE_LINE.match(line.rstrip("\n"))
        if hit:
            found.append((hit.group(1), hit.group(2).strip(), (hit.group(3) or "").strip()))
    return found


def has_totals(lines):
    """Did the smoke reach its totals line (it printed every check)?"""
    return any(TOTALS_LINE.match(line) for line in lines)


def add_case(suite, classname, name, status, message):
    """One <testcase>; PASS has no child, FAIL a <failure>, SKIP a <skipped>."""
    case = ET.SubElement(suite, "testcase", classname=classname, name=name)
    if status == "FAIL":
        ET.SubElement(case, "failure", message=message).text = message
    elif status == "SKIP":
        ET.SubElement(case, "skipped", type=harness.SKIP_TYPE, message=message)
    return case


def write_suite(suite, out_path):
    """Write <suite> as a junit file with its counts."""
    cases = list(suite.iter("testcase"))
    suite.set("tests", str(len(cases)))
    suite.set("failures", str(len(suite.findall("testcase/failure"))))
    suite.set("skipped", str(len(suite.findall("testcase/skipped"))))
    root = ET.Element("testsuites")
    root.append(suite)
    ET.ElementTree(root).write(out_path, encoding="utf-8", xml_declaration=True)


def classname_of(path):
    """The junit classname a manifest test path gets (tests/x.py -> tests.x)."""
    return harness.junit_key(path)[0]


def cmd_from_smoke(classname, variant, log_path, exit_code, out_path):
    """Turn a smoke's output into junit.  A smoke that exited non-zero with
    no FAIL line, or never printed its totals, is itself a failure."""
    with open(log_path, encoding="utf-8", errors="replace") as fh:
        lines = fh.readlines()
    suite = ET.Element("testsuite", name=classname)
    checks = parse_smoke(lines)
    for status, text, note in checks:
        add_case(suite, classname, case_name(text, variant), status,
                 note or text)
    completed = has_totals(lines)
    failed_lines = any(status == "FAIL" for status, _t, _n in checks)
    if completed and (exit_code == 0 or failed_lines):
        add_case(suite, classname, case_name(RAN_TO_COMPLETION, variant), "PASS", "")
    else:
        tail = "".join(lines[-TAIL_LINES:]).strip()
        add_case(suite, classname, case_name(RAN_TO_COMPLETION, variant), "FAIL",
                 "smoke exited %s%s: %s" % (
                     exit_code, "" if completed else " without its totals line",
                     tail or "no output"))
    write_suite(suite, out_path)
    return 0


def rows_of_layer(capability, layer, variant):
    """The manifest rows the layer would run, with the variant filter."""
    manifest = harness.load_manifest(capability)
    return [s for s in harness.scenarios_for_layer(manifest, layer, variant)
            if s.get("test") and s["status"] != "blocked"]


def cmd_skipped(capability, layer, variant, reason, out_path):
    """One skipped case per distinct test id of the layer's rows."""
    suite = ET.Element("testsuite", name="%s-%s" % (capability, layer))
    seen = set()
    for scenario in rows_of_layer(capability, layer, variant):
        test_id = scenario["test"]
        if test_id in seen:
            continue
        seen.add(test_id)
        classname, name = harness.junit_key(test_id)
        add_case(suite, classname, name, "SKIP", reason)
    write_suite(suite, out_path)
    return 0


def variant_arg(text):
    """The variant a command line names; "-" means the layer has none."""
    return None if text == "-" else text


def main(argv):
    if len(argv) == 6 and argv[0] == "from-smoke":
        return cmd_from_smoke(argv[1], variant_arg(argv[2]),
                              argv[3], int(argv[4]), argv[5])
    if len(argv) == 6 and argv[0] == "skipped":
        return cmd_skipped(argv[1], argv[2], variant_arg(argv[3]),
                           argv[4], argv[5])
    sys.stderr.write(__doc__)
    return 2


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
