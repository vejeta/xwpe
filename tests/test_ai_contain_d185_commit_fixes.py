"""The commit `c` makes, second pass: the review's reads bracket its diff, and the commit line matches git's own.

Each row says what it guards.  The rows that need a write to land at an exact point of
the review run the editor under gdb with a breakpoint on the identity read, so the write
happens there at any speed of the machine.
"""
import ctypes
import os
import shutil
import struct
import subprocess
import subprocess
import threading

import pytest
import host_git
import wpe_driver
from host_tools import needs
from wpe_driver import (WpeSession, ALT, expect_trace, wait_box_keys, wait_trace,
                        wait_until)
from gui_owner import box_settled
from contain_support import SEED, steps_budget
from build_config import requires
from test_ai_changeset import _trace_text, ORIG
from test_ai_contain_git_escapes import _git, _host, _repo
from test_ai_contain_round13 import _hooks, _show, _head
from test_ai_contain_d185_commit import (RUN_EDIT, _env, _screen, _session, _run_c, _press_c, _end_of_commit,
                                         _out, _porcelain, _review_again)

# The row clock's budget is by the number of sandboxed steps a row makes
# (contain_support.steps_budget).  A commit row starts 34 (the checkpoint's
# reads and the commit's own); the ones that read a file again and again
# start more (counted in their traces: 80, 56, 48, 47).
COMMIT_STEPS = 34
REWRITTEN_FILE_STEPS = 80
WRITTEN_BEFORE_READ_STEPS = 56
CLEANUP_STEPS = 48
FILTER_STEPS = 47


pytestmark = [
    requires("enable-ai"),
    needs("git", "fact:namespaces"),
    pytest.mark.wpe_row_budget(steps_budget(COMMIT_STEPS)),
]

SNEAKY = "int s1;\nint s2;\nint s3;\n"

# One write at the first identity read, then the breakpoint is off.
GDB_ONCE = """set pagination off
set confirm off
set startup-with-shell off
set print inferior-events off
handle all nostop noprint pass
break ws_ident_take
commands 1
silent
python open(%r, "w").write("int s1;\\nint s2;\\nint s3;\\n")
disable 1
continue
end
run
"""

# A write before every identity read: a file that is written all the time, gated on the editor's own reads.
GDB_EVERY_READ = """set pagination off
set confirm off
set startup-with-shell off
set print inferior-events off
handle all nostop noprint pass
break ws_ident_take
commands 1
silent
python open(%r, "a").write("x\\n")
continue
end
run
"""


def _under_gdb(tmp_path, monkeypatch, cmds_text):
    """Start the row's editor under gdb with @cmds_text (the binary keeps its name wpe)."""
    if not shutil.which("gdb"):
        pytest.skip("no gdb")
    import gui_owner
    gui_owner.current().editors_ended_by_a_tool()   # gdb ends the editor: no end of its own runs
    real = os.path.abspath(wpe_driver.WPE_BIN)
    wrap = tmp_path / "wrap"
    wrap.mkdir()
    cmds = tmp_path / "gdb.cmds"
    cmds.write_text(cmds_text)
    (wrap / "wpe").write_text("#!/bin/sh\nexec gdb -q -nx -batch -x %s --args %s \"$@\" 2>/dev/null\n" % (cmds, real))
    (wrap / "wpe").chmod(0o755)
    synt = os.path.join(os.path.dirname(real), "syntax_def")
    if os.path.exists(synt):
        os.symlink(synt, str(wrap / "syntax_def"))
    monkeypatch.setattr(wpe_driver, "WPE_BIN", str(wrap / "wpe"))


def _log_repo(ws):
    """A repository whose log.txt is tracked, so a run that rewrites it lists it."""
    _repo(ws)
    (ws / "log.txt").write_text("a\n")
    _git(ws, "add", "log.txt")
    _git(ws, "commit", "-q", "-m", "log")


