/* we_contain_lock.h -- the second layer of an assistant command's sandbox:
 * what the helper (xwpe-contain) restricts in itself before it runs the
 * command.
 *
 * Landlock narrows the files, the sockets and the signals the command can
 * reach to the places the profile names, as the command will see them (inside
 * the namespaces, or on the host on a system without bubblewrap); seccomp
 * refuses the system calls that undo that (a new io_uring, a foreign system
 * call number, a mount, a ptrace).  Both are inherited by every process the
 * command starts and neither can be lifted.
 *
 * This is the one owner of the Landlock and seccomp system calls: no other
 * file of the editor spells them (tests/check-contain-lock.sh).  Plain C and
 * the system only, so the helper can include it and the editor can link its
 * text functions.
 *
 * The profile reaches the helper as options on its command line, between
 * --stage2 and the --:
 *
 *   --fs            restrict the files to the places named below
 *   --ro PATH       a place the command may read and run programs from
 *   --rw PATH       a place the command may read, write and make files in
 *   --scratch PATH  the same, but no socket may be made there or connected to
 *                   (the host's /tmp, where the desktop keeps its sockets)
 *   --net-off       no TCP and no UDP at all
 *   --no-unix       no unix socket of any kind (a system without Landlock's
 *                   unix socket rule)
 *   --abi-max N     use no more of Landlock than ABI N (a test seam: it only
 *                   masks what this kernel has, it is not an older kernel)
 *   --canaries      (with --probe) also list each canary: what the attempt
 *                   gave with nothing on it (control), what it gave with the
 *                   profile on (after), and whether it showed its hold
 *   --no-landlock   load no Landlock rules; --no-filter  load no system call
 *                   filter (test seams: a kernel or a build without them)
 *   --step no-bwrap this helper is the only wall: every hold of the step's
 *                   floor (we_contain_proto.h) is a requirement, measured by
 *                   canaries on a child of the helper before the command runs,
 *                   and a command that would not hold it is not run
 *   --protect PATH  a place inside a writable one that must stay unchanged:
 *                   the helper tries to create a name in it, and a profile
 *                   that could is refused
 *   --rw-id DEV:INO:PATH
 *                   an entry of a folder that is otherwise only read: granted
 *                   only when it is that very file or folder (not a link, not
 *                   something else put there since the editor listed it)
 *
 * The options are on the command line, not on a descriptor: the network
 * wrapper closes every descriptor but the helper's channel.
 */
#ifndef WE_CONTAIN_LOCK_H
#define WE_CONTAIN_LOCK_H

#include <stddef.h>

#include "we_contain_proto.h"

#define WPE_LOCK_OPT_FS      "--fs"
#define WPE_LOCK_OPT_RO       "--ro"
#define WPE_LOCK_OPT_RW       "--rw"
#define WPE_LOCK_OPT_SCRATCH  "--scratch"
#define WPE_LOCK_OPT_NET_OFF  "--net-off"
#define WPE_LOCK_OPT_NO_UNIX  "--no-unix"
#define WPE_LOCK_OPT_ABI_MAX  "--abi-max"
#define WPE_LOCK_OPT_PROBE    WPE_CONTAIN_HELPER_PROBE
#define WPE_LOCK_OPT_CANARIES "--canaries"
#define WPE_LOCK_OPT_NO_LANDLOCK "--no-landlock"
#define WPE_LOCK_OPT_NO_FILTER   "--no-filter"
#define WPE_LOCK_OPT_STEP     "--step"
#define WPE_LOCK_OPT_PROTECT  "--protect"
#define WPE_LOCK_OPT_RW_ID    "--rw-id"
#define WPE_LOCK_STEP_NOBWRAP "no-bwrap"


/* The kinds of seccomp the helper can load. */
#define WPE_LOCK_SECCOMP_NONE   "none"
#define WPE_LOCK_SECCOMP_LIB    "libseccomp"
#define WPE_LOCK_SECCOMP_TABLE  "table"

#define WPE_LOCK_LOST_MAX 160
#define WPE_LOCK_CANARY_TEXT_MAX 2048

/* An entry granted by identity: the file or folder the editor listed. */
typedef struct WpeLockId {
 unsigned long long dev;
 unsigned long long ino;
 const char *path;
} WpeLockId;

/* A place of the profile that the helper already opened and compared with the one the editor planned
   (--same): its path, as the profile names it, and the descriptor it was opened with.  A rule for that
   place is made on this very descriptor, so nothing is resolved again between the comparison and the
   rule.  The helper owns the descriptors and closes them once the rules are on. */
typedef struct WpeLockPinned {
 const char *path;
 int fd;
} WpeLockPinned;

typedef struct WpeLockProfile {
 const WpeLockPinned *pinned; /* the places already opened and compared; a place not listed is opened as the pin does */
 size_t npinned;
 int step;                    /* WPE_STEP_*: which floor this start must hold */
 const char **protect;        /* places that must stay unchanged inside a writable one */
 size_t nprotect;
 WpeLockId *rwid;             /* entries granted by identity */
 size_t nrwid;
 int fs;                      /* restrict the files */
 const char **ro;             /* places read-only */
 size_t nro;
 const char **rw;             /* places read-write */
 size_t nrw;
 const char **scratch;        /* places read-write for files only: no socket made, none connected to */
 size_t nscratch;
 int net_off;                 /* no TCP, no UDP */
 int no_unix;                 /* no unix sockets (seccomp) */
 int no_landlock;             /* the seam: load no Landlock rules */
 int no_filter;               /* the seam: load no system call filter */
 int verbose;                 /* the probe lists its canaries */
 int abi_max;                 /* 0: the kernel's own */
} WpeLockProfile;

