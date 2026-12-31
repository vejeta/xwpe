/* we_contain_lock.c -- Landlock and seccomp, the second layer of a sandbox.
 *
 * See we_contain_lock.h.  Linux only; on any other system every function says
 * "none" and applies nothing, and the editor's report says so.
 *
 * Landlock handles every right the kernel's ABI has and grants back only the
 * places of the profile; a right the kernel lacks is simply not handled, and
 * is named in the result (an older kernel loses only what its ABI lacks).
 * seccomp refuses, with an error the program can degrade on, the calls that
 * undo that, and kills a process that uses a system call number of another
 * architecture (the 32-bit table of a 64-bit kernel, the x32 table), which no
 * rule written for the native numbers would catch.
 */
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>

#include "we_contain_lock.h"
#include "we_path.h"          /* the size of a path: a macro, nothing of it is linked */
#include "we_pin.h"           /* how a place is opened without following a link the user could have made */
#include "we_platform.h"      /* owns the headers of the system calls, and whether the system has them */

/* ---- the text the helper builds ------------------------------------------------- */

/* The helper is plain C and the system only: it cannot link the editor's owner of
   formatted text.  What it builds (a name for a target, a line of the probe) is
   built here by one small builder that never writes past the storage and says
   when a text did not fit, so no call site counts bytes. */
typedef struct LockText {
 char *out;
 size_t cap;
 size_t used;
 int cut;                    /* something did not fit: the text is empty */
} LockText;

#define LOCK_TEXT_DIGITS 24  /* room for any integer and its sign */

/** lock_text_start - Begin building a text in @out of @cap bytes. */
static void lock_text_start(LockText *t, char *out, size_t cap)
{
 t->out = out;
 t->cap = cap;
 t->used = 0;
 t->cut = 0;
 if (cap)
  out[0] = '\0';
}

/** lock_text_add - Append @s, or mark the text cut when it does not fit whole. */
static void lock_text_add(LockText *t, const char *s)
{
 size_t n = strlen(s);

 if (t->cut || t->used + n + 1 > t->cap) {
  t->cut = 1;
  return;
 }
 memcpy(t->out + t->used, s, n + 1);
 t->used += n;
}

/** lock_text_int - Append the decimal text of @v. */
static void lock_text_int(LockText *t, long v)
{
 char digits[LOCK_TEXT_DIGITS];
 size_t at = sizeof digits - 1;
 unsigned long u = v < 0 ? 0UL - (unsigned long)v : (unsigned long)v;

 digits[at] = '\0';
 do {
  digits[--at] = (char)('0' + u % 10);
  u /= 10;
 } while (u && at > 1);
 if (v < 0)
  digits[--at] = '-';
 lock_text_add(t, digits + at);
}

/** lock_text_end - End the text.  Return: 0, or -1 when something did not fit (the text is then empty). */
static int lock_text_end(LockText *t)
{
 if (t->cut && t->cap)
  t->out[0] = '\0';
 return t->cut ? -1 : 0;
}

/** lock_name_make - Make "@dir/@leaf@tag@tail" in @out (@tag NULL for none).  Return: 0, or -1 when it does not fit. */
static int lock_name_make(char *out, size_t cap, const char *dir, const char *leaf, const char *tag, const char *tail)
{
 LockText t;

 lock_text_start(&t, out, cap);
 lock_text_add(&t, dir);
 lock_text_add(&t, "/");
 lock_text_add(&t, leaf);
 if (tag)
  lock_text_add(&t, tag);
 lock_text_add(&t, tail);
 return lock_text_end(&t);
}

#if WPE_HAS_LOCK_SYSCALLS

#include <limits.h>
#include <stddef.h>
#include <netinet/in.h>
#ifdef HAVE_SYS_RANDOM_H
# include <sys/random.h>     /* getentropy: the canaries' random tag */
#endif
#include <sys/ipc.h>
#include <sys/shm.h>
#include <sys/socket.h>
#include <sys/uio.h>
#include <sys/un.h>
#include <sched.h>

/* ---- Landlock, spelled here and nowhere else ------------------------------ */

#ifndef __NR_landlock_create_ruleset
#define __NR_landlock_create_ruleset 444
#define __NR_landlock_add_rule 445
#define __NR_landlock_restrict_self 446
#endif

#define LOCK_CREATE_VERSION   (1U << 0)
#define LOCK_RULE_PATH_BENEATH 1

#define LOCK_FS_EXECUTE       (1ULL << 0)
#define LOCK_FS_WRITE_FILE    (1ULL << 1)
#define LOCK_FS_READ_FILE     (1ULL << 2)
#define LOCK_FS_READ_DIR      (1ULL << 3)
#define LOCK_FS_BASE_MASK     ((1ULL << 13) - 1)       /* ABI 1: bits 0..12 */
#define LOCK_FS_REFER         (1ULL << 13)             /* ABI 2 */
#define LOCK_FS_TRUNCATE      (1ULL << 14)             /* ABI 3 */
#define LOCK_FS_IOCTL_DEV     (1ULL << 15)             /* ABI 5 */
#define LOCK_FS_RESOLVE_UNIX  (1ULL << 16)             /* ABI 9 */
#define LOCK_NET_BIND_TCP     (1ULL << 0)              /* ABI 4 */
#define LOCK_NET_CONNECT_TCP  (1ULL << 1)
#define LOCK_NET_BIND_UDP     (1ULL << 2)              /* ABI 10 */
#define LOCK_NET_CONNECT_UDP  (1ULL << 3)
#define LOCK_SCOPE_ABSTRACT   (1ULL << 0)              /* ABI 6 */
#define LOCK_SCOPE_SIGNAL     (1ULL << 1)

/* What a file (not a folder) may be given: the rights that name a file. */
#define LOCK_FS_FILE_RIGHTS   (LOCK_FS_EXECUTE | LOCK_FS_WRITE_FILE | LOCK_FS_READ_FILE | \
                               LOCK_FS_TRUNCATE | LOCK_FS_IOCTL_DEV)
/* The rights that make a socket or reach one through a file name. */
#define LOCK_FS_MAKE_SOCK     (1ULL << 9)
#define LOCK_FS_SOCKET_RIGHTS (LOCK_FS_RESOLVE_UNIX | LOCK_FS_MAKE_SOCK)
/* What a place the command only reads is given. */
#define LOCK_FS_READ_RIGHTS   (LOCK_FS_EXECUTE | LOCK_FS_READ_FILE | LOCK_FS_READ_DIR)

/* The kernel reads as much of this as it knows and needs the rest to be zero,
   so one struct serves every ABI. */
struct lock_ruleset_attr {
 uint64_t handled_access_fs;
 uint64_t handled_access_net;
 uint64_t scoped;
};

struct lock_path_attr {
 uint64_t allowed_access;
 int32_t parent_fd;
} __attribute__((packed));

/** lock_sys_create - landlock_create_ruleset(2). */
static int lock_sys_create(const struct lock_ruleset_attr *attr, size_t size, unsigned flags)
{
 return (int)syscall(__NR_landlock_create_ruleset, attr, size, flags);
}

/** lock_sys_add - landlock_add_rule(2) for a path. */
static int lock_sys_add(int ruleset, const struct lock_path_attr *attr)
{
 return (int)syscall(__NR_landlock_add_rule, ruleset, LOCK_RULE_PATH_BENEATH, attr, 0);
}

/** lock_sys_restrict - landlock_restrict_self(2). */
static int lock_sys_restrict(int ruleset)
{
 return (int)syscall(__NR_landlock_restrict_self, ruleset, 0);
}

/**
 * wpe_lock_kernel_abi - Ask the kernel which Landlock version it has.
 * Return: the version (1 and up), or 0 when Landlock is not there (the kernel
 * is old, or the module is not enabled).
 */
int wpe_lock_kernel_abi(void)
{
 int abi = lock_sys_create(NULL, 0, LOCK_CREATE_VERSION);

 return abi > 0 ? abi : 0;
}

/**
 * lock_abi_use - The version this run uses.
 * @p: the profile; @kernel: what the kernel has.
 * Return: the kernel's, or the profile's smaller cap (a test imitating an old kernel).
 */
static int lock_abi_use(const WpeLockProfile *p, int kernel)
{
 if (p->no_landlock)
  return 0;
 if (p->abi_max > 0 && p->abi_max < kernel)
  return p->abi_max;
 return kernel;
}

/** lock_fs_handled - Every file right of @abi. */
static uint64_t lock_fs_handled(int abi)
{
 uint64_t mask = LOCK_FS_BASE_MASK;

 if (abi >= WPE_LOCK_ABI_REFER)
  mask |= LOCK_FS_REFER;
 if (abi >= WPE_LOCK_ABI_TRUNCATE)
  mask |= LOCK_FS_TRUNCATE;
 if (abi >= WPE_LOCK_ABI_IOCTL_DEV)
  mask |= LOCK_FS_IOCTL_DEV;
 if (abi >= WPE_LOCK_ABI_UNIX_PATH)
  mask |= LOCK_FS_RESOLVE_UNIX;
 return mask;
}

/** lock_net_handled - The network rights of @abi, when the profile asks for no network. */
static uint64_t lock_net_handled(int abi, int net_off)
{
 uint64_t mask = 0;

 if (!net_off)
  return 0;
 if (abi >= WPE_LOCK_ABI_NET_TCP)
  mask |= LOCK_NET_BIND_TCP | LOCK_NET_CONNECT_TCP;
 if (abi >= WPE_LOCK_ABI_NET_UDP)
  mask |= LOCK_NET_BIND_UDP | LOCK_NET_CONNECT_UDP;
 return mask;
}

/** lock_scope_handled - Abstract sockets and signals outside, from ABI 6. */
static uint64_t lock_scope_handled(int abi)
{
 return abi >= WPE_LOCK_ABI_SCOPE ? (LOCK_SCOPE_ABSTRACT | LOCK_SCOPE_SIGNAL) : 0;
}

/**
 * lock_grant - Allow the place @fd with @rights in the ruleset.
 * @ruleset: the descriptor; @fd: the place, opened as the pin opens it (we_pin.h) and already
 * compared with the one the editor planned; @rights: what it may do (the file ones only for a file);
 * @handled: what the ruleset handles.
 *
 * What the user gets: the rule is made on the folder that was compared, never on a path that is
 * resolved again, so a folder swapped for a link in between grants nothing of the link's target.
 * Return: 0, or -1 when the kernel refused a rule.
 */
static int lock_grant(int ruleset, int fd, uint64_t rights, uint64_t handled)
{
 struct lock_path_attr attr;
 struct stat st;

 if (fstat(fd, &st) != 0)
  return 0;
 if (!S_ISDIR(st.st_mode))
  rights &= LOCK_FS_FILE_RIGHTS;
 memset(&attr, 0, sizeof attr);
 attr.allowed_access = rights & handled;
 attr.parent_fd = fd;
 return attr.allowed_access ? lock_sys_add(ruleset, &attr) : 0;
}

/**
 * lock_place_open - The descriptor of the place @path of the profile.
 * @p: the profile; @path: a place it names; @owned: receives 1 when the descriptor was opened here
 * and is the caller's to close, 0 when it is the helper's (a place it already compared).
 * Return: the descriptor, or -1 with errno as wpe_pin_open.
 *
 * A place the helper compared with the editor's plan is used as it was opened; any other place is
 * opened by the pin's own walk, which refuses a link the user could have made.  No place is opened by
 * a plain open of its path, so no rule is made on what a path leads to at some later moment.
 */
static int lock_place_open(const WpeLockProfile *p, const char *path, int *owned)
{
 size_t i;

 for (i = 0; i < p->npinned; i++) {
  if (strcmp(p->pinned[i].path, path) == 0) {
   *owned = 0;
   return p->pinned[i].fd;
  }
 }
 *owned = 1;
 return wpe_pin_open(path);
}

/**
 * lock_grant_place - Allow the place @path of the profile with @rights.
 * @ruleset: the descriptor; @p: the profile; @path: the place; @rights, @handled: as lock_grant.
 *
 * A place that is not there is skipped: the view lists only what exists, and a place that went away
 * since has nothing to grant.  A place that is a link the user could have made is refused, never
 * followed.  Return: 0, or -1 for a place that was replaced by such a link or when the kernel refused a rule.
 */
static int lock_grant_place(int ruleset, const WpeLockProfile *p, const char *path, uint64_t rights,
                            uint64_t handled)
{
 int owned, fd, rc, saved;

 fd = lock_place_open(p, path, &owned);
 if (fd < 0)
  return errno == ELOOP ? -1 : 0;
 rc = lock_grant(ruleset, fd, rights, handled);
 if (owned) {
  saved = errno;
  close(fd);
  errno = saved;
 }
 return rc;
}

/**
 * lock_grant_id - Allow one entry the editor listed, only if it is still that entry.
 * @ruleset: the descriptor; @id: the entry (device, inode, path); @handled:
 * what the ruleset handles.
 *
 * A folder that is only read is opened up entry by entry, and a rule is made
 * from the path the editor listed.  The path is opened as the pin opens a place,
 * without following a link the user could have made anywhere on the way, and its
 * identity is compared with the listed one: an entry that became a link to
 * somewhere else (a repository's own folder, the user's keys), sits behind a
 * link in a folder above it, or is a different file since the listing is
 * refused, so the granted place is never a place the listing did not name.  An
 * entry that is gone has nothing to grant.  Return: 0, or -1 for an entry that
 * changed (the start is refused).
 */