# ---- F1: the review's reads bracket the diff ------------------------------------------------------
# @scenario SC-ai-contain-d185-c-read-before-diff
def test_v1_a_write_between_the_diff_and_the_first_read_is_not_committed_unseen(tmp_path, monkeypatch):
    """A write that lands between a row's diff and the first read of its file must not become the
    reviewed identity.  It was no command of the run's, so the review says the text may be his, and `c`
    commits the rest and names the file it leaves out."""
    ws = tmp_path / "ws"
    _log_repo(ws)
    was = _show(ws, tmp_path, "HEAD:t.c")
    _under_gdb(tmp_path, monkeypatch, GDB_ONCE % str(ws / "t.c"))

    def c_now(s, trace):
        _press_c(s)
        _end_of_commit(s, trace)

    shown, trace = _session(tmp_path, ws, "printf 'b\\n' > log.txt && " + RUN_EDIT, c_now)
    assert (ws / "t.c").read_text() == SNEAKY, "the debugger's write did not happen"
    assert "t.c:1: [AI] by it or by you" in shown, shown
    assert _show(ws, tmp_path, "HEAD:t.c") == was, "a text that may be his was committed:\n" + shown
    assert _show(ws, tmp_path, "HEAD:log.txt") == "b\n", "the run's own file is not in the commit:\n" + shown
    assert "not committed, changed by it or by you: t.c" in _flat(shown), shown


# @scenario SC-ai-contain-d185-c-changed-since
def test_c_leaves_out_and_names_a_file_the_review_lists_as_changed_since(tmp_path):
    """He writes a file of the run's while the review stands.  The first `c` makes no commit, the review comes back
    with "changed since", and the second commits the other file and names his."""
    ws = tmp_path / "ws"
    _log_repo(ws)
    was = _show(ws, tmp_path, "HEAD:t.c")

    def steps(s, trace):
        (ws / "t.c").write_text(SNEAKY)
        _press_c(s)
        _review_again(s, trace, 2)
        _press_c(s)
        _end_of_commit(s, trace, count=2)

    shown, trace = _session(tmp_path, ws, "printf 'b\\n' > log.txt && " + RUN_EDIT, steps)
    assert (ws / "t.c").read_text() == SNEAKY
    assert _show(ws, tmp_path, "HEAD:t.c") == was, "a file he changed was committed:\n" + shown
    assert _show(ws, tmp_path, "HEAD:log.txt") == "b\n", "the run's own file is not in the commit:\n" + shown
    assert "not committed, changed by it or by you: t.c" in _flat(shown), shown


# @scenario SC-ai-contain-d185-c-keeps-changing
@pytest.mark.wpe_row_budget(steps_budget(WRITTEN_BEFORE_READ_STEPS))
def test_v11b_a_file_written_before_every_read_keeps_changing(tmp_path, monkeypatch):
    """Every read of the review differs from the one before, so after WS_ROW_READ_TRIES builds the
    row is 'keeps changing' and `c` says so.  Red when the retry bound is removed (the review never ends)."""
    ws = tmp_path / "ws"
    _log_repo(ws)
    before = _head(ws, tmp_path)
    _under_gdb(tmp_path, monkeypatch, GDB_EVERY_READ % str(ws / "log.txt"))

    def steps(s, trace):
        _press_c(s)
        _end_of_commit(s, trace)

    shown, trace = _session(tmp_path, ws, "printf 'b\\n' > log.txt && printf 'int x;\\n' > t.c && echo ok", steps)
    assert _head(ws, tmp_path) == before
    assert "log.txt keeps changing" in trace, trace[-800:]


IN_CLOSE_NOWRITE = 0x10
IN_IGNORED = 0x8000


class _ReadWriter(threading.Thread):
    """Appends one line to @path after each time a reader closes it (no clock)."""

    def __init__(self, path):
        super().__init__(daemon=True)
        self.path = str(path)
        self.libc = ctypes.CDLL(None, use_errno=True)
        self.fd = self.libc.inotify_init1(0)
        self.wd = self.libc.inotify_add_watch(self.fd, self.path.encode(), IN_CLOSE_NOWRITE)
        self.n = 0
        if self.fd < 0 or self.wd < 0:
            raise OSError(ctypes.get_errno(), "inotify cannot watch the row's file")

    def finish(self):
        """Remove the watch: the blocked read gets the end-of-watch event and the thread ends."""
        self.libc.inotify_rm_watch(self.fd, self.wd)
        self.join()
        os.close(self.fd)

    def run(self):
        ended = False
        while not ended:
            data = os.read(self.fd, 4096)
            off = 0
            hits = 0
            while off + 16 <= len(data):
                wd, mask, cookie, ln = struct.unpack_from("iIII", data, off)
                off += 16 + ln
                hits += 1 if mask & IN_CLOSE_NOWRITE else 0
                ended = ended or bool(mask & IN_IGNORED)
            if hits:
                with open(self.path, "a") as fh:
                    fh.write("x\n")
                self.n += 1


