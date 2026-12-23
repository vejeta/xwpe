"""What the user reads when the script of a hosted command is a file the sandbox does not show.

AIHostCommand `python3 ~/engine.py` names a file in the home, and nothing of the home is shown because a command
names it: only what the user lists (AIHostRead) is.  The engine then ends at its start, and the line says which
file the sandbox did not show, the exit status, and what to do about it: the reason before the path, the path by
its tail, at 40 and at 80 columns.  A word that is the value of an option (--key X) is never blamed.

The rows give the command a home outside the folders the sandbox empties (tests/contain_support.home_outside_emptied)
and the stand-in engine of tests/test_ai_contain_host_home.py.
"""
import re
import sys
from pathlib import Path

import pytest
from build_config import requires
from host_tools import needs

import test_ai_contain_host_home as base
from contain_support import home_outside_emptied
from test_ai_contain_host_home import Run

pytestmark = [requires("enable-ai", "enable-ai-agent-host"), needs("fact:namespaces", "fact:open-network")]

NOT_SHOWN = "the sandbox does not show"
ADD_FOLDER = "To let the engine read it, add its folder"
TO_HOST_READS = "to Host reads (Options > AI > Advanced)"
MOVE_IT = "To let the engine read it, move it to a folder of its own and add that folder to Host reads (Options > AI > Advanced)"
WHAT_TO_DO = ADD_FOLDER
EXIT = "(exit status"
COULD_NOT = "could not run"
LONG_NAME = "x" * 100


def _engine_in(folder, name="engine.py"):
    """The stand-in engine as a file of @folder; the path of the file."""
    folder = Path(folder)
    folder.mkdir(parents=True, exist_ok=True)
    path = folder / name
    path.write_text(base.ENGINE)
    return path


def _run(tmp_path, home, command, **more):
    """One hosted task whose command line is @command; the engine is not expected to run."""
    env = {"XWPE_AI_HOST_CMD": command, "XDG_CONFIG_HOME": str(Path(home) / ".config")}
    return Run(tmp_path, home=home, env_more=env, wait_for_report=False,
               needles=[NOT_SHOWN, ADD_FOLDER, MOVE_IT, TO_HOST_READS, EXIT, COULD_NOT, "exit status 3", "~/notes.txt"],
               **more)


def _said(run):
    return " ".join(run.pane.split())


def _tilde(path, home):
    return "~" + str(path)[len(str(home)):]


# @scenario SC-ai-contain-hscript-word
def test_a_script_in_the_home_is_named_with_the_status_and_what_to_do(tmp_path, request):
    home = Path(home_outside_emptied(request))
    script = _engine_in(home)
    run = _run(tmp_path, home, "%s ~/engine.py" % sys.executable)
    assert run.report is None, "an engine kept in the home ran, though nothing of the home is shown:\n" + run.pane
    said = _said(run)
    assert COULD_NOT in said and NOT_SHOWN + " ~/engine.py " + EXIT in said, "the file is not named:\n" + run.pane
    assert re.search(r"\(exit status \d+\)\. " + re.escape(MOVE_IT), said), \
        "the file is right in the home: it must move to a folder of its own first:\n" + run.pane
    assert script.exists()


# @scenario SC-ai-contain-hscript-home-var
def test_a_script_named_with_the_home_variable_and_a_relative_path_is_named_too(tmp_path, request):
    home = Path(home_outside_emptied(request))
    _engine_in(home / "tools")
    run = _run(tmp_path, home, "%s $HOME/tools/engine.py" % sys.executable)
    assert run.report is None, run.pane
    said = _said(run)
    assert NOT_SHOWN + " ~/tools/engine.py " + EXIT in said, run.pane
    assert ADD_FOLDER + " " in said and "/tools " + TO_HOST_READS in said, \
        "the sentence does not give the folder to add (by its tail where it is long):\n" + run.pane