typedef struct WpeLockResult {
 int abi;                     /* the Landlock ABI used, 0 when none */
 int kernel_abi;              /* the ABI the kernel has, 0 when none */
 int fs_held;                 /* the files are restricted */
 int net_tcp_held;            /* TCP is refused by Landlock */
 int net_udp_held;            /* UDP is refused by Landlock */
 int net_udp_seccomp;         /* UDP and raw sockets are refused by seccomp instead */
 int net_inet_seccomp;        /* every internet socket is refused by seccomp instead of TCP's rule */
 int scope_held;              /* abstract sockets and signals outside are refused */
 int unix_path_held;          /* path sockets are judged by the file rules */
 int unix_seccomp;            /* unix sockets are refused by seccomp */
 const char *seccomp;         /* WPE_LOCK_SECCOMP_* the filter was built with */
 char lost[WPE_LOCK_LOST_MAX];/* the rights the ABI lacks, "refer,truncate", or "" */
 int witnessed;               /* this process showed on itself, by a witness, that a signal outside is refused */
 unsigned held;               /* the holds (we_contain_proto.h) this start measured */
 unsigned asked;              /* the holds the floor and the profile require */
 unsigned missing;            /* asked and not held: a start with any is not run */
 char missing_text[WPE_HOLDS_TEXT_MAX];  /* ... as words */
 char canaries[WPE_LOCK_CANARY_TEXT_MAX]; /* with --canaries: one line for each canary that ran */
} WpeLockResult;

/* wpe_lock_apply's answer when the profile could not be held: nothing failed
   to load, the helper measured that a hold of the step's floor is not there. */
#define WPE_LOCK_NOT_HELD (-2)

/** The Landlock ABI the kernel has (1 and up), or 0 when it has none. */
int wpe_lock_kernel_abi(void);

/** Which seccomp the build has: WPE_LOCK_SECCOMP_LIB, _TABLE or _NONE. */
const char *wpe_lock_seccomp_kind(void);

/**
 * Read one lock option at @argv[*i] into @p and move *i past it.
 * Return: 1 when it was one, 0 when it is not (the caller's word), -1 when
 * its value is missing or wrong.  The strings of @p point into @argv, and the
 * lists grow with realloc: free them with wpe_lock_profile_free.
 */
int wpe_lock_option(WpeLockProfile *p, char **argv, int argc, int *i);
void wpe_lock_profile_free(WpeLockProfile *p);

/** The rights an ABI lacks that this profile would have used, as text. */
void wpe_lock_lost_text(const WpeLockProfile *p, int abi, char *out, size_t n);

/**
 * Restrict this process and everything it will start as @p says: no_new_privs,
 * then Landlock with every right the ABI has and the rules for the places, then
 * the seccomp filter.  @r says what was achieved.
 *
 * For the step without bubblewrap (@p->step) this is "hold exactly what the
 * floor and the profile ask, or fail": the holds are measured on a child of
 * this process (wpe_lock_measure) and the judge (wpe_contain_floor_missing)
 * decides; a right the kernel lacks is then a missing hold, not a note.  The
 * signal hold is then also shown on this very process by a witness (a process
 * of the same user that is made before the restrictions and stays outside
 * them): @r->witnessed says so, and without it the hold is not held.  For
 * the namespaces step the walls are the namespaces and this is a second wall
 * that holds what it can and says what it held.
 * Return: 0; -1 when a layer that the kernel has failed to load; or
 * WPE_LOCK_NOT_HELD when a hold is missing (@r->missing_text names them).  The
 * command must not run on anything but 0.
 */
int wpe_lock_apply(const WpeLockProfile *p, WpeLockResult *r);

/**
 * Keep this process, and what it becomes, from the abstract sockets made outside it, and restrict nothing else.
 *
 * What the user gets: a program that has his own network (his hosted command) cannot reach his desktop's X
 * server or a bus through a name that no folder hides, and type into his windows.
 * Return: 0 when it is held, 1 when the kernel cannot (Landlock before version 6), -1 when it failed.
 */
int wpe_lock_scope_abstract(void);

/**
 * Measure what the profile of the no-bwrap step holds, on a child of this
 * process, and fill @r->held, asked, missing and missing_text.  The child puts
 * the same restrictions on itself and then tries each canary (we_contain_lock.c)
 * after having shown that the attempt works with nothing on it.  This process
 * is not restricted by it: `xwpe-contain --probe` uses it to say what the
 * system gives before any command exists.
 */
void wpe_lock_measure(const WpeLockProfile *p, WpeLockResult *r);

/**
 * Print @h's measured holds, and the report's words for the version in use,
 * as the probe's line (see we_contain_proto.h).
 */
void wpe_lock_probe_line(const WpeLockProfile *p, const WpeLockResult *r, char *out, size_t n);

#endif /* WE_CONTAIN_LOCK_H */
