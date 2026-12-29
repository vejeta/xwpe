"""harness_tmp.py -- the one owner of what the test harness makes outside a
row's own folder.

What a person gets from it: a session that is killed (SIGKILL, an out of
memory kill, a job cut) leaves nothing behind for long.  The next session of
the same user that starts in the same temporary folder removes what the dead
one left, so /tmp does not fill up with tool farms, runtime folders and
editor TMPDIRs, one batch per killed run.

How it works, in four sentences.  Each process has at most one "root" per
parent folder, a folder named xwpe-t-<pid>-<8 random> with a lock file of the
same name plus ".lock" beside it.  Everything the harness makes outside a
row's tmp_path (tool farm, tool home, editor TMPDIRs, runtime folders, module
scratch, script scratch) goes inside the root.  The process holds an flock on
the lock file for its whole life, and the kernel drops that lock when the
process ends, SIGKILL included.  Before a process makes its root in a parent
it sweeps the parent: a root whose lock is free belongs to a dead process
and is removed, link-safe, and nothing else is.

This module has no pytest import and no conftest hook, and imports nothing of
the harness, so a script, gui_owner and a row can all use it.  Every way of
getting a root goes through ProcessTmp's constructor, which makes the root
and sweeps at once, in the setup of a session and not in a row's body under
the row clock.

The names, the lock and the sweep rules here are the one contract of the
class "the harness owns what it makes in a temporary folder", written so any
language can keep it.  The C units (tests/testdir.h) join it after their own
evidence step.

Layers that look redundant and are not removed:
  - the sweep checks a lock file with lstat (regular, ours) before it opens
    it, and again with fstat on the handle it opened.  The second look is
    for a swap between the two calls, which no row can reach; the first look
    is pinned by the rows of a link, a FIFO and another user's file.
  - the open uses O_NOFOLLOW and O_NONBLOCK as well.  They are the same
    reason: a lock name swapped for a link or a FIFO after the lstat must
    neither be followed nor block the sweep.
A lock that is a link or a FIFO is therefore caught by two layers; the row
turns red when both are dropped, which is the honest mutation.

API (section 3.3 of the design):
    process()                    the process's ProcessTmp, made on first call
    folder(name, parent=None)    a new empty folder in the root
    temporary(name, parent=None) context manager: folder(), removed at the end
    remove_folder(path)          remove one folder this process made
    sweep(parent, maker_pid=None) remove the roots of dead processes
    ProcessTmp.group()           the o<N> subtree one Owner takes
"""
import atexit
import collections
import contextlib
import errno
import fcntl
import os
import random
import stat
import sys
import tempfile
import time

ROOT_PREFIX = "xwpe-t-"
LOCK_SUFFIX = ".lock"
RANDOM_NAME_CHARS = "abcdefghijklmnopqrstuvwxyz0123456789"
RANDOM_NAME_LENGTH = 8
ROOT_MODE = 0o700
LOCK_MODE = 0o600
# How many names a root may try before it gives up: each retry follows a
# collision or a sweeper that took the free lock first, both rare.
ROOT_ATTEMPTS_MAX = 100
# The path of a Unix socket must fit sun_path; this is the same limit
# tests/gui_owner.py checks when a compositor registers its socket.
SOCKET_PATH_MAX = 100
# The longest socket name below a runtime folder: weston's "wl-<pid>" with
# the widest pid Linux allows (7 digits), plus the slash before it.
RUNTIME_SOCKET_NAME_MAX = len("/wl-") + 7
# The folder a runtime folder goes to when the bulk root is too long for a
# socket path to fit below it.
SHORT_PARENT = "/tmp"
GROUP_PREFIX = "o"
RUNTIME_PREFIX = "rt"
PROC_SELF_FD = "/proc/self/fd"      # an open handle's own path, to change its mode (Linux)

# The folder the harness uses for its bulk, read once at import: a row that
# changes TMPDIR later does not move the root.
BULK_PARENT = tempfile.gettempdir()

