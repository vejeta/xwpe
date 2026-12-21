/* we_platform.h - what differs between the systems xwpe builds on.
 *
 * configure probes each system fact once, writes it into config.h as
 * WPE_HAS_<NAME> (always defined, to 0 or 1) and prints it in its summary
 * with what a "no" turns off.  This header turns those facts, and the few
 * names that move from one system to another (the header that declares
 * openpty, the time fields of struct stat), into one vocabulary.  No other
 * file names an operating system, includes a header that exists on only
 * some systems, or reads a system HAVE_*: it tests a fact with "#if
 * WPE_HAS_X" (never #ifdef) and says in the branch for a missing fact what
 * the user then loses.  A misspelt fact is then a -Wundef warning and
 * never a silent "no".
 *
 * A static inline header, so every program, including the unit tests that
 * link one source file alone, takes the rule without a library.
 */
#ifndef WE_PLATFORM_H
#define WE_PLATFORM_H

#ifndef WPE_HAS_PARENT_DEATH_SIGNAL
# error "we_platform.h reads the facts configure writes into config.h; the build includes config.h before every file"
#endif

#include <limits.h>
#include <signal.h>
#include <time.h>
#include <sys/types.h>
#include <sys/stat.h>

#ifdef HAVE_SYS_PRCTL_H
# include <sys/prctl.h>
#endif
#ifdef HAVE_SYS_PROCCTL_H
# include <sys/wait.h>      /* P_PID, the idtype procctl takes */
# include <sys/procctl.h>
#endif
#if WPE_HAS_LOCK_SYSCALLS
# include <sys/syscall.h>     /* the system call numbers the helper's filter names */
# include <linux/audit.h>     /* AUDIT_ARCH_*: which table a call came through */
# include <linux/filter.h>    /* the filter's instructions */
# include <linux/seccomp.h>   /* the filter's verdicts and the data it is given */
# ifdef WPE_HAVE_LIBSECCOMP   /* set by configure for the helper only */
#  include <seccomp.h>
# endif
#endif
#if WPE_HAS_TIMERFD
# include <sys/timerfd.h>
#endif
#if WPE_HAS_BACKTRACE
# include <execinfo.h>
#endif

/* The header that declares openpty differs: glibc <pty.h>, macOS, NetBSD and
 * OpenBSD <util.h>, FreeBSD <libutil.h>.  It also brings in names of its own
 * (<util.h> pulls <sys/param.h> and its MIN and MAX), so a file that calls
 * openpty asks for it by defining WPE_PLATFORM_WANTS_OPENPTY before it
 * includes this header. */
#ifdef WPE_PLATFORM_WANTS_OPENPTY
# if defined(HAVE_PTY_H)
#  include <pty.h>
# elif defined(HAVE_UTIL_H)
#  include <util.h>
# elif defined(HAVE_LIBUTIL_H)
#  include <libutil.h>
# endif
#endif

/* The Linux virtual console's ioctls (KDGETMODE, VT_GETSTATE, TIOCLINUX).
 * Their kernel headers define short names of their own, so a file that
 * uses them asks by defining WPE_PLATFORM_WANTS_CONSOLE_IOCTLS. */
#if WPE_HAS_LINUX_CONSOLE && defined(WPE_PLATFORM_WANTS_CONSOLE_IOCTLS)
# include <sys/ioctl.h>
# include <linux/kd.h>
# include <linux/vt.h>
#endif

/* The Linux routing table's netlink interface (RTM_GETROUTE and its attributes).
 * A file that reads the routes asks by defining WPE_PLATFORM_WANTS_NETLINK. */
#if WPE_HAS_NETLINK_ROUTES && defined(WPE_PLATFORM_WANTS_NETLINK)
# include <sys/socket.h>
# include <linux/netlink.h>
# include <linux/rtnetlink.h>
#endif

/* The longest path the system takes is WPE_PLATFORM_PATH_MAX, in we_path.h:
   the path owner holds every number of a path's length. */

