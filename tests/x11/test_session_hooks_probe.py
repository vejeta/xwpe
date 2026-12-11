"""Probe rows for a nested pytest session: what the hooks of tests/conftest.py
did there.

tests/test_gui_owner.py starts a pytest of its own from a folder outside the
repository, against one graphical suite, and reads the file these rows write.
They tell it whether the session got the row's begin, the owner's session
fixture, the row clock, the noted basetemp and the engine guard's verdict, the
things a session loses when tests/conftest.py is not loaded.  Outside such a
run the variable is not set and every row skips itself.
"""
import json
import os

import pytest

import engine_guard
import gui_owner

RECORD_VAR = "INNER_PROBE_RECORD"
SYSTEM_PATH = "/usr/bin:/bin"
PROBE_ENGINE = "probe-engine"
DENIED_RUN_S = 10.0

pytestmark = pytest.mark.skipif(
    not os.environ.get(RECORD_VAR),
    reason="a probe of the nested-session rows of tests/test_gui_owner.py")


# @scenario SC-harness-tmp-P2C
def test_the_session_hooks_ran(request):
    """Write what the session's hooks did for this row."""
    owner = gui_owner.current()
    clock = gui_owner.ROW_CLOCK
    facts = {"node": request.node.nodeid,
             "row_node": owner._row_node,
             "process_owner_fixture": "process_owner" in request.fixturenames,
             "clock_armed": clock.armed, "clock_row": clock.row,
             "clock_budget_s": clock.budget_s,
             "noted_basetemp": gui_owner._SESSION_BASETEMP,
             "basetemp": str(request.config._tmp_path_factory.getbasetemp())}
    with open(os.environ[RECORD_VAR], "w", encoding="utf-8") as handle:
        json.dump(facts, handle)


def _write_denied_program(folder):
    """A program of the machine's PATH that the tool farm does not allow."""
    os.makedirs(folder)
    path = os.path.join(folder, PROBE_ENGINE)
    with open(path, "w", encoding="utf-8") as handle:
        handle.write("#!/bin/sh\n: > %s.ran\n" % path)
    os.chmod(path, 0o755)


# @scenario SC-harness-tmp-P2C
def test_a_denied_program_ends_the_row_in_an_error(tmp_path):
    """Run a program the farm denies.  The session's row-end step then fails
    the row with EngineReached; without the conftest the program's stub is
    never read and the row passes."""
    folder = str(tmp_path / "machine")
    _write_denied_program(folder)
    owner = gui_owner.current()
    owner._machine = engine_guard.MachineTools.from_path(
        "%s:%s" % (folder, SYSTEM_PATH))
    owner._farm = None
    env = {"PATH": "%s:%s" % (folder, SYSTEM_PATH), "HOME": str(tmp_path)}
    owned = owner.launch(["/bin/sh", "-c", PROBE_ENGINE], env, str(tmp_path),
                         str(tmp_path), "tool", "probe")
    assert owned.proc.wait(timeout=DENIED_RUN_S) == engine_guard.STUB_EXIT_CODE