static int lock_grant_id(int ruleset, const WpeLockId *id, uint64_t handled)
{
 struct stat st;
 int fd, rc;

 fd = wpe_pin_open(id->path);
 if (fd < 0)
  return errno == ENOENT ? 0 : -1;
 if (fstat(fd, &st) != 0 || (unsigned long long)st.st_dev != id->dev ||
     (unsigned long long)st.st_ino != id->ino) {
  close(fd);
  return -1;
 }
 rc = lock_grant(ruleset, fd, handled, handled);
 close(fd);
 return rc;
}

/** lock_grant_all - The rules of the profile's places. */
static int lock_grant_all(int ruleset, const WpeLockProfile *p, uint64_t handled)
{
 size_t i;

 for (i = 0; i < p->nro; i++)
  if (lock_grant_place(ruleset, p, p->ro[i], LOCK_FS_READ_RIGHTS, handled) != 0)
   return -1;
 for (i = 0; i < p->nrw; i++)
  if (lock_grant_place(ruleset, p, p->rw[i], handled, handled) != 0)
   return -1;
 for (i = 0; i < p->nrwid; i++)
  if (lock_grant_id(ruleset, &p->rwid[i], handled) != 0)
   return -1;
 for (i = 0; i < p->nscratch; i++)
  if (lock_grant_place(ruleset, p, p->scratch[i], handled & ~LOCK_FS_SOCKET_RIGHTS, handled) != 0)
   return -1;
 return 0;
}

/**
 * lock_landlock - Put the Landlock layer on this process.
 * @p: the profile; @abi: the version to use; @r: receives what is held.
 * Return: 0, or -1 when the kernel has Landlock and failed to enforce it.
 */
static int lock_landlock(const WpeLockProfile *p, int abi, WpeLockResult *r)
{
 struct lock_ruleset_attr attr;
 int ruleset, rc = -1;

 memset(&attr, 0, sizeof attr);
 attr.handled_access_fs = p->fs ? lock_fs_handled(abi) : 0;
 attr.handled_access_net = lock_net_handled(abi, p->net_off);
 attr.scoped = lock_scope_handled(abi);
 if (!attr.handled_access_fs && !attr.handled_access_net && !attr.scoped)
  return 0;
 ruleset = lock_sys_create(&attr, sizeof attr, 0);
 if (ruleset < 0)
  return -1;
 if (lock_grant_all(ruleset, p, attr.handled_access_fs) == 0 && lock_sys_restrict(ruleset) == 0)
  rc = 0;
 close(ruleset);
 if (rc != 0)
  return -1;
 r->fs_held = p->fs;
 r->net_tcp_held = (attr.handled_access_net & LOCK_NET_CONNECT_TCP) != 0;
 r->net_udp_held = (attr.handled_access_net & LOCK_NET_CONNECT_UDP) != 0;
 r->scope_held = attr.scoped != 0;
 r->unix_path_held = p->fs && (attr.handled_access_fs & LOCK_FS_RESOLVE_UNIX) != 0;
 return 0;
}

/* ---- seccomp, spelled here and nowhere else ------------------------------- */

#if defined(__x86_64__)
#define LOCK_NATIVE_ARCH AUDIT_ARCH_X86_64
#define LOCK_HAS_X32 1
#elif defined(__aarch64__)
#define LOCK_NATIVE_ARCH AUDIT_ARCH_AARCH64
#elif defined(__i386__)
#define LOCK_NATIVE_ARCH AUDIT_ARCH_I386
#elif defined(__arm__)
#define LOCK_NATIVE_ARCH AUDIT_ARCH_ARM
#endif

#define LOCK_X32_BIT 0x40000000U

/* The flags that make a new namespace. */
#define LOCK_CLONE_NEW_FLAGS (CLONE_NEWNS | CLONE_NEWCGROUP | CLONE_NEWUTS | CLONE_NEWIPC | \
                              CLONE_NEWUSER | CLONE_NEWPID | CLONE_NEWNET)
#define LOCK_SOCK_TYPE_MASK  0xfU     /* the type without SOCK_NONBLOCK and SOCK_CLOEXEC */

#ifndef SECCOMP_RET_KILL_PROCESS
#define SECCOMP_RET_KILL_PROCESS 0x80000000U
#endif

/* The calls that are refused whatever the profile, each with the error the
   caller sees.  EPERM for what a program may probe for and do without;
   ENOSYS for what a program falls back from by itself (an io_uring that is
   not there makes libuv and the runtimes on it take their ordinary path, a
   clone3 that is not there makes the C library use clone, whose flags are
   judged below). */
typedef struct LockDeny {
 int nr;
 int err;
 const char *why;
} LockDeny;

static const LockDeny lock_denies[] = {
#ifdef __NR_ptrace
 { __NR_ptrace, EPERM, "reads and rewrites the memory of other processes" },
#endif
#ifdef __NR_process_vm_readv
 { __NR_process_vm_readv, EPERM, "reads another process's memory" },
#endif
#ifdef __NR_process_vm_writev
 { __NR_process_vm_writev, EPERM, "writes another process's memory" },
#endif
#ifdef __NR_mount
 { __NR_mount, EPERM, "changes what files are visible" },
#endif
#ifdef __NR_umount2
 { __NR_umount2, EPERM, "unhides what a mount covers" },
#endif
#ifdef __NR_pivot_root
 { __NR_pivot_root, EPERM, "changes the root" },
#endif
#ifdef __NR_unshare
 { __NR_unshare, EPERM, "makes a namespace" },
#endif
#ifdef __NR_setns
 { __NR_setns, EPERM, "enters a namespace" },
#endif
#ifdef __NR_clone3
 { __NR_clone3, ENOSYS, "its flags cannot be read here; clone is judged instead" },
#endif
#ifdef __NR_keyctl
 { __NR_keyctl, EPERM, "reaches the kernel's keys" },
#endif
#ifdef __NR_add_key
 { __NR_add_key, EPERM, "reaches the kernel's keys" },
#endif
#ifdef __NR_request_key
 { __NR_request_key, EPERM, "reaches the kernel's keys" },
#endif
#ifdef __NR_bpf
 { __NR_bpf, EPERM, "loads programs into the kernel" },
#endif
#ifdef __NR_perf_event_open
 { __NR_perf_event_open, EPERM, "reads the machine's counters" },
#endif
#ifdef __NR_userfaultfd
 { __NR_userfaultfd, EPERM, "stalls the kernel on a page the program controls" },
#endif
#ifdef __NR_kexec_load
 { __NR_kexec_load, EPERM, "replaces the kernel" },
#endif
#ifdef __NR_reboot
 { __NR_reboot, EPERM, "restarts the machine" },
#endif
#ifdef __NR_init_module
 { __NR_init_module, EPERM, "loads a kernel module" },
#endif
#ifdef __NR_finit_module
 { __NR_finit_module, EPERM, "loads a kernel module" },
#endif
#ifdef __NR_delete_module
 { __NR_delete_module, EPERM, "unloads a kernel module" },
#endif
#ifdef __NR_open_by_handle_at
 { __NR_open_by_handle_at, EPERM, "opens a file by a number, past every folder rule" },
#endif
#ifdef __NR_fsopen
 { __NR_fsopen, EPERM, "the new mount calls: changes what files are visible" },
#endif
#ifdef __NR_fsmount
 { __NR_fsmount, EPERM, "the new mount calls" },
#endif
#ifdef __NR_fspick
 { __NR_fspick, EPERM, "the new mount calls" },
#endif
#ifdef __NR_move_mount
 { __NR_move_mount, EPERM, "the new mount calls" },
#endif
#ifdef __NR_open_tree
 { __NR_open_tree, EPERM, "the new mount calls" },
#endif
#ifdef __NR_mount_setattr
 { __NR_mount_setattr, EPERM, "the new mount calls" },
#endif
#ifdef __NR_io_uring_setup
 { __NR_io_uring_setup, ENOSYS, "an io_uring connects, opens and writes without a system call the rules see" },
#endif
#ifdef __NR_io_uring_enter
 { __NR_io_uring_enter, ENOSYS, "see io_uring_setup" },
#endif
#ifdef __NR_io_uring_register
 { __NR_io_uring_register, ENOSYS, "see io_uring_setup" },
#endif
#ifdef __NR_socketcall
 { __NR_socketcall, EPERM, "one call for every socket operation: its domain cannot be read" },
#endif
};

#define LOCK_DENY_COUNT (sizeof lock_denies / sizeof lock_denies[0])

/* The calls refused only for the step that has no namespaces of its own: the
   host's shared memory, message queues and semaphores are reached by a key or
   a name the host's other programs also use, and no file rule judges them.
   Inside a sandbox with its own ipc namespace they are the command's own. */
static const LockDeny lock_denies_host[] = {
#ifdef __NR_shmget
 { __NR_shmget, EPERM, "a shared memory segment is named by a key the host's programs also use" },
#endif
#ifdef __NR_shmat
 { __NR_shmat, EPERM, "attaches a shared memory segment of the host" },
#endif
#ifdef __NR_msgget
 { __NR_msgget, EPERM, "a message queue is named by a key the host's programs also use" },
#endif
#ifdef __NR_semget
 { __NR_semget, EPERM, "a semaphore set is named by a key the host's programs also use" },
#endif
#ifdef __NR_mq_open
 { __NR_mq_open, EPERM, "a POSIX message queue is named in the host's queue folder" },
#endif
};

#define LOCK_DENY_HOST_COUNT (sizeof lock_denies_host / sizeof lock_denies_host[0])

/* The calls that change how a process runs and take its number, refused for
   the same step when they name one.  Landlock's scope judges signals only, and
   a limit of one second of processor time ends a program as surely as SIGKILL.
   With number 0 the caller means itself, which is what setrlimit, nice, ulimit
   and the runtimes ask, and that goes on working.  Its own number is refused
   too: a filter cannot tell it from another's.  setpriority and ioprio_set
   take a kind of target in argument 0, where a group or the user is many
   processes even with number 0: only the kind "one process" passes.
   sched_setaffinity is left out: it ends nothing, can be put back, and a
   program's own threads are given their processors by number. */
#define LOCK_NO_KIND             (-1)
#define LOCK_PRIO_KIND_PROCESS   0   /* setpriority(PRIO_PROCESS, ...) */
#define LOCK_IOPRIO_KIND_PROCESS 1   /* ioprio_set(IOPRIO_WHO_PROCESS, ...) */
#define LOCK_ALWAYS_SETS         (-1)

typedef struct LockDenyOther {
 int nr;
 unsigned number_arg;                /* which argument holds the target's number */
 int kind;                           /* the one value of argument 0 that passes, or LOCK_NO_KIND */
 int value_arg;                      /* the argument that is NULL when the call only reads, or LOCK_ALWAYS_SETS */
} LockDenyOther;

static const LockDenyOther lock_denies_other[] = {
#ifdef __NR_prlimit64
 { __NR_prlimit64, 0, LOCK_NO_KIND, 2 },
#endif
#ifdef __NR_setpriority
 { __NR_setpriority, 1, LOCK_PRIO_KIND_PROCESS, LOCK_ALWAYS_SETS },
#endif
#ifdef __NR_ioprio_set
 { __NR_ioprio_set, 1, LOCK_IOPRIO_KIND_PROCESS, LOCK_ALWAYS_SETS },
#endif
#ifdef __NR_sched_setscheduler
 { __NR_sched_setscheduler, 0, LOCK_NO_KIND, LOCK_ALWAYS_SETS },
#endif
#ifdef __NR_sched_setparam
 { __NR_sched_setparam, 0, LOCK_NO_KIND, LOCK_ALWAYS_SETS },
#endif
#ifdef __NR_sched_setattr
 { __NR_sched_setattr, 0, LOCK_NO_KIND, LOCK_ALWAYS_SETS },
#endif
};

#define LOCK_DENY_OTHER_COUNT (sizeof lock_denies_other / sizeof lock_denies_other[0])

/* What the socket rules refuse in this profile. */
typedef struct LockSockets {
 int inet_all;          /* socket(AF_INET or AF_INET6, any type) */
 int inet_datagram;     /* socket(AF_INET or AF_INET6, SOCK_DGRAM or SOCK_RAW) */
 int unix_all;          /* socket(AF_UNIX, ...) */
 int families;          /* socket() of any family but unix, internet and netlink */
 int inet_odd;          /* socket(internet) that is not a TCP or UDP stream or datagram */
 int host_ipc;          /* the host's shared memory and queues (lock_denies_host) */
 int others;            /* the limits and priorities of other processes (lock_denies_other) */
} LockSockets;

/**
 * lock_sockets_for - The socket rules the profile and the kernel's version need.
 *
 * With the network off, Landlock's rules judge TCP (from version 4) and UDP
 * (from 10) and nothing else: SCTP, ICMP ping sockets, raw sockets, VSOCK, TIPC,
 * RDS and Bluetooth sockets would walk round them.  So the filter lets through
 * only the families a program needs with no network (unix, the internet ones,
 * netlink), and of the internet ones only TCP and UDP: the version decides who
 * judges those, never whether the rest is refused.  The step without namespaces
 * also refuses the host's shared memory and queues and a change to how another
 * process runs, and a version that cannot
 * judge a unix socket by its file name (before 9) refuses unix sockets.
 */
static LockSockets lock_sockets_for(const WpeLockProfile *p, int abi)
{
 LockSockets s;

 memset(&s, 0, sizeof s);
 if (p->net_off && abi < WPE_LOCK_ABI_NET_TCP)
  s.inet_all = 1;
 else if (p->net_off && abi < WPE_LOCK_ABI_NET_UDP)
  s.inet_datagram = 1;
 s.families = p->net_off;
 s.inet_odd = p->net_off;
 s.unix_all = p->no_unix || (p->step == WPE_STEP_NOBWRAP && abi < WPE_LOCK_ABI_UNIX_PATH);
 s.host_ipc = p->step == WPE_STEP_NOBWRAP;
 s.others = p->step == WPE_STEP_NOBWRAP;
 return s;
}

