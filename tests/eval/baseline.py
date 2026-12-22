#!/usr/bin/env python3
"""One command: the editor's agent on a local model, every task, one table.

    tests/.venv/bin/python tests/eval/baseline.py [MODEL] [--dry-run]
        [--server URL | --endpoint URL] [--remote]
        [--tasks E01,E02] [--runs N] [--deadline-s S]

The server's shape decides how it is asked and which lane runs:

* `--server URL`: a server of the OpenAI shape, llama.cpp's (its list of models
  is `/v1/models`).  With neither option the address the environment already
  names (OPENAI_BASE_URL) is used when it is this machine's own.  MODEL may
  then be left out: the environment's OPENAI_MODEL, else the one model the
  server lists.
* `--endpoint URL`, or nothing at all: an Ollama server (its list is
  `/api/tags`), http://localhost:11434 by default.  MODEL is required.

An address that is not this machine's is refused unless `--remote` is given,
and one that carries a user name or password is always refused.  The server's
key, when it needs one, is OPENAI_API_KEY of the environment: it is sent to
the server only to ask for the list of models and to the editor in its
environment, and it is never printed or stored.

Before any model is asked for anything it checks what a run needs and says what
is missing: the terminal binary `wpe`, the server answering, and MODEL among
the models it holds.  The only call it makes is for that list, once.  It then
prints the plan (tasks, runs, the longest the run can take) and the exact
`run.py` line, and, unless `--dry-run`, runs it: the suite's self-test with the
scripted backend first, then the lane.  The table has one row per task, model
and run, in `tests/eval/out/<stamp>.md`; its path is the last line printed.
"""
import argparse
import json
import os
import subprocess
import sys
import urllib.error
import urllib.parse
import urllib.request

HERE = os.path.dirname(os.path.abspath(__file__))
TESTS_DIR = os.path.dirname(HERE)
REPO_ROOT = os.path.dirname(TESTS_DIR)
sys.path.insert(0, HERE)

import run as runner  # noqa: E402
from lanes import xwpe_ollama  # noqa: E402

BIN_NAME = "wpe"
OLLAMA_LIST = "/api/tags"
OPENAI_LIST = "/models"
OPENAI_PREFIX = "/v1"
ASK_S = 5
# The scripted self-test the runner makes first: measured at about a minute and a half.
SELFTEST_S = 120
EXIT_PROBLEM = 2
ENV_URL = "OPENAI_BASE_URL"
ENV_MODEL = "OPENAI_MODEL"
ENV_KEY = "OPENAI_API_KEY"
SHAPE_OPENAI = "openai"
SHAPE_OLLAMA = "ollama"


def is_this_machine(url):
    """Is the host of @url this machine's own loopback?"""
    host = urllib.parse.urlparse(url).hostname or ""
    return host in ("localhost", "::1") or host.startswith("127.")


def carries_a_login(url):
    """Does @url hold a user name or a password (a key in the address)?"""
    parsed = urllib.parse.urlparse(url)
    return bool(parsed.username or parsed.password)


def server_of(args):
    """(shape, URL, why not): the server this run talks to, from the options and the environment."""
    named = os.environ.get(ENV_URL, "")
    if args.server:
        shape, url = SHAPE_OPENAI, args.server
    elif args.endpoint:
        shape, url = SHAPE_OLLAMA, args.endpoint
    elif named:
        shape, url = SHAPE_OPENAI, named
    else:
        shape, url = SHAPE_OLLAMA, xwpe_ollama.DEFAULT_ENDPOINT
    if carries_a_login(url):
        return shape, url, "the server's address holds a user name or a password; give the key by the environment"
    if not is_this_machine(url) and not args.remote:
        return shape, url, ("%s is not this machine's own address; pass --remote to ask a server elsewhere" %
                            urllib.parse.urlparse(url).hostname)
    return shape, url, None


def list_url(shape, url):
    """The address that lists the models of a server of @shape at @url."""
    base = url.rstrip("/")
    if shape == SHAPE_OLLAMA:
        return base + OLLAMA_LIST
    if urllib.parse.urlparse(base).path in ("", "/"):
        base += OPENAI_PREFIX
    return base + OPENAI_LIST


def models_of(shape, url):
    """(names the server holds, None) or (None, why it could not be asked)."""
    request = urllib.request.Request(list_url(shape, url))
    key = os.environ.get(ENV_KEY, "")
    if shape == SHAPE_OPENAI and key:
        request.add_header("Authorization", "Bearer " + key)
    try:
        with urllib.request.urlopen(request, timeout=ASK_S) as answer:
            body = json.loads(answer.read().decode("utf-8", "replace"))
    except (urllib.error.URLError, OSError, ValueError) as exc:
        return None, "no model server answers at %s (%s)" % (url, exc)
    if not isinstance(body, dict):
        return None, "the server at %s answered its list of models in a shape this command does not know" % url
    key_of = (SHAPE_OPENAI, "data", "id") if shape == SHAPE_OPENAI else (SHAPE_OLLAMA, "models", "name")
    entries = body.get(key_of[1]) or []             # a server with no model says null as well as []
    return [m.get(key_of[2], "") for m in entries if isinstance(m, dict)], None


