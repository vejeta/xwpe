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
#if WPE_HAS_INOTIFY
# include <sys/inotify.h>     /* the hold of a start watches the folders on the way to a lower folder */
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

/**
 * WPE_PLATFORM_MOUNT_TABLE - Can the kernel's table of mounts be read?
 * WPE_PLATFORM_MOUNT_LIST - Is it read with a call (the BSDs, macOS) and not as a file?
 *
 * Linux lists its mounts in /proc.  The BSDs and macOS hand the table to
 * getfsstat or, on NetBSD, getvfsstat; told not to wait, neither asks a mount
 * anything.  Both always 0 or 1.  A file that reads the table asks by defining
 * WPE_PLATFORM_WANTS_MOUNT_TABLE.  With a list, one mount is a
 * WPE_PLATFORM_MOUNT_ENTRY, WPE_PLATFORM_MOUNT_ENTRIES fills an array of them
 * (NULL: says how many there are) and WPE_PLATFORM_MOUNT_FSID is word @k of its
 * file system's number.  A test names its own list in WPE_PLATFORM_MOUNT_SHIM.
 */
#ifdef WPE_PLATFORM_WANTS_MOUNT_TABLE
# if defined(WPE_PLATFORM_MOUNT_SHIM)
#  include WPE_PLATFORM_MOUNT_SHIM
#  define WPE_PLATFORM_MOUNT_TABLE 1
#  define WPE_PLATFORM_MOUNT_LIST 1
# elif defined(__linux__)
#  include <mntent.h>
#  define WPE_PLATFORM_MOUNT_TABLE 1
#  define WPE_PLATFORM_MOUNT_LIST 0
#  define WPE_PLATFORM_MOUNT_TABLE_NAME "/proc/self/mounts"
#  define WPE_PLATFORM_MOUNT_NUMBERS_NAME "/proc/self/mountinfo"  /* the same, each with its number */
# elif defined(_AIX)           /* no sys/mount.h: the table is not read */
#  define WPE_PLATFORM_MOUNT_TABLE 0
#  define WPE_PLATFORM_MOUNT_LIST 0
# else
#  include <sys/types.h>
#  include <sys/param.h>
#  include <sys/mount.h>
#  include <sys/statvfs.h>
#  if defined(ST_NOWAIT)
#   define WPE_PLATFORM_MOUNT_TABLE 1
#   define WPE_PLATFORM_MOUNT_LIST 1
#   define WPE_PLATFORM_MOUNT_ENTRY struct statvfs
#   define WPE_PLATFORM_MOUNT_ENTRIES(buf, bytes) getvfsstat((buf), (bytes), ST_NOWAIT)
#   define WPE_PLATFORM_MOUNT_FSID(entry, k) ((entry)->f_fsidx.__fsid_val[k])
#  elif defined(MNT_NOWAIT)
#   define WPE_PLATFORM_MOUNT_TABLE 1
#   define WPE_PLATFORM_MOUNT_LIST 1
#   define WPE_PLATFORM_MOUNT_ENTRY struct statfs
#   define WPE_PLATFORM_MOUNT_ENTRIES(buf, bytes) getfsstat((buf), (bytes), MNT_NOWAIT)
#   define WPE_PLATFORM_MOUNT_FSID(entry, k) ((entry)->f_fsid.val[k])
#  else
#   define WPE_PLATFORM_MOUNT_TABLE 0
#   define WPE_PLATFORM_MOUNT_LIST 0
#  endif
# endif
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
#if defined(_AIX)
/* AIX's struct stat keeps the times in a type of its own, st_timespec_t,
   which a struct timespec cannot take: the two fields are copied into one. */
# define WPE_STAT_TIMESPEC(t) \
 ((struct timespec){ .tv_sec = (t).tv_sec, .tv_nsec = (t).tv_nsec })
# define WPE_STAT_MTIM(st) WPE_STAT_TIMESPEC((st)->st_mtim)
# define WPE_STAT_CTIM(st) WPE_STAT_TIMESPEC((st)->st_ctim)
#elif defined(HAVE_STRUCT_STAT_ST_MTIM) && defined(HAVE_STRUCT_STAT_ST_CTIM)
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
 * flock - The whole-file lock, where the C library has none (AIX).
 *
 * A record lock over the whole file stands in.  It needs a descriptor open for
 * writing, so a folder cannot be locked: the call fails, and every caller
 * treats that as a lock somebody else holds (it keeps what it might have
 * removed, and goes on without the order).  The lock belongs to the process,
 * not to the descriptor.  AIX's libbsd has the same limits and would replace
 * signal() and sigaction() besides.
 */
#ifndef HAVE_FLOCK
# include <fcntl.h>
# include <unistd.h>
# include <sys/file.h>      /* LOCK_*, and the system's declaration before the name is taken */
static inline int wpe_platform_record_lock(int fd, int how)
{
 struct flock lock = { 0 };

 lock.l_type = (how & LOCK_UN) ? F_UNLCK : (how & LOCK_SH) ? F_RDLCK : F_WRLCK;
 lock.l_whence = SEEK_SET;
 return fcntl(fd, (how & LOCK_NB) ? F_SETLK : F_SETLKW, &lock);
}
# define flock(fd, how) wpe_platform_record_lock((fd), (how))
#endif

/**
 * wpe_platform_fsync - fsync(), so that the text survives a power cut.
 * wpe_platform_fdatasync - The same for fdatasync().
 *
 * What the user gets: a copy the editor keeps before it writes over a file is
 * there after the power went.  On macOS fsync() ends when the drive has the
 * bytes in its own memory, which a power cut empties; F_FULLFSYNC has the
 * drive write them.  A file system that does not know the request (a network
 * folder) has done what it can with fsync(), whose answer is the one given.
 */
#if defined(__APPLE__)
# include <fcntl.h>
# include <unistd.h>
static inline int wpe_platform_fsync(int fd)
{
 if (fsync(fd) != 0)
  return -1;
# ifdef F_FULLFSYNC
 (void)fcntl(fd, F_FULLFSYNC);
# endif
 return 0;
}
# define wpe_platform_fdatasync(fd) wpe_platform_fsync(fd)
#else
# define wpe_platform_fsync(fd) fsync(fd)
# define wpe_platform_fdatasync(fd) fdatasync(fd)
#endif

/**
 * WPE_PLATFORM_HOLDS_LAST_WORDS - Does a program that leads its terminal's
 * session stay until the text it wrote last has been read?
 *
 * macOS, NetBSD and OpenBSD let the leader end only when its terminal is
 * drained, or after some seconds: no text is lost there, and a program that is
 * run to find that out, with nobody reading, does not end in time.
 */
