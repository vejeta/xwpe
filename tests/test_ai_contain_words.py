"""What a start that did not run the command says, and who says it.

A sandbox puts programs in front of the command (the network wrapper, the
namespaces, the helper).  What a command's result holds must be the command's
output, so a start that did not run the command is told by typed words on the
helper's channel (we_contain_proto.h), and the editor writes the one sentence
the model reads:

 * STARTED, written once the program was executed, then the wait status;
 * NORUN and the errno, written instead when the program could not be executed;
 * REFUSED and the missing holds, when the restrictions could not be held.

The rows run the helper by hand with the channel on its standard input (the
words, the empty standard output) and the editor through a forced refusal (the
sentence the model reads).  The editor's reading of the words, and the sentence
of a start no helper answered, are in tests/test_ai_contain.c.
"""
import errno
import os
import re
import socket
import subprocess
import sys

import pytest

from contain_support import (CHANNEL_READ_MAX, NORUN_ERRNO_MASK, NORUN_FLAG, REFUSED_FLAG, STARTED_FLAG,
                             channel_words, must_have_sandbox, read_text, run_for_results)
from test_ai_contain_floor import FORCE, helper_path, need_editor_floor, step_view, stepped
from wpe_driver import assistant_build

RUN_TIMEOUT_S = 60
EXIT_NOT_RUN = 127
EXIT_THREE = 3
STATUS_SHIFT = 8
NOT_HELD_SENTENCE = re.compile(r"^cannot hold the command: this system does not hold [a-z,-]+ for it "
                               r"\(the sandbox's floor\), so it is not run\n\Z")
CANNOT_START_SEED = "no-bwrap,start-abi=5"        # the helper meets a floor the editor did not expect
PLAIN_FILE_MODE = 0o644

pytestmark = pytest.mark.skipif(not assistant_build() or sys.platform != "linux",
                                reason="the helper is built with --enable-ai on Linux")


@pytest.fixture
def helper():
    path = helper_path()
    if not os.access(path, os.X_OK):
        pytest.skip("xwpe-contain is not built (configure --enable-ai)")
    return path


class Said:
    """What the helper left of one run: its words, its two streams and how it ended."""

    def __init__(self, words, out, err, rc):
        self.words = words
        self.out = out
        self.err = err
        self.rc = rc


def run_helper(helper_bin, options, command):
    """Run @command under `--stage2 @options --` with the channel on the standard input."""
    mine, theirs = socket.socketpair()
    try:
        proc = subprocess.Popen([helper_bin, "--stage2"] + list(options) + ["--"] + [str(c) for c in command],
                                stdin=theirs, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        theirs.close()
        out, err = proc.communicate(timeout=RUN_TIMEOUT_S)
        data = mine.recv(CHANNEL_READ_MAX)
    finally:
        mine.close()
    return Said(channel_words(data), out.decode("utf-8", "replace"), err.decode("utf-8", "replace"), proc.returncode)


# @scenario SC-ai-contain-words-helper-norun
def test_a_program_that_is_not_there_is_told_as_not_run_with_its_errno(helper):
    said = run_helper(helper, [], ["/nonexistent/xwpe-program"])
    assert said.words == [NORUN_FLAG | errno.ENOENT], "the channel says %r" % said.words
    assert said.out == "", "a command that was not run wrote on the command's output: " + said.out
    assert said.rc == EXIT_NOT_RUN, said.rc


# @scenario SC-ai-contain-words-helper-norun
def test_a_file_that_may_not_be_executed_is_told_as_not_run_with_its_errno(helper, tmp_path):
    plain = tmp_path / "plain"
    plain.write_text("#!/bin/sh\nexit 0\n")
    plain.chmod(PLAIN_FILE_MODE)
    said = run_helper(helper, [], [plain])
    assert said.words == [NORUN_FLAG | errno.EACCES], "the channel says %r" % said.words
    assert said.words[0] & NORUN_ERRNO_MASK == errno.EACCES


# @scenario SC-ai-contain-words-helper-started
def test_a_program_that_runs_is_told_as_started_and_then_how_it_ended(helper):
    said = run_helper(helper, [], ["/bin/sh", "-c", "exit %d" % EXIT_THREE])
    assert said.words == [STARTED_FLAG, EXIT_THREE << STATUS_SHIFT], "the channel says %r" % said.words


# @scenario SC-ai-contain-words-helper-refused
def test_a_refusal_is_told_without_a_start(helper, tmp_path):
    place, options = step_view(tmp_path)
    said = run_helper(helper, stepped(options, "--no-landlock"), ["/bin/sh", "-c", "exit 0"])
    assert len(said.words) == 1 and said.words[0] & REFUSED_FLAG, "the channel says %r" % said.words
    assert not said.words[0] & STARTED_FLAG, "a refused command was told as started"


# Asked one number at a time: a glob would open the folder itself and list that descriptor too.
LIST_DESCRIPTORS = 'for n in 0 1 2 3 4 5 6 7 8 9; do if [ -L /proc/self/fd/$n ]; then echo $n; fi; done'
STANDARD_DESCRIPTORS = ["0", "1", "2"]


# @scenario SC-ai-contain-words-descriptors
def test_a_command_started_by_the_helper_has_only_the_three_standard_descriptors(helper):
    """The helper's exec report pipe and its channel must not reach the command."""
    said = run_helper(helper, [], ["/bin/sh", "-c", LIST_DESCRIPTORS])
    assert said.out.split() == STANDARD_DESCRIPTORS, "the command holds descriptors: %r" % said.out


# @scenario SC-ai-contain-words-descriptors
def test_a_command_the_editor_runs_has_only_the_three_standard_descriptors(tmp_path):
    if must_have_sandbox() is not None:
        pytest.skip(must_have_sandbox())
    ws = tmp_path / "ws"
    ws.mkdir()
    home = tmp_path / "home"
    home.mkdir()
    results, trace, done = run_for_results(tmp_path, [LIST_DESCRIPTORS], env_extra={"HOME": str(home)},
                                           workspace=ws)
    assert done, trace
    assert results[0].split() == STANDARD_DESCRIPTORS, "the command holds descriptors: %r" % results[0]


# @scenario SC-ai-contain-words-refusal-result
def test_a_refusal_the_helper_makes_is_one_sentence_in_the_result(tmp_path):
    """Through the editor: the seam caps the start alone, so the helper finds it cannot hold the
    floor the editor expected.  The model reads the editor's one sentence, whole, and the trace
    holds the refusal the editor learned."""
    need_editor_floor()
    ws = tmp_path / "ws"
    ws.mkdir()
    home = tmp_path / "home"
    home.mkdir()
    results, trace, done = run_for_results(tmp_path, ["echo ran > %s/ran.txt" % ws],
                                           env_extra={FORCE: CANNOT_START_SEED, "HOME": str(home)}, workspace=ws)
    assert done, trace
    assert not (ws / "ran.txt").exists(), "the command ran under a helper that cannot hold it"
    assert NOT_HELD_SENTENCE.match(results[0]), "the result is not the one sentence: %r" % results[0]
    ui = read_text(tmp_path / "ui.trace")
    assert "contain helper refused" in trace + ui, (trace + ui)[-800:]