# @scenario SC-ai-contain-hscript-secret
def test_a_script_in_a_place_the_credentials_are_kept_in_is_named_the_same_way(tmp_path, request):
    home = Path(home_outside_emptied(request))
    _engine_in(home / ".ssh")
    run = _run(tmp_path, home, "%s ~/.ssh/engine.py" % sys.executable)
    assert run.report is None, run.pane
    said = _said(run)
    assert NOT_SHOWN + " ~/.ssh/engine.py " + EXIT in said, run.pane
    assert MOVE_IT in said, "a place the listing refuses was offered to be listed:\n" + run.pane


# @scenario SC-ai-contain-hscript-option
def test_the_value_of_an_option_is_never_blamed(tmp_path, request):
    home = Path(home_outside_emptied(request))
    (home / "k.txt").write_text("a key\n")
    run = _run(tmp_path, home, "%s -c 'import sys; sys.exit(3)' --key ~/k.txt" % sys.executable)
    assert run.report is None, run.pane
    said = _said(run)
    assert COULD_NOT in said and "exit status 3" in said, "the exit status is not said:\n" + run.pane
    assert NOT_SHOWN not in said, "the value of --key was blamed:\n" + run.pane


# @scenario SC-ai-contain-hscript-script-word
def test_only_the_program_or_its_script_is_ever_named(tmp_path, request):
    home = Path(home_outside_emptied(request))
    _engine_in(home / "tools")
    (home / "notes.txt").write_text("notes\n")
    run = _run(tmp_path, home, "%s -u ~/tools/engine.py ~/notes.txt" % sys.executable)
    said = _said(run)
    assert NOT_SHOWN + " ~/tools/engine.py " + EXIT in said, "the script was not named, or a word after it was:\n" + run.pane
    assert NOT_SHOWN + " ~/notes.txt" not in said, "an argument of the script was blamed:\n" + run.pane
    other = tmp_path / "own-error"
    other.mkdir()
    home = Path(home_outside_emptied(request))              # a start of its own: the first one made the home's tools
    (home / "notes.txt").write_text("notes\n")
    run = _run(other, home, "sh -c 'exit 3' ~/notes.txt")
    said = _said(run)
    assert COULD_NOT in said and "exit status 3" in said, "the exit status is not said:\n" + run.pane
    assert NOT_SHOWN not in said, "an engine that ended with its own error blamed a file of the line:\n" + run.pane


# @scenario SC-ai-contain-hscript-listed
def test_a_folder_the_user_listed_is_shown_and_the_script_runs(tmp_path, request):
    home = Path(home_outside_emptied(request))
    script = _engine_in(home / "tools")
    run = Run(tmp_path, home=home, env_more={"XWPE_AI_HOST_CMD": "%s %s" % (sys.executable, script),
                                              "XWPE_AI_HOST_READ": str(home / "tools"),
                                              "XDG_CONFIG_HOME": str(home / ".config")})
    assert run.report, "a script in a listed folder never ran:\n" + run.pane


@pytest.mark.parametrize("cols", [40, 80])
# @scenario SC-ai-contain-hscript-width
def test_the_words_fit_at_40_and_80_columns_with_a_path_of_300_letters(tmp_path, request, cols):
    home = Path(home_outside_emptied(request))
    deep = home / LONG_NAME / (LONG_NAME + "y") / (LONG_NAME + "z")
    script = _engine_in(deep)
    assert len(str(script.relative_to(home))) > 300
    run = _run(tmp_path, home, "%s ~/%s" % (sys.executable, script.relative_to(home)), cols=cols)
    assert run.report is None, run.pane
    said = _said(run)
    assert NOT_SHOWN in said and ADD_FOLDER in said and TO_HOST_READS in said and EXIT in said, \
        "the reason is cut:\n" + run.pane
    assert said.index(NOT_SHOWN) < said.rindex("engine.py"), "the path comes before the reason:\n" + run.pane
    assert said.count("x" * 100) < 5, "the long paths were not cut by their start:\n" + run.pane
    assert "engine.py" in said, "the tail of the path is not left:\n" + run.pane