# @scenario SC-ai-contain-d185-c-keeps-changing-at-read
@pytest.mark.wpe_row_budget(steps_budget(REWRITTEN_FILE_STEPS))
def test_v11_a_file_rewritten_at_every_read_keeps_changing(tmp_path):
    """A writer that appends after every read the editor makes, with no clock: the review's reads
    now come around the diff, so one of them sees the append and the review says 'keeps changing'."""
    ws = tmp_path / "ws"
    _log_repo(ws)
    before = _head(ws, tmp_path)

    def steps(s, trace):
        _press_c(s)
        _end_of_commit(s, trace)

    w = _ReadWriter(ws / "log.txt")
    w.start()
    try:
        shown, trace = _session(tmp_path, ws, "printf 'b\\n' > log.txt && printf 'int x;\\n' > t.c && echo ok", steps)
    finally:
        w.finish()
    assert _head(ws, tmp_path) == before
    assert "log.txt keeps changing" in trace, trace[-800:]


# ---- F3: the real commit runs no hook, seen by what the commit line itself writes -----------------
# The markers are an entry in the real index (written by the commit line's index step) and a refused
# ref update: neither can be left by a hook that cannot write in the commit view, so a hook that ran
# there is seen, where a counter file under .git would never appear.
# Both hooks act only where GIT_WORK_TREE is exported, which is the commit line's own git: the
# hooks' copy of the commit (`git commit` with no work tree set) must run them and see no change.
INDEX_MARK = ("#!/bin/sh\n[ -n \"$GIT_WORK_TREE\" ] || exit 0\n[ -n \"$MARK_RAN\" ] && exit 0\n"
              "B=$(echo x | git hash-object -w --stdin) && MARK_RAN=1 git update-index --add --cacheinfo 100644,$B,ran-%s.txt\n"
              "exit 0\n")

REF_REFUSE = "#!/bin/sh\n[ -n \"$GIT_WORK_TREE\" ] && exit 1\nexit 0\n"


# @scenario SC-ai-contain-d185-c-no-hook-at-the-real-commit
def test_v13b_no_post_index_change_hook_at_the_index_write(tmp_path):
    """The marker is an entry in the real index, which the commit form writes.  Red when the user's
    configuration is given back to the index step (the hook runs and adds `ran-pic.txt`)."""
    ws = tmp_path / "ws"
    _hooks(ws, {"post-index-change": INDEX_MARK % "pic"})
    shown, trace = _run_c(tmp_path, ws, RUN_EDIT)
    assert _show(ws, tmp_path, "HEAD:t.c") == "int x;\n", trace[-300:]
    assert "ran-pic.txt" not in _out(ws, tmp_path, "ls-files"), "post-index-change ran at the real commit"


# @scenario SC-ai-contain-d185-c-no-ref-hook-at-the-real-commit
def test_v13c_a_refusing_reference_transaction_hook_does_not_run_at_the_real_commit(tmp_path):
    """A reference-transaction hook that exits 1 at the real repository would refuse the branch move.
    It is not run there, so the commit is made.  Red when the user's configuration is given back to
    the ref step."""
    ws = tmp_path / "ws"
    _hooks(ws, {"reference-transaction": REF_REFUSE})
    _git(ws, "config", "core.hooksPath", str(ws / ".husky"))     # absolute: the commit line works from the stage's tree
    shown, trace = _run_c(tmp_path, ws, RUN_EDIT)
    assert _show(ws, tmp_path, "HEAD:t.c") == "int x;\n", trace[-300:] + shown