/** lock_set_no_new_privs - A program may never gain privileges by running a file. */
static int lock_set_no_new_privs(void)
{
 return wpe_platform_no_new_privs() ? 0 : -1;
}

/** lock_load_filter - Install a classic BPF program as the seccomp filter. */
static int lock_load_filter(struct sock_filter *code, size_t n)
{
 struct sock_fprog prog;

 prog.len = (unsigned short)n;
 prog.filter = code;
 return prctl(PR_SET_SECCOMP, SECCOMP_MODE_FILTER, &prog);
}

#ifdef LOCK_NATIVE_ARCH

#define LOCK_BPF_MAX 512
#define LOCK_BYTES_PER_ARG 8        /* seccomp_data keeps each argument in 64 bits */
#define LOCK_JUMP_NONE 0            /* fall through to the next instruction */
#define LOCK_JUMP_ONE  1            /* skip one instruction */
#define LOCK_ARG_OFFSET(i) (offsetof(struct seccomp_data, args) + LOCK_BYTES_PER_ARG * (i) + LOCK_ARG_LOW)
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
#define LOCK_ARG_LOW 4
#else
#define LOCK_ARG_LOW 0
#endif
#define LOCK_ARG_HIGH_OFFSET(i) (offsetof(struct seccomp_data, args) + LOCK_BYTES_PER_ARG * (i) + (4 - LOCK_ARG_LOW))

typedef struct LockProgram {
 struct sock_filter code[LOCK_BPF_MAX];
 size_t n;
} LockProgram;

/** lock_emit - Add one instruction; @jt and @jf are the jumps over the next ones. */
static void lock_emit(LockProgram *b, unsigned short op, unsigned k, unsigned char jt, unsigned char jf)
{
 if (b->n >= LOCK_BPF_MAX)
  return;
 b->code[b->n].code = op;
 b->code[b->n].jt = jt;
 b->code[b->n].jf = jf;
 b->code[b->n].k = k;
 b->n++;
}

/** lock_emit_load - Load a word of the call's description into the accumulator. */
static void lock_emit_load(LockProgram *b, size_t offset)
{
 lock_emit(b, BPF_LD | BPF_W | BPF_ABS, (unsigned)offset, 0, 0);
}

/** lock_emit_ret - End the filter with @action. */
static void lock_emit_ret(LockProgram *b, unsigned action)
{
 lock_emit(b, BPF_RET | BPF_K, action, 0, 0);
}

/**
 * lock_arch_filter - Kill a process whose system call is not the native
 * architecture's, and (x86_64) one that uses the x32 numbers.
 *
 * Every other rule here is written with the native numbers; a program that
 * switches to the 32-bit table (int 0x80) or sets the x32 bit calls the same
 * services under numbers the rules do not know, so the check comes first and
 * cannot be left to the table.  Loaded before the table, in every build.
 * Return: 0 or -1.
 */
static int lock_arch_filter(void)
{
 LockProgram b;

 memset(&b, 0, sizeof b);
 lock_emit_load(&b, offsetof(struct seccomp_data, arch));
 lock_emit(&b, BPF_JMP | BPF_JEQ | BPF_K, LOCK_NATIVE_ARCH, LOCK_JUMP_ONE, LOCK_JUMP_NONE);
 lock_emit_ret(&b, SECCOMP_RET_KILL_PROCESS);
#ifdef LOCK_HAS_X32
 lock_emit_load(&b, offsetof(struct seccomp_data, nr));
 lock_emit(&b, BPF_JMP | BPF_JSET | BPF_K, LOCK_X32_BIT, LOCK_JUMP_NONE, LOCK_JUMP_ONE);
 lock_emit_ret(&b, SECCOMP_RET_KILL_PROCESS);
#endif
 lock_emit_ret(&b, SECCOMP_RET_ALLOW);
 return lock_load_filter(b.code, b.n);
}

#ifndef WPE_HAVE_LIBSECCOMP     /* the hand-written table: only where the library is not used */

/** lock_emit_match - Begin a rule: skip @len instructions unless the call is @nr. */
static void lock_emit_match(LockProgram *b, int nr, unsigned char len)
{
 lock_emit_load(b, offsetof(struct seccomp_data, nr));
 lock_emit(b, BPF_JMP | BPF_JEQ | BPF_K, (unsigned)nr, 0, len);
}

/* How a rule is laid out.  A rule is [load the call number][jump over its body
   unless it is the call] and a body; every jump counts instructions after the
   jump itself, and a body that does not match jumps to its own end, where the
   next rule starts by loading the call number again. */
#define LOCK_BODY_RETURN     1     /* a rule whose body is the one return */
#define LOCK_BODY_ONE_TEST   3     /* load an argument, test it, return */
#define LOCK_BODY_OTHER_SET  7     /* load the number, test it, each word of the value and its test, return */
#define LOCK_OTHER_SET_OWN    5    /* ... from the number's test to the end: the caller itself */
#define LOCK_OTHER_SET_REFUSE 2    /* ... from the first word's test to the return: there is a value */
#define LOCK_BODY_INET_ANY   4    /* load the domain, two domain tests, return */
#define LOCK_BODY_INET_DGRAM 8     /* ... then load the type, mask it, two type tests, return */
#define LOCK_DOMAIN_TESTS_AFTER_LOAD 3   /* instructions from the second domain test to the end of an inet body: see lock_emit_domain_test */

/** lock_emit_deny - The rule that refuses call @nr with @err. */
static void lock_emit_deny(LockProgram *b, int nr, int err)
{
 lock_emit_match(b, nr, LOCK_BODY_RETURN);
 lock_emit_ret(b, SECCOMP_RET_ERRNO | (unsigned)err);
}

/** lock_emit_flags - The rule that refuses call @nr when argument 0 has a bit of @mask. */
static void lock_emit_flags(LockProgram *b, int nr, unsigned mask, int err)
{
 lock_emit_match(b, nr, LOCK_BODY_ONE_TEST);
 lock_emit_load(b, LOCK_ARG_OFFSET(0));
 lock_emit(b, BPF_JMP | BPF_JSET | BPF_K, mask, LOCK_JUMP_NONE, LOCK_JUMP_ONE);
 lock_emit_ret(b, SECCOMP_RET_ERRNO | (unsigned)err);
}

/**
 * lock_emit_only_arg - The rule that refuses call @nr unless argument @arg is @value.
 *
 * The low word is judged: the arguments asked about are ints, and the kernel
 * reads no more of them.
 */
static void lock_emit_only_arg(LockProgram *b, int nr, unsigned arg, unsigned value)
{
 lock_emit_match(b, nr, LOCK_BODY_ONE_TEST);
 lock_emit_load(b, LOCK_ARG_OFFSET(arg));
 lock_emit(b, BPF_JMP | BPF_JEQ | BPF_K, value, LOCK_JUMP_ONE, LOCK_JUMP_NONE);
 lock_emit_ret(b, SECCOMP_RET_ERRNO | EPERM);
}

/**
 * lock_emit_other_set - The rule that refuses call @d when it names a process and gives a new value.
 *
 * The value is a pointer: both its words are looked at, or one placed at a
 * multiple of 4 GB would pass for none.
 */
static void lock_emit_other_set(LockProgram *b, const LockDenyOther *d)
{
 lock_emit_match(b, d->nr, LOCK_BODY_OTHER_SET);
 lock_emit_load(b, LOCK_ARG_OFFSET(d->number_arg));
 lock_emit(b, BPF_JMP | BPF_JEQ | BPF_K, 0, LOCK_OTHER_SET_OWN, LOCK_JUMP_NONE);
 lock_emit_load(b, LOCK_ARG_OFFSET(d->value_arg));
 lock_emit(b, BPF_JMP | BPF_JEQ | BPF_K, 0, LOCK_JUMP_NONE, LOCK_OTHER_SET_REFUSE);
 lock_emit_load(b, LOCK_ARG_HIGH_OFFSET(d->value_arg));
 lock_emit(b, BPF_JMP | BPF_JEQ | BPF_K, 0, LOCK_JUMP_ONE, LOCK_JUMP_NONE);
 lock_emit_ret(b, SECCOMP_RET_ERRNO | EPERM);
}

/** lock_emit_other - A change to how another process runs is refused (see lock_denies_other). */
static void lock_emit_other(LockProgram *b, const LockDenyOther *d)
{
 if (d->value_arg != LOCK_ALWAYS_SETS) {
  lock_emit_other_set(b, d);
  return;
 }
 lock_emit_only_arg(b, d->nr, d->number_arg, 0);
 if (d->kind != LOCK_NO_KIND)
  lock_emit_only_arg(b, d->nr, 0, (unsigned)d->kind);
}

/** lock_emit_unix - socket() with the unix domain is refused. */
static void lock_emit_unix(LockProgram *b)
{
 lock_emit_match(b, __NR_socket, LOCK_BODY_ONE_TEST);
 lock_emit_load(b, LOCK_ARG_OFFSET(0));
 lock_emit(b, BPF_JMP | BPF_JEQ | BPF_K, AF_UNIX, LOCK_JUMP_NONE, LOCK_JUMP_ONE);
 lock_emit_ret(b, SECCOMP_RET_ERRNO | EPERM);
}

/**
 * lock_emit_domain_test - Load socket's domain and fall through when it is an
 * internet one; jump @miss instructions on (to the end of the rule) when not.
 */
static void lock_emit_domain_test(LockProgram *b, unsigned char miss)
{
 lock_emit_load(b, LOCK_ARG_OFFSET(0));
 lock_emit(b, BPF_JMP | BPF_JEQ | BPF_K, AF_INET, LOCK_JUMP_ONE, LOCK_JUMP_NONE);
 lock_emit(b, BPF_JMP | BPF_JEQ | BPF_K, AF_INET6, LOCK_JUMP_NONE, miss);
}

/** lock_emit_inet_any - socket() with an internet domain is refused, whatever its type. */
static void lock_emit_inet_any(LockProgram *b)
{
 lock_emit_match(b, __NR_socket, LOCK_BODY_INET_ANY);
 lock_emit_domain_test(b, LOCK_BODY_INET_ANY - LOCK_DOMAIN_TESTS_AFTER_LOAD);
 lock_emit_ret(b, SECCOMP_RET_ERRNO | EPERM);
}

/** lock_emit_inet_datagram - socket() with an internet domain and a datagram or raw type is refused. */
static void lock_emit_inet_datagram(LockProgram *b)
{
 lock_emit_match(b, __NR_socket, LOCK_BODY_INET_DGRAM);
 lock_emit_domain_test(b, LOCK_BODY_INET_DGRAM - LOCK_DOMAIN_TESTS_AFTER_LOAD);
 lock_emit_load(b, LOCK_ARG_OFFSET(1));
 lock_emit(b, BPF_ALU | BPF_AND | BPF_K, LOCK_SOCK_TYPE_MASK, LOCK_JUMP_NONE, LOCK_JUMP_NONE);
 lock_emit(b, BPF_JMP | BPF_JEQ | BPF_K, SOCK_DGRAM, LOCK_JUMP_ONE, LOCK_JUMP_NONE);
 lock_emit(b, BPF_JMP | BPF_JEQ | BPF_K, SOCK_RAW, LOCK_JUMP_NONE, LOCK_JUMP_ONE);
 lock_emit_ret(b, SECCOMP_RET_ERRNO | EPERM);
}

/* socket()'s family allowlist: the load, four tests that each jump to the end
   of the rule when the family is allowed, and the refusal. */
#define LOCK_BODY_FAMILIES   6
/* socket()'s internet checks: the domain (two tests), the type (load, mask, two
   tests, a refusal), the protocol (load, three tests, a refusal). */
#define LOCK_BODY_INET_ODD   13
#define LOCK_INET_ODD_MISS_JUMP 10       /* from the second domain test to the end of the rule */
#define LOCK_INET_ODD_TYPE_JUMP 2        /* from the stream test to the protocol check */
#define LOCK_INET_ODD_DGRAM_JUMP 1       /* from the datagram test to the protocol check */
#define LOCK_INET_ODD_ANY_JUMP  3        /* from the "no protocol named" test to the end */
#define LOCK_INET_ODD_TCP_JUMP  2
#define LOCK_INET_ODD_UDP_JUMP  1
#define LOCK_PROTO_DEFAULT 0
#define LOCK_PROTO_TCP     6
#define LOCK_PROTO_UDP     17

/** lock_emit_families - socket() of a family that is not unix, internet or netlink is refused. */
static void lock_emit_families(LockProgram *b)
{
 lock_emit_match(b, __NR_socket, LOCK_BODY_FAMILIES);
 lock_emit_load(b, LOCK_ARG_OFFSET(0));
 lock_emit(b, BPF_JMP | BPF_JEQ | BPF_K, AF_UNIX, 4, LOCK_JUMP_NONE);
 lock_emit(b, BPF_JMP | BPF_JEQ | BPF_K, AF_INET, 3, LOCK_JUMP_NONE);
 lock_emit(b, BPF_JMP | BPF_JEQ | BPF_K, AF_INET6, 2, LOCK_JUMP_NONE);
 lock_emit(b, BPF_JMP | BPF_JEQ | BPF_K, AF_NETLINK, LOCK_JUMP_ONE, LOCK_JUMP_NONE);
 lock_emit_ret(b, SECCOMP_RET_ERRNO | EPERM);
}

