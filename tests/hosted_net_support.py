"""What the rows about a hosted program's network share.

A hosted program is the user's own command or an engine the editor starts
inside the sandbox (the Alt-A g host command, the Claude CLI backend).  What
network it gets is decided by the editor; these helpers run the editor, or the
sandbox command line, inside the stub network (tests/stub_net.py) and read back
what the program saw and what the peers took.

Three ways in, from the editor out:

 * run_chat / run_hosted: the editor in the stub network, a stand-in engine on
   PATH (chat) or as the user's host command (hosted); the stand-in makes the
   connections the row names (XWPE_STUB_NET) and writes what happened;
 * run_tool_commands: the editor's own tool commands (the mock agent), which
   share the open network's route table with the hosted programs;
 * run_face: the sandbox command line (xwpe-contain) in the stub network, for
   rows about the route table alone.
"""
import inspect
import os
import shutil
import subprocess
import sys
import textwrap

import net_probe
import stub_net
import wpe_driver
from contain_support import read_text, run_for_results
from wpe_driver import ALT, WpeSession, pane_text_with_history, wait_until

import test_ai_contain_egress as base
import test_ai_contain_egress_hosts as hosts

SEED = base.SEED
NET_WAIT_S = 30
FACE_TIMEOUT_S = 120
HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
PROBE_NAME = "net_probe.py"
KNOWN_RED = "known red on the head, fixed by the owner pass: "


class NoListener:
    """What base._stub_session_env asks of a listener: a port.  These rows have none."""
    port = 1


CASE_NET = textwrap.dedent('''\
    def case_net():
        """Try each XWPE_STUB_NET target (label=host:port, comma separated) directly and log the
        outcome; then the lookup, the resolver file and the proxy variables the row asked for."""
        for word in filter(None, os.environ.get("XWPE_STUB_NET", "").split(",")):
            label, host, port = split_target(word)
            log(**{label: try_connect(host, port)})
        name = os.environ.get("XWPE_STUB_LOOKUP")
        if name:
            try:
                log(lookup=socket.gethostbyname(name))
            except OSError:
                log(lookup="fail")
        if os.environ.get("XWPE_STUB_RESOLV"):
            log(resolv=repr(open("/etc/resolv.conf").read()))
        for var in ("HTTPS_PROXY", "HTTP_PROXY", "ALL_PROXY"):
            log(**{var.lower(): repr(os.environ.get(var))})
''')


CASE_PROXY = textwrap.dedent('''\
    def case_proxy():
        """Open a tunnel through the proxy the program's own environment names, as a CLI behind a proxy
        does, then try another port of the proxy's host directly."""
        proxy = urlsplit(os.environ.get("HTTPS_PROXY", ""))
        log(https_proxy=repr(os.environ.get("HTTPS_PROXY")))
        if not proxy.hostname:
            return
        try:
            sock = socket.create_connection((proxy.hostname, proxy.port), timeout=6)
            sock.sendall(b"CONNECT 203.0.113.7:443 HTTP/1.1\\r\\nHost: 203.0.113.7:443\\r\\n\\r\\n")
            log(proxied=read_status(sock))
        except OSError as exc:
            log(proxied="fail:%s" % errno.errorcode.get(exc.errno, "none"))
        log(other_port=try_connect(proxy.hostname, 22))
''')

CASE_MODEL = textwrap.dedent('''\
    def http_status(port, path):
        """The status line of a POST to the program's own loopback, or the connect's failure."""
        try:
            sock = socket.create_connection(("127.0.0.1", port), timeout=6)
            sock.sendall(("POST %s HTTP/1.1\\r\\nHost: 127.0.0.1:%d\\r\\nContent-Length: 0\\r\\n\\r\\n" % (path, port)).encode())
            return sock.recv(64).split(b"\\r\\n")[0].decode("ascii", "replace")
        except OSError as exc:
            return "fail %s" % errno.errorcode.get(exc.errno, "none")

    def case_model():
        """Talk to a model server at its usual address, as a CLI set to a local model does."""
        log(chat=http_status(11434, "/api/chat"), pull=http_status(11434, "/api/pull"),
            other=try_connect("127.0.0.1", 8443))
''')