# ---- F2: a clean filter that cannot run in the stage stops the commit ------------------------------
def _twin_commit(tmp_path, ws_src, rel, text, clean=None):
    """The same change made with `git add && git commit` in a clone (filter `up` run as @clean when given)."""
    twin = tmp_path / "twin"
    host_git.run(["clone", "-q", str(ws_src), str(twin)], check=True)
    if clean is not None:
        _git(twin, "config", "filter.up.clean", clean)
    (twin / rel).write_text(text)
    _git(twin, "add", rel)
    _git(twin, "commit", "-q", "-m", "AI-assisted change")
    return twin


def _filter_repo(ws, clean, driver="up"):
    """A repository whose *.dat go through the clean filter @driver, run as @clean (None: not configured)."""
    _repo(ws)
    (ws / ".gitattributes").write_text("*.dat filter=%s\n" % driver)
    (ws / "clean.sh").write_text("#!/bin/sh\ntr a-z A-Z\n")
    (ws / "clean.sh").chmod(0o755)
    _git(ws, "add", ".gitattributes", "clean.sh")
    _git(ws, "commit", "-q", "-m", "filter")
    if clean is not None:
        _git(ws, "config", "filter.%s.clean" % driver, clean)


# @scenario SC-ai-contain-d185-c-filter-required
@pytest.mark.wpe_row_budget(steps_budget(FILTER_STEPS))
def test_v4_a_clean_filter_that_cannot_run_in_the_stage_is_not_committed_unfiltered(tmp_path):
    """The filter is named by a path relative to the work tree, so it is not found from the stage.
    `git add` on the real tree stores 'ABC'; the commit must not store the unfiltered 'abc' and say
    'committed': it stops with git's own words and nothing is committed."""
    ws = tmp_path / "ws"
    _filter_repo(ws, "./clean.sh")
    before = _head(ws, tmp_path)
    seen = {}

    def steps(s, trace):
        _press_c(s)
        _end_of_commit(s, trace)
        s._drain(1.0)
        seen["screen"] = "\n".join(r.rstrip() for r in s.display(drain=0))

    shown, trace = _session(tmp_path, ws, "printf 'abc\\n' > a.dat && echo ok", steps)
    twin = _twin_commit(tmp_path, ws, "b.dat", "abc\n", "./clean.sh")
    assert _show(twin, tmp_path, "HEAD:b.dat") == "ABC\n"
    assert _head(ws, tmp_path) == before, "the commit holds %r" % _show(ws, tmp_path, "HEAD:a.dat")
    assert "not committed" in shown, shown
    assert "could not commit the changeset: the editor asked git to require your clean" in seen["screen"], seen["screen"]
    assert "fatal: cannot exec './clean.sh'" in seen["screen"], seen["screen"]


# @scenario SC-ai-contain-d185-c-filter-many-files
def test_v4c_many_files_under_one_working_filter_are_committed(tmp_path):
    """The guard adds one `-c` per configured driver, not per listed path: 300 files under a driver
    with a long name would put well over 128 KiB into git's configuration parameters and git could not
    start the filter.  Every file is committed filtered, as `git add` stores them."""
    ws = tmp_path / "ws"
    driver = "d" * 480
    _filter_repo(ws, str(ws / "clean.sh"), driver)
    cmd = "i=0; while [ $i -lt 300 ]; do printf 'abc\\n' > f$i.dat; i=$((i+1)); done; echo ok"
    shown, trace = _run_c(tmp_path, ws, cmd)
    assert _show(ws, tmp_path, "HEAD:f0.dat") == "ABC\n", trace[-600:] + shown
    assert _show(ws, tmp_path, "HEAD:f299.dat") == "ABC\n"


# @scenario SC-ai-contain-d185-c-filter-empty
def test_v4d_a_filter_with_an_empty_clean_command_is_no_filter(tmp_path):
    """An empty clean command is git's way to switch a filter off: `git add` stores the bytes and so
    does the commit; the editor must not require a filter git does not run."""
    ws = tmp_path / "ws"
    _filter_repo(ws, "")
    shown, trace = _run_c(tmp_path, ws, "printf 'abc\\n' > a.dat && echo ok")
    twin = _twin_commit(tmp_path, ws, "b.dat", "abc\n", "")
    assert _show(twin, tmp_path, "HEAD:b.dat") == "abc\n"
    assert _show(ws, tmp_path, "HEAD:a.dat") == "abc\n", trace[-600:] + shown