Swept = collections.namedtuple("Swept", "removed busy failed")
Swept.__doc__ = """What one sweep did.  removed: the root paths it removed.  busy:
how many roots had a lock held by a live process (or by another sweeper that
was removing them).  failed: (path, reason) for every root it could not judge
or could not remove; those keep their lock file, so the next sweep tries
again."""


class HarnessTmpError(Exception):
    """A root cannot be made, or a folder is asked outside every root."""


def _lock_file(handle):
    """Take the exclusive lock of @handle without waiting.  The one place the
    lock is asked, so a row can stand in for a file system that fails or that
    emulates flock with record locks."""
    fcntl.flock(handle, fcntl.LOCK_EX | fcntl.LOCK_NB)


def _between_create_and_lock(lock_path):
    """Called after a lock file is created and before it is locked.  Does
    nothing; a row replaces it to be the sweeper that takes the lock in that
    gap (the moment the inode check of the maker exists for)."""


def _my_uid():
    """The user a sweep may remove for.  A function so a row can say another
    user owns an entry."""
    return os.geteuid()


def _is_regular(info):
    """True for a regular file: not a link, a FIFO, a folder."""
    return stat.S_ISREG(info.st_mode)


def _is_mine(info):
    """True when the entry belongs to the user the sweep runs for."""
    return info.st_uid == _my_uid()


def _same_file(first, second):
    """True when two stat results name the same file (device and inode)."""
    return first.st_dev == second.st_dev and first.st_ino == second.st_ino


def _is_busy_error(error):
    """True for the one flock failure that means another holder: the lock is
    taken.  Any other failure (ENOLCK, EOPNOTSUPP on a share without locking)
    means the lock cannot be judged, and is never read as free."""
    return error.errno in (errno.EWOULDBLOCK, errno.EAGAIN)


# ----------------------------------------------------------------------
# Removal that never follows a link
# ----------------------------------------------------------------------

def _remove_folder_or_link(path):
    """Remove one entry os.walk listed as a folder: a link to a folder (an
    overlay copy of a repository, a tool's output) is unlinked and never
    followed, a real folder was emptied already and is removed."""
    if os.path.islink(path):
        os.unlink(path)
    else:
        os.rmdir(path)


def _remove_tree(path):
    """Remove one folder this process made, by its exact path.  A folder that
    is already gone has nothing left to remove; a link is unlinked and never
    followed."""
    if not os.path.lexists(path):
        return
    if os.path.islink(path):
        os.unlink(path)
        return
    for top, dirs, files in os.walk(path, topdown=False):
        for name in files:
            os.unlink(os.path.join(top, name))
        for name in dirs:
            _remove_folder_or_link(os.path.join(top, name))
    os.rmdir(path)


def _chmod_real_folder_by_parent(folder):
    """_chmod_real_folder for a system where an O_PATH handle has no path
    (no O_PATH, or no /proc): the folder is reached
    as an entry of its parent's open handle, never by a path that a link could
    redirect.  A link is refused by the look (lstat) and again by the change
    (follow_symlinks=False, refused where the system cannot do it without
    following).  False when it is not a folder or cannot be changed."""
    parent, name = os.path.split(os.path.abspath(folder))
    if not name:
        return False
    try:
        parent_handle = os.open(parent, os.O_RDONLY | os.O_DIRECTORY)
    except OSError:
        return False
    try:
        mode = os.stat(name, dir_fd=parent_handle, follow_symlinks=False).st_mode
        if not stat.S_ISDIR(mode):
            return False
        os.chmod(name, mode | stat.S_IRWXU, dir_fd=parent_handle, follow_symlinks=False)
    except (OSError, NotImplementedError):
        return False
    finally:
        os.close(parent_handle)
    return True


def _o_path_handles_have_a_path():
    """True where an O_PATH handle can be named by a path to change its mode:
    O_PATH and /proc/self/fd both exist (Linux).  FreeBSD has O_PATH and no
    /proc, OpenBSD has neither, so both need the route through the parent."""
    return hasattr(os, "O_PATH") and os.path.isdir(PROC_SELF_FD)


