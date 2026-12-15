"""The setting that narrows a hosted program's network, as the user meets it.

The key AIEgressHosts is a narrowing list: empty means the internet (minus this
machine and the local network), names mean only those hosts on port 443.  The
field in Options > AI > Advanced says so in its label, and with the field
empty the sandbox's report names the network "open".
"""
import pytest

from build_config import requires
from host_tools import needs
from contain_support import agent_env
from hosted_net_support import KNOWN_RED, net_host_for
from test_ai_contain_controls import _open_info
from test_ai_contain_egress_hosts import KEY, SEED, _env_for_options, _open_advanced, _write_config
from wpe_driver import WpeSession, pane_text_with_history

pytestmark = [requires("enable-ai")]

FIELD_LABEL = "Only these hosts (Alt-L)"
ENGINES_HEAD = "[AI] engines:"
OPEN_NET = "open"


def known_red(finding):
    """Mark a row red on the head: strict, so the pass that fixes it must remove the marker."""
    return pytest.mark.xfail(reason=KNOWN_RED + finding, strict=True, raises=AssertionError)


# @scenario SC-ai-hosted-net-field-label
@known_red("USABILITY-AUDIT-AI item 1: the field is still called 'Allowed hosts', as a list that opens something")
def test_the_hosts_field_says_it_narrows_the_network(tmp_path):
    _write_config(tmp_path, ["AIBackend : 4", "%s : files.example.test" % KEY])
    with WpeSession(str(tmp_path), SEED, env_extra=_env_for_options(tmp_path), filename="t.c") as s:
        _open_advanced(s)
        shown = "\n".join(s.display())
    assert FIELD_LABEL in shown, "the field's label is not the narrowing one:\n" + shown


# @scenario SC-ai-hosted-net-report-open
@known_red("USABILITY-AUDIT-AI item 1: with no hosts listed a hosted program's network is reported as the endpoint")
@needs("fact:namespaces", "fact:open-network", "fact:stub-host")
def test_with_the_field_empty_the_report_names_the_open_network(tmp_path, monkeypatch):
    net_host_for(tmp_path, monkeypatch)
    env = agent_env(tmp_path, "DONE ok")
    with WpeSession(str(tmp_path), SEED, env_extra=env) as s:
        _open_info(s)
        text = "\n".join(pane_text_with_history(s, [ENGINES_HEAD]))
    engines = [line for line in text.splitlines() if line.startswith(ENGINES_HEAD)]
    assert engines, "the pane has no engines' report line:\n" + text
    words = dict(w.split("=", 1) for w in engines[0][len(ENGINES_HEAD):].split() if "=" in w)
    assert words.get("net") == OPEN_NET, "the engines' report says: %s" % engines[0]