#if defined(__APPLE__) || defined(__NetBSD__) || defined(__OpenBSD__)
# define WPE_PLATFORM_HOLDS_LAST_WORDS 1
#else
# define WPE_PLATFORM_HOLDS_LAST_WORDS 0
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
 * Linux gives a magic number in f_type of statfs (<sys/vfs.h>);
 * FreeBSD, OpenBSD and macOS give the name in f_fstypename of statfs
 * (<sys/mount.h>); NetBSD has no statfs and gives it in f_fstypename of
 * statvfs (<sys/statvfs.h>).  Where none is there, a test says it cannot
 * tell.  Always defined.
 */
#define WPE_PLATFORM_STATFS_NONE        0
#define WPE_PLATFORM_STATFS_F_TYPE      1
#define WPE_PLATFORM_STATFS_FSTYPENAME  2
#define WPE_PLATFORM_STATFS_STATVFS     3
#if defined(HAVE_STRUCT_STATFS_F_FSTYPENAME)
# define WPE_PLATFORM_STATFS_KIND WPE_PLATFORM_STATFS_FSTYPENAME
#elif defined(HAVE_SYS_VFS_H)
# define WPE_PLATFORM_STATFS_KIND WPE_PLATFORM_STATFS_F_TYPE
#elif defined(__NetBSD__)
# define WPE_PLATFORM_STATFS_KIND WPE_PLATFORM_STATFS_STATVFS
#else
# define WPE_PLATFORM_STATFS_KIND WPE_PLATFORM_STATFS_NONE
#endif

/**
 * WPE_PLATFORM_SYSTEM - Which system this is, where the name of a file system
 * does not say enough: "ffs" is one thing on NetBSD and another on OpenBSD.
 * The numbers have a name each, so that a test asks about every system on any.
 * Always defined.
 */
#define WPE_PLATFORM_SYSTEM_OTHER    0
#define WPE_PLATFORM_SYSTEM_MACOS    1
#define WPE_PLATFORM_SYSTEM_FREEBSD  2
#define WPE_PLATFORM_SYSTEM_NETBSD   3
#define WPE_PLATFORM_SYSTEM_OPENBSD  4
#if defined(__APPLE__)
# define WPE_PLATFORM_SYSTEM WPE_PLATFORM_SYSTEM_MACOS
#elif defined(__FreeBSD__)
# define WPE_PLATFORM_SYSTEM WPE_PLATFORM_SYSTEM_FREEBSD
#elif defined(__NetBSD__)
# define WPE_PLATFORM_SYSTEM WPE_PLATFORM_SYSTEM_NETBSD
#elif defined(__OpenBSD__)
# define WPE_PLATFORM_SYSTEM WPE_PLATFORM_SYSTEM_OPENBSD
#else
# define WPE_PLATFORM_SYSTEM WPE_PLATFORM_SYSTEM_OTHER
#endif

/**
 * WPE_PLATFORM_STAMPS_BEHIND_MS - How far the time the kernel gives a changed
 * file can stand behind CLOCK_REALTIME, where no clock a program can read
 * stands still with it.  OpenBSD takes it at the last tick of a clock of 100 a
 * second.  Always defined.
 */
#if defined(__OpenBSD__)
# define WPE_PLATFORM_STAMPS_BEHIND_MS 10
#else
# define WPE_PLATFORM_STAMPS_BEHIND_MS 0
#endif

/**
 * WPE_PLATFORM_BIRTH_SET_ANY - Can the file's owner set its birth time to any
 * time, also a later one?  1 on macOS (setattrlist), where a birth time
 * therefore proves nothing about who made a thing.  Always defined.
 */
#if defined(__APPLE__)
# define WPE_PLATFORM_BIRTH_SET_ANY 1
#else
# define WPE_PLATFORM_BIRTH_SET_ANY 0
#endif

/**
 * WPE_PLATFORM_MAKE_KEEPS_FOLDERS - Must the system's make be asked to say which folder a make below it works in?
 *
 * GNU make says so by itself in a make that make ran.  macOS' /usr/bin/make
 * (3.81) does not, so an error printed there cannot be told from one of the
 * folder above.  Asked with -w it is GNU make as well.  Elsewhere 0: a make
 * that is not GNU's may not know -w (OpenBSD).  Always defined.
 */
#if defined(__APPLE__)
# define WPE_PLATFORM_MAKE_KEEPS_FOLDERS 1
#else
# define WPE_PLATFORM_MAKE_KEEPS_FOLDERS 0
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
 * FreeBSD and NetBSD are 1: utimes(2) there sets the birth time only when the
 * value given is older than the one set.  Probes agree: FreeBSD 15.1 on UFS2,
 * and NetBSD 11.1 on FFS and on tmpfs, where utimes, utimensat and futimens
 * each moved the birth back and none moved it forward.  The two share one
 * configure fact (HAVE_STRUCT_STAT_ST_BIRTHTIM), so the member alone does not
 * name the rule.  The rule binds system calls, not mounts: a server that
 * applies a client's birth time (an NFS export) or a fusefs daemon that
 * reports its own is not held to it.  There a real move of a file the run
 * also resized reads removed plus created, and taking the removal back would
 * delete the only copy; the same limit as Linux cifs and FUSE mounts.  macOS
 * stays 0 until a probe on that system shows no forward move.
 */
#if (defined(__FreeBSD__) || defined(__NetBSD__)) && WPE_PLATFORM_STAT_BIRTH == WPE_PLATFORM_STAT_BIRTHTIM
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
 * The Linux file and the kinfo_proc of FreeBSD, NetBSD and OpenBSD were read
 * on the systems themselves.  What a macOS start means is taken from Apple's
 * public kernel source (the wall clock at fork, never moved afterwards).
 *
 * WPE_PLATFORM_BOOT_FILE - Is this boot's id read from the Linux file?
 *
 * WPE_PLATFORM_BOOT_CALL - Is it read by a call, FreeBSD's kern.boot_id or
 * macOS's kern.bootsessionuuid, in wpe_platform_boot_id?  It follows its own
 * configure fact, not the start reader's, so the boot id the build summary
 * names is the one the editor reads.  The kernels of NetBSD and OpenBSD give none: wpe_platform_boot_id
 * makes one there of what is written once in a boot.
 */