def _chmod_real_folder(folder):
    """Give the user the bits on @folder when it is a folder, never when it is
    a link, so the sweep can empty what a killed session left read-only.
    Where an O_PATH handle has a path, the folder is opened with O_PATH and
    O_NOFOLLOW (a link is refused) and the mode is set through that handle,
    so a link put in its place after the check leads nowhere.  Elsewhere the
    change goes through the parent's handle.  False when it is not a folder
    or cannot be changed."""
    if not _o_path_handles_have_a_path():
        return _chmod_real_folder_by_parent(folder)
    o_path = os.O_PATH
    flags = o_path | os.O_DIRECTORY | os.O_NOFOLLOW
    try:
        handle = os.open(folder, flags)
    except OSError:
        return False
    try:
        mode = os.fstat(handle).st_mode
        os.chmod("%s/%d" % (PROC_SELF_FD, handle), mode | stat.S_IRWXU)
    except OSError:
        return False
    finally:
        os.close(handle)
    return True


def _give_owner_bits(folder):
    """Give the user the bits on every folder below @folder, itself included.

    An ended editor's tools may leave read-only folders; neither can be
    listed nor emptied until the owner has its bits.  A link, at the top or
    below, is never followed: its target is not ours to change."""
    if not _chmod_real_folder(folder):
        return
    try:
        entries = list(os.scandir(folder))
    except OSError:
        return
    for entry in entries:
        if entry.is_dir(follow_symlinks=False):
            _give_owner_bits(entry.path)


def _remove_tree_forced(path):
    """Remove a folder this process made, by its exact path, also what holds
    folders with no permission bits.  A folder that is gone has nothing to
    remove."""
    if not os.path.lexists(path):
        return
    _give_owner_bits(path)
    _remove_tree(path)


# ----------------------------------------------------------------------
# Making a root
# ----------------------------------------------------------------------

# The (device, inode) of every lock file this process holds: the sweep never
# opens one, because on a file system that emulates flock with record locks a
# close of a second handle drops the process's own lock.
_OWN_LOCKS = set()


def _random_name(pid):
    """A root name: the prefix, the maker's pid, 8 random characters."""
    chooser = random.SystemRandom()
    suffix = "".join(chooser.choice(RANDOM_NAME_CHARS)
                     for _ in range(RANDOM_NAME_LENGTH))
    return "%s%d-%s" % (ROOT_PREFIX, pid, suffix)


def _lock_text(pid):
    """What the lock file says for a person reading ls and cat: the pid, the
    start time and the program.  No decision reads it; the lock decides."""
    started = time.strftime("%Y-%m-%dT%H:%M:%S")
    return "pid %d\nstarted %s\nargv0 %s\n" % (pid, started, sys.argv[0] if sys.argv else "")


def _fail_making(parent, error):
    """Raise the hard error of a root that cannot be made in @parent.  A
    session cannot keep its invariant there, and never falls back to an
    unlocked root."""
    raise HarnessTmpError("cannot make a locked root in %s: %s (errno %s)"
                          % (parent, os.strerror(error.errno or 0), error.errno))


def _open_new_lock(parent, lock_path):
    """Create the lock file of a new root, exclusively and without following
    a link.  The handle, or None when the name is taken (try another)."""
    flags = os.O_RDWR | os.O_CREAT | os.O_EXCL | os.O_NOFOLLOW | os.O_CLOEXEC
    try:
        return os.open(lock_path, flags, LOCK_MODE)
    except FileExistsError:
        return None
    except OSError as error:
        _fail_making(parent, error)


def _lock_new_root(parent, lock_path, handle):
    """Take the lock of a new root's file.  True when held, False when
    someone else holds it (the handle is closed; try another name).  Any
    other error is a hard error: the file system cannot keep the invariant,
    so the lock file is abandoned and the parent and errno are named."""
    try:
        _lock_file(handle)
    except OSError as error:
        if _is_busy_error(error):
            os.close(handle)
            return False
        _abandon_lock(lock_path, handle)
        _fail_making(parent, error)
    return True