/**
 * WPE_STAT_MTIM, WPE_STAT_CTIM - A file's modification and status-change
 * time as a struct timespec.
 *
 * POSIX 2008 names the fields st_mtim and st_ctim, macOS st_mtimespec and
 * st_ctimespec.  Where neither exists the time is whole seconds: the built
 * outputs store then cannot tell a build from an edit made in the same
 * second.
 */
#if defined(HAVE_STRUCT_STAT_ST_MTIM) && defined(HAVE_STRUCT_STAT_ST_CTIM)
# define WPE_STAT_MTIM(st) ((st)->st_mtim)
# define WPE_STAT_CTIM(st) ((st)->st_ctim)
#elif defined(HAVE_STRUCT_STAT_ST_MTIMESPEC) && defined(HAVE_STRUCT_STAT_ST_CTIMESPEC)
# define WPE_STAT_MTIM(st) ((st)->st_mtimespec)
# define WPE_STAT_CTIM(st) ((st)->st_ctimespec)
#else
/** wpe_platform_whole_seconds - A timespec for a time known to the second. */
static inline struct timespec wpe_platform_whole_seconds(time_t seconds)
{
 struct timespec ts;

 ts.tv_sec = seconds;
 ts.tv_nsec = 0;
 return ts;
}
# define WPE_STAT_MTIM(st) wpe_platform_whole_seconds((st)->st_mtime)
# define WPE_STAT_CTIM(st) wpe_platform_whole_seconds((st)->st_ctime)
#endif

/**
 * WPE_PLATFORM_STATX_BTIME - Does the system have statx with a birth time?
 * WPE_PLATFORM_STAT_BIRTH - Which member of struct stat carries a birth time.
 *
 * Linux (glibc 2.28 and later) gives a file's birth time through statx, and
 * only the kernel sets it.  FreeBSD and NetBSD name it st_birthtim, macOS
 * st_birthtimespec, and there the file's owner can set it.  OpenBSD and old
 * Linux headers have neither: no birth time, and the owner of "is this the
 * object I saw" (we_seen.c) then answers "not proven" for a touched file.
 * Always defined, to 0 or 1; the member is one of the three
 * WPE_PLATFORM_STAT_BIRTH* values.
 */
#if defined(HAVE_STATX) && defined(HAVE_DECL_STATX_BTIME) && HAVE_DECL_STATX_BTIME
# define WPE_PLATFORM_STATX_BTIME 1
# include <fcntl.h>
# include <sys/sysmacros.h>   /* makedev, to name the device statx reports */
#else
# define WPE_PLATFORM_STATX_BTIME 0
#endif
/**
 * WPE_PLATFORM_STATFS_KIND - How a program reads the name of a file system.
 *
 * Linux gives a magic number in f_type of statfs (<sys/vfs.h>); FreeBSD,
 * NetBSD, OpenBSD and macOS give the name in f_fstypename (<sys/mount.h>).
 * Where neither is there, a test says it cannot tell.  Always defined.
 */
#define WPE_PLATFORM_STATFS_NONE        0
#define WPE_PLATFORM_STATFS_F_TYPE      1
#define WPE_PLATFORM_STATFS_FSTYPENAME  2
#if defined(HAVE_STRUCT_STATFS_F_FSTYPENAME)
# define WPE_PLATFORM_STATFS_KIND WPE_PLATFORM_STATFS_FSTYPENAME
#elif defined(HAVE_SYS_VFS_H)
# define WPE_PLATFORM_STATFS_KIND WPE_PLATFORM_STATFS_F_TYPE
#else
# define WPE_PLATFORM_STATFS_KIND WPE_PLATFORM_STATFS_NONE
#endif