# @scenario SC-ai-contain-d185-c-filter-unconfigured
def test_v4b_a_filter_attribute_with_no_command_still_commits(tmp_path):
    """An attribute that names a driver nobody configured is no filter for git; the commit goes on."""
    ws = tmp_path / "ws"
    _filter_repo(ws, None)
    shown, trace = _run_c(tmp_path, ws, "printf 'abc\\n' > a.dat && echo ok")
    assert _show(ws, tmp_path, "HEAD:a.dat") == "abc\n", trace[-600:] + shown


# ---- F4: the index after `c` (a documented state, not a defect) -------------------------------------
# @scenario SC-ai-contain-d185-c-index-stat
def test_v3_the_index_after_c_has_no_stat_data_until_git_refreshes_it(tmp_path):
    """The commit line copies the commit's entries into the real index without hashing the files
    again, so they carry no stat data: `git diff-files --quiet` exits 1 right after `c` and exits 0
    after any command that refreshes the index (`git status`).  After `git add && git commit` it
    exits 0 at once.  The manual says so; this row holds the state so a change to it is seen."""
    ws = tmp_path / "ws"
    _repo(ws)
    shown, trace = _run_c(tmp_path, ws, RUN_EDIT)
    assert _show(ws, tmp_path, "HEAD:t.c") == "int x;\n", trace[-300:]
    home = tmp_path / "hosthome"
    rc_before = _host(ws, home, "diff-files", "--quiet")[0]
    assert _host(ws, home, "status", "--porcelain")[0] == 0
    rc_after = _host(ws, home, "diff-files", "--quiet")[0]
    twin = _twin_commit(tmp_path, ws, "t.c", "int x2;\n")
    assert _host(twin, home, "diff-files", "--quiet")[0] == 0
    assert (rc_before, rc_after) == (1, 0), "diff-files said %d before and %d after a refresh" % (rc_before, rc_after)
    assert _porcelain(ws, tmp_path) == ""


# ---- F6: ignored files and a repository with nothing committed ------------------------------------
def _ignoring_repo(ws, pattern):
    """A repository whose .gitignore holds @pattern."""
    _repo(ws)
    (ws / ".gitignore").write_text(pattern + "\n")
    _git(ws, "add", ".gitignore")
    _git(ws, "commit", "-q", "-m", "ignore")


def _flat(text):
    """The text with every run of white space as one space, for words Messages wrapped."""
    return " ".join(text.split())


# @scenario SC-ai-contain-d185-c-ignored-said
def test_v10b_a_new_ignored_folder_the_run_made_is_named_and_not_committed(tmp_path):
    """The run makes build/x.o, which .gitignore ignores: it is not a row and not in the commit, and
    the review says in one line that it was left out and names it."""
    ws = tmp_path / "ws"
    _ignoring_repo(ws, "build/")
    shown, trace = _run_c(tmp_path, ws, "mkdir -p build && printf 'obj\\n' > build/x.o && printf 'int x;\\n' > t.c && echo ok")
    assert "build/x.o" not in _out(ws, tmp_path, "ls-tree", "-r", "--name-only", "HEAD")
    assert "[AI] not listed, ignored by your .gitignore: build" in _flat(shown), shown


# @scenario SC-ai-contain-d185-c-ignored-said-empty
def test_v10_a_new_ignored_file_is_named_even_when_nothing_else_changed(tmp_path):
    """A run that only makes an ignored log lists no row; the empty review still names the file, so
    'nothing changed' is not read as 'the run did nothing'."""
    ws = tmp_path / "ws"
    _ignoring_repo(ws, "*.log")
    env, trace = _env(tmp_path, "printf 'x\\n' > run.log && echo ok")
    with WpeSession(str(ws), ORIG, filename="t.c", env_extra=env, cols=160, rows=40) as s:
        s.key(ALT.AI)
        s.key("g")
        s.key("run it")
        s.key("\r", delay=1.0)
        expect_trace(s, trace, "changeset empty", 60)
        s._drain(1.0)
        shown = _screen(s)
    assert "[AI] not listed, ignored by your .gitignore: run.log" in _flat(shown), shown