def _still_names_handle(lock_path, handle):
    """True when @lock_path still names the file @handle has open.  A sweeper
    may have taken the free lock between create and lock and unlinked the
    file; a lock on an unlinked file protects nothing."""
    try:
        return _same_file(os.lstat(lock_path), os.fstat(handle))
    except OSError:
        return False


def _abandon_lock(lock_path, handle):
    """Give up a lock file the maker created: close it and unlink it."""
    os.close(handle)
    with contextlib.suppress(OSError):
        os.unlink(lock_path)


def _make_root_folder(parent, root_path, lock_path, handle):
    """Make the folder beside a held lock.  False when the name is taken by
    something else (a leftover folder with no lock): the lock is abandoned
    and the maker tries another name.  The leftover stays, the sweep rule
    leaves a prefix folder with no lock alone."""
    try:
        os.mkdir(root_path, ROOT_MODE)
    except FileExistsError:
        _abandon_lock(lock_path, handle)
        return False
    except OSError as error:
        _abandon_lock(lock_path, handle)
        _fail_making(parent, error)
    return True


class _Root(object):
    """One locked root: its folder, its lock file, the open handle that holds
    the lock until the process ends."""

    def __init__(self, parent, path, lock_path, handle):
        self.parent = parent
        self.path = path
        self.lock_path = lock_path
        self.handle = handle
        self.lock_id = _file_id(os.fstat(handle))

    def remove(self):
        """Remove the folder, then the lock file, then release the lock.  The
        lock goes last so a sweeper never sees a free lock beside a root
        that is half removed."""
        _remove_tree_forced(self.path)
        with contextlib.suppress(OSError):
            os.unlink(self.lock_path)
        _OWN_LOCKS.discard(self.lock_id)
        with contextlib.suppress(OSError):
            os.close(self.handle)

    def contains(self, path):
        """True when @path is the root or below it, by its text (no link is
        followed)."""
        base = os.path.abspath(self.path)
        target = os.path.abspath(path)
        return target == base or target.startswith(base + os.sep)


def _file_id(info):
    """The (device, inode) pair that names a file."""
    return (info.st_dev, info.st_ino)


def make_root(parent):
    """Make a locked root in @parent and return it.  The order matters: lock
    file created, locked, checked to be the file the path still names, and
    only then the folder, so no root ever exists without a held lock.  The
    only state a kill can leave is a lock file with no folder, which the
    sweep removes too."""
    pid = os.getpid()
    for _ in range(ROOT_ATTEMPTS_MAX):
        name = _random_name(pid)
        root_path = os.path.join(parent, name)
        lock_path = root_path + LOCK_SUFFIX
        handle = _open_new_lock(parent, lock_path)
        if handle is None:
            continue
        _between_create_and_lock(lock_path)
        if not _lock_new_root(parent, lock_path, handle):
            continue
        if not _still_names_handle(lock_path, handle):
            os.close(handle)
            continue
        if not _make_root_folder(parent, root_path, lock_path, handle):
            continue
        os.write(handle, _lock_text(pid).encode("utf-8", "replace"))
        root = _Root(parent, root_path, lock_path, handle)
        _OWN_LOCKS.add(root.lock_id)
        return root
    raise HarnessTmpError("no free root name in %s after %d attempts"
                          % (parent, ROOT_ATTEMPTS_MAX))


# ----------------------------------------------------------------------
# The sweep
# ----------------------------------------------------------------------

def _lock_names(parent, maker_pid):
    """The lock file names of @parent that are this harness's, sorted; only
    those of @maker_pid when it is given.  A parent that is not there has
    none."""
    try:
        names = os.listdir(parent)
    except OSError:
        return []
    prefix = ROOT_PREFIX
    if maker_pid is not None:
        prefix = "%s%d-" % (ROOT_PREFIX, maker_pid)
    return sorted(name for name in names
                  if name.startswith(prefix) and name.endswith(LOCK_SUFFIX))