def holds(names, model):
    """Does the server hold MODEL: its exact name, or its name without a tag when the tag is `latest`."""
    return model in names or (":" not in model and model + ":latest" in names)


def model_of(args, shape, names):
    """The model to run: the one named, the environment's, or the only one the server lists."""
    if args.model:
        return args.model
    if shape == SHAPE_OPENAI:
        if os.environ.get(ENV_MODEL):
            return os.environ[ENV_MODEL]
        if len(names) == 1:
            return names[0]
    return None


def problem_of(args, shape, url):
    """(model, why not): the model of this run, or the first thing that makes a run pointless."""
    binary = os.path.abspath(args.bin)
    if os.path.basename(binary) != BIN_NAME or not os.access(binary, os.X_OK):
        return None, ("the terminal binary %s is not built (configure --enable-ai, make, and it must be named wpe)"
                      % binary)
    names, why = models_of(shape, url)
    if why:
        return None, why
    model = model_of(args, shape, names)
    if not model:
        return None, ("say which model to run: the server lists %s" % (", ".join(sorted(names)) or "none"))
    if not holds(names, model):
        have = ", ".join(sorted(names)) or "none"
        pull = " ; pull it first, for example `ollama pull %s`" % model if shape == SHAPE_OLLAMA else ""
        return None, "the server holds no model called %s (it holds: %s)%s" % (model, have, pull)
    return model, None


def run_line(args, shape, url, model):
    """The words of the run.py command this plan stands for (no key is in it)."""
    lane = "openai" if shape == SHAPE_OPENAI else "local"
    words = [sys.executable, os.path.join(HERE, "run.py"), "--lanes", lane, "--models", model,
             "--runs", str(args.runs), "--endpoint", url, "--bin", os.path.abspath(args.bin)]
    if args.tasks:
        words += ["--tasks", args.tasks]
    if args.deadline_s:
        words += ["--deadline-s", str(args.deadline_s)]
    return words


def plan_of(args):
    """(number of tasks, the longest the run can take in seconds)."""
    tasks = [t for t in args.tasks.split(",") if t] or runner.all_tasks()
    deadline = args.deadline_s or runner.LOCAL_DEADLINE_S
    return len(tasks), SELFTEST_S + len(tasks) * args.runs * deadline


def tables_in(folder):
    """The names of the tables a run leaves in @folder (none when it is not there yet)."""
    if not os.path.isdir(folder):
        return set()
    return {n for n in os.listdir(folder) if n.endswith(".md")}


def hours(seconds):
    return "%dh%02d" % (seconds // 3600, seconds % 3600 // 60)


def parse(argv):
    p = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    p.add_argument("model", nargs="?", default="", help="the name the server knows the model by")
    p.add_argument("--server", default="", help="a server of the OpenAI shape (llama.cpp's)")
    p.add_argument("--endpoint", default="", help="an Ollama server (default %s)" % xwpe_ollama.DEFAULT_ENDPOINT)
    p.add_argument("--remote", action="store_true", help="allow a server that is not this machine's")
    p.add_argument("--tasks", default="", help="comma list of fixture ids (default: all)")
    p.add_argument("--runs", type=int, default=1)
    p.add_argument("--deadline-s", type=int, default=0, help="per run (default %d)" % runner.LOCAL_DEADLINE_S)
    p.add_argument("--bin", default=os.path.join(REPO_ROOT, BIN_NAME))
    p.add_argument("--dry-run", action="store_true", help="check and print the plan; start nothing")
    return p.parse_args(argv)


def main(argv):
    args = parse(argv)
    shape, url, why = server_of(args)
    if why:
        sys.stderr.write("baseline: %s\n" % why)
        return EXIT_PROBLEM
    model, why = problem_of(args, shape, url)
    if why:
        sys.stderr.write("baseline: %s\n" % why)
        return EXIT_PROBLEM
    count, longest = plan_of(args)
    line = run_line(args, shape, url, model)
    print("baseline: %d task(s), %d run(s) each, model %s at %s (%s shape)" % (count, args.runs, model, url, shape))
    print("baseline: at most %s (self-test %d s, then up to %d s a run)"
          % (hours(longest), SELFTEST_S, args.deadline_s or runner.LOCAL_DEADLINE_S))
    print("baseline: " + " ".join(line))
    if args.dry_run:
        return 0
    out = os.path.join(HERE, "out")
    before = tables_in(out)
    status = subprocess.call(line, cwd=REPO_ROOT)
    made = sorted(tables_in(out) - before)
    if made:
        print("baseline: table " + os.path.join(out, made[-1]))
    return status


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