#define WPE_PLATFORM_PROC_NONE             0   /* no reader: a record is tied to the pid alone */
#define WPE_PLATFORM_PROC_STAT_FILE        1   /* Linux: /proc/PID/stat field 22, ticks since boot */
#define WPE_PLATFORM_PROC_KINFO_UPTIME     2   /* FreeBSD: the start is uptime at fork plus the boot time now */
#define WPE_PLATFORM_PROC_KINFO2_WALL      3   /* NetBSD: the wall clock at fork, kept as written */
#define WPE_PLATFORM_PROC_KINFO_UPTIME_CUT 4   /* OpenBSD: as FreeBSD, cut to microseconds after the sum */
#define WPE_PLATFORM_PROC_KINFO_WALL       5   /* macOS: the wall clock at fork, kept as written */
#if defined(__linux__) && WPE_HAS_PROCESS_START
# define WPE_PLATFORM_PROC_TABLE WPE_PLATFORM_PROC_STAT_FILE
#elif defined(__FreeBSD__) && WPE_HAS_PROCESS_START && defined(HAVE_STRUCT_KINFO_PROC_KI_START)
# define WPE_PLATFORM_PROC_TABLE WPE_PLATFORM_PROC_KINFO_UPTIME
#elif defined(__NetBSD__) && WPE_HAS_PROCESS_START && defined(HAVE_STRUCT_KINFO_PROC2_P_USTART_SEC)
# define WPE_PLATFORM_PROC_TABLE WPE_PLATFORM_PROC_KINFO2_WALL
#elif defined(__OpenBSD__) && WPE_HAS_PROCESS_START && defined(HAVE_STRUCT_KINFO_PROC_P_USTART_SEC)
# define WPE_PLATFORM_PROC_TABLE WPE_PLATFORM_PROC_KINFO_UPTIME_CUT
#elif defined(__APPLE__) && WPE_HAS_PROCESS_START && defined(HAVE_STRUCT_KINFO_PROC_KP_PROC_P_STARTTIME)
# define WPE_PLATFORM_PROC_TABLE WPE_PLATFORM_PROC_KINFO_WALL
#else
# define WPE_PLATFORM_PROC_TABLE WPE_PLATFORM_PROC_NONE
#endif
/* Does the table give the members of one process group (wpe_platform_group_rows)? */
#define WPE_PLATFORM_GROUP_ROWS (WPE_PLATFORM_PROC_TABLE == WPE_PLATFORM_PROC_KINFO2_WALL || \
                                 WPE_PLATFORM_PROC_TABLE == WPE_PLATFORM_PROC_KINFO_WALL)
#if defined(__linux__) && WPE_HAS_BOOT_ID
# define WPE_PLATFORM_BOOT_FILE 1
#else
# define WPE_PLATFORM_BOOT_FILE 0
#endif
#if (defined(__FreeBSD__) || defined(__APPLE__)) && WPE_HAS_BOOT_ID
# define WPE_PLATFORM_BOOT_CALL 1
#else
# define WPE_PLATFORM_BOOT_CALL 0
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
# include <limits.h>
# include <stddef.h>
# include <stdlib.h>
# include <string.h>
# if WPE_PLATFORM_BOOT_CALL && defined(__APPLE__)
#  include <sys/types.h>
#  include <sys/sysctl.h>
# elif WPE_PLATFORM_PROC_TABLE == WPE_PLATFORM_PROC_KINFO_UPTIME || WPE_PLATFORM_BOOT_CALL
#  include <sys/param.h>
#  include <sys/time.h>
#  include <sys/queue.h>
#  include <sys/sysctl.h>
#  include <sys/user.h>
#  include <sys/proc.h>
# elif WPE_PLATFORM_PROC_TABLE == WPE_PLATFORM_PROC_KINFO2_WALL || WPE_PLATFORM_PROC_TABLE == WPE_PLATFORM_PROC_KINFO_UPTIME_CUT
#  include <sys/param.h>
#  include <sys/time.h>
#  include <sys/sysctl.h>
#  include <sys/proc.h>
# elif WPE_PLATFORM_PROC_TABLE == WPE_PLATFORM_PROC_KINFO_WALL
#  include <sys/param.h>
#  include <sys/time.h>
#  include <sys/proc.h>       /* extern_proc, and p_starttime: a macro for a member of the union in it */
#  include <sys/sysctl.h>     /* kinfo_proc, which holds one */
# endif

#define WPE_PLATFORM_PROC_ROW     1  /* the system gave the process's row */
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
 int       in_exec;              /* the process is replacing its program: its start is not told now */
} WpePlatformProcRow;

#if WPE_PLATFORM_PROC_TABLE == WPE_PLATFORM_PROC_KINFO_UPTIME || WPE_PLATFORM_PROC_TABLE == WPE_PLATFORM_PROC_KINFO_UPTIME_CUT

/**
 * wpe_platform_boottime - The kernel's boot time into @tv: 1, or 0 when the call failed.
 *
 * A real platform difference: FreeBSD gives it by name, OpenBSD has no sysctlbyname and gives it
 * by the numeric name {CTL_KERN, KERN_BOOTTIME}.  Both fill a struct timeval.
 */
#if WPE_PLATFORM_PROC_TABLE == WPE_PLATFORM_PROC_KINFO_UPTIME
#define WPE_PLATFORM_BOOTTIME_NAME "kern.boottime"

static inline int wpe_platform_boottime(struct timeval *tv)
{
 size_t len = sizeof *tv;

 memset(tv, 0, sizeof *tv);
 if (sysctlbyname(WPE_PLATFORM_BOOTTIME_NAME, tv, &len, NULL, 0) != 0)
  return 0;
 return len == sizeof *tv;
}
#else
static inline int wpe_platform_boottime(struct timeval *tv)
{
 int mib[2] = { CTL_KERN, KERN_BOOTTIME };
 size_t len = sizeof *tv;

 memset(tv, 0, sizeof *tv);
 if (sysctl(mib, 2, tv, &len, NULL, 0) != 0)
  return 0;
 return len == sizeof *tv;
}
#endif

/** wpe_platform_boot_same - Did the boot time read before the row equal the one read after it? */
static inline int wpe_platform_boot_same(const struct timeval *a, const struct timeval *b)
{
 return a->tv_sec == b->tv_sec && a->tv_usec == b->tv_usec;
}
#endif

#if WPE_PLATFORM_PROC_TABLE == WPE_PLATFORM_PROC_KINFO_UPTIME

/** wpe_platform_proc_fill - Put the kinfo_proc @kp, @len bytes long, into @row; its boot time is read by the caller. */
static inline void wpe_platform_proc_fill(const struct kinfo_proc *kp, size_t len, WpePlatformProcRow *row)
{
 row->answer = WPE_PLATFORM_PROC_ROW;
 row->got_len = len;
 row->want_len = sizeof *kp;
 row->pid = kp->ki_pid;
 row->ended = kp->ki_stat == SZOMB;
 row->start_s = kp->ki_start.tv_sec;
 row->start_us = kp->ki_start.tv_usec;
}

/**
 * wpe_platform_proc_row - One attempt to read FreeBSD's row of @pid.
 *
 * ki_start is the uptime at fork plus the boot time of the moment of the call, so the boot time
 * is read before and after the row: when the two differ the clock was stepped between them and
 * boot_moved says so.  One attempt, no arithmetic: what the numbers mean is the owner's.
 */