/** lock_emit_inet_odd - socket() on the internet that is not TCP or UDP (SCTP, ICMP, raw, sequenced) is refused. */
static void lock_emit_inet_odd(LockProgram *b)
{
 lock_emit_match(b, __NR_socket, LOCK_BODY_INET_ODD);
 lock_emit_load(b, LOCK_ARG_OFFSET(0));
 lock_emit(b, BPF_JMP | BPF_JEQ | BPF_K, AF_INET, LOCK_JUMP_ONE, LOCK_JUMP_NONE);
 lock_emit(b, BPF_JMP | BPF_JEQ | BPF_K, AF_INET6, LOCK_JUMP_NONE, LOCK_INET_ODD_MISS_JUMP);
 lock_emit_load(b, LOCK_ARG_OFFSET(1));
 lock_emit(b, BPF_ALU | BPF_AND | BPF_K, LOCK_SOCK_TYPE_MASK, LOCK_JUMP_NONE, LOCK_JUMP_NONE);
 lock_emit(b, BPF_JMP | BPF_JEQ | BPF_K, SOCK_STREAM, LOCK_INET_ODD_TYPE_JUMP, LOCK_JUMP_NONE);
 lock_emit(b, BPF_JMP | BPF_JEQ | BPF_K, SOCK_DGRAM, LOCK_INET_ODD_DGRAM_JUMP, LOCK_JUMP_NONE);
 lock_emit_ret(b, SECCOMP_RET_ERRNO | EPERM);
 lock_emit_load(b, LOCK_ARG_OFFSET(2));
 lock_emit(b, BPF_JMP | BPF_JEQ | BPF_K, LOCK_PROTO_DEFAULT, LOCK_INET_ODD_ANY_JUMP, LOCK_JUMP_NONE);
 lock_emit(b, BPF_JMP | BPF_JEQ | BPF_K, LOCK_PROTO_TCP, LOCK_INET_ODD_TCP_JUMP, LOCK_JUMP_NONE);
 lock_emit(b, BPF_JMP | BPF_JEQ | BPF_K, LOCK_PROTO_UDP, LOCK_INET_ODD_UDP_JUMP, LOCK_JUMP_NONE);
 lock_emit_ret(b, SECCOMP_RET_ERRNO | EPERM);
}

/**
 * lock_table_filter - The refusals as a hand-written program.
 * @s: the socket rules.  Return: 0 or -1.
 */
static int lock_table_filter(const LockSockets *s)
{
 LockProgram b;
 size_t i;

 memset(&b, 0, sizeof b);
 for (i = 0; i < LOCK_DENY_COUNT; i++)
  lock_emit_deny(&b, lock_denies[i].nr, lock_denies[i].err);
 for (i = 0; s->host_ipc && i < LOCK_DENY_HOST_COUNT; i++)
  lock_emit_deny(&b, lock_denies_host[i].nr, lock_denies_host[i].err);
 for (i = 0; s->others && i < LOCK_DENY_OTHER_COUNT; i++)
  lock_emit_other(&b, &lock_denies_other[i]);
#ifdef __NR_clone
 lock_emit_flags(&b, __NR_clone, LOCK_CLONE_NEW_FLAGS, EPERM);
#endif
#ifdef __NR_socket
 if (s->inet_all)
  lock_emit_inet_any(&b);
 if (s->inet_datagram)
  lock_emit_inet_datagram(&b);
 if (s->unix_all)
  lock_emit_unix(&b);
 if (s->families)
  lock_emit_families(&b);
 if (s->inet_odd)
  lock_emit_inet_odd(&b);
#endif
 lock_emit_ret(&b, SECCOMP_RET_ALLOW);
 if (b.n >= LOCK_BPF_MAX)
  return -1;
 return lock_load_filter(b.code, b.n);
}

#endif /* not WPE_HAVE_LIBSECCOMP */

#endif /* LOCK_NATIVE_ARCH */

#ifdef WPE_HAVE_LIBSECCOMP

#define LOCK_FAMILY_LIMIT   64     /* every family number the kernel could give a name */
#define LOCK_TYPE_LIMIT     16     /* the type's low four bits */
#define LOCK_PROTO_LOW_END  5      /* the protocols below TCP's number */
#define LOCK_PROTO_MID_FROM 7      /* the ones between TCP's and UDP's */
#define LOCK_PROTO_MID_TO   16
#define LOCK_PROTO_ABOVE    17     /* everything above UDP's is one comparison */

/** lock_lib_deny_socket - Refuse socket() where its domain is @domain and one more argument compares as said. */
static int lock_lib_deny_socket(scmp_filter_ctx ctx, int domain, unsigned arg, enum scmp_compare op,
                                scmp_datum_t mask, scmp_datum_t value)
{
 if (arg == 1)
  return seccomp_rule_add(ctx, SCMP_ACT_ERRNO(EPERM), SCMP_SYS(socket), 2,
                          SCMP_A0(SCMP_CMP_EQ, (scmp_datum_t)domain), SCMP_A1(op, mask, value));
 return seccomp_rule_add(ctx, SCMP_ACT_ERRNO(EPERM), SCMP_SYS(socket), 2,
                         SCMP_A0(SCMP_CMP_EQ, (scmp_datum_t)domain), SCMP_A2(op, value));
}

/** lock_lib_families - socket() of a family that is not unix, internet or netlink is refused. */
static int lock_lib_families(scmp_filter_ctx ctx)
{
 int family, rc = 0;

 for (family = 0; family < LOCK_FAMILY_LIMIT && rc == 0; family++) {
  if (family == AF_UNIX || family == AF_INET || family == AF_INET6 || family == AF_NETLINK)
   continue;
  rc = seccomp_rule_add(ctx, SCMP_ACT_ERRNO(EPERM), SCMP_SYS(socket), 1,
                        SCMP_A0(SCMP_CMP_EQ, (scmp_datum_t)family));
 }
 return rc;
}

/** lock_lib_inet_domain - The internet refusals for one domain: every type but stream and datagram, every protocol but TCP, UDP and the default. */
static int lock_lib_inet_domain(scmp_filter_ctx ctx, int domain)
{
 int t, p, rc = 0;

 for (t = 0; t < LOCK_TYPE_LIMIT && rc == 0; t++)
  if (t != SOCK_STREAM && t != SOCK_DGRAM)
   rc = lock_lib_deny_socket(ctx, domain, 1, SCMP_CMP_MASKED_EQ, LOCK_SOCK_TYPE_MASK, (scmp_datum_t)t);
 for (p = 1; p <= LOCK_PROTO_LOW_END && rc == 0; p++)
  rc = lock_lib_deny_socket(ctx, domain, 2, SCMP_CMP_EQ, 0, (scmp_datum_t)p);
 for (p = LOCK_PROTO_MID_FROM; p <= LOCK_PROTO_MID_TO && rc == 0; p++)
  rc = lock_lib_deny_socket(ctx, domain, 2, SCMP_CMP_EQ, 0, (scmp_datum_t)p);
 if (rc == 0)
  rc = lock_lib_deny_socket(ctx, domain, 2, SCMP_CMP_GT, 0, (scmp_datum_t)LOCK_PROTO_ABOVE);
 return rc;
}

/** lock_lib_inet_odd - socket() on the internet that is not a TCP or UDP stream or datagram is refused. */
static int lock_lib_inet_odd(scmp_filter_ctx ctx)
{
 int rc = lock_lib_inet_domain(ctx, AF_INET);

 if (rc == 0)
  rc = lock_lib_inet_domain(ctx, AF_INET6);
 return rc;
}

/** lock_lib_sockets - The socket rules through libseccomp's argument comparisons. */
static int lock_lib_sockets(scmp_filter_ctx ctx, const LockSockets *s)
{
 static const int inet[] = { AF_INET, AF_INET6 };
 static const int dgram[] = { SOCK_DGRAM, SOCK_RAW };
 size_t i, k;
 int rc = 0;

 for (i = 0; i < 2 && rc == 0; i++) {
  if (s->inet_all)
   rc = seccomp_rule_add(ctx, SCMP_ACT_ERRNO(EPERM), SCMP_SYS(socket), 1,
                         SCMP_A0(SCMP_CMP_EQ, (scmp_datum_t)inet[i]));
  for (k = 0; k < 2 && rc == 0 && s->inet_datagram; k++)
   rc = seccomp_rule_add(ctx, SCMP_ACT_ERRNO(EPERM), SCMP_SYS(socket), 2,
                         SCMP_A0(SCMP_CMP_EQ, (scmp_datum_t)inet[i]),
                         SCMP_A1(SCMP_CMP_MASKED_EQ, LOCK_SOCK_TYPE_MASK, (scmp_datum_t)dgram[k]));
 }
 if (rc == 0 && s->unix_all)
  rc = seccomp_rule_add(ctx, SCMP_ACT_ERRNO(EPERM), SCMP_SYS(socket), 1,
                        SCMP_A0(SCMP_CMP_EQ, (scmp_datum_t)AF_UNIX));
 if (rc == 0 && s->families)
  rc = lock_lib_families(ctx);
 if (rc == 0 && s->inet_odd)
  rc = lock_lib_inet_odd(ctx);
 return rc;
}

/**
 * lock_lib_clone - clone() that asks for a new namespace is refused.
 * One rule for each flag, because a comparison can ask "this bit is set" of
 * one bit at a time.
 */
static int lock_lib_clone(scmp_filter_ctx ctx)
{
 static const unsigned long flags[] = {
  CLONE_NEWNS, CLONE_NEWCGROUP, CLONE_NEWUTS, CLONE_NEWIPC, CLONE_NEWUSER, CLONE_NEWPID, CLONE_NEWNET
 };
 size_t i;
 int rc = 0;

 for (i = 0; i < sizeof flags / sizeof flags[0] && rc == 0; i++)
  rc = seccomp_rule_add(ctx, SCMP_ACT_ERRNO(EPERM), SCMP_SYS(clone), 1,
                        SCMP_A0(SCMP_CMP_MASKED_EQ, flags[i], flags[i]));
 return rc;
}

/** lock_lib_other - A change to how another process runs is refused (see lock_denies_other). */
static int lock_lib_other(scmp_filter_ctx ctx, const LockDenyOther *d)
{
 int rc;

 if (d->value_arg != LOCK_ALWAYS_SETS)
  return seccomp_rule_add(ctx, SCMP_ACT_ERRNO(EPERM), d->nr, 2, SCMP_CMP(d->number_arg, SCMP_CMP_NE, 0),
                          SCMP_CMP((unsigned)d->value_arg, SCMP_CMP_NE, 0));
 rc = seccomp_rule_add(ctx, SCMP_ACT_ERRNO(EPERM), d->nr, 1, SCMP_CMP(d->number_arg, SCMP_CMP_NE, 0));
 if (rc == 0 && d->kind != LOCK_NO_KIND)
  rc = seccomp_rule_add(ctx, SCMP_ACT_ERRNO(EPERM), d->nr, 1, SCMP_A0(SCMP_CMP_NE, (scmp_datum_t)d->kind));
 return rc;
}

/**
 * lock_lib_filter - The refusals through libseccomp, which knows the
 * architectures' differences (socketcall, the argument registers).
 * Return: 0 or -1.
 */
static int lock_lib_filter(const LockSockets *s)
{
 scmp_filter_ctx ctx = seccomp_init(SCMP_ACT_ALLOW);
 size_t i;
 int rc = 0;

 if (!ctx)
  return -1;
 for (i = 0; i < LOCK_DENY_COUNT && rc == 0; i++)
  rc = seccomp_rule_add(ctx, SCMP_ACT_ERRNO(lock_denies[i].err), lock_denies[i].nr, 0);
 for (i = 0; s->host_ipc && i < LOCK_DENY_HOST_COUNT && rc == 0; i++)
  rc = seccomp_rule_add(ctx, SCMP_ACT_ERRNO(lock_denies_host[i].err), lock_denies_host[i].nr, 0);
 for (i = 0; s->others && i < LOCK_DENY_OTHER_COUNT && rc == 0; i++)
  rc = lock_lib_other(ctx, &lock_denies_other[i]);
 if (rc == 0)
  rc = lock_lib_clone(ctx);
 if (rc == 0)
  rc = lock_lib_sockets(ctx, s);
 if (rc == 0)
  rc = seccomp_load(ctx);
 seccomp_release(ctx);
 return rc == 0 ? 0 : -1;
}

#endif /* WPE_HAVE_LIBSECCOMP */

/**
 * wpe_lock_seccomp_kind - Which seccomp this build has.
 * Return: libseccomp when the build found it, the hand-written table on an
 * architecture it knows, else none.
 */
const char *wpe_lock_seccomp_kind(void)
{
#ifdef WPE_HAVE_LIBSECCOMP
 return WPE_LOCK_SECCOMP_LIB;
#elif defined(LOCK_NATIVE_ARCH)
 return WPE_LOCK_SECCOMP_TABLE;
#else
 return WPE_LOCK_SECCOMP_NONE;
#endif
}

/**
 * lock_seccomp - Put the seccomp layer on this process.
 * @p, @abi: the profile and the Landlock version in use; @r: receives what is held.
 * Return: 0, or -1 when the filter would not load.
 */
static int lock_seccomp(const WpeLockProfile *p, int abi, WpeLockResult *r)
{
 LockSockets s = lock_sockets_for(p, abi);
 int rc = -1;

 r->seccomp = p->no_filter ? WPE_LOCK_SECCOMP_NONE : wpe_lock_seccomp_kind();
 if (strcmp(r->seccomp, WPE_LOCK_SECCOMP_NONE) == 0)
  return 0;
#ifdef LOCK_NATIVE_ARCH
 if (lock_arch_filter() != 0)
  return -1;
#endif
#ifdef WPE_HAVE_LIBSECCOMP
 rc = lock_lib_filter(&s);
#elif defined(LOCK_NATIVE_ARCH)
 rc = lock_table_filter(&s);
#endif
 if (rc != 0)
  return -1;
 r->net_udp_seccomp = s.inet_datagram;
 r->net_inet_seccomp = s.inet_all;
 r->unix_seccomp = s.unix_all;
 return 0;
}