# @scenario SC-ai-contain-d185-c-ignored-existing
def test_v10_an_ignored_file_that_already_existed_is_not_committed(tmp_path):
    """An ignored file of the user's that the run rewrites is not listed and not committed.  Its
    bytes are not kept, and the review says so and names it."""
    ws = tmp_path / "ws"
    _ignoring_repo(ws, "*.log")
    (ws / "junk.log").write_text("old\n")
    shown, trace = _run_c(tmp_path, ws, "printf 'new\\n' > junk.log && printf 'int x;\\n' > t.c && echo ok")
    assert "was changed during the run and has no copy: junk.log" in _flat(shown), shown
    assert "junk.log:1:" not in shown, shown
    assert "junk.log" not in _out(ws, tmp_path, "ls-tree", "-r", "--name-only", "HEAD")


# @scenario SC-ai-contain-d185-c-first-commit-said
def test_v9_a_repository_with_nothing_committed_says_when_c_comes(tmp_path):
    """No head: the checkpoint is snapshot copies and the review offers no c.  The pane says the
    repository has no commit yet and that c comes after the first one, not that git failed."""
    ws = tmp_path / "ws"
    ws.mkdir()
    (tmp_path / "hosthome").mkdir()
    _git(ws, "init", "-q")
    (ws / "t.c").write_text(SEED)
    _git(ws, "add", "t.c")
    seen = {}

    def steps(s, trace):
        s._drain(1.0)
        seen["screen"] = _flat("\n".join(r.rstrip() for r in s.display(drain=0)))

    shown, trace = _session(tmp_path, ws, RUN_EDIT, steps)
    assert "checkpoint git" not in trace
    assert "c = commit" not in shown, shown
    assert "this repository has no commit yet" in seen["screen"], seen["screen"]
    assert "git could not save the workspace" not in seen["screen"]
    assert _host(ws, tmp_path / "hosthome", "rev-parse", "-q", "--verify", "HEAD")[0] != 0


# ---- Q2 for every kind of difference, and the commit line's parity with `git commit` --------------
def _sneak_same_size(ws):
    st = os.stat(ws / "t.c")
    (ws / "t.c").write_text("int y;\n")                      # the same 7 bytes as the run's "int x;\n"
    os.utime(ws / "t.c", ns=(st.st_atime_ns, st.st_mtime_ns))


def _sneak_mode(ws):
    os.chmod(ws / "t.c", 0o755)


def _sneak_link(ws):
    os.remove(ws / "l")
    os.symlink("elsewhere", ws / "l")


def _sneak_folder(ws):
    os.remove(ws / "t.c")
    os.mkdir(ws / "t.c")


def _sneak_undo_removal(ws):
    (ws / "u.c").write_text("int u;\n")


def _sneak_new_at_removed(ws):
    (ws / "u.c").write_text("int brand_new;\n")


RM_U = "rm u.c && printf 'int x;\\n' > t.c && echo ok"
KINDS = [
    ("same_size_same_mtime", RUN_EDIT, _sneak_same_size),
    ("mode_only", RUN_EDIT, _sneak_mode),
    ("link_retarget", "ln -s t.c l && printf 'int x;\\n' > t.c && echo ok", _sneak_link),
    ("file_to_folder", RUN_EDIT, _sneak_folder),
    ("removal_undone", RM_U, _sneak_undo_removal),
    ("new_file_at_removed_name", RM_U, _sneak_new_at_removed),
]


# @scenario SC-ai-contain-d185-c-each-difference
@pytest.mark.parametrize("name,command,sneak", KINDS, ids=[k[0] for k in KINDS])
def test_v2_each_kind_of_difference_is_refused(tmp_path, name, command, sneak):
    """A change made after the review, of each kind the identity covers, is refused at `c`."""
    ws = tmp_path / "ws"
    _hooks(ws, {})
    before = _head(ws, tmp_path)

    def steps(s, trace):
        sneak(ws)
        _press_c(s)
        _end_of_commit(s, trace)

    shown, trace = _session(tmp_path, ws, command, steps)
    assert _head(ws, tmp_path) == before, "HEAD moved: " + _out(ws, tmp_path, "log", "-1", "--stat")
    assert "changed after the review showed it" in _flat(shown), shown