static inline void wpe_platform_proc_row(long pid, WpePlatformProcRow *row)
{
 int mib[4] = { CTL_KERN, KERN_PROC, KERN_PROC_PID, (int)pid };
 struct kinfo_proc kp;
 struct timeval before, after;
 size_t len = sizeof kp;

 memset(row, 0, sizeof *row);
 row->answer = WPE_PLATFORM_PROC_REFUSED;
 memset(&kp, 0, sizeof kp);
 if (!wpe_platform_boottime(&before))
  return;
 if (sysctl(mib, 4, &kp, &len, NULL, 0) != 0) {
  if (errno == ESRCH)
   row->answer = WPE_PLATFORM_PROC_GONE;
  return;
 }
 if (len == 0) {
  row->answer = WPE_PLATFORM_PROC_GONE;
  return;
 }
 if (!wpe_platform_boottime(&after))
  return;
 wpe_platform_proc_fill(&kp, len, row);
 row->boot_s = before.tv_sec;
 row->boot_us = before.tv_usec;
 row->boot_moved = !wpe_platform_boot_same(&before, &after);
}

#elif WPE_PLATFORM_PROC_TABLE == WPE_PLATFORM_PROC_KINFO2_WALL

/** wpe_platform_stat_ended - Is @stat, a NetBSD process state, one of the kernel's set for "ended"? */
static inline int wpe_platform_stat_ended(int stat)
{
 return stat == SZOMB || stat == SDYING || stat == SDEAD;
}

/**
 * wpe_platform_proc_fill - Put the kinfo_proc2 @kp, @len bytes long, into @row.
 *
 * p_stat is the state of the process's LWP and a dying process still reads asleep there;
 * p_realstat is the process's own.  A zombie keeps no start (p_ustart_sec is 0), which the
 * owner reads as unknown.  A process in the middle of an exec is held by the kernel, which then
 * gives the row without the start too, though the process runs: in_exec says so.
 */
static inline void wpe_platform_proc_fill(const struct kinfo_proc2 *kp, size_t len, WpePlatformProcRow *row)
{
 row->answer = WPE_PLATFORM_PROC_ROW;
 row->got_len = len;
 row->want_len = sizeof *kp;
 row->pid = kp->p_pid;
 row->ended = wpe_platform_stat_ended(kp->p_realstat);
 row->in_exec = !row->ended && kp->p_ustart_sec == 0;
 row->start_s = kp->p_ustart_sec;
 row->start_us = kp->p_ustart_usec;
}

/**
 * wpe_platform_proc_row - One attempt to read NetBSD's row of @pid.
 *
 * NetBSD keeps the wall clock at fork as it was written, so there is no boot time to read and
 * the row is one call.  A pid that is gone gives success with a length of 0.
 */
static inline void wpe_platform_proc_row(long pid, WpePlatformProcRow *row)
{
 int mib[6] = { CTL_KERN, KERN_PROC2, KERN_PROC_PID, (int)pid, (int)sizeof(struct kinfo_proc2), 1 };
 struct kinfo_proc2 kp;
 size_t len = sizeof kp;

 memset(row, 0, sizeof *row);
 row->answer = WPE_PLATFORM_PROC_REFUSED;
 memset(&kp, 0, sizeof kp);
 if (sysctl(mib, 6, &kp, &len, NULL, 0) != 0) {
  if (errno == ESRCH)
   row->answer = WPE_PLATFORM_PROC_GONE;
  return;
 }
 if (len == 0) {
  row->answer = WPE_PLATFORM_PROC_GONE;
  return;
 }
 wpe_platform_proc_fill(&kp, len, row);
}

/* NetBSD's question for the members of the group @pgid, and the row it gives for each. */
typedef struct kinfo_proc2 WpePlatformGroupRow;
#define WPE_PLATFORM_GROUP_MIB(pgid) \
 { CTL_KERN, KERN_PROC2, KERN_PROC_PGRP, (int)(pgid), (int)sizeof(WpePlatformGroupRow), INT_MAX }

#elif WPE_PLATFORM_PROC_TABLE == WPE_PLATFORM_PROC_KINFO_UPTIME_CUT

/**
 * wpe_platform_proc_fill - Put the kinfo_proc @kp, @len bytes long, into @row; its boot time is read by the caller.
 *
 * p_stat belongs to the main thread, and SDEAD there is "the thread is almost gone": the process
 * has ended when PS_ZOMBIE ("dead and ready to be waited for") is set in p_psflags.
 */
static inline void wpe_platform_proc_fill(const struct kinfo_proc *kp, size_t len, WpePlatformProcRow *row)
{
 row->answer = WPE_PLATFORM_PROC_ROW;
 row->got_len = len;
 row->want_len = sizeof *kp;
 row->pid = kp->p_pid;
 row->ended = (kp->p_psflags & PS_ZOMBIE) != 0;
 row->start_s = (long long)kp->p_ustart_sec;
 row->start_us = kp->p_ustart_usec;
}

/**
 * wpe_platform_proc_row - One attempt to read OpenBSD's row of @pid.
 *
 * p_ustart is the uptime at fork plus the boot time of the moment of the call, so the boot time
 * is read before and after the row, as on FreeBSD: when the two differ the clock was stepped
 * between them and boot_moved says so.  One attempt, no arithmetic.  A pid that is gone gives
 * success with a length of 0.
 */
static inline void wpe_platform_proc_row(long pid, WpePlatformProcRow *row)
{
 int mib[6] = { CTL_KERN, KERN_PROC, KERN_PROC_PID, (int)pid, (int)sizeof(struct kinfo_proc), 1 };
 struct kinfo_proc kp;
 struct timeval before, after;
 size_t len = sizeof kp;

 memset(row, 0, sizeof *row);
 row->answer = WPE_PLATFORM_PROC_REFUSED;
 memset(&kp, 0, sizeof kp);
 if (!wpe_platform_boottime(&before))
  return;
 if (sysctl(mib, 6, &kp, &len, NULL, 0) != 0) {
  if (errno == ESRCH)
   row->answer = WPE_PLATFORM_PROC_GONE;
  return;
 }
 if (len == 0) {
  row->answer = WPE_PLATFORM_PROC_GONE;
  return;
 }
 if (!wpe_platform_boottime(&after))
  return;
 wpe_platform_proc_fill(&kp, len, row);
 row->boot_s = before.tv_sec;
 row->boot_us = before.tv_usec;
 row->boot_moved = !wpe_platform_boot_same(&before, &after);
}

#elif WPE_PLATFORM_PROC_TABLE == WPE_PLATFORM_PROC_KINFO_WALL

