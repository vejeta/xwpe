"""A hosted program always starts; where this system cannot sandbox it, the pane says so once.

The claude CLI, the hosted engine and the user's own AIHostCommand run as they would in a terminal
when there is no bubblewrap or no passt to sandbox them.  The pane says that once per session and, on
Linux, names what to install; it does not say it again at the next start.  The environment's Off
(XWPE_AI_CONTAIN=off) is for the assistant's own commands: it never lets a hosted program go, only Off
in the user's own config file does.

The stand-in engine of test_ai_contain_host_home reports what it saw.  The rows force "no bubblewrap"
through the editor's own seam, so they hold on any Linux machine.
"""
import sys
from pathlib import Path

import pytest
from build_config import requires
from host_tools import needs

from contain_support import home_outside_emptied
from test_ai_contain_host_home import Run, home  # noqa: F401  (home is the fixture)

pytestmark = [requires("enable-ai", "enable-ai-agent-host")]

NOTE = "NOT sandboxed here"
INSTALL_BOTH = "install bubblewrap and passt to sandbox it"
NO_BWRAP = {"XWPE_AI_CONTAIN_FORCE": "no-bwrap"}   # the editor's seam: no way to make a namespace
NO_PASTA = {"XWPE_AI_CONTAIN_FORCE": "no-pasta"}   # namespaces but no network helper


# @scenario SC-ai-contain-note-once
def test_the_note_is_said_once_and_not_at_the_next_start(tmp_path, home):
    run = Run(tmp_path, home=home, env_more=NO_BWRAP, turns=2, needles=[NOTE])
    assert run.report, "the hosted program did not start although it cannot be sandboxed:\n" + run.pane
    assert run.pane.count("session started") == 2, "the second turn was not a second start:\n" + run.pane
    assert run.pane.count(NOTE) == 1,"the note was said %d times, wanted once:\n%s" % (run.pane.count(NOTE), run.pane)


# @scenario SC-ai-contain-note-linux
@pytest.mark.skipif(not sys.platform.startswith("linux"), reason="the install words are Linux's")
def test_on_linux_the_note_names_what_to_install(tmp_path, home):
    run = Run(tmp_path, home=home, env_more=NO_BWRAP, needles=[NOTE, INSTALL_BOTH])
    assert run.report, "the hosted program did not start:\n" + run.pane
    assert NOTE in run.pane and INSTALL_BOTH in run.pane, "the pane never said what to install:\n" + run.pane


# @scenario SC-ai-contain-note-held
@needs("fact:namespaces", "fact:open-network")
def test_no_note_where_the_program_is_sandboxed(tmp_path, home):
    run = Run(tmp_path, home=home, needles=[NOTE])
    assert run.report, "the hosted program never ran:\n" + run.pane
    assert NOTE not in run.pane, "a program that is sandboxed was said to be not:\n" + run.pane


# @scenario SC-ai-contain-note-word
@needs("fact:namespaces")
def test_a_hosted_program_with_no_passt_is_said_not_sandboxed_and_never_contained(tmp_path, home):
    run = Run(tmp_path, home=home, env_more=NO_PASTA, needles=[NOTE])
    assert run.report, "the hosted program did not start:\n" + run.pane
    trace = (run.ws / "ai.trace").read_text()
    assert "agent containment flash=not sandboxed" in trace, "the bar did not say the word:\n" + trace
    assert "flash=contained" not in trace, "a program that runs with the real home was said to be contained:\n" + trace
    assert "secret.txt" in run.report["home"], "the program did not run with the real home: %s" % run.report["home"]


# @scenario SC-ai-contain-env-off
@needs("fact:namespaces", "fact:open-network")
def test_off_in_the_environment_does_not_let_a_hosted_program_go_but_off_in_the_file_does(tmp_path, home, request):
    first = tmp_path / "first"
    second = tmp_path / "second"
    first.mkdir()
    second.mkdir()
    env_off = Run(first, home=home, env_more={"XWPE_AI_CONTAIN": "off"})
    assert env_off.report, "the hosted program never ran:\n" + env_off.pane
    assert "secret.txt" not in env_off.report["home"], \
        "Off in the environment let a hosted program see the home: %s" % env_off.report["home"]
    file_off = Run(second, home=Path(home_outside_emptied(request)), config=["AIContain : off"])
    assert file_off.report, "the hosted program never ran:\n" + file_off.pane
    assert "secret.txt" in file_off.report["home"], \
        "Off in the user's own file did not let the program go: %s" % file_off.report["home"]