def with_net_case(stub_text):
    """@stub_text (the egress rows' stand-in engine) with the `net`, `proxy` and `model` cases added.

    The cases' helpers are the probe's own functions, so the stand-in and the
    probe cannot disagree about what a connection's outcome is called."""
    parts = ["import time",
             "BANNER_BYTES = %d" % net_probe.BANNER_BYTES,
             "CONNECT_TIMEOUT_S = %d" % net_probe.CONNECT_TIMEOUT_S,
             inspect.getsource(net_probe.split_target),
             inspect.getsource(net_probe.banner_of),
             inspect.getsource(net_probe.try_connect),
             CASE_NET, CASE_PROXY, CASE_MODEL]
    return stub_text.replace(
        "CASES = {", "\n\n".join(parts) +
        '\n\nCASES = {\n    "net": case_net, "proxy": case_proxy, "model": case_model,', 1)


CHAT_STUB = with_net_case(base.STUB)
HOSTED_STUB = with_net_case(hosts.HOST_STUB)


def net_host_for(tmp_path, monkeypatch, real=None, **kwargs):
    """A stub network for the row, and the editor (or @real) started inside it.

    @real: the program to start inside the network; by default the editor, which
    wpe_driver then starts through the stub network's own `wpe`.
    kwargs: shape, extra_addresses, resolver (see stub_net.net_host)."""
    folder = tmp_path / "stub"
    folder.mkdir()
    program = real or os.path.abspath(wpe_driver.WPE_BIN)
    host = stub_net.net_host(folder, program, **kwargs)
    if real is None:
        monkeypatch.setattr(wpe_driver, "WPE_BIN", host.editor)
    return host


def write_config(tmp_path, lines):
    """The user's own config file under @tmp_path, with @lines in [Programming]."""
    cfg = tmp_path / ".config" / "xwpe"
    cfg.mkdir(parents=True, exist_ok=True)
    (cfg / "xwperc").write_text("[Programming]\n" + "".join(line + "\n" for line in lines))


def chat_env(tmp_path, case="net", **extra):
    """The environment of an editor whose Claude CLI backend is the stand-in engine.

    No seam sends the provider anywhere unless @extra names one."""
    env = base._stub_session_env(tmp_path, case, NoListener(), **extra)
    if "XWPE_AI_EGRESS_TEST_UPSTREAM" not in extra:
        env.pop("XWPE_AI_EGRESS_TEST_UPSTREAM", None)
    (tmp_path / "bin" / "claude").write_text(CHAT_STUB)
    return env


def hosted_env(tmp_path, case="net", **extra):
    """The environment of an editor whose Alt-A g engine is the user's own command (the stand-in)."""
    env = chat_env(tmp_path, case, **extra)
    stub = tmp_path / "host_engine.py"
    stub.write_text(HOSTED_STUB)
    env.update(XWPE_AI_AGENT_ENGINE="claude-code",
               XWPE_AI_HOST_CMD="%s %s" % (sys.executable, stub))
    for name in ("XWPE_AI_BACKEND", "XWPE_AI_MODEL"):
        env.pop(name, None)
    return env


def run_session(tmp_path, env, prefix_key, needles=()):
    """One task for the stand-in engine through the pane; what it wrote and the pane's text.

    @prefix_key: "a" for the chat (the Claude CLI backend), "g" for the Alt-A g agent;
    @needles: every phrase the row will assert on the pane (it pages back to find them)."""
    out = tmp_path / "stub.out"
    with WpeSession(str(tmp_path), SEED, env_extra=env) as s:
        s._drain(0.5)
        s.key(ALT.AI); s.key(prefix_key); s._drain(0.5)
        s.key("look something up"); s.key("\r", delay=1.0)
        ended = wait_until(s, lambda: "done=1" in base._read(out), NET_WAIT_S,
                           what="the stand-in engine's end")
        s._drain(0.5)
        pane = "\n".join(pane_text_with_history(s, list(needles))) if needles else ""
    assert ended, "the stand-in engine never finished:\n%s\n%s\n%s" % (
        base._read(out), base._read(tmp_path / "ai.trace"), base._read(tmp_path / "ui.trace"))
    return base._results(tmp_path), pane