def _open_for_sweep(lock_path):
    """Open a lock file to judge it, or None when it is not a regular file of
    ours, is this process's own lock, or vanished.  The own lock is never
    opened (see _OWN_LOCKS).  O_NOFOLLOW and O_NONBLOCK keep a name swapped
    for a link or a FIFO from being followed or from blocking."""
    try:
        before = os.lstat(lock_path)
    except OSError:
        return None
    if not _is_regular(before) or not _is_mine(before):
        return None
    if _file_id(before) in _OWN_LOCKS:
        return None
    flags = os.O_RDONLY | os.O_NOFOLLOW | os.O_CLOEXEC | os.O_NONBLOCK
    try:
        handle = os.open(lock_path, flags)
    except OSError:
        return None
    after = os.fstat(handle)
    if not _is_regular(after) or not _is_mine(after):
        os.close(handle)
        return None
    return handle


def _remove_dead_folder(root_path):
    """Remove the folder of a dead root.  A missing folder is fine (the maker
    was killed between lock and mkdir), a link is unlinked and never followed,
    a real folder of ours is removed with the forced, link-safe removal.
    Anything else at the name is not ours to remove: an error."""
    try:
        info = os.lstat(root_path)
    except FileNotFoundError:
        return
    if stat.S_ISLNK(info.st_mode):
        os.unlink(root_path)
        return
    if stat.S_ISDIR(info.st_mode) and _is_mine(info):
        _remove_tree_forced(root_path)
        return
    raise OSError(errno.ENOTDIR, "not a folder of this user", root_path)


def _sweep_one(parent, name, removed, failed):
    """Judge and remove one dead root.  Returns "busy" when a live process
    (or another sweeper) holds the lock, "skipped" when the entry is not a
    lock file of ours, else "done" after it recorded the result in
    @removed or @failed."""
    lock_path = os.path.join(parent, name)
    handle = _open_for_sweep(lock_path)
    if handle is None:
        return "skipped"
    try:
        try:
            _lock_file(handle)
        except OSError as error:
            if _is_busy_error(error):
                return "busy"
            failed.append((lock_path, "cannot judge the lock: errno %s" % error.errno))
            return "done"
        try:
            if not _same_file(os.lstat(lock_path), os.fstat(handle)):
                return "skipped"
        except OSError:
            return "skipped"
        root_path = lock_path[:-len(LOCK_SUFFIX)]
        try:
            _remove_dead_folder(root_path)
        except OSError as error:
            failed.append((root_path, "cannot remove: %s" % error))
            return "done"
        with contextlib.suppress(OSError):
            os.unlink(lock_path)
        removed.append(root_path)
        return "done"
    finally:
        os.close(handle)


def sweep(parent, maker_pid=None):
    """Remove the roots of dead processes of this user in @parent.

    Used when a session starts, so what a killed session left is gone before
    the new one adds its own.  A root is dead when its lock is free; a root
    whose lock is held is a live session's and stays (counted as busy).  A
    prefix folder with no lock file, another user's entry, a link, a name
    without the prefix and this process's own roots are never touched.  With
    @maker_pid only the roots made by that pid are judged, which is what a row
    that ended a nested session uses to clean its own roots and no more.
    Returns Swept(removed, busy, failed)."""
    removed = []
    failed = []
    busy = 0
    for name in _lock_names(parent, maker_pid):
        if _sweep_one(parent, name, removed, failed) == "busy":
            busy += 1
    return Swept(removed, busy, failed)


# ----------------------------------------------------------------------
# What the processes of one user share
# ----------------------------------------------------------------------

SHARED_PREFIX = "xwpe-s-"
SHARED_NEW = ".new-"                    # a folder being made: never taken for a whole one
SHARED_MODE = 0o700


def _open_shared_lock(lock_path):
    """Open (or make) the lock file of a shared folder, or None when the name
    is not a regular file of this user: a link there is not followed."""
    flags = os.O_RDWR | os.O_CREAT | os.O_NOFOLLOW | os.O_CLOEXEC | os.O_NONBLOCK
    try:
        handle = os.open(lock_path, flags, LOCK_MODE)
    except OSError:
        return None
    info = os.fstat(handle)
    if not _is_regular(info) or not _is_mine(info):
        os.close(handle)
        return None
    return handle