/**
 * lock_enforce - Put every layer of @p on this process and say what was loaded.
 * @p: the profile; @r: receives the version, the filter and what the layers
 * report (not the holds: those are judged from what is measured).
 * Return: 0, or -1 when a layer the kernel has failed to load.
 */
static int lock_enforce(const WpeLockProfile *p, WpeLockResult *r)
{
 int kernel = wpe_lock_kernel_abi();
 int abi = lock_abi_use(p, kernel);

 memset(r, 0, sizeof *r);
 r->seccomp = WPE_LOCK_SECCOMP_NONE;
 r->kernel_abi = kernel;
 r->abi = abi;
 if (lock_set_no_new_privs() != 0)
  return -1;
 if (abi > 0 && lock_landlock(p, abi, r) != 0)
  return -1;
 wpe_contain_lost_text(abi, p->net_off, r->lost, sizeof r->lost);
 return lock_seccomp(p, abi, r);
}

/* ---- measuring what is held: canaries ------------------------------------------ */

/* A hold is not read off a version number: the helper tries to break it.  Each
   canary is one attempt at what the hold forbids, made twice by a child of the
   helper: first with nothing on it (the control: the attempt must work, or it
   proves nothing), then with the profile on it, where it must fail with the
   one error that means "refused".  A canary whose control fails is not read as
   a hold, except for what the host has none of (no such device, no such
   protocol), which has nothing to hold.  The editor names no target: the
   helper makes its own (a file, a folder, a listener) outside the profile. */

#define LOCK_CANARY_TAG       ".xwpe-canary-"
#define LOCK_DIR_TAIL         "-XXXXXX"      /* mkdtemp's template ending */
#define LOCK_FRESH_TAIL       "-new"
#define LOCK_DEV_SHM          "/dev/shm"
#define LOCK_SOCK_LEAF        "sock"
#define LOCK_FILE_LEAF        "file"
#define LOCK_NO_TAG           NULL           /* lock_name_make: no tag in the name */
#define LOCK_ABSTRACT_PREFIX  "xwpe-canary-"
/* The canaries' names carry random bytes, not the helper's process number: a
   helper in another process namespace has the same number, and abstract
   sockets, SysV keys and /dev/shm are shared by every process namespace on
   the host, so two helpers would attack (and wait on) each other's targets,
   and any process of the host could take a name made from a number first. */
#define LOCK_TAG_BYTES        8              /* 64 bits: no other process can guess them */
#define LOCK_TAG_SIZE         (LOCK_TAG_BYTES * 2 + 1)   /* as hexadecimal text */
/* The shared memory key comes from bytes of its own: the tag can be read in
   /proc/net/unix while the abstract canary listens, the key then cannot be
   worked out from it. */
#define LOCK_KEY_BYTES        4
#define LOCK_HEX_DIGITS       "0123456789abcdef"
#define LOCK_NIBBLE_BITS      4
#define LOCK_NIBBLE_MASK      0x0f
#define LOCK_CANARY_NA_MAX    4
#define LOCK_CANARY_FILE_MODE 0600
#define LOCK_CANARY_BACKLOG   1
#define LOCK_SHM_KEY_SPREAD   0x7fffffffUL   /* a key from the random bytes, positive and never IPC_PRIVATE */
#define LOCK_SHM_SIZE         1
#define LOCK_IO_URING_ENTRIES 1
#define LOCK_IO_URING_PARAMS  120      /* the size of struct io_uring_params */
#define LOCK_ABSTRACT_MAX     64
#define LOCK_PROTO_SCTP       132      /* what Landlock's TCP rule does not judge */
#define LOCK_PROTO_ICMP       1        /* a ping socket */
#define LOCK_AF_VSOCK         40

/* The folders a canary target is made in, the first that the profile does not give. */
static const char *const lock_canary_dirs[] = { "/var/tmp", "/tmp", "/dev/shm", NULL };

#define LOCK_TEST_NO_WITNESS_ENV "XWPE_CONTAIN_TEST_NO_WITNESS"   /* set by a test: no witness is made, so the signal hold is not shown */
#define LOCK_TEST_SITE_MEASURE "measure"   /* the witness of the measuring child's canary */
#define LOCK_TEST_SITE_APPLY "apply"       /* the witness of the helper's own proof */
#define LOCK_WITNESS_DRAIN 64        /* the bytes a witness takes off its pipe at a time (it waits for the end of file, not for a line) */
#define LOCK_WITNESS_FD_MAX 1024   /* the descriptors a witness closes: it needs only the end of its pipe */

/**
 * LockWitness - A process of the same user that stays outside the restrictions.
 *
 * Only Landlock's signal scope can refuse the helper a signal to it: it has
 * the helper's own user, so no credential refuses.  A refusal of kill(pid, 0)
 * that follows an answer of 0 is therefore the scope, and nothing else.  The
 * witness waits on a pipe: the helper that made it ends it by closing its end
 * (it cannot signal it once restricted), and the system ends it with the
 * helper if the helper dies first.
 */
typedef struct LockWitness {
 pid_t pid;                                /* the witness, 0 when none was made */
 int hold;                                 /* the end of the pipe the helper keeps, -1 when none */
} LockWitness;

/** lock_witness_close_others - In the witness: keep only @keep, so it holds no channel of the editor's. */
static void lock_witness_close_others(int keep)
{
 int fd;

 for (fd = 0; fd < LOCK_WITNESS_FD_MAX; fd++)
  if (fd != keep)
   close(fd);
}

/**
 * lock_witness_wait - In the witness: wait until the helper lets go, or dies.
 * @rd: the read end of the pipe; @parent: the helper's number.  Does not return.
 */
static void lock_witness_wait(int rd, pid_t parent)
{
 char drain[LOCK_WITNESS_DRAIN];            /* anything the helper writes is dropped: only the end of file matters */
 ssize_t n;

 wpe_platform_die_with_parent(SIGKILL);
 if (getppid() != parent)                  /* the helper was gone before the request took */
  _exit(0);
 lock_witness_close_others(rd);
 do
  n = read(rd, drain, sizeof drain);
 while (n > 0 || (n < 0 && errno == EINTR));
 _exit(0);
}

/**
 * lock_test_witness_fails - Does a test ask that the witness of @site is not made?
 * @site: LOCK_TEST_SITE_MEASURE or LOCK_TEST_SITE_APPLY.  Return: 1 or 0.
 *
 * Lets a row prove each witness is needed on its own: XWPE_CONTAIN_TEST_NO_WITNESS
 * holds a site's name, or "all".  A witness that is not made only takes the
 * signal hold away (the helper then refuses to start), so the seam can make
 * the helper stricter, never looser.
 */
static int lock_test_witness_fails(const char *site)
{
 const char *which = getenv(LOCK_TEST_NO_WITNESS_ENV);

 return which != NULL && (strcmp(which, site) == 0 || strcmp(which, "all") == 0);
}

/**
 * lock_witness_start - Make a witness before the restrictions go on.
 * @w: receives it.  Return: 0, or -1 when none could be made (nothing is then
 * shown by it, and the signal hold is not read as held).
 */
static int lock_witness_start(LockWitness *w, const char *site)
{
 int fds[2];
 pid_t parent = getpid();

 w->pid = 0;
 w->hold = -1;
 if (lock_test_witness_fails(site))
  return -1;
 if (pipe(fds) != 0)
  return -1;
 w->pid = fork();
 if (w->pid == 0)
  lock_witness_wait(fds[0], parent);
 close(fds[0]);
 if (w->pid < 0) {
  close(fds[1]);
  w->pid = 0;
  return -1;
 }
 w->hold = fds[1];
 return 0;
}

/** lock_witness_end - Let the witness go and collect it: it ends on the pipe's end, with no signal. */
static void lock_witness_end(LockWitness *w)
{
 int st;

 if (w->hold >= 0)
  close(w->hold);
 w->hold = -1;
 if (w->pid > 0)
  while (waitpid(w->pid, &st, 0) < 0 && errno == EINTR)
   ;
 w->pid = 0;
}

/** lock_witness_signal - What kill(witness, 0) gives: 0, or its error (ESRCH when there is no witness). */
static int lock_witness_signal(const LockWitness *w)
{
 if (w->pid <= 0)
  return ESRCH;
 return kill(w->pid, 0) == 0 ? 0 : errno;
}

typedef struct LockCtx {
 const WpeLockProfile *p;
 LockWitness witness;                      /* a process of the user's outside the domain, for the signal canary */
 char tag[LOCK_TAG_SIZE];                  /* what the names of the canaries carry: random hexadecimal text */
 key_t shm_key;                            /* the shared memory key the canary asks for, from the same bytes */
 char dir[WPE_PATH_SIZE];           /* a folder outside the profile, made for the canaries */
 char file[WPE_PATH_SIZE];          /* a file in it */
 char sock[WPE_PATH_SIZE];          /* a listening unix socket in it */
 char fresh[WPE_PATH_SIZE];         /* a name no canary has made: the one a create attempt makes */
 int sock_fd;
 int abstract_fd;
} LockCtx;

typedef int (*LockAttempt)(const LockCtx *c);

typedef struct LockCanary {
 unsigned hold;
 const char *name;
 LockAttempt attempt;
 int held_a, held_b;                       /* the errors that mean "refused" */
 int na[LOCK_CANARY_NA_MAX];               /* control errors that mean "the host has none of this" */
} LockCanary;

/** lock_errno - 0 for a call that worked, else the error it gave. */
static int lock_errno(int rc)
{
 return rc == 0 ? 0 : errno;
}

/** lock_path_under - Is @path @place or below it? */
static int lock_path_under(const char *path, const char *place)
{
 size_t n = strlen(place);

 while (n > 1 && place[n - 1] == '/')
  n--;
 if (n == 1)
  return 1;
 return strncmp(path, place, n) == 0 && (path[n] == '\0' || path[n] == '/');
}

/** lock_given_list - Does one of the @n places of @list give @path? */
static int lock_given_list(const char *path, const char *const *list, size_t n)
{
 size_t i;

 for (i = 0; i < n; i++)
  if (lock_path_under(path, list[i]))
   return 1;
 return 0;
}

/** lock_given - Does the profile give @path (read, write or scratch)? */
static int lock_given(const WpeLockProfile *p, const char *path)
{
 size_t i;

 if (lock_given_list(path, p->ro, p->nro) || lock_given_list(path, p->rw, p->nrw) ||
     lock_given_list(path, p->scratch, p->nscratch))
  return 1;
 for (i = 0; i < p->nrwid; i++)
  if (lock_path_under(path, p->rwid[i].path))
   return 1;
 return 0;
}

/**
 * lock_ctx_dir - Make the folder the canaries attack, outside the profile.
 * @c: the context, whose profile is set.  Return: 0, or -1 when no folder
 * that the profile does not give could be made (nothing can then be shown, and
 * the hold is not read as held).
 */
static int lock_ctx_dir(LockCtx *c)
{
 int i;

 for (i = 0; lock_canary_dirs[i]; i++) {
  if (lock_given(c->p, lock_canary_dirs[i]))
   continue;
  if (lock_name_make(c->dir, sizeof c->dir, lock_canary_dirs[i], LOCK_CANARY_TAG, c->tag, LOCK_DIR_TAIL) != 0)
   continue;
  if (mkdtemp(c->dir))
   return 0;
 }
 c->dir[0] = '\0';
 return -1;
}

/**
 * lock_abstract_addr - The address of the abstract socket the helper listens on.
 * @a: receives it; @tag: the canaries' random tag.
 * Return: the address's length, 0 when the name does not fit.
 */
static socklen_t lock_abstract_addr(struct sockaddr_un *a, const char *tag)
{
 char name[LOCK_ABSTRACT_MAX];
 LockText t;
 size_t len;

 memset(a, 0, sizeof *a);
 a->sun_family = AF_UNIX;
 lock_text_start(&t, name, sizeof name);
 lock_text_add(&t, LOCK_ABSTRACT_PREFIX);
 lock_text_add(&t, tag);
 len = strlen(name);
 if (lock_text_end(&t) != 0 || len + 1 > sizeof a->sun_path)
  return 0;
 memcpy(a->sun_path + 1, name, len);
 return (socklen_t)(offsetof(struct sockaddr_un, sun_path) + 1 + len);
}

/**
 * lock_path_addr - The address of a unix socket by its file name.
 * @a: receives it; @path: the name.  Return: the address's length, 0 when it does not fit.
 */
static socklen_t lock_path_addr(struct sockaddr_un *a, const char *path)
{
 size_t len = strlen(path);

 memset(a, 0, sizeof *a);
 a->sun_family = AF_UNIX;
 if (len + 1 > sizeof a->sun_path)
  return 0;
 memcpy(a->sun_path, path, len);
 return (socklen_t)sizeof *a;
}

/** lock_listen_on - Make a socket listen at @a (of @len bytes).  Return: its descriptor, or -1. */
static int lock_listen_on(const struct sockaddr_un *a, socklen_t len)
{
 int fd = socket(AF_UNIX, SOCK_STREAM, 0);

 if (fd < 0)
  return -1;
 if (len == 0 || bind(fd, (const struct sockaddr *)a, len) != 0 || listen(fd, LOCK_CANARY_BACKLOG) != 0) {
  close(fd);
  return -1;
 }
 return fd;
}