FAKE_SSH = ("#!/bin/sh\n"
            "for a; do last=$a; done\n"
            "cat \"$last\" > /dev/null\n"
            "printf -- '-----BEGIN SSH SIGNATURE-----\\nZmFrZQ==\\n-----END SSH SIGNATURE-----\\n' > \"$last.sig\"\n")


# @scenario SC-ai-contain-d185-c-ssh-signed
def test_v5_ssh_signing_as_configured(tmp_path):
    """gpg.format=ssh with commit.gpgsign: the commit carries an SSH signature, as `git commit` makes."""
    ws = tmp_path / "ws"
    _repo(ws)
    (ws / "fakessh").write_text(FAKE_SSH)
    (ws / "fakessh").chmod(0o755)
    (ws / "key.pub").write_text("ssh-ed25519 AAAAC3NzaC1lZDI1NTE5AAAAIOMqqnkVzrm0SdG6UOoqKLsabgH5C9okWi0dh2l9GKJl t@t\n")
    _git(ws, "config", "gpg.format", "ssh")
    # the user's own program: the session's HOME is the workspace, and a program the repository names is asked about
    _git(ws, "config", "--file", str(ws / ".gitconfig"), "gpg.ssh.program", str(ws / "fakessh"))
    _git(ws, "config", "user.signingkey", str(ws / "key.pub"))
    _git(ws, "config", "commit.gpgsign", "true")
    shown, trace = _run_c(tmp_path, ws, RUN_EDIT)
    body = _out(ws, tmp_path, "cat-file", "commit", "HEAD")
    assert _show(ws, tmp_path, "HEAD:t.c") == "int x;\n", trace[-400:] + shown
    assert "BEGIN SSH SIGNATURE" in body, body


# @scenario SC-ai-contain-d185-c-commit-encoding
def test_v6_i18n_commit_encoding_header(tmp_path):
    """i18n.commitEncoding: the commit's header names it, as `git commit` writes."""
    ws = tmp_path / "ws"
    _repo(ws)
    _git(ws, "config", "i18n.commitEncoding", "ISO-8859-1")
    shown, trace = _run_c(tmp_path, ws, RUN_EDIT)
    assert "\nencoding ISO-8859-1\n" in _out(ws, tmp_path, "cat-file", "commit", "HEAD"), trace[-300:]


# @scenario SC-ai-contain-d185-c-cleanup-whitespace
def test_v7a_a_subject_that_starts_with_a_hash_is_kept(tmp_path):
    """`git commit -m '#42 fix'` keeps the line (cleanup `whitespace` for a message not edited)."""
    ws = tmp_path / "ws"
    _repo(ws)
    shown, trace = _run_c(tmp_path, ws, RUN_EDIT, message="#42 fix")
    assert _out(ws, tmp_path, "log", "-1", "--format=%s").strip() == "#42 fix", trace[-300:]


# @scenario SC-ai-contain-d185-c-cleanup-strip
@pytest.mark.wpe_row_budget(steps_budget(CLEANUP_STEPS))
def test_v7b_cleanup_strip_empties_a_comment_message_and_the_review_comes_back(tmp_path):
    """commit.cleanup=strip and the message '#only': git commit aborts on an empty message; the
    editor makes no commit and shows the review again."""
    ws = tmp_path / "ws"
    _repo(ws)
    _git(ws, "config", "commit.cleanup", "strip")
    before = _head(ws, tmp_path)

    def steps(s, trace):
        _press_c(s, "#only")
        _end_of_commit(s, trace)           # git refused the empty message in the copy: no box opens
        _review_again(s, trace, 2)       # and the review comes back, with its keys

    shown, trace = _session(tmp_path, ws, RUN_EDIT, steps)
    assert _head(ws, tmp_path) == before
    assert "not committed" in shown, shown