#define WPE_PLATFORM_STAT_BIRTH_NONE         0
#define WPE_PLATFORM_STAT_BIRTHTIM           1
#define WPE_PLATFORM_STAT_BIRTHTIMESPEC      2
#if defined(HAVE_STRUCT_STAT_ST_BIRTHTIM)
# define WPE_PLATFORM_STAT_BIRTH WPE_PLATFORM_STAT_BIRTHTIM
#elif defined(HAVE_STRUCT_STAT_ST_BIRTHTIMESPEC)
# define WPE_PLATFORM_STAT_BIRTH WPE_PLATFORM_STAT_BIRTHTIMESPEC
#else
# define WPE_PLATFORM_STAT_BIRTH WPE_PLATFORM_STAT_BIRTH_NONE
#endif

/**
 * WPE_PLATFORM_BIRTH_BACK_ONLY - Can a system call move a birth time back, and never forward?
 *
 * 1 where the file's owner can set the birth time to an earlier time and no
 * system call sets it to a later one, 0 elsewhere (where it is not read, or
 * its owner can set it either way, or the way is not established).  Always
 * defined.
 *
 * Only FreeBSD is 1: utimes(2) there sets the birth time only when the value
 * given is older than the one set, and a probe on 15.1 UFS2 agrees.  FreeBSD
 * and NetBSD share one configure fact (HAVE_STRUCT_STAT_ST_BIRTHTIM), so the
 * member alone cannot tell them apart.  The rule binds system calls, not
 * mounts: a server that applies a client's birth time (an NFS export) or a
 * fusefs daemon that reports its own is not held to it.  There a real move
 * of a file the run also resized reads removed plus created, and taking the
 * removal back would delete the only copy; the same limit as Linux cifs and
 * FUSE mounts.  NetBSD and macOS stay 0 until a probe on that system shows
 * no forward move.
 */
#if defined(__FreeBSD__) && WPE_PLATFORM_STAT_BIRTH == WPE_PLATFORM_STAT_BIRTHTIM
# define WPE_PLATFORM_BIRTH_BACK_ONLY 1
#else
# define WPE_PLATFORM_BIRTH_BACK_ONLY 0
#endif

/**
 * WPE_PLATFORM_PROC_TABLE - How this system tells when a process started.
 *
 * A shape is on only on the system it was measured on: the members of a
 * kernel's process struct can be compiled against, but what a start value
 * means (uptime kept, or the wall clock kept) cannot, and a subtraction on
 * a kernel that keeps the wall clock moves with every clock step.  So a
 * shape is named by the compiler's system macro, never by a member alone,
 * and any other system is WPE_PLATFORM_PROC_NONE whatever members it has.
 * Only the Linux file is on today; the BSD readers join with their own
 * measured system.
 */
#define WPE_PLATFORM_PROC_NONE             0   /* no reader: a record is tied to the pid alone */
#define WPE_PLATFORM_PROC_STAT_FILE        1   /* Linux: /proc/PID/stat field 22, ticks since boot */
#define WPE_PLATFORM_PROC_KINFO_UPTIME     2   /* FreeBSD: the start is uptime at fork plus the boot time now */
#define WPE_PLATFORM_PROC_KINFO2_WALL      3   /* NetBSD: the wall clock at fork, kept as written */
#define WPE_PLATFORM_PROC_KINFO_UPTIME_CUT 4   /* OpenBSD: as FreeBSD, cut to microseconds after the sum */
#define WPE_PLATFORM_PROC_KINFO_WALL       5   /* macOS: the wall clock at fork, kept as written */
#if defined(__linux__) && WPE_HAS_PROCESS_START
# define WPE_PLATFORM_PROC_TABLE WPE_PLATFORM_PROC_STAT_FILE
#else
# define WPE_PLATFORM_PROC_TABLE WPE_PLATFORM_PROC_NONE
#endif

/**
 * WPE_PLATFORM_WANTS_PROCESS_TABLE - The system's process table, as one attempt at one row.
 *
 * The file that reads it (we_procid.c) asks by defining this before it includes
 * this header.  A reader makes one attempt, fills a WpePlatformProcRow and does
 * no arithmetic and no retry: what the numbers mean, and whether to try again,
 * is the owner's (we_procid.c), which tests both with planted rows.
 */
