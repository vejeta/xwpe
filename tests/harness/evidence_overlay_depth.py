#!/usr/bin/env python3
"""evidence_overlay_depth.py -- at what depth does bubblewrap refuse the overlay mount?

Evidence, not a test: it never fails.  tests/ci-shard.sh runs it once on the
Linux runner so the job log shows which quantity the refusal follows: the
length of the git folder, the length of the layer folders, or the length of
the options string bubblewrap builds from the lower, upper and work folders
(`lowerdir=...,upperdir=...,workdir=...`).

For every pair (git folder length, layer folder length) it makes, in one
folder of its own under TMPDIR, a git folder of exactly that many bytes and
the layer folders `<layer>/upper` and `<layer>/work`, then starts bubblewrap
with the overlay mount shaped as the editor's (contain_argv_overlays in
we_contain.c): `--overlay-src <git> --overlay <upper> <work> <git>`.  Each
case prints the two lengths, the length of the options string, the exit
status and the last 300 bytes of stderr.  The folder is removed again by its
exact path.

    python3 tests/harness/evidence_overlay_depth.py [--out FILE]

Exit status is always 0.  With --out the table is also written to FILE.
"""
import os
import shutil
import subprocess
import sys
import tempfile

GIT_LENGTHS = (1000, 2000, 3000, 3800, 4000)
LAYER_LENGTHS = (100, 1500, 3000)
NAME_MAX = 200                      # one folder name; the file system allows 255
TAIL_BYTES = 300
RUN_TIMEOUT_S = 30
# What bubblewrap 0.8 to 0.11 builds: each folder is reached through /oldroot, and the flag ends it.
OPTION_PARTS = ("upperdir=/oldroot", ",workdir=/oldroot", ",lowerdir=/oldroot", ",userxattr")
BWRAP_UNSHARE = ("--unshare-user", "--unshare-pid", "--unshare-ipc", "--unshare-uts",
                 "--unshare-net", "--die-with-parent", "--cap-drop", "ALL")


def pad_path(root, length):
    """Make the folder under @root whose whole path is exactly @length bytes.

    Returns the path, or None when @root is already too long.  Each folder
    name is at most NAME_MAX bytes and never leaves a remainder of one byte
    (a name needs its slash and at least one letter).
    """
    cur = root
    if len(cur) > length or length - len(cur) == 1:
        return None
    while len(cur) < length:
        n = length - len(cur) - 1
        if n > NAME_MAX:
            n = NAME_MAX
            if length - len(cur) - 1 - n == 1:
                n -= 1
        cur = cur + "/" + "a" * n
    os.makedirs(cur)
    return cur


def options_length(lower, upper, work):
    """The length of the options string bubblewrap hands to mount(2).

    Escaping of `,` `:` and backslash is counted too: each costs one byte.
    """
    def esc(path):
        return len(path) + sum(path.count(c) for c in ",:\\")
    return sum(len(p) for p in OPTION_PARTS) + esc(lower) + esc(upper) + esc(work)


def bwrap_argv(bwrap, git, upper, work):
    """The bubblewrap start: system folders read-only, the overlay as the editor makes it."""
    argv = [bwrap] + list(BWRAP_UNSHARE) + ["--ro-bind", "/", "/", "--dev", "/dev",
                                            "--proc", "/proc"]
    argv += ["--overlay-src", git, "--overlay", upper, work, git, "/usr/bin/true"]
    return argv


def run_case(bwrap, root, git_len, layer_len):
    """One row of the table, as a line of text."""
    case = tempfile.mkdtemp(prefix="c.", dir=root)
    git = pad_path(os.path.join(case, "g"), git_len)
    layer = pad_path(os.path.join(case, "l"), layer_len)
    head = "git=%d layer=%d" % (git_len, layer_len)
    if git is None or layer is None:
        return head + " skipped: the base folder is longer than the case"
    upper, work = layer + "/upper", layer + "/work"
    os.mkdir(upper)
    os.mkdir(work)
    opts = options_length(git, upper, work)
    try:
        done = subprocess.run(bwrap_argv(bwrap, git, upper, work), stdin=subprocess.DEVNULL,
                              stdout=subprocess.DEVNULL, stderr=subprocess.PIPE,
                              timeout=RUN_TIMEOUT_S)
        status, err = str(done.returncode), done.stderr
    except subprocess.TimeoutExpired:
        status, err = "no answer in %d s" % RUN_TIMEOUT_S, b""
    except OSError as exc:
        status, err = "not started (%s)" % type(exc).__name__, b""
    try:
        os.chmod(work + "/work", 0o700)     # the overlay's own scratch folder is mode 000
    except OSError:
        pass
    tail = err[-TAIL_BYTES:].decode("utf-8", "replace").replace(case, "<case>")
    return "%s options=%d exit=%s stderr-tail=%r" % (head, opts, status, tail)


def make_removable(func, path, exc_info):
    """rmtree's error hook: the overlay makes `work/work` with mode 000, so
    open the folder up and try the removal once more; give up quietly."""
    try:
        os.chmod(path, 0o700)
        func(path)
    except OSError:
        pass


def main(argv):
    out = argv[argv.index("--out") + 1] if "--out" in argv else None
    lines = []
    bwrap = shutil.which("bwrap")
    if not bwrap:
        lines.append("overlay evidence: no bwrap on this host")
    else:
        lines.append("overlay evidence: %s" % bwrap)
        root = tempfile.mkdtemp(prefix="ovl-evidence.")
        try:
            for git_len in GIT_LENGTHS:
                for layer_len in LAYER_LENGTHS:
                    lines.append(run_case(bwrap, root, git_len, layer_len))
        finally:
            shutil.rmtree(root, onerror=make_removable)
    text = "\n".join(lines) + "\n"
    sys.stdout.write(text)
    if out:
        try:
            with open(out, "w") as fh:
                fh.write(text)
        except OSError:
            pass
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