/** wpe_platform_proc_fill - Put the kinfo_proc @kp, @len bytes long, into @row; p_stat there is the whole process's. */
static inline void wpe_platform_proc_fill(const struct kinfo_proc *kp, size_t len, WpePlatformProcRow *row)
{
 row->answer = WPE_PLATFORM_PROC_ROW;
 row->got_len = len;
 row->want_len = sizeof *kp;
 row->pid = kp->kp_proc.p_pid;
 row->ended = kp->kp_proc.p_stat == SZOMB;
 row->start_s = kp->kp_proc.p_starttime.tv_sec;
 row->start_us = kp->kp_proc.p_starttime.tv_usec;
}

/**
 * wpe_platform_proc_row - One attempt to read macOS's row of @pid.
 *
 * The start is the wall clock at fork, kept as it was written, so no boot time is read with it.
 * proc_pidinfo gives a start too, but refuses the process of another user; this call does not.
 * A pid that is gone gives success with a length of 0.
 */
static inline void wpe_platform_proc_row(long pid, WpePlatformProcRow *row)
{
 int mib[4] = { CTL_KERN, KERN_PROC, KERN_PROC_PID, (int)pid };
 struct kinfo_proc kp;
 size_t len = sizeof kp;

 memset(row, 0, sizeof *row);
 row->answer = WPE_PLATFORM_PROC_REFUSED;
 memset(&kp, 0, sizeof kp);
 if (sysctl(mib, 4, &kp, &len, NULL, 0) != 0) {
  if (errno == ESRCH)
   row->answer = WPE_PLATFORM_PROC_GONE;
  return;
 }
 if (len == 0) {
  row->answer = WPE_PLATFORM_PROC_GONE;
  return;
 }
 wpe_platform_proc_fill(&kp, len, row);
}

/* macOS's question for the members of the group @pgid, and the row it gives for each. */
typedef struct kinfo_proc WpePlatformGroupRow;
#define WPE_PLATFORM_GROUP_MIB(pgid) { CTL_KERN, KERN_PROC, KERN_PROC_PGRP, (int)(pgid) }

#else   /* no reader of a process table here */

/** wpe_platform_proc_row - One attempt to read the table's row of @pid; no reader here, so refused. */
static inline void wpe_platform_proc_row(long pid, WpePlatformProcRow *row)
{
 (void)pid;
 memset(row, 0, sizeof *row);
 row->answer = WPE_PLATFORM_PROC_REFUSED;
}

#endif

#if WPE_PLATFORM_GROUP_ROWS

/* Rows the buffer has room for beyond what the system asked for: members that start meanwhile. */
#define WPE_PLATFORM_GROUP_SPARE 8

/**
 * wpe_platform_group_rows - One attempt at the rows of the members of the group @pgid.
 *
 * The system gives a group's members by one call, the zombies included.
 * Return: how many, with *@rows to be freed; -1 when the system did not tell all of them.
 */
static inline int wpe_platform_group_rows(long pgid, WpePlatformProcRow **rows)
{
 int mib[] = WPE_PLATFORM_GROUP_MIB(pgid);
 const unsigned int names = sizeof mib / sizeof mib[0];
 WpePlatformGroupRow *kp;
 size_t len = 0, room;
 int i, n = -1;

 *rows = NULL;
 if (sysctl(mib, names, NULL, &len, NULL, 0) != 0)
  return -1;
 room = len + WPE_PLATFORM_GROUP_SPARE * sizeof *kp;
 kp = malloc(room);
 if (!kp)
  return -1;
 len = room;
 /* A buffer that came back full may have left some out. */
 if (sysctl(mib, names, kp, &len, NULL, 0) == 0 && len + sizeof *kp <= room) {
  n = (int)(len / sizeof *kp);
  *rows = calloc(n ? (size_t)n : 1, sizeof **rows);
  if (!*rows)
   n = -1;
  for (i = 0; i < n; i++)
   wpe_platform_proc_fill(&kp[i], sizeof *kp, &(*rows)[i]);
 }
 free(kp);
 return n;
}

#endif

#if WPE_PLATFORM_BOOT_CALL && defined(__APPLE__)

#define WPE_PLATFORM_BOOTID_NAME   "kern.bootsessionuuid"
#define WPE_PLATFORM_BOOTID_CHARS  36   /* a uuid as text, without its NUL */

/** wpe_platform_boot_id - macOS's uuid of this boot, in lower case as Linux writes one, into @out: 0, or the errno that
    says why not. */
static inline int wpe_platform_boot_id(char *out, size_t n)
{
 char uuid[WPE_PLATFORM_BOOTID_CHARS + 1];
 size_t len = sizeof uuid, i;

 if (n > 0)
  out[0] = '\0';
 if (n < sizeof uuid)
  return ENOMEM;
 memset(uuid, 0, sizeof uuid);
 if (sysctlbyname(WPE_PLATFORM_BOOTID_NAME, uuid, &len, NULL, 0) != 0)
  return errno;
 if (strnlen(uuid, sizeof uuid) != WPE_PLATFORM_BOOTID_CHARS)
  return EINVAL;
 for (i = 0; i < sizeof uuid; i++)
  out[i] = uuid[i] >= 'A' && uuid[i] <= 'F' ? (char)(uuid[i] - 'A' + 'a') : uuid[i];
 return 0;
}

#elif WPE_PLATFORM_BOOT_CALL

#define WPE_PLATFORM_BOOTID_NAME   "kern.boot_id"
#define WPE_PLATFORM_BOOTID_BYTES  16   /* the kernel's id, opaque bytes */
#define WPE_PLATFORM_HEX_NIBBLE    4
#define WPE_PLATFORM_HEX_MASK      0xf

/** wpe_platform_boot_id - FreeBSD's id of this boot, 32 lower-case hex digits, into @out: 0, or the errno that says why not. */
static inline int wpe_platform_boot_id(char *out, size_t n)
{
 static const char digits[] = "0123456789abcdef";
 unsigned char raw[WPE_PLATFORM_BOOTID_BYTES];
 size_t len = sizeof raw, i;

 if (n > 0)
  out[0] = '\0';
 if (n < 2 * sizeof raw + 1)
  return ENOMEM;
 if (sysctlbyname(WPE_PLATFORM_BOOTID_NAME, raw, &len, NULL, 0) != 0)
  return errno;
 if (len != sizeof raw)
  return EINVAL;
 for (i = 0; i < sizeof raw; i++) {
  out[2 * i] = digits[raw[i] >> WPE_PLATFORM_HEX_NIBBLE];
  out[2 * i + 1] = digits[raw[i] & WPE_PLATFORM_HEX_MASK];
 }
 out[2 * sizeof raw] = '\0';
 return 0;
}