def _hold_shared_lock(lock_path):
    """A handle that holds the shared lock of @lock_path, or None.  The last
    user may remove the file between the open and the lock: then again."""
    for _ in range(ROOT_ATTEMPTS_MAX):
        handle = _open_shared_lock(lock_path)
        if handle is None:
            return None
        try:
            fcntl.flock(handle, fcntl.LOCK_SH)
        except OSError:
            os.close(handle)
            return None
        if _still_names_handle(lock_path, handle):
            return handle
        os.close(handle)
    return None


def _nobody_else_holds(lock_path, handle):
    """True when @handle now holds the only lock of @lock_path."""
    try:
        _lock_file(handle)
    except OSError:
        return False
    return _still_names_handle(lock_path, handle)


def _remove_shared(path):
    """Remove the shared folder @path and what was left half made beside it;
    the caller holds the only lock."""
    parent, name = os.path.split(path)
    for found in os.listdir(parent):
        if found == name or found.startswith(name + SHARED_NEW):
            _remove_dead_folder(os.path.join(parent, found))


def _drop_if_unused(path, handle):
    """Close @handle, and before that remove @path and its lock file when no
    other process holds it."""
    lock_path = path + LOCK_SUFFIX
    try:
        if _nobody_else_holds(lock_path, handle):
            _remove_shared(path)
            os.unlink(lock_path)
    except OSError:
        pass                    # kept: the next user checks it, or sweeps it
    finally:
        os.close(handle)


def _sweep_shared(parent, kind_prefix, keep):
    """Remove this user's shared folders of one kind that no process uses (a
    killed session's, of a list that has changed since)."""
    for name in os.listdir(parent):
        path = os.path.join(parent, name[:-len(LOCK_SUFFIX)])
        if not name.startswith(kind_prefix) or not name.endswith(LOCK_SUFFIX) or path == keep:
            continue
        handle = _open_shared_lock(path + LOCK_SUFFIX)
        if handle is not None:
            _drop_if_unused(path, handle)


def _make_shared(path, fill):
    """Make @path whole: @fill writes into a folder of its own name, which is
    then renamed into place.  Of two that make it at once, one wins."""
    made = tempfile.mkdtemp(prefix=os.path.basename(path) + SHARED_NEW, dir=os.path.dirname(path))
    try:
        fill(made)
        os.rename(made, path)
    except OSError:
        if not os.path.isdir(path):
            raise
    finally:
        if os.path.lexists(made):
            _remove_tree_forced(made)


def _is_private_folder(path):
    """True when @path is a folder (no link) of this user that nobody else can
    write into."""
    try:
        info = os.lstat(path)
    except OSError:
        return False
    return stat.S_ISDIR(info.st_mode) and _is_mine(info) and not info.st_mode & 0o022


class Shared(object):
    """A folder several processes of one user read, held by this one until
    close(); the last holder removes it."""

    def __init__(self, path, handle):
        self.path = path
        self._handle = handle
        self._pid = os.getpid()

    def close(self):
        """Give the folder up.  A forked child leaves its parent's hold alone.
        A process that ends without this keeps nothing held: the kernel drops
        the lock, and the next user takes the folder over or sweeps it."""
        if self._handle is None or os.getpid() != self._pid:
            return
        handle, self._handle = self._handle, None
        _drop_if_unused(self.path, handle)


def shared(kind, content, fill, is_whole, parent=None):
    """The folder of @kind for the list @content (a digest), made once for all
    processes of this user in @parent and held by the caller.

    @fill(folder) writes it; @is_whole(folder) says whether it holds exactly
    what it must.  A folder that does not is made again when nobody else uses
    it.  Returns a Shared, or None when no folder here can be trusted (another
    user's, a link, writable by others, damaged and in use): the caller then
    makes a private one."""
    parent = parent or BULK_PARENT
    prefix = "%s%d-%s-" % (SHARED_PREFIX, _my_uid(), kind)
    path = os.path.join(parent, prefix + content)
    lock_path = path + LOCK_SUFFIX
    handle = _hold_shared_lock(lock_path)
    if handle is None:
        return None
    try:
        _sweep_shared(parent, prefix, path)
        if os.path.lexists(path) and not (_is_private_folder(path) and is_whole(path)):
            if not _is_private_folder(path) or not _nobody_else_holds(lock_path, handle):
                os.close(handle)
                return None
            _remove_shared(path)
            fcntl.flock(handle, fcntl.LOCK_SH)
        if not os.path.lexists(path):
            _make_shared(path, fill)
        if _is_private_folder(path) and is_whole(path):
            return Shared(path, handle)
    except OSError:
        pass
    os.close(handle)
    return None


