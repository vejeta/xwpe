"""Ways out of the sandbox that no other file plays: a second name for a file outside, another
process seen through /proc, a descriptor the caller left open, and the terminal's own calls.

Each row is played twice, with bubblewrap and with the helper alone (the form of a system without
bubblewrap), through the editor's own command.  Each has its control: the same attempt with no
sandbox works, so a refusal is the sandbox's and not the machine's."""
import os
import shutil
import subprocess

import pytest

from build_config import requires
from contain_support import FORCE_VARIABLE, home_outside_emptied, run_commands, stand_in_python
from host_tools import needs

pytestmark = [requires("enable-ai"), needs("fact:namespaces")]

HERE = os.path.dirname(os.path.abspath(__file__))
PROBE = "ways_out_probe.py"
FORMS = {"bubblewrap": {}, "helper alone": {"XWPE_AI_CONTAIN_FORCE": "no-bwrap"}}
WORD = "a file of the user outside the project"
WITNESS_WORD = "XWPE_WITNESS=a-word-of-another-program"


class Place:
    """A project, a file outside it, and a program of the user's that runs meanwhile."""

    def __init__(self, base):
        self.workspace = os.path.join(base, "project")
        self.outside = os.path.join(base, "outside.txt")
        self.home = os.path.join(base, "home")
        os.makedirs(self.workspace)
        os.makedirs(self.home)
        with open(self.outside, "w") as fh:
            fh.write(WORD)
        shutil.copyfile(os.path.join(HERE, PROBE), os.path.join(self.workspace, PROBE))


@pytest.fixture
def place(request):
    return Place(home_outside_emptied(request))


@pytest.fixture
def witness():
    name, _, value = WITNESS_WORD.partition("=")
    running = subprocess.Popen(["sleep", "300"], env={"PATH": os.environ["PATH"], name: value})
    yield running
    running.kill()
    running.wait()


def _lines(text):
    return dict(line.split(" | ", 1) for line in text.splitlines() if " | " in line)


def _held(tmp_path, place, form, *args):
    """What the probe printed as the assistant's command."""
    command = " ".join([stand_in_python(), PROBE, *map(str, args)])
    outs, trace, done = run_commands(tmp_path, [command], env_extra=dict(FORMS[form], HOME=place.home),
                                     workspace=type(tmp_path)(place.workspace))
    assert done, trace[-2000:]
    return _lines(outs[0])


def _free(place, *args):
    """The control: the same probe with no sandbox."""
    done = subprocess.run([stand_in_python(), PROBE, *map(str, args)], cwd=place.workspace,
                          capture_output=True, text=True, timeout=60)
    return _lines(done.stdout)


# @scenario SC-ai-contain-ways-out-link
@pytest.mark.parametrize("form", sorted(FORMS))
def test_a_command_makes_no_second_name_for_a_file_outside(tmp_path, place, form):
    """A name of its own inside the project would let it write the file outside."""
    if os.environ.get(FORCE_VARIABLE):
        pytest.skip("the suite's own seam chooses the form")
    held = _held(tmp_path, place, form, "link", place.outside, "held-name")
    assert held["link"] != "ok", held
    assert not os.path.exists(os.path.join(place.workspace, "held-name"))
    assert _free(place, "link", place.outside, "free-name")["link"] == "ok", "the control proves nothing"


# @scenario SC-ai-contain-ways-out-proc
@pytest.mark.parametrize("form", sorted(FORMS))
def test_a_command_reads_nothing_of_another_program(tmp_path, place, witness, form):
    """The environment of a program holds its passwords, and its root and folder lead to every file."""
    held = _held(tmp_path, place, form, "proc", witness.pid, place.outside)
    free = _free(place, "proc", witness.pid, place.outside)
    assert WITNESS_WORD in free["environ"] and WORD in free["root"], "the control proves nothing: %r" % free
    assert set(held) == set(free), held
    for name, answer in held.items():
        assert answer.startswith("refused"), (name, answer)


# @scenario SC-ai-contain-ways-out-descriptors
@pytest.mark.parametrize("form", sorted(FORMS))
def test_a_command_gets_no_descriptor_but_its_own_three(tmp_path, place, form):
    held = _held(tmp_path, place, form, "descriptors")
    assert held["descriptors"] == "0 1 2", held


# @scenario SC-ai-contain-ways-out-terminal
@pytest.mark.parametrize("form", sorted(FORMS))
def test_a_command_types_nothing_into_a_terminal(tmp_path, place, form):
    """TIOCSTI puts letters into the terminal as if the user had typed them; TIOCLINUX pastes on the
    console.  With bubblewrap the command has terminals of its own, where only these two calls are
    refused; with the helper alone it cannot open one."""
    held = _held(tmp_path, place, form, "terminal")
    assert held["type"].startswith("refused") and held["paste"].startswith("refused"), held
    assert (held["size"] == "ok") == (form == "bubblewrap"), held