#elif WPE_PLATFORM_PROC_TABLE == WPE_PLATFORM_PROC_KINFO2_WALL || WPE_PLATFORM_PROC_TABLE == WPE_PLATFORM_PROC_KINFO_UPTIME_CUT

#define WPE_PLATFORM_HEX_HALF      16   /* the digits of a 64-bit number */

/** wpe_platform_hex_half - @value as 16 lower-case hex digits at @out, with no NUL. */
static inline void wpe_platform_hex_half(unsigned long long value, char *out)
{
 static const char digits[] = "0123456789abcdef";
 int i;

 for (i = WPE_PLATFORM_HEX_HALF - 1; i >= 0; i--, value /= 16)
  out[i] = digits[value % 16];
}

# if WPE_PLATFORM_PROC_TABLE == WPE_PLATFORM_PROC_KINFO_UPTIME_CUT

#  include <sys/stat.h>

/* /etc/rc empties /var/run at each boot and then writes the kernel's messages there, once. */
#define WPE_PLATFORM_BOOT_RECORD "/var/run/dmesg.boot"

/**
 * wpe_platform_boot_id - A name for this boot of OpenBSD, 32 lower-case hex digits: the nanosecond its record of the
 * kernel's messages was written.  A later change of the clock leaves it alone; the start of the first process does
 * not serve, as the kernel gives it as a distance from a boot time that moves with the clock.
 * Return: 0, or the errno that says why not; ENOENT where the record is not there.
 */
static inline int wpe_platform_boot_id(char *out, size_t n)
{
 struct stat record;

 if (n > 0)
  out[0] = '\0';
 if (n < 2 * WPE_PLATFORM_HEX_HALF + 1)
  return ENOMEM;
 if (lstat(WPE_PLATFORM_BOOT_RECORD, &record) != 0)
  return errno;
 if (!S_ISREG(record.st_mode) || record.st_uid != 0)
  return ENOENT;
 wpe_platform_hex_half((unsigned long long)record.st_mtim.tv_sec, out);
 wpe_platform_hex_half((unsigned long long)record.st_mtim.tv_nsec, out + WPE_PLATFORM_HEX_HALF);
 out[2 * WPE_PLATFORM_HEX_HALF] = '\0';
 return 0;
}

# else

#define WPE_PLATFORM_FIRST_PROCESS 1    /* init: it starts once in a boot and ends with it */

/**
 * wpe_platform_boot_id - A name for this boot of NetBSD, 32 lower-case hex digits: the microsecond its first process
 * started, which the kernel writes once and a later change of the clock leaves alone (kern.boottime moves with it).
 * Return: 0, or the errno that says why not; ENOENT where the administrator hides other users' processes.
 */
static inline int wpe_platform_boot_id(char *out, size_t n)
{
 WpePlatformProcRow first;

 if (n > 0)
  out[0] = '\0';
 if (n < 2 * WPE_PLATFORM_HEX_HALF + 1)
  return ENOMEM;
 wpe_platform_proc_row(WPE_PLATFORM_FIRST_PROCESS, &first);
 if (first.answer != WPE_PLATFORM_PROC_ROW)
  return ENOENT;
 if (first.start_s <= 0)
  return EAGAIN;
 wpe_platform_hex_half((unsigned long long)first.start_s, out);
 wpe_platform_hex_half((unsigned long long)first.start_us, out + WPE_PLATFORM_HEX_HALF);
 out[2 * WPE_PLATFORM_HEX_HALF] = '\0';
 return 0;
}

# endif

#else   /* no call for a boot id here */

/** wpe_platform_boot_id - The kernel's id of this boot into @out: 0, or the errno that says why not (no reader here: ENOENT). */
static inline int wpe_platform_boot_id(char *out, size_t n)
{
 if (n > 0)
  out[0] = '\0';
 return ENOENT;
}

#endif
#endif

/**
 * WPE_PLATFORM_WANTS_MACHINE_ID - The id of this machine, where the system gives one by a call.
 *
 * Linux gives it in /etc/machine-id, which the owner of process identity reads itself.  The others give a
 * host uuid: macOS by gethostuuid, FreeBSD by the string kern.hostuuid, OpenBSD by hw.uuid (a mib, the
 * system has no sysctlbyname) and NetBSD by machdep.dmi.system-uuid, which only root may read there.  The id is
 * the hardware's, so two clones of one disk image on one hardware model still have an id of their own, but
 * two virtual machines cloned from one image may share it: the manual says so.  A system that gives none, or
 * a call that fails, answers an errno and the machine has no id.  Compile-tested by the platform check on
 * each of them; run only on the CI of that system.
 */
#ifdef WPE_PLATFORM_WANTS_MACHINE_ID
# include <errno.h>
# include <stddef.h>
# include <string.h>
# include <unistd.h>
# if defined(__APPLE__)
#  define WPE_PLATFORM_MACHINE_CALL 1
#  include <sys/time.h>
#  define WPE_PLATFORM_UUID_BYTES 16
/** wpe_platform_machine_id - macOS's hardware uuid as 32 lower-case hex digits into @out: 0, or an errno. */
static inline int wpe_platform_machine_id(char *out, size_t n)
{
 static const char digits[] = "0123456789abcdef";
 unsigned char raw[WPE_PLATFORM_UUID_BYTES];
 struct timespec wait = { 1, 0 };
 size_t i;

 if (n > 0)
  out[0] = '\0';
 if (n < 2 * sizeof raw + 1)
  return ENOMEM;
 if (gethostuuid(raw, &wait) != 0)
  return errno ? errno : ENOENT;
 for (i = 0; i < sizeof raw; i++) {
  out[2 * i] = digits[raw[i] >> 4];
  out[2 * i + 1] = digits[raw[i] & 0xf];
 }
 out[2 * sizeof raw] = '\0';
 return 0;
}
# elif defined(__FreeBSD__) || defined(__NetBSD__)
#  define WPE_PLATFORM_MACHINE_CALL 1
#  include <sys/param.h>
#  include <sys/sysctl.h>
#  ifdef __FreeBSD__
#   define WPE_PLATFORM_MACHINE_NAME "kern.hostuuid"
#  else
#   define WPE_PLATFORM_MACHINE_NAME "machdep.dmi.system-uuid"
#  endif
/** wpe_platform_machine_id - The host uuid string of FreeBSD or NetBSD into @out: 0, or an errno. */
static inline int wpe_platform_machine_id(char *out, size_t n)
{
 size_t len = n;

 if (n > 0)
  out[0] = '\0';
 if (n < 2)
  return ENOMEM;
 if (sysctlbyname(WPE_PLATFORM_MACHINE_NAME, out, &len, NULL, 0) != 0)
  return errno ? errno : ENOENT;
 out[n - 1] = '\0';
 return out[0] ? 0 : ENOENT;
}
# elif defined(__OpenBSD__)
#  define WPE_PLATFORM_MACHINE_CALL 1
#  include <sys/param.h>
#  include <sys/sysctl.h>
/** wpe_platform_machine_id - OpenBSD's hw.uuid string into @out: 0, or an errno. */
static inline int wpe_platform_machine_id(char *out, size_t n)
{
 int mib[2] = { CTL_HW, HW_UUID };
 size_t len = n;

 if (n > 0)
  out[0] = '\0';
 if (n < 2)
  return ENOMEM;
 if (sysctl(mib, 2, out, &len, NULL, 0) != 0)
  return errno ? errno : ENOENT;
 out[n - 1] = '\0';
 return out[0] ? 0 : ENOENT;
}
# else
#  define WPE_PLATFORM_MACHINE_CALL 0
/** wpe_platform_machine_id - No call gives this system's machine id (Linux reads its file): ENOENT. */
static inline int wpe_platform_machine_id(char *out, size_t n)
{
 if (n > 0)
  out[0] = '\0';
 return ENOENT;
}
# endif