# ----------------------------------------------------------------------
# What one process holds
# ----------------------------------------------------------------------

def _remove_children_then_folder(path):
    """Remove each child of @path on its own, then @path.  A child that
    cannot be removed (a stuck farm entry) does not keep its siblings (the
    tool home, the editors' TMPDIRs) in place until the process ends.  The
    first error is raised after every child was tried."""
    first = None
    try:
        names = sorted(os.listdir(path))
    except FileNotFoundError:
        return
    for name in names:
        try:
            _remove_tree_forced(os.path.join(path, name))
        except OSError as error:
            first = first or error
    try:
        os.rmdir(path)
    except OSError as error:
        first = first or error
    if first is not None:
        raise first


class Group(object):
    """The o<N> subtree one Owner takes in the roots of its process.  What an
    Owner makes (farm, tool home, editor TMPDIRs, runtime folders) is in one
    place that one call removes, and a failure to remove one part does not
    stop the others."""

    def __init__(self, process_tmp, number):
        self._process = process_tmp
        self.name = "%s%d" % (GROUP_PREFIX, number)
        self._runtime_count = 0
        self._numbered = {}
        self._subtrees = []

    def _subtree(self, root):
        """The group's folder in @root, made on first use."""
        path = os.path.join(root.path, self.name)
        if path not in self._subtrees:
            os.mkdir(path, ROOT_MODE)
            self._subtrees.append(path)
        return path

    def folder(self, name):
        """A new empty <root>/o<N>/<name>, made.  One name is made once."""
        path = os.path.join(self._subtree(self._process.bulk_root()), name)
        os.mkdir(path, ROOT_MODE)
        return path

    def numbered(self, name):
        """A new <root>/o<N>/<name>/<n>, a new one each call, for the editor
        TMPDIRs: the first call makes <name> itself."""
        base = os.path.join(self._subtree(self._process.bulk_root()), name)
        count = self._numbered.get(name, 0) + 1
        if count == 1:
            os.mkdir(base, ROOT_MODE)
        self._numbered[name] = count
        path = os.path.join(base, str(count))
        os.mkdir(path, ROOT_MODE)
        return path

    def short_folder(self, name):
        """A new <root>/o<N>/<name><k> whose path leaves room for a
        compositor's socket name below it.  In the bulk root when that fits,
        else in the short root (/tmp) so a long TMPDIR does not break a
        socket path."""
        self._runtime_count += 1
        leaf = "%s%d" % (name, self._runtime_count)
        root = self._process.root_for_runtime(self.name, leaf)
        path = os.path.join(self._subtree(root), leaf)
        os.mkdir(path, ROOT_MODE)
        return path

    def remove_folder(self, path):
        """Remove one folder of this group, by its exact path.  Refused for a
        path outside the group."""
        if not any(path == sub or path.startswith(sub + os.sep)
                   for sub in self._subtrees):
            raise HarnessTmpError("%s is not in group %s" % (path, self.name))
        _remove_tree_forced(path)

    def remove(self):
        """Remove the whole group, in every root it has a subtree in.  Goes
        on after a failure so one stuck part leaves the others removed, then
        raises the first error."""
        first = None
        for path in self._subtrees:
            try:
                _remove_children_then_folder(path)
            except OSError as error:
                first = first or error
        self._subtrees = []
        if first is not None:
            raise first


