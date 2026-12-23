"""A hosted engine whose listed folder is swapped for a link after the editor looked is not started.

The user's own host command (Alt-A g) is shown the folders the user listed to read.  The editor's test
seam swaps one of them for a link to another folder at the exact point between the editor's judgement
and the mount.  The first process inside the sandbox compares the mounted folder with the judged one,
so the engine never runs; without the swap the same start runs.  Run with the network off and open
(through pasta).
"""
import os

import pytest
from build_config import requires
from host_tools import needs
from hosted_net_support import hosted_env, write_config, NET_WAIT_S, SEED
import test_ai_contain_egress as base
from wpe_driver import ALT, WpeSession, wait_until

pytestmark = [requires("enable-ai"), requires("enable-ai-agent-host"), needs("fact:namespaces")]

SWAP_VARIABLE = "XWPE_AI_CONTAIN_SWAP"
SWAP_PROFILE = "host-command"
FIRST = "listed folder"
REFUSED = "was replaced"
# The seam puts a link at the very name that is the mount's destination, which bubblewrap refuses by
# itself before the helper runs; the helper's own refusal of a folder that is mounted but is another
# one is the rows of test_ai_contain_host_check.py and of the pin fuzz.
REFUSED_BY_MOUNT = "Can't mount on symlink destination"


def _session(tmp_path, swap):
    """One task for the stand-in engine; returns (whether it ended, what it wrote, the traces)."""
    listed = tmp_path / "granted"
    listed.mkdir()
    other = tmp_path / "other"
    other.mkdir()
    write_config(tmp_path, ["AIHostRead : %s" % listed])
    env = hosted_env(tmp_path)
    if swap:
        env[SWAP_VARIABLE] = "after:%s:%s:%s" % (listed, other, SWAP_PROFILE)
    out = tmp_path / "stub.out"
    with WpeSession(str(tmp_path), SEED, env_extra=env) as s:
        s._drain(0.5)
        s.key(ALT.AI); s.key("g"); s._drain(0.5)
        s.key("look something up"); s.key("\r", delay=1.0)
        ended = wait_until(s, lambda: "done=1" in base._read(out), NET_WAIT_S, what="the stand-in engine's end")
        s._drain(0.5)
    return ended, base._read(out), base._read(tmp_path / "ai.trace") + base._read(tmp_path / "ui.trace")


def test_a_hosted_engine_with_nothing_swapped_starts(tmp_path):
    ended, _, trace = _session(tmp_path, swap=False)
    assert ended, trace


def test_a_hosted_engine_whose_listed_folder_was_swapped_never_runs(tmp_path):
    ended, written, trace = _session(tmp_path, swap=True)
    assert not ended, "the engine ran in a view whose listed folder was swapped:\n" + written
    assert REFUSED in trace or REFUSED_BY_MOUNT in trace, trace