# define WPE_PLATFORM_CARD_BYTES 6
# if defined(__APPLE__) || defined(__FreeBSD__) || defined(__NetBSD__) || defined(__OpenBSD__)
#  include <sys/types.h>
#  include <sys/socket.h>
#  include <net/if.h>
#  include <net/if_dl.h>
#  include <net/if_types.h>
#  include <ifaddrs.h>
/**
 * wpe_platform_card_address - The hardware address of the machine's first network card.
 *
 * It names a machine whose host uuid cannot be read: NetBSD shows its own to root alone, and a board without
 * the tables of a PC has none.  Any user may read it.  The first card by number is taken, as the kernel
 * numbers the cards it finds at the start before the bridges and tunnels made later.
 * @card: receives the address.
 * Return: 0, or an errno when there is no card.
 */
static inline int wpe_platform_card_address(unsigned char card[WPE_PLATFORM_CARD_BYTES])
{
 struct ifaddrs *all, *one;
 unsigned first = 0;

 if (getifaddrs(&all) != 0)
  return errno ? errno : ENOENT;
 for (one = all; one; one = one->ifa_next) {
  struct sockaddr_dl at;

  if (!one->ifa_addr || one->ifa_addr->sa_family != AF_LINK)
   continue;
  memcpy(&at, one->ifa_addr, offsetof(struct sockaddr_dl, sdl_data));
  if (at.sdl_type != IFT_ETHER || at.sdl_alen != WPE_PLATFORM_CARD_BYTES || (first != 0 && at.sdl_index >= first))
   continue;
  first = at.sdl_index;
  memcpy(card, (const char *)one->ifa_addr + offsetof(struct sockaddr_dl, sdl_data) + at.sdl_nlen,
         WPE_PLATFORM_CARD_BYTES);
 }
 freeifaddrs(all);
 return first != 0 ? 0 : ENOENT;
}
# else
/** wpe_platform_card_address - Not asked where the system's own id can be read: ENOENT. */
static inline int wpe_platform_card_address(unsigned char card[WPE_PLATFORM_CARD_BYTES])
{
 (void)card;
 return ENOENT;
}
# endif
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
 * WPE_HAS_ASYNC_FORK - The C library has _Fork, the fork a signal handler may
 * call: it runs no fork handler and takes no lock.  Without it the crash
 * handler writes its file itself.
 */
#ifdef HAVE__FORK
# define WPE_HAS_ASYNC_FORK 1
#else
# define WPE_HAS_ASYNC_FORK 0
#endif

/**
 * WPE_HAS_GLIBC_HEAP - The C library's heap keeps a block's size in the word
 * before it, and checks a neighbour under its own lock when the block is
 * freed.  Only the crash a test asks for (XWPE_TEST_CRASH=heap) relies on it.
 */
#if defined(__GLIBC__)
# define WPE_HAS_GLIBC_HEAP 1
#else
# define WPE_HAS_GLIBC_HEAP 0
#endif

/**
 * WPE_UNSANITIZED - A function that faults on purpose, for a crash a test asks
 * for: a sanitizer build leaves it alone, so the fault reaches the editor's own
 * crash handler instead of being reported.  Empty where the compiler has no
 * such mark.
 */
#if defined(__has_attribute)
# if __has_attribute(no_sanitize)
#  define WPE_UNSANITIZED __attribute__((noinline, no_sanitize("undefined"), no_sanitize("address")))
# endif
#endif
#ifndef WPE_UNSANITIZED
# define WPE_UNSANITIZED
#endif

/**
 * WPE_X11_DEFAULT_ALTMASK -The X modifier the editor takes as Alt when the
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
 * wpe_platform_adopt_begin - From here until wpe_platform_adopt_end, a
 * grandchild whose own parent ends becomes this process's child.
 *
 * What the user gets: a program started by a helper of the editor's is still
 * the editor's own child, so its exit code and signal reach Messages as they
 * are.  Linux (prctl) and FreeBSD (procctl) have the call.
 * Return: 1 when it holds; 0 where the system has no such call, it refused, or
 * this process adopts already for another reason.
 */
static inline int wpe_platform_adopt_begin(void)
{
#if defined(HAVE_SYS_PRCTL_H) && defined(PR_SET_CHILD_SUBREAPER)
 int already = 1;

 if (prctl(PR_GET_CHILD_SUBREAPER, &already, 0, 0, 0) != 0 || already)
  return 0;
 return prctl(PR_SET_CHILD_SUBREAPER, 1, 0, 0, 0) == 0;
#elif defined(HAVE_SYS_PROCCTL_H) && defined(PROC_REAP_ACQUIRE)
 return procctl(P_PID, 0, PROC_REAP_ACQUIRE, NULL) == 0;
#else
 return 0;
#endif
}

/** wpe_platform_adopt_end - Adopt no more; what was adopted stays a child. */
static inline void wpe_platform_adopt_end(void)
{
#if defined(HAVE_SYS_PRCTL_H) && defined(PR_SET_CHILD_SUBREAPER)
 prctl(PR_SET_CHILD_SUBREAPER, 0, 0, 0, 0);
#elif defined(HAVE_SYS_PROCCTL_H) && defined(PROC_REAP_ACQUIRE)
 procctl(P_PID, 0, PROC_REAP_RELEASE, NULL);
#endif
}

/**
 * wpe_platform_name_thread - Name the calling thread, so a process listing
 * shows what it is.
 * @name: at most 15 characters.
 *
 * Linux (prctl) has the call; elsewhere the thread keeps the process's name.
 */