class ProcessTmp(object):
    """The roots of one process.  Made once, early (an Owner's constructor,
    a script's start), so the sweep and the root's removal at exit are in
    place before anything else the process registers: atexit runs last in,
    first out, and the root must be removed after the Owner's own end."""

    def __init__(self, bulk_parent=None, short_parent=None):
        self._pid = os.getpid()
        self._bulk_parent = bulk_parent or BULK_PARENT
        self._short_parent = short_parent or SHORT_PARENT
        self._roots = {}
        self._groups = 0
        self._named = 0
        self._swept = set()
        # What each sweep of this process did, for the notice a session
        # writes about a root it could not remove.
        self.sweeps = []
        self._sweep_parent(self._bulk_parent)
        self._sweep_parent(self._short_parent)
        self._roots[self._bulk_parent] = make_root(self._bulk_parent)
        atexit.register(self.remove_at_exit)

    def _sweep_parent(self, parent):
        """Sweep @parent once in this process."""
        if parent in self._swept:
            return
        self._swept.add(parent)
        self.sweeps.append(sweep(parent))

    def root_in(self, parent):
        """The root of this process in @parent, made (after a sweep of it)
        on first use."""
        if parent not in self._roots:
            self._sweep_parent(parent)
            self._roots[parent] = make_root(parent)
        return self._roots[parent]

    def root_paths(self):
        """The folders of every root this process holds now."""
        return [root.path for root in self._roots.values()]

    def bulk_root(self):
        """The root the bulk goes in (TMPDIR as it was at import)."""
        return self._roots[self._bulk_parent]

    def root_for_runtime(self, group_name, leaf):
        """The root a runtime folder goes in: the bulk root when a socket path
        fits below it, else the short root.  Computed from the real path of
        this folder, not from constants alone."""
        bulk = self.bulk_root()
        below = len("/%s/%s/" % (group_name, leaf)) + RUNTIME_SOCKET_NAME_MAX
        if len(bulk.path) + below < SOCKET_PATH_MAX:
            return bulk
        return self.root_in(self._short_parent)

    def group(self):
        """A new Group: the o<N> subtree one Owner takes."""
        self._groups += 1
        return Group(self, self._groups)

    def folder(self, name, parent=None):
        """A new empty <root>/<name>-<n>, in the bulk root or in the root of
        the named @parent; removed with its root."""
        if os.sep in name:
            raise HarnessTmpError("a folder name has no slash: %s" % name)
        root = self.bulk_root() if parent is None else self.root_in(parent)
        self._named += 1
        path = os.path.join(root.path, "%s-%d" % (name, self._named))
        os.mkdir(path, ROOT_MODE)
        return path

    def remove_folder(self, path):
        """Remove one folder this process made, by its exact path.  Refused
        for a path outside every root of this process."""
        if not any(root.contains(path) for root in self._roots.values()):
            raise HarnessTmpError("%s is not inside a root of this process" % path)
        _remove_tree_forced(path)

    def remove(self):
        """Remove every root of this process, the folders first and the locks
        last.  Goes on after a failure and raises the first."""
        first = None
        for parent in list(self._roots):
            try:
                self._roots[parent].remove()
            except OSError as error:
                first = first or error
            del self._roots[parent]
        if first is not None:
            raise first

    def remove_at_exit(self):
        """The atexit step: remove the roots, but only in the process that
        made them, so a forked child that exits leaves its parent's root."""
        if os.getpid() != self._pid:
            return
        with contextlib.suppress(OSError):
            self.remove()


_PROCESS = None


def process():
    """The process's ProcessTmp, made on first call."""
    global _PROCESS
    if _PROCESS is None:
        _PROCESS = ProcessTmp()
    return _PROCESS


def folder(name, parent=None):
    """A new empty folder in this process's root (or in its root in the named
    @parent), removed with the root."""
    return process().folder(name, parent)


@contextlib.contextmanager
def temporary(name, parent=None):
    """A folder for the length of a with block: made as folder() does and
    removed at the end, also when the block raises."""
    path = folder(name, parent)
    try:
        yield path
    finally:
        remove_folder(path)


def remove_folder(path):
    """Remove one folder this process made, by its exact path."""
    process().remove_folder(path)