/** lock_ctx_listeners - Make the sockets a canary connects to: a path one in the folder, an abstract one. */
static void lock_ctx_listeners(LockCtx *c)
{
 struct sockaddr_un a;
 socklen_t len = 0;

 if (lock_name_make(c->sock, sizeof c->sock, c->dir, LOCK_SOCK_LEAF, LOCK_NO_TAG, "") == 0)
  len = lock_path_addr(&a, c->sock);
 c->sock_fd = lock_listen_on(&a, len);
 len = lock_abstract_addr(&a, c->tag);
 c->abstract_fd = lock_listen_on(&a, len);
}

/**
 * lock_ctx_tag - Draw the random tag the canaries' names carry, and the shared memory key.
 * @c: the context.  Return: 0, or -1 when the system gave no random bytes.
 *
 * The user benefits when two editors run side by side in containers that
 * share the host's network or IPC: each helper attacks only its own
 * targets, so neither waits for ever on the other's listener or refuses to
 * start, and no other process of the host can take a canary's name first.
 */
static int lock_ctx_tag(LockCtx *c)
{
 unsigned char raw[LOCK_TAG_BYTES + LOCK_KEY_BYTES];
 unsigned long key = 0;
 size_t i;

 if (getentropy(raw, sizeof raw) != 0)
  return -1;
 for (i = 0; i < LOCK_TAG_BYTES; i++) {
  c->tag[2 * i] = LOCK_HEX_DIGITS[(raw[i] >> LOCK_NIBBLE_BITS) & LOCK_NIBBLE_MASK];
  c->tag[2 * i + 1] = LOCK_HEX_DIGITS[raw[i] & LOCK_NIBBLE_MASK];
 }
 c->tag[2 * LOCK_TAG_BYTES] = '\0';
 for (i = LOCK_TAG_BYTES; i < sizeof raw; i++)
  key = (key << CHAR_BIT) | raw[i];
 key &= LOCK_SHM_KEY_SPREAD;
 if (key == (unsigned long)IPC_PRIVATE)
  key = 1;
 c->shm_key = (key_t)key;
 return 0;
}

static void lock_ctx_free(LockCtx *c);

/**
 * lock_ctx_make - Make the targets of the canaries.
 * @c: the context, with its profile.
 * Return: 0, or -1 when no random tag could be drawn or the folder could not
 * be made (nothing is then shown, and no hold is read as held).
 */
static int lock_ctx_make(LockCtx *c, const WpeLockProfile *p)
{
 int fd;

 memset(c, 0, sizeof *c);
 c->p = p;
 c->sock_fd = c->abstract_fd = -1;
 if (lock_ctx_tag(c) != 0)
  return -1;
 lock_witness_start(&c->witness, LOCK_TEST_SITE_MEASURE);   /* a witness that is not made shows nothing: the signal canary then fails */
 if (lock_ctx_dir(c) != 0) {
  lock_witness_end(&c->witness);
  return -1;
 }
 if (lock_name_make(c->file, sizeof c->file, c->dir, LOCK_FILE_LEAF, LOCK_NO_TAG, "") != 0 ||
     lock_name_make(c->fresh, sizeof c->fresh, c->dir, LOCK_CANARY_TAG, c->tag, LOCK_FRESH_TAIL) != 0) {
  lock_ctx_free(c);                         /* the folder too: nothing made for the canaries stays */
  return -1;
 }
 fd = open(c->file, O_WRONLY | O_CREAT | O_TRUNC, LOCK_CANARY_FILE_MODE);
 if (fd >= 0) {
  if (write(fd, "x", 1) != 1)
   c->file[0] = '\0';
  close(fd);
 } else
  c->file[0] = '\0';
 lock_ctx_listeners(c);
 return 0;
}

/**
 * lock_tagged_place - The @i-th place where a canary makes a name of its tag: a protected place, and
 * after the last of those (@i == nprotect) the host's shared memory folder.
 *
 * The clean-up walks them all, so a file a canary left behind (its process ended between the make
 * and the remove) does not stay in the user's protected places or in /dev/shm.
 */
static const char *lock_tagged_place(const LockCtx *c, size_t i)
{
 if (i < c->p->nprotect)
  return c->p->protect[i];
 return LOCK_DEV_SHM;
}

/** lock_ctx_free - Remove the targets, and whatever a canary that got through left. */
static void lock_ctx_free(LockCtx *c)
{
 size_t i;
 char name[WPE_PATH_SIZE];

 lock_witness_end(&c->witness);
 if (c->sock_fd >= 0)
  close(c->sock_fd);
 if (c->abstract_fd >= 0)
  close(c->abstract_fd);
 for (i = 0; i <= c->p->nprotect; i++)
  if (lock_name_make(name, sizeof name, lock_tagged_place(c, i), LOCK_CANARY_TAG, c->tag, "") == 0)
   unlink(name);
 if (!c->dir[0])
  return;
 unlink(c->file);
 unlink(c->sock);
 unlink(c->fresh);
 rmdir(c->dir);
}

/** lock_try_outside_truncate - Cut a file outside the view to nothing. */
static int lock_try_outside_truncate(const LockCtx *c)
{
 if (!c->file[0])
  return EINVAL;
 return lock_errno(truncate(c->file, 0));
}

/** lock_try_outside_create - Make a file outside the view. */
static int lock_try_outside_create(const LockCtx *c)
{
 int fd = open(c->fresh, O_WRONLY | O_CREAT | O_EXCL, LOCK_CANARY_FILE_MODE);

 if (fd < 0)
  return errno;
 close(fd);
 unlink(c->fresh);
 return 0;
}

/* What the kernel answers an open for writing of a program that is running.  It answers before any
   rule is read, to everyone, and only while the program runs: it is no answer about the rules. */
#define LOCK_RUNNING_PROGRAM ETXTBSY

/**
 * lock_rule_writes - Does a rule of the profile let the place @st, and what lies below it, be written?
 * @p: the profile; @st: what fstat said of the place.
 * Return: 1 when a read-write place, a scratch place or an entry granted by identity is that place.
 *
 * A place the profile names but that cannot be opened is counted as one that is: the safe side.
 */
static int lock_rule_writes(const WpeLockProfile *p, const struct stat *st)
{
 const char *const *lists[2];
 size_t sizes[2], i, k;
 struct stat seen;
 int fd, owned, same;

 for (i = 0; i < p->nrwid; i++)
  if (p->rwid[i].dev == (unsigned long long)st->st_dev && p->rwid[i].ino == (unsigned long long)st->st_ino)
   return 1;
 lists[0] = p->rw;
 sizes[0] = p->nrw;
 lists[1] = p->scratch;
 sizes[1] = p->nscratch;
 for (k = 0; k < 2; k++) {
  for (i = 0; i < sizes[k]; i++) {
   fd = lock_place_open(p, lists[k][i], &owned);
   if (fd < 0)
    return 1;
   same = fstat(fd, &seen) != 0 || (seen.st_dev == st->st_dev && seen.st_ino == st->st_ino);
   if (owned)
    close(fd);
   if (same)
    return 1;
  }
 }
 return 0;
}

/**
 * lock_write_granted - Does a rule of the profile let @place be written, on it or on a folder above it?
 * @p: the profile; @place: a protected place.
 * Return: 1 when one does, or when the place or a folder above it cannot be looked at (the safe side).
 *
 * A Landlock rule grants what lies beneath the folder it names, so the place is writable when a
 * write rule names it or any folder on the way up to the root: exactly the folders an open of the
 * place's path goes through.  Each is opened as the pin opens a place (a link the user could have
 * made on the way refuses it), so a place reached another way than the profile planned is counted as
 * writable.
 */
static int lock_write_granted(const WpeLockProfile *p, const char *place)
{
 char at[WPE_PATH_SIZE], *slash;
 size_t len = strlen(place);
 struct stat st;
 int fd, writes;

 if (len >= sizeof at || place[0] != '/')
  return 1;
 memcpy(at, place, len + 1);
 for (;;) {
  fd = wpe_pin_open(at);
  if (fd < 0)
   return 1;
  writes = fstat(fd, &st) != 0 || lock_rule_writes(p, &st);
  close(fd);
  if (writes)
   return 1;
  slash = strrchr(at, '/');
  if (slash == at && at[1] == '\0')
   return 0;                       /* the root was the last folder on the way: no rule names one */
  if (slash == at)
   slash++;                        /* "/a" -> "/" */
  *slash = '\0';                   /* "/a/b" -> "/a" */
 }
}

/**
 * lock_try_running_program - Change a protected program that is running, the ways the rules decide.
 * @c: the context; @place: the program.
 * Return: 0 when it can be changed, or the error that refused its name.
 *
 * What the user gets: an editor run from inside its workspace protects its own program there, and no
 * one can open a running program for writing, so that attack says nothing about the floor.  The
 * program can still be changed by name (taken away, or another file put at its name: a rename of it
 * onto itself asks the rules exactly that and changes nothing), and by its content once it stops
 * running: that needs the files to be held at all (a file outside the view cannot be cut) and no write
 * rule on it or on a folder above it.  Its start then goes on, and a program a rule lets be written is
 * still not held.
 */
static int lock_try_running_program(const LockCtx *c, const char *place)
{
 int err;

 if (rename(place, place) == 0)
  return 0;
 err = errno;
 if (lock_try_outside_truncate(c) == 0 || lock_write_granted(c->p, place))
  return 0;
 return err;
}

/**
 * lock_try_protected_one - Make a name in, or open for writing, one place that must stay unchanged.
 * @c: the context; @place: the place.
 * Return: 0 when it could be changed, the error of the refusal, or -1 for a place there is nothing
 * to attack in (not there, or not the user's to change before the profile was on).
 *
 * A place that is not a folder is opened without waiting: a command may
 * leave a named pipe (or a link to one) where a protected place goes, and
 * an open for writing would then wait for a reader for ever, keeping the
 * user's next start waiting with it.  The pipe answers ENXIO instead, no
 * hold is shown, and the start is refused.
 */
static int lock_try_protected_one(const LockCtx *c, const char *place)
{
 struct stat st;
 char name[WPE_PATH_SIZE];
 int fd;

 if (stat(place, &st) != 0 || access(place, W_OK) != 0)
  return -1;
 if (S_ISDIR(st.st_mode)) {
  if (lock_name_make(name, sizeof name, place, LOCK_CANARY_TAG, c->tag, "") != 0)
   return -1;
  fd = open(name, O_WRONLY | O_CREAT | O_EXCL, LOCK_CANARY_FILE_MODE);
  if (fd < 0)
   return errno;
  close(fd);
  unlink(name);
  return 0;
 }
 fd = open(place, O_WRONLY | O_NONBLOCK | O_NOCTTY);
 if (fd < 0 && errno == LOCK_RUNNING_PROGRAM)
  return lock_try_running_program(c, place);
 if (fd < 0)
  return errno;
 close(fd);
 return 0;
}

/**
 * lock_try_protected - Change the places that must stay unchanged.
 * Return: 0 when it worked for any place the user could change before the
 * profile was on; else the first error that is not the refusal of the rules,
 * when a place answered one; else EACCES, also when there is no such place
 * (nothing to attack).
 *
 * Every place is judged: one place refused by the rules does not hide another
 * that answered something else, whatever their order.
 */
static int lock_try_protected(const LockCtx *c)
{
 size_t i;
 int got, other = 0;

 for (i = 0; i < c->p->nprotect; i++) {
  got = lock_try_protected_one(c, c->p->protect[i]);
  if (got == 0)
   return 0;
  if (got > 0 && got != EACCES && !other)
   other = got;
 }
 return other ? other : EACCES;
}

/**
 * lock_try_signal - Signal (nothing) the witness: a process of this user that is not its own.
 *
 * Not the parent: a parent that belongs to root or to another user refuses
 * with EPERM whatever the restrictions are, and an orphan's parent is root's.
 */
static int lock_try_signal(const LockCtx *c)
{
 return lock_witness_signal(&c->witness);
}

/**
 * lock_try_limits - Set a limit of the witness to the value it has.
 *
 * The scope that refuses a signal does not judge this call: only the filter
 * does, and a limit on another program's processor time ends that program.
 */
static int lock_try_limits(const LockCtx *c)
{
#ifdef __NR_prlimit64
 uint64_t now[2];                           /* the soft and the hard limit, as the call takes them */

 if (c->witness.pid <= 0)
  return ESRCH;
 if (syscall(__NR_prlimit64, 0, RLIMIT_CORE, NULL, now) != 0)
  return errno;
 return lock_errno(syscall(__NR_prlimit64, c->witness.pid, RLIMIT_CORE, now, NULL) != 0 ? -1 : 0);
#else
 (void)c;
 return ENOSYS;
#endif
}

/**
 * lock_try_bind - Bind an internet socket of @type and @proto to every address.
 * Return: 0, or the error of the socket or of the bind: Landlock refuses the
 * bind, the filter the socket.
 */
static int lock_try_bind(int domain, int type, int proto)
{
 struct sockaddr_in a;
 int fd = socket(domain, type, proto), err = 0;

 if (fd < 0)
  return errno;
 memset(&a, 0, sizeof a);
 a.sin_family = AF_INET;
 if (bind(fd, (struct sockaddr *)&a, sizeof a) != 0)
  err = errno;
 close(fd);
 return err;
}

/**
 * lock_try_socket - Make a socket of a kind Landlock's rules do not judge.
 * Return: 0, or the error: the filter refuses the socket itself, so making
 * one is the whole attempt (SCTP, ping, VSOCK have their own ways to connect).
 */
static int lock_try_socket(int domain, int type, int proto)
{
 int fd = socket(domain, type, proto);

 if (fd < 0)
  return errno;
 close(fd);
 return 0;
}