static inline void wpe_platform_name_thread(const char *name)
{
#if HAVE_DECL_PR_SET_NAME
 prctl(PR_SET_NAME, name, 0, 0, 0);
#else
 (void) name;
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

/**
 * WPE_PLATFORM_GDB_FIRST - The name the system's newer gdb goes by, looked for before "gdb".
 *
 * OpenBSD's base system has gdb 6.3, too old for the editor (it has no auto-load setting to pin),
 * and the package of gdb installs the newer one as egdb.  A user who has the package means that
 * one.  "" where gdb is gdb.
 * WPE_PLATFORM_GDB_OLD_HINT - What an old gdb's user is told to do about it, or NULL.
 */
#if defined(__OpenBSD__)
# define WPE_PLATFORM_GDB_FIRST    "egdb"
# define WPE_PLATFORM_GDB_OLD_HINT "pkg_add gdb gives egdb"
#else
# define WPE_PLATFORM_GDB_FIRST    ""
# define WPE_PLATFORM_GDB_OLD_HINT NULL
#endif

/**
 * WPE_PLATFORM_GDB_PASSES_INTERRUPT - Does gdb hand a SIGINT it gets while its program runs to that
 * program, so that the program stops?
 *
 * NetBSD's gdb (15.1) sends it to its own process group instead, itself among it, and does nothing
 * but answer its own signal from then on (kill(0, SIGINT) without end, seen with ktrace).  There
 * the program is sent the signal and gdb reports the stop as anywhere else.
 */
#if defined(__NetBSD__)
# define WPE_PLATFORM_GDB_PASSES_INTERRUPT 0
#else
# define WPE_PLATFORM_GDB_PASSES_INTERRUPT 1
#endif

/**
 * WPE_PLATFORM_KILL_TRIES - How many times is SIGKILL sent, a pause apart, before it can be taken as sent?
 *
 * NetBSD (10.1) loses it when it comes while the process replaces its program: kill() answers 0, nothing is left
 * pending and the new program runs on (11 of 120 with a process that does nothing but exec, none of 120 without;
 * FreeBSD 16 and OpenBSD 8.0 lost none of 200).  A second one a moment later ends it.
 */
#if defined(__NetBSD__)
# define WPE_PLATFORM_KILL_TRIES 5
#else
# define WPE_PLATFORM_KILL_TRIES 1
#endif

/**
 * WPE_PLATFORM_GDB_CALLS_IN_A_CUT_STEP - May gdb call a function of the program where an interrupt cut a step short?
 *
 * FreeBSD's gdb (15.1) leaves the thread stepping there: the call ends at its first instruction with a SIGTRAP and the
 * program is left inside the function (48 of 48 with gdb alone; a call after another step, or where an interrupt
 * stopped a program that ran, is whole).
 */
#if defined(__FreeBSD__)
# define WPE_PLATFORM_GDB_CALLS_IN_A_CUT_STEP 0
#else
# define WPE_PLATFORM_GDB_CALLS_IN_A_CUT_STEP 1
#endif

/**
 * WPE_PLATFORM_GDB_CALLS_IN_SIGSUSPEND - May gdb call a function of a program that was stopped in sigsuspend or pause?
 *
 * FreeBSD's kernel goes back to the sleep when the debugger lets the program go, whatever its registers say, so the
 * call never begins and gdb answers no more (15.1, measured; a program stopped in read or nanosleep makes the call).
 */
#if defined(__FreeBSD__)
# define WPE_PLATFORM_GDB_CALLS_IN_SIGSUSPEND 0
#else
# define WPE_PLATFORM_GDB_CALLS_IN_SIGSUSPEND 1
#endif

/*
 * WPE_PLATFORM_WANTS_PINNED_SIGNAL - A signal for one process that cannot
 * reach another given its number meanwhile: a file that needs it asks by
 * defining this.  wpe_platform_pin holds the process @pid names now (a
 * descriptor to close, or -1), wpe_platform_pin_signal sends @sig to the one
 * held (0 only asks).  Linux has it (pidfd); WPE_PLATFORM_PINNED_SIGNAL says.
 */
#ifdef WPE_PLATFORM_WANTS_PINNED_SIGNAL
# include <stddef.h>
# include <sys/types.h>
# include <unistd.h>
# if defined(__linux__)
#  include <sys/syscall.h>
# endif
# if defined(SYS_pidfd_open) && defined(SYS_pidfd_send_signal)
#  define WPE_PLATFORM_PINNED_SIGNAL 1
static inline int wpe_platform_pin(pid_t pid)
{
 return (int)syscall(SYS_pidfd_open, pid, 0);
}
static inline int wpe_platform_pin_signal(int held, int sig)
{
 return (int)syscall(SYS_pidfd_send_signal, held, sig, NULL, 0);
}
# else
#  define WPE_PLATFORM_PINNED_SIGNAL 0
# endif
#endif

/*
 * WPE_PLATFORM_VFORK_DEPRECATED - 1 where the system marks vfork as deprecated
 * (macOS): the owner of children then forks to start a command's keeper.
 */
#if defined(__APPLE__)
# define WPE_PLATFORM_VFORK_DEPRECATED 1
#else
# define WPE_PLATFORM_VFORK_DEPRECATED 0
#endif

/*
 * WPE_PLATFORM_WANTS_FOLDER_WAY - Going through folders in a child, with
 * calls that take no lock: a file that needs it asks by defining this.
 * WPE_PLATFORM_FOLDER_WAY opens a folder that is only a way to what is in it
 * (where the system has no such way, it must be one the user may read), and
 * WPE_PLATFORM_GETDENTS64 says that wpe_platform_getdents reads a folder's
 * entries straight from the kernel, as struct wpe_platform_dirent.
 */
#ifdef WPE_PLATFORM_WANTS_FOLDER_WAY
# include <fcntl.h>
# include <stddef.h>
# include <unistd.h>
# if defined(__linux__)
#  include <sys/syscall.h>
# endif
# ifdef O_PATH
#  define WPE_PLATFORM_FOLDER_WAY O_PATH
# elif defined(O_SEARCH)
#  define WPE_PLATFORM_FOLDER_WAY O_SEARCH
# else
#  define WPE_PLATFORM_FOLDER_WAY O_RDONLY
# endif
# if defined(SYS_getdents64)
#  define WPE_PLATFORM_GETDENTS64 1
struct wpe_platform_dirent {
 unsigned long long ino;
 long long off;
 unsigned short len;
 unsigned char type;
 char name[];
};
static inline long wpe_platform_getdents(int fd, void *into, size_t size)
{
 return(syscall(SYS_getdents64, fd, into, size));
}
# else
#  define WPE_PLATFORM_GETDENTS64 0
# endif
#endif

#endif /* WE_PLATFORM_H */