#ifdef WPE_PLATFORM_WANTS_PROCESS_TABLE
# include <errno.h>
# include <stddef.h>
# include <string.h>

#define WPE_PLATFORM_PROC_ROW     1   /* the system gave the process's row */
#define WPE_PLATFORM_PROC_GONE     2   /* the table has no such process */
#define WPE_PLATFORM_PROC_REFUSED  3   /* the call failed, or was not made */

typedef struct {
 int       answer;               /* WPE_PLATFORM_PROC_ROW, _GONE or _REFUSED */
 int       ended;                /* the system says the whole process has ended */
 long long pid;                  /* the pid the row is of */
 size_t    got_len, want_len;    /* the bytes the call gave, and the bytes of a whole row */
 long long start_s, start_us;    /* the start as the system gives it */
 long long boot_s, boot_us;      /* the boot time read with it, where the start needs it */
 int       boot_moved;           /* the boot time differed before and after the row */
} WpePlatformProcRow;

/** wpe_platform_proc_row - One attempt to read the table's row of @pid; no reader here, so refused. */
static inline void wpe_platform_proc_row(long pid, WpePlatformProcRow *row)
{
 (void)pid;
 memset(row, 0, sizeof *row);
 row->answer = WPE_PLATFORM_PROC_REFUSED;
}

/** wpe_platform_boot_id - The kernel's id of this boot into @out: 0, or the errno that says why not (no reader here: ENOENT). */
static inline int wpe_platform_boot_id(char *out, size_t n)
{
 if (n > 0)
  out[0] = '\0';
 return ENOENT;
}
#endif

/**
 * WPE_PLATFORM_MEMORY_STREAM - Which call makes a stream over bytes in memory.
 *
 * The read owner hands a read under a bound back as a stream that owns its
 * bytes and frees them when the caller closes it, so a caller that only closes
 * the stream leaks nothing and a reader is given no byte the file does not
 * hold.  glibc and musl make such a stream with fopencookie, the BSDs and
 * macOS with funopen; a library's own memory stream does neither (with a
 * buffer of the caller's the close leaks it, with none of its own a read runs
 * to the end of the buffer on some systems).
 *
 * FreeBSD has both calls and configure names fopencookie first, so FreeBSD
 * takes the cookie branch.  That costs nothing: the two branches are one read,
 * one seek and one release in the shape each library asks for, and the FreeBSD
 * job of the CI builds the read owner and runs its rows, so a shape FreeBSD's
 * prototype did not want would fail the build there.
 *
 * Always defined; NONE is a system with neither call (illumos, AIX).  There
 * the read owner holds the bytes in a temporary file the stream owns, so the
 * caller still closes it with fclose and still frees nothing itself.
 */
#define WPE_PLATFORM_MEMORY_STREAM_NONE      0
#define WPE_PLATFORM_MEMORY_STREAM_COOKIE    1
#define WPE_PLATFORM_MEMORY_STREAM_FUNOPEN   2
#if defined(HAVE_FOPENCOOKIE)
# define WPE_PLATFORM_MEMORY_STREAM WPE_PLATFORM_MEMORY_STREAM_COOKIE
#elif defined(HAVE_FUNOPEN)
# define WPE_PLATFORM_MEMORY_STREAM WPE_PLATFORM_MEMORY_STREAM_FUNOPEN
#else
# define WPE_PLATFORM_MEMORY_STREAM WPE_PLATFORM_MEMORY_STREAM_NONE
#endif

/**
 * WpePlatformStreamOffset - The type a memory stream's seek takes its place by.
 *
 * glibc's fopencookie asks for an off64_t, musl's for an off_t: musl names
 * off64_t only under _LARGEFILE64_SOURCE since 1.2.4, and this build asks for
 * _GNU_SOURCE alone.  The funopen family takes an off_t on every system that
 * has it, and so does the cookie family of every system but glibc, so only
 * glibc needs the wider name.  Both hold a count of bytes from the start of
 * the file, which is all a place here is.
 */