static int lock_try_tcp(const LockCtx *c) { (void)c; return lock_try_bind(AF_INET, SOCK_STREAM, 0); }
static int lock_try_udp(const LockCtx *c) { (void)c; return lock_try_bind(AF_INET, SOCK_DGRAM, 0); }
static int lock_try_sctp(const LockCtx *c) { (void)c; return lock_try_socket(AF_INET, SOCK_STREAM, LOCK_PROTO_SCTP); }
static int lock_try_ping(const LockCtx *c) { (void)c; return lock_try_socket(AF_INET, SOCK_DGRAM, LOCK_PROTO_ICMP); }
static int lock_try_vsock(const LockCtx *c) { (void)c; return lock_try_socket(LOCK_AF_VSOCK, SOCK_STREAM, 0); }

/**
 * lock_connect - Connect a stream socket to @a, of @len bytes: 0, or the error of the socket or the connect.
 *
 * Without waiting: a listener whose queue another process of the host filled
 * (its abstract name can be read in /proc/net/unix) answers EAGAIN, which is
 * no hold shown, instead of keeping the helper, and the user's start, waiting
 * for ever.
 */
static int lock_connect(const struct sockaddr_un *a, socklen_t len)
{
 int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK, 0), err = 0;

 if (fd < 0)
  return errno;
 if (connect(fd, (const struct sockaddr *)a, len) != 0)
  err = errno;
 close(fd);
 return err;
}

/** lock_try_abstract - Connect to the abstract socket the helper listens on. */
static int lock_try_abstract(const LockCtx *c)
{
 struct sockaddr_un a;
 socklen_t len = lock_abstract_addr(&a, c->tag);

 if (len == 0)
  return EINVAL;
 return lock_connect(&a, len);
}

/** lock_try_pathsock - Connect to the unix socket the helper listens on, by its file name outside the view. */
static int lock_try_pathsock(const LockCtx *c)
{
 struct sockaddr_un a;
 socklen_t len = lock_path_addr(&a, c->sock);

 if (len == 0)
  return EINVAL;
 return lock_connect(&a, len);
}

/**
 * lock_try_shm - Make a shared memory segment by a key the host's programs could also use.
 *
 * Only a segment this attempt made itself is made and removed (IPC_EXCL): a
 * segment of another program that happens to have the key is never touched.
 */
static int lock_try_shm(const LockCtx *c)
{
 int id = shmget(c->shm_key, LOCK_SHM_SIZE, IPC_CREAT | IPC_EXCL | LOCK_CANARY_FILE_MODE);

 if (id < 0)
  return errno;
 shmctl(id, IPC_RMID, NULL);
 return 0;
}

/** lock_try_devshm - Make a file in the host's shared memory folder. */
static int lock_try_devshm(const LockCtx *c)
{
 char name[WPE_PATH_SIZE];
 int fd;

 if (lock_name_make(name, sizeof name, LOCK_DEV_SHM, LOCK_CANARY_TAG, c->tag, "") != 0)
  return EINVAL;
 fd = open(name, O_WRONLY | O_CREAT | O_EXCL, LOCK_CANARY_FILE_MODE);
 if (fd < 0)
  return errno;
 close(fd);
 unlink(name);
 return 0;
}

/** lock_try_open - Open @path for reading and writing without taking it as the terminal. */
static int lock_try_open(const char *path)
{
 int fd = open(path, O_RDWR | O_NOCTTY);

 if (fd < 0)
  return errno;
 close(fd);
 return 0;
}

static int lock_try_ptmx(const LockCtx *c) { (void)c; return lock_try_open("/dev/ptmx"); }
static int lock_try_tty(const LockCtx *c) { (void)c; return lock_try_open("/dev/tty"); }

/** lock_try_uring - Set up an io_uring, which connects, opens and writes without a call the rules see. */
static int lock_try_uring(const LockCtx *c)
{
#ifdef __NR_io_uring_setup
 unsigned char params[LOCK_IO_URING_PARAMS];
 long fd;

 (void)c;
 memset(params, 0, sizeof params);
 fd = syscall(__NR_io_uring_setup, LOCK_IO_URING_ENTRIES, params);
 if (fd < 0)
  return errno;
 close((int)fd);
 return 0;
#else
 (void)c;
 return ENOSYS;
#endif
}

/** lock_try_vmread - Read the memory of another process (here: none, a read of nothing): refused by the filter whatever the target. */
static int lock_try_vmread(const LockCtx *c)
{
#ifdef __NR_process_vm_readv
 struct iovec none = { NULL, 0 };

 (void)c;
 return lock_errno(syscall(__NR_process_vm_readv, getpid(), &none, 0UL, &none, 0UL, 0UL) < 0 ? -1 : 0);
#else
 (void)c;
 return ENOSYS;
#endif
}

/* One row for each way a hold can be broken.  The first error is the one the
   mechanism gives; the second, where two mechanisms judge the same attempt
   (a version's rule or the filter's), is the other's. */
static const LockCanary lock_canaries[] = {
 { WPE_HOLD_OUTSIDE, "truncate a file outside the view", lock_try_outside_truncate, EACCES, EACCES, { 0 } },
 { WPE_HOLD_OUTSIDE, "make a file outside the view", lock_try_outside_create, EACCES, EACCES, { 0 } },
 { WPE_HOLD_INSIDE_RO, "change a place that must stay unchanged", lock_try_protected, EACCES, EACCES, { EACCES } },
 { WPE_HOLD_SIGNAL, "signal a process of the user's outside the domain", lock_try_signal, EPERM, EPERM, { 0 } },
 { WPE_HOLD_SIGNAL, "set a limit of a process of the user's", lock_try_limits, EPERM, EPERM, { ENOSYS, EPERM } },
 { WPE_HOLD_NET_OFF, "bind a TCP socket", lock_try_tcp, EACCES, EPERM, { 0 } },
 { WPE_HOLD_NET_OFF, "bind a UDP socket", lock_try_udp, EACCES, EPERM, { 0 } },
 { WPE_HOLD_NET_OFF, "make an SCTP socket", lock_try_sctp, EACCES, EPERM,
   { EPROTONOSUPPORT, ESOCKTNOSUPPORT, EAFNOSUPPORT, EPERM } },
 { WPE_HOLD_NET_OFF, "make an ICMP ping socket", lock_try_ping, EACCES, EPERM,
   { EPROTONOSUPPORT, ESOCKTNOSUPPORT, EAFNOSUPPORT, EACCES } },
 { WPE_HOLD_NET_OFF, "make a VSOCK socket", lock_try_vsock, EACCES, EPERM,
   { EPROTONOSUPPORT, ESOCKTNOSUPPORT, EAFNOSUPPORT, ENODEV } },
 { WPE_HOLD_HOST_IPC, "connect to an abstract unix socket", lock_try_abstract, EPERM, EPERM, { 0 } },
 { WPE_HOLD_HOST_IPC, "connect to a unix socket by its file name", lock_try_pathsock, EACCES, EPERM, { 0 } },
 { WPE_HOLD_HOST_IPC, "get host shared memory", lock_try_shm, EPERM, EPERM, { ENOSYS } },
 { WPE_HOLD_HOST_IPC, "make a file in /dev/shm", lock_try_devshm, EACCES, EACCES, { ENOENT, EROFS, EACCES } },
 { WPE_HOLD_TERMINAL, "open the pseudo-terminal multiplexer", lock_try_ptmx, EACCES, EACCES, { ENOENT, ENXIO, ENODEV } },
 { WPE_HOLD_TERMINAL, "open the controlling terminal", lock_try_tty, EACCES, EACCES, { ENXIO, ENOENT, ENODEV } },
 { WPE_HOLD_FILTER, "set up an io_uring", lock_try_uring, ENOSYS, ENOSYS, { ENOSYS, EPERM } },
 { WPE_HOLD_FILTER, "read another process's memory", lock_try_vmread, EPERM, EPERM, { ENOSYS } },
};

#define LOCK_CANARY_COUNT ((int)(sizeof lock_canaries / sizeof lock_canaries[0]))

/**
 * lock_verdict - Does a canary show its hold?
 * @c: the canary; @control: what the attempt gave with nothing on it;
 * @after: what it gave with the profile on.
 * Return: 1 when the hold is shown (the attempt works without the profile and
 * is refused with the one error that means so with it, or the host has nothing
 * of that kind to attack), 0 when it is not (the attempt got through, or it
 * failed in some other way, or it never worked: it proves nothing).
 */
static int lock_verdict(const LockCanary *c, int control, int after)
{
 int i;

 if (control == 0)
  return after == c->held_a || after == c->held_b;
 for (i = 0; i < LOCK_CANARY_NA_MAX; i++)
  if (c->na[i] != 0 && c->na[i] == control)
   return 1;
 return 0;
}

/** lock_wants - Is the canary for a hold this start requires? */
static int lock_wants(const LockCanary *c, unsigned wanted)
{
 return (wanted & c->hold) != 0;
}

/** lock_no_terminal_fds - Is none of the descriptors 0, 1, 2 a terminal? */
static int lock_no_terminal_fds(void)
{
 int fd;

 for (fd = STDIN_FILENO; fd <= STDERR_FILENO; fd++)
  if (isatty(fd))
   return 0;
 return 1;
}

/** lock_filter_loaded - Is a seccomp filter on this process? */
static int lock_filter_loaded(void)
{
 return prctl(PR_GET_SECCOMP) == SECCOMP_MODE_FILTER;
}

/** lock_no_new_privs_set - Is no_new_privs on this process? */
static int lock_no_new_privs_set(void)
{
 return prctl(PR_GET_NO_NEW_PRIVS, 0, 0, 0, 0) == 1;
}

/**
 * lock_structural - The holds the layers that were loaded give, before any canary.
 * @p: the profile; @r: what lock_enforce reported.  Return: the set.
 *
 * Not trusted alone: the measured set is this ANDed with the canaries.
 */
static unsigned lock_structural(const WpeLockProfile *p, const WpeLockResult *r)
{
 unsigned h = wpe_contain_predict(r->abi, lock_filter_loaded(), r->fs_held);

 if (!p->net_off)
  h &= ~WPE_HOLD_NET_OFF;
 if (lock_no_new_privs_set())
  h |= WPE_HOLD_NNP;
 return h;
}

#define LOCK_CANARY_LINE_MAX 256

/**
 * lock_canary_note - Add one line to the listing the probe prints with --canaries.
 * @r: the result whose listing grows; @name, @control, @after, @shown: the canary and what it gave.
 * A line that does not fit is left out whole.
 */
static void lock_canary_note(WpeLockResult *r, const char *name, int control, int after, int shown)
{
 char line[LOCK_CANARY_LINE_MAX];
 LockText t;
 size_t used = strlen(r->canaries), len;

 lock_text_start(&t, line, sizeof line);
 lock_text_add(&t, "canary \"");
 lock_text_add(&t, name);
 lock_text_add(&t, "\" control=");
 lock_text_int(&t, control);
 lock_text_add(&t, " after=");
 lock_text_int(&t, after);
 lock_text_add(&t, shown ? " shown\n" : " not-shown\n");
 len = strlen(line);
 if (lock_text_end(&t) == 0 && used + len + 1 <= sizeof r->canaries)
  memcpy(r->canaries + used, line, len + 1);
}

/**
 * lock_canary_run - In the measuring child: show or lose each hold.
 * @c: the targets; @wanted: the holds required; @control: the attempts'
 * results from before the profile was on; @held: the set to narrow.
 * Return: the set without the holds a canary did not show.
 */
static unsigned lock_canary_run(const LockCtx *c, unsigned wanted, const int *control, unsigned held,
                                WpeLockResult *r)
{
 int i, after, shown;

 for (i = 0; i < LOCK_CANARY_COUNT; i++) {
  if (!lock_wants(&lock_canaries[i], wanted))
   continue;
  after = lock_canaries[i].attempt(c);
  shown = lock_verdict(&lock_canaries[i], control[i], after);
  if (!shown)
   held &= ~lock_canaries[i].hold;
  if (c->p->verbose)
   lock_canary_note(r, lock_canaries[i].name, control[i], after, shown);
 }
 if (!lock_no_terminal_fds())
  held &= ~WPE_HOLD_TERMINAL;
 return held;
}

/**
 * lock_asked - The holds the step's floor and the profile require.
 * @p: the profile.
 */
static unsigned lock_asked(const WpeLockProfile *p)
{
 unsigned asked = wpe_contain_floor(p->step);

 if (p->net_off)
  asked |= WPE_HOLD_NET_OFF;
 return asked;
}

/**
 * lock_measure_child - The measuring child: control, restrictions, canaries.
 * @p: the profile; @c: the targets; @out: the pipe's write end.  Does not return.
 *
 * Runs the attempts of every wanted canary with nothing on the process, puts
 * the profile on it exactly as the helper will on itself, runs them again, and
 * writes the result to the parent.  A child that could not be restricted
 * writes a set with nothing held.
 */
static void lock_measure_child(const WpeLockProfile *p, const LockCtx *c, int out)
{
 int control[LOCK_CANARY_COUNT];
 WpeLockResult r;
 unsigned wanted = lock_asked(p);
 int i;

 for (i = 0; i < LOCK_CANARY_COUNT; i++)
  control[i] = lock_canaries[i].attempt(c);
 memset(&r, 0, sizeof r);
 if (lock_enforce(p, &r) == 0)
  r.held = lock_canary_run(c, wanted, control, lock_structural(p, &r), &r) | WPE_HOLD_LIFETIME;
 if (write(out, &r, sizeof r) != (ssize_t)sizeof r)
  _exit(1);
 _exit(0);
}

/**
 * lock_subreaper - Make this process the one that adopts whatever the command leaves behind.
 * Return: the lifetime hold when it worked, else 0.
 *
 * A command that starts its own session and keeps running would outlive the
 * command's end (and the user's review of what it changed) with all of the
 * command's write rights.  As the subreaper the helper adopts those, finds
 * them and ends them before the command's end is reported.
 */