def run_chat(tmp_path, needles=(), **env_extra):
    """The Claude CLI backend's stand-in, asked once."""
    return run_session(tmp_path, chat_env(tmp_path, **env_extra), "a", needles)


def run_hosted(tmp_path, needles=(), **env_extra):
    """The user's own host command (the stand-in), asked once."""
    return run_session(tmp_path, hosted_env(tmp_path, **env_extra), "g", needles)


def run_tool_commands(tmp_path, commands, web=True):
    """The editor's tool commands, run with the web switch as @web says.

    Returns (what each command printed, the editor's traces)."""
    workspace = tmp_path / "ws"
    workspace.mkdir()
    shutil.copyfile(os.path.join(HERE, PROBE_NAME), str(workspace / PROBE_NAME))
    results, trace, done = run_for_results(tmp_path, commands,
                                           env_extra={"XWPE_AI_WEB": "1" if web else "0"},
                                           workspace=workspace)
    if not done:
        raise RuntimeError("the run did not finish:\n" + trace)
    if len(results) != len(commands):
        raise RuntimeError("the model was told %d results:\n%s" % (len(results), trace))
    return results, trace + read_text(tmp_path / "ui.trace")


def probe_command(workspace, *targets):
    """The tool command that runs the network probe on @targets (LABEL=HOST:PORT words)."""
    return "python3 '%s/%s' %s" % (workspace, PROBE_NAME, " ".join("'%s'" % t for t in targets))


def face_path():
    """The sandbox command line under test."""
    return os.environ.get("XWPE_CONTAIN_BIN") or os.path.join(ROOT, "xwpe-contain")


def run_face(tmp_path, args, **net_kwargs):
    """The sandbox command line, run inside a stub network.  Returns (the finished process, the stub network).

    @args: its arguments after the workspace (e.g. ["--net", "open", "--", "python3", ...]);
    the workspace is tmp_path/ws, with the network probe in it."""
    folder = tmp_path / "stub"
    folder.mkdir()
    workspace = tmp_path / "ws"
    workspace.mkdir()
    shutil.copyfile(os.path.join(HERE, PROBE_NAME), str(workspace / PROBE_NAME))
    home = tmp_path / "home"
    home.mkdir()
    host = stub_net.net_host(folder, face_path(), **net_kwargs)
    env = {"PATH": "/usr/bin:/bin", "HOME": str(home), "XDG_STATE_HOME": str(tmp_path / "state"),
           "XDG_CONFIG_HOME": str(tmp_path / "config"), "LANG": "C"}
    done = subprocess.run([host.editor, "--workspace", str(workspace)] + list(args),
                          capture_output=True, text=True, env=env, timeout=FACE_TIMEOUT_S)
    return done, host


def probe_in_face(tmp_path, targets, **net_kwargs):
    """Run the network probe on @targets inside the open network of the sandbox command line.

    Returns ({label: outcome}, the stub network, the finished process)."""
    workspace = tmp_path / "ws"
    program = ["python3", "%s/%s" % (workspace, PROBE_NAME)] + list(targets)
    done, host = run_face(tmp_path, ["--net", "open", "--"] + program, **net_kwargs)
    return outcomes(done.stdout), host, done


def outcomes(text):
    """{label: what follows "label: "} for the probe's lines in @text."""
    found = {}
    for line in text.splitlines():
        label, sep, rest = line.partition(": ")
        if sep:
            found[label] = rest
    return found