#if defined(__GLIBC__)
typedef off64_t WpePlatformStreamOffset;
#else
typedef off_t WpePlatformStreamOffset;
#endif

/**
 * WPE_X11_DEFAULT_ALTMASK - The X modifier the editor takes as Alt when the
 * display's own modifier map says nothing.
 *
 * The X11 backend asks XGetModifierMapping at start (x_alt_mask_choose in
 * WeXterm.c) and uses this only when no modifier carries Alt or Meta.  Linux
 * and Tru64 servers put Alt on Mod1; macOS's X servers on Mod4.
 */
#if defined(__linux__) || defined(__osf__)
# define WPE_X11_DEFAULT_ALTMASK Mod1Mask
#else
# define WPE_X11_DEFAULT_ALTMASK Mod4Mask
#endif

/**
 * wpe_platform_die_with_parent - In a forked child: ask the system to send
 * this process @sig when its parent dies.
 * @sig: the signal to receive.
 *
 * When the editor is killed outright, a debugger or server that works for it
 * would otherwise keep running with nobody to stop it.  Linux (prctl) and
 * FreeBSD (procctl) have the call.  Where WPE_HAS_PARENT_DEATH_SIGNAL is 0
 * (macOS, NetBSD, OpenBSD) nothing is set, and such a child ends only when
 * it sees its input close.
 * Return: 1 when the system was asked, 0 when this system has no such call.
 */
static inline int wpe_platform_die_with_parent(int sig)
{
#if WPE_HAS_PARENT_DEATH_SIGNAL && HAVE_DECL_PR_SET_PDEATHSIG
 return prctl(PR_SET_PDEATHSIG, sig) == 0;
#elif WPE_HAS_PARENT_DEATH_SIGNAL && HAVE_DECL_PROC_PDEATHSIG_CTL
 int arg = sig;

 return procctl(P_PID, 0, PROC_PDEATHSIG_CTL, &arg) == 0;
#else
 (void) sig;
 return 0;
#endif
}

/**
 * wpe_platform_not_dumpable - Close this process to ptrace and to reading its
 * memory through /proc by other processes of the same user.
 *
 * The first process of an assistant command's sandbox holds the channel to the
 * editor; the command, running as the same user, must not be able to attach to
 * it.  Linux (prctl) has the call; elsewhere nothing is set.
 */
static inline void wpe_platform_not_dumpable(void)
{
#if HAVE_DECL_PR_SET_NO_NEW_PRIVS
 prctl(PR_SET_DUMPABLE, 0, 0, 0, 0);
#endif
}

/**
 * wpe_platform_no_new_privs - In a forked child: give up the right to gain
 * privileges through an exec.
 *
 * An assistant command that runs a set-user-ID program (or a file with
 * capabilities) gets no more rights from it than the editor has.  Linux
 * (prctl) and FreeBSD (procctl) have the call; where WPE_HAS_NO_NEW_PRIVS is
 * 0 nothing is set and the containment report says so.
 * Return: 1 when the system was asked and agreed, 0 when it refused or this
 * system has no such call.
 */
static inline int wpe_platform_no_new_privs(void)
{
#if WPE_HAS_NO_NEW_PRIVS && HAVE_DECL_PR_SET_NO_NEW_PRIVS
 return prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) == 0;
#elif WPE_HAS_NO_NEW_PRIVS && HAVE_DECL_PROC_NO_NEW_PRIVS_CTL
 int arg = PROC_NO_NEW_PRIVS_ENABLE;

 return procctl(P_PID, 0, PROC_NO_NEW_PRIVS_CTL, &arg) == 0;
#else
 return 0;
#endif
}

#endif /* WE_PLATFORM_H */