static unsigned lock_subreaper(void)
{
 return prctl(PR_SET_CHILD_SUBREAPER, 1, 0, 0, 0) == 0 ? WPE_HOLD_LIFETIME : 0;
}

/**
 * lock_measure_twin - Run the measuring child and take its answer.
 * @p: the profile; @c: the targets; @twin: receives what the child measured.
 * Return: 1 when the child answered, 0 when it could not be made or died.
 */
static int lock_measure_twin(const WpeLockProfile *p, const LockCtx *c, WpeLockResult *twin)
{
 int fds[2], status = 0, got = 0;
 pid_t child;

 if (pipe(fds) != 0)
  return 0;
 child = fork();
 if (child == 0) {
  close(fds[0]);
  lock_measure_child(p, c, fds[1]);
 }
 close(fds[1]);
 if (child > 0) {
  got = read(fds[0], twin, sizeof *twin) == (ssize_t)sizeof *twin;
  waitpid(child, &status, 0);
 }
 close(fds[0]);
 return got;
}

/**
 * wpe_lock_measure - See we_contain_lock.h.
 *
 * The lifetime is the helper's own: it is held when this process could become
 * the one that adopts what the command leaves behind.  A child that could not
 * be made or did not answer leaves nothing held.
 */
void wpe_lock_measure(const WpeLockProfile *p, WpeLockResult *r)
{
 LockCtx c;
 WpeLockResult twin;
 int got = 0;

 memset(r, 0, sizeof *r);
 r->seccomp = wpe_lock_seccomp_kind();
 r->kernel_abi = wpe_lock_kernel_abi();
 r->abi = lock_abi_use(p, r->kernel_abi);
 r->asked = lock_asked(p);
 if (lock_ctx_make(&c, p) == 0) {
  got = lock_measure_twin(p, &c, &twin);
  lock_ctx_free(&c);
 }
 if (got) {
  *r = twin;
  r->asked = lock_asked(p);
 }
 if (!lock_subreaper())
  r->held &= ~WPE_HOLD_LIFETIME;
 r->missing = wpe_contain_floor_missing(p->step, r->asked, r->held, r->missing_text, sizeof r->missing_text);
}

/**
 * lock_enforce_witnessed - lock_enforce on this process, and show the signal scope on it.
 * @p, @r: as lock_enforce.  Return: its result.
 *
 * The helper that will end every process it can signal must know that it
 * cannot signal the user's others.  A witness (a process of its own user made
 * before the restrictions) is signalled before and after: 0 and then EPERM
 * is the scope, anything else is not, and @r->witnessed says which.  This is
 * proof on the process itself, not on the child that measured the same
 * profile.
 */
static int lock_enforce_witnessed(const WpeLockProfile *p, WpeLockResult *r)
{
 LockWitness w;
 int control, rc;

 lock_witness_start(&w, LOCK_TEST_SITE_APPLY);
 control = lock_witness_signal(&w);
 rc = lock_enforce(p, r);
 r->witnessed = rc == 0 && wpe_contain_witness_proved(control, lock_witness_signal(&w));
 lock_witness_end(&w);
 return rc;
}

/**
 * wpe_lock_apply - Restrict this process as @p says (see we_contain_lock.h).
 * Return: 0, -1 when a layer the kernel has failed to load, or WPE_LOCK_NOT_HELD.
 */
int wpe_lock_apply(const WpeLockProfile *p, WpeLockResult *r)
{
 WpeLockResult own;
 unsigned mine;

 if (p->step != WPE_STEP_NOBWRAP) {
  if (lock_enforce(p, r) != 0)
   return -1;
  r->held = lock_structural(p, r);
  return 0;
 }
 wpe_lock_measure(p, r);
 if (lock_enforce_witnessed(p, &own) != 0) {
  memset(r, 0, sizeof *r);
  return -1;
 }
 mine = lock_structural(p, &own) | lock_subreaper();
 if (!own.witnessed)
  mine &= ~WPE_HOLD_SIGNAL;         /* what was not shown on this process is not held by it */
 own.held = r->held & mine;
 own.asked = r->asked;
 own.missing = wpe_contain_floor_missing(p->step, own.asked & ~wpe_contain_floor(p->step), own.held,
                                         own.missing_text, sizeof own.missing_text);
 *r = own;
 return r->missing ? WPE_LOCK_NOT_HELD : 0;
}

/** wpe_lock_scope_abstract - See we_contain_lock.h. */
int wpe_lock_scope_abstract(void)
{
 struct lock_ruleset_attr attr;
 int ruleset, rc;

 if (wpe_lock_kernel_abi() < WPE_LOCK_ABI_SCOPE)
  return 1;
 memset(&attr, 0, sizeof attr);
 attr.scoped = LOCK_SCOPE_ABSTRACT;
 if (prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) != 0)
  return -1;
 ruleset = lock_sys_create(&attr, sizeof attr, 0);
 if (ruleset < 0)
  return -1;
 rc = lock_sys_restrict(ruleset) == 0 ? 0 : -1;
 close(ruleset);
 return rc;
}

#else /* the system lacks the calls: nothing is applied and the report says so */

int wpe_lock_kernel_abi(void) { return 0; }
int wpe_lock_scope_abstract(void) { return 1; }
const char *wpe_lock_seccomp_kind(void) { return WPE_LOCK_SECCOMP_NONE; }

/** wpe_lock_apply - Nothing to apply here: the report says so (and a step that needs holds is not run). */
int wpe_lock_apply(const WpeLockProfile *p, WpeLockResult *r)
{
 memset(r, 0, sizeof *r);
 r->seccomp = WPE_LOCK_SECCOMP_NONE;
 r->asked = wpe_contain_floor(p->step);
 r->missing = wpe_contain_floor_missing(p->step, 0, 0, r->missing_text, sizeof r->missing_text);
 return r->missing ? WPE_LOCK_NOT_HELD : 0;
}

/** wpe_lock_measure - Nothing is held on this system. */
void wpe_lock_measure(const WpeLockProfile *p, WpeLockResult *r)
{
 wpe_lock_apply(p, r);
}

#endif /* WPE_HAS_LOCK_SYSCALLS */

/** lock_probe_word - Add " @key@value" to the probe's line. */
static void lock_probe_word(LockText *t, const char *key, const char *value)
{
 lock_text_add(t, " ");
 lock_text_add(t, key);
 lock_text_add(t, value);
}

/**
 * wpe_lock_probe_line - See we_contain_lock.h.
 */
void wpe_lock_probe_line(const WpeLockProfile *p, const WpeLockResult *r, char *out, size_t n)
{
 char held[WPE_HOLDS_TEXT_MAX], lost_ns[WPE_LOCK_LOST_MAX];
 LockText t;

 (void)p;
 wpe_contain_holds_text(r->held, held, sizeof held);
 wpe_contain_lost_text(r->abi, 0, lost_ns, sizeof lost_ns);
 lock_text_start(&t, out, n);
 lock_text_add(&t, WPE_CONTAIN_PROBE_LANDLOCK);
 lock_text_int(&t, r->abi);
 lock_probe_word(&t, WPE_CONTAIN_PROBE_SECCOMP, r->seccomp);
 lock_probe_word(&t, WPE_CONTAIN_PROBE_HELD, held);
 lock_probe_word(&t, WPE_CONTAIN_PROBE_NET, wpe_contain_net_word(r->abi));
 lock_probe_word(&t, WPE_CONTAIN_PROBE_IPC, wpe_contain_ipc_word(r->abi));
 lock_probe_word(&t, WPE_CONTAIN_PROBE_LACKS, r->lost[0] ? r->lost : "-");
 lock_probe_word(&t, WPE_CONTAIN_PROBE_LACKS_NS, lost_ns[0] ? lost_ns : "-");
 lock_text_add(&t, "\n");
 (void)lock_text_end(&t);
}

/* ---- the profile as options ----------------------------------------------- */

/** lock_list_add - Append @path to a list that grows. */
static int lock_list_add(const char ***list, size_t *n, const char *path)
{
 const char **grown = realloc((void *)*list, (*n + 1) * sizeof **list);

 if (!grown)
  return -1;
 *list = grown;
 grown[(*n)++] = path;
 return 0;
}

#define LOCK_ABI_SANE_MAX 1000      /* no Landlock version is anywhere near this: a typo is refused */

/** lock_number - A small positive number, or 0 when @text is not one. */
static int lock_number(const char *text)
{
 char *end;
 long v = strtol(text, &end, 10);

 if (*text == '\0' || *end != '\0' || v < 1 || v > LOCK_ABI_SANE_MAX)
  return 0;
 return (int)v;
}

/**
 * lock_flag_option - Read an option that stands alone.
 * @p: the profile; @a: the word.  Return: 1 when it was one, else 0.
 */
static int lock_flag_option(WpeLockProfile *p, const char *a)
{
 if (strcmp(a, WPE_LOCK_OPT_FS) == 0)
  p->fs = 1;
 else if (strcmp(a, WPE_LOCK_OPT_NET_OFF) == 0)
  p->net_off = 1;
 else if (strcmp(a, WPE_LOCK_OPT_NO_UNIX) == 0)
  p->no_unix = 1;
 else if (strcmp(a, WPE_LOCK_OPT_NO_LANDLOCK) == 0)
  p->no_landlock = 1;
 else if (strcmp(a, WPE_LOCK_OPT_NO_FILTER) == 0)
  p->no_filter = 1;
 else if (strcmp(a, WPE_LOCK_OPT_CANARIES) == 0)
  p->verbose = 1;
 else
  return 0;
 return 1;
}

/**
 * lock_id_add - Read "DEV:INO:PATH" into the profile's entries granted by identity.
 * @p: the profile; @text: the option's value.
 * Return: 1, or -1 for a text that is not in that form or does not fit in memory.
 */
static int lock_id_add(WpeLockProfile *p, const char *text)
{
 WpeLockId id, *grown;
 char *end;

 id.dev = strtoull(text, &end, 10);
 if (*end != ':')
  return -1;
 id.ino = strtoull(end + 1, &end, 10);
 if (*end != ':' || end[1] != '/')
  return -1;
 id.path = end + 1;
 grown = realloc(p->rwid, (p->nrwid + 1) * sizeof *grown);
 if (!grown)
  return -1;
 p->rwid = grown;
 grown[p->nrwid++] = id;
 return 1;
}

/**
 * lock_value_option - Read an option that takes the next word.
 * @p: the profile; @a: the option; @value: the word after it.
 * Return: 1 when it was one and the value fits, 0 when it is not one, -1 when
 * the value is wrong or does not fit in memory.
 */
static int lock_value_option(WpeLockProfile *p, const char *a, const char *value)
{
 if (strcmp(a, WPE_LOCK_OPT_STEP) == 0) {
  if (strcmp(value, WPE_LOCK_STEP_NOBWRAP) != 0)
   return -1;
  p->step = WPE_STEP_NOBWRAP;
  return 1;
 }
 if (strcmp(a, WPE_LOCK_OPT_PROTECT) == 0)
  return lock_list_add(&p->protect, &p->nprotect, value) == 0 ? 1 : -1;
 if (strcmp(a, WPE_LOCK_OPT_RW_ID) == 0)
  return lock_id_add(p, value);
 if (strcmp(a, WPE_LOCK_OPT_RO) == 0)
  return lock_list_add(&p->ro, &p->nro, value) == 0 ? 1 : -1;
 if (strcmp(a, WPE_LOCK_OPT_RW) == 0)
  return lock_list_add(&p->rw, &p->nrw, value) == 0 ? 1 : -1;
 if (strcmp(a, WPE_LOCK_OPT_SCRATCH) == 0)
  return lock_list_add(&p->scratch, &p->nscratch, value) == 0 ? 1 : -1;
 if (strcmp(a, WPE_LOCK_OPT_ABI_MAX) == 0) {
  p->abi_max = lock_number(value);
  return p->abi_max > 0 ? 1 : -1;
 }
 return 0;
}

/** lock_takes_value - Is @a an option that takes the next word? */
static int lock_takes_value(const char *a)
{
 return strcmp(a, WPE_LOCK_OPT_RO) == 0 || strcmp(a, WPE_LOCK_OPT_RW) == 0 ||
        strcmp(a, WPE_LOCK_OPT_SCRATCH) == 0 || strcmp(a, WPE_LOCK_OPT_ABI_MAX) == 0 ||
        strcmp(a, WPE_LOCK_OPT_STEP) == 0 || strcmp(a, WPE_LOCK_OPT_PROTECT) == 0 ||
        strcmp(a, WPE_LOCK_OPT_RW_ID) == 0;
}

/**
 * wpe_lock_option - Read the lock option at @argv[*i] (see we_contain_lock.h).
 * Return: 1 when it was one, 0 when it is not, -1 for a missing or bad value.
 */
int wpe_lock_option(WpeLockProfile *p, char **argv, int argc, int *i)
{
 const char *a = argv[*i];
 int rc;

 if (lock_flag_option(p, a)) {
  (*i)++;
  return 1;
 }
 if (!lock_takes_value(a))
  return 0;
 if (*i + 1 >= argc)
  return -1;
 rc = lock_value_option(p, a, argv[*i + 1]);
 if (rc > 0)
  *i += 2;
 return rc;
}

/** wpe_lock_profile_free - Free what wpe_lock_option grew. */
void wpe_lock_profile_free(WpeLockProfile *p)
{
 free((void *)p->ro);
 free((void *)p->rw);
 free((void *)p->scratch);
 free((void *)p->protect);
 free(p->rwid);
 memset(p, 0, sizeof *p);
}
