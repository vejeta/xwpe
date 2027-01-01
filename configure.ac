AC_PREREQ([2.70])
AC_INIT([xwpe], [1.7.0], [juan.mendezr@proton.me], [xwpe],
        [https://codeberg.org/mendezr/xwpe])
AC_CONFIG_SRCDIR([Xwpe.h])
AC_CONFIG_AUX_DIR([build-aux])
AC_CONFIG_HEADERS([config.h])
AC_CANONICAL_HOST
AM_INIT_AUTOMAKE([foreign subdir-objects -Wall])

# Compiler
AC_PROG_CC
# The feature macros (_GNU_SOURCE, _DARWIN_C_SOURCE, _NETBSD_SOURCE, ...)
# are decided here and written into config.h, which is force-included before
# every source file.  No source file sets a feature macro of its own.
AC_USE_SYSTEM_EXTENSIONS
AC_PROG_LN_S
# nm of the toolchain that built the objects (a cross or LTO build's own),
# for tests/check-one-owner.sh.
AC_CHECK_TOOL([NM], [nm], [:])

# Whether the linker can take over malloc and realloc (GNU ld and lld:
# -Wl,--wrap=).  Apple's ld cannot.  tests/test_startplan.c uses it to make
# allocations fail on purpose; where it is missing those rows report SKIP.
AC_MSG_CHECKING([whether the linker supports -Wl,--wrap])
ace_save_LDFLAGS="$LDFLAGS"
LDFLAGS="$LDFLAGS -Wl,--wrap=malloc -Wl,--wrap=realloc"
AC_LINK_IFELSE(
  [AC_LANG_PROGRAM([[#include <stdlib.h>
void *__real_malloc(size_t n);
void *__wrap_malloc(size_t n) { return __real_malloc(n); }
void *__real_realloc(void *p, size_t n);
void *__wrap_realloc(void *p, size_t n) { return __real_realloc(p, n); }]],
     [[free(malloc(1));]])],
  [have_ld_wrap=yes], [have_ld_wrap=no])
LDFLAGS="$ace_save_LDFLAGS"
AC_MSG_RESULT([$have_ld_wrap])
AM_CONDITIONAL([HAVE_LD_WRAP], [test "x$have_ld_wrap" = xyes])

# Whether the compiler can build and run a program under AddressSanitizer.
# tests/test_winlife_poison.c needs it: the poison on a window that ended is a
# sanitizer feature, so that unit is built only where this holds and is
# skipped everywhere else.
AC_MSG_CHECKING([whether programs can be built with -fsanitize=address])
ace_save_CFLAGS="$CFLAGS"
CFLAGS="$CFLAGS -fsanitize=address"
AC_LINK_IFELSE(
  [AC_LANG_PROGRAM([[#include <sanitizer/asan_interface.h>]],
     [[void *p = 0; ASAN_POISON_MEMORY_REGION(&p, sizeof p); ASAN_UNPOISON_MEMORY_REGION(&p, sizeof p);]])],
  [have_asan_units=yes], [have_asan_units=no])
CFLAGS="$ace_save_CFLAGS"
AC_MSG_RESULT([$have_asan_units])
AM_CONDITIONAL([HAVE_ASAN_UNITS], [test "x$have_asan_units" = xyes])

# What a sanitizer program needs after its link before it can run.  The
# address layout randomisation of NetBSD and FreeBSD stops one at its start
# ("not compatible with enabled ASLR") unless the program's own ELF note turns
# it off, which paxctl +a writes on NetBSD and elfctl -e +noaslr on FreeBSD
# (building without PIE is refused the same way there).  Measured, not named
# by system: a program that does not run is marked by the first of the two
# that there is, and the mark becomes the step after the link of every
# sanitizer unit only when the marked program then runs.  ":" (nothing) where
# the program runs as linked, or when cross-compiling.
ASAN_UNIT_RUN_PREP=:
AS_IF([test "x$have_asan_units" = xyes && test "x$cross_compiling" != xyes], [
  AC_PATH_PROG([PAXCTL], [paxctl], [], [$PATH$PATH_SEPARATOR/usr/sbin$PATH_SEPARATOR/sbin])
  AC_PATH_PROG([ELFCTL], [elfctl], [], [$PATH$PATH_SEPARATOR/usr/bin$PATH_SEPARATOR/usr/sbin])
  AC_MSG_CHECKING([what a sanitizer program needs before it runs])
  CFLAGS="$CFLAGS -fsanitize=address"
  asan_run_prep="it does not link"
  AC_LINK_IFELSE([AC_LANG_PROGRAM([[]], [[]])], [
    AS_IF([./conftest$EXEEXT >&AS_MESSAGE_LOG_FD 2>&1], [asan_run_prep=nothing], [
      asan_run_prep="it does not run"
      AS_IF([test -n "$PAXCTL" && "$PAXCTL" +a conftest$EXEEXT >&AS_MESSAGE_LOG_FD 2>&1 &&
             ./conftest$EXEEXT >&AS_MESSAGE_LOG_FD 2>&1],
            [asan_run_prep="paxctl +a"; ASAN_UNIT_RUN_PREP="$PAXCTL +a"],
            [test -n "$ELFCTL" && "$ELFCTL" -e +noaslr conftest$EXEEXT >&AS_MESSAGE_LOG_FD 2>&1 &&
             ./conftest$EXEEXT >&AS_MESSAGE_LOG_FD 2>&1],
            [asan_run_prep="elfctl -e +noaslr"; ASAN_UNIT_RUN_PREP="$ELFCTL -e +noaslr"])])])
  CFLAGS="$ace_save_CFLAGS"
  AC_MSG_RESULT([$asan_run_prep])
])
AC_SUBST([ASAN_UNIT_RUN_PREP])

# The flag that makes an executable export its own functions to the dynamic
# linker, so a C test's hook of a C library function (tests/interpose.h) can
# be found by dladdr under the name the compiler bound it to.  GNU ld, lld,
# and the BSDs' ld take -Wl,-E or -rdynamic; Mach-O exports globals already
# and takes neither, so it measures to nothing.  Each candidate is linked
# with a program that asks dladdr for its own function's exported name.
AC_MSG_CHECKING([for the flag that exports a program's functions to dladdr])
TEST_EXPORT_DYNAMIC=
ace_save_LDFLAGS="$LDFLAGS"
ace_found_export=no
for ace_try in "" "-Wl,-E" "-rdynamic"; do
  LDFLAGS="$ace_save_LDFLAGS $ace_try"
  AC_RUN_IFELSE(
    [AC_LANG_PROGRAM([[#include <dlfcn.h>
#include <string.h>
int ace_exported_probe(void) { return 0; }]],
       [[Dl_info info;
         if (dladdr((void *)ace_exported_probe, &info) == 0 || info.dli_sname == NULL)
           return 1;
         return strcmp(info.dli_sname, "ace_exported_probe") != 0
                || info.dli_saddr != (void *)ace_exported_probe;]])],
    [ace_found_export=yes; TEST_EXPORT_DYNAMIC="$ace_try"],
    [], [ace_found_export=no])
  test "x$ace_found_export" = xyes && break
done
LDFLAGS="$ace_save_LDFLAGS"
if test "x$ace_found_export" = xyes; then
  AC_MSG_RESULT([${TEST_EXPORT_DYNAMIC:-none needed}])
else
  AC_MSG_RESULT([none works])
fi
AC_SUBST([TEST_EXPORT_DYNAMIC])

# Pick a C standard flag that keeps K&R unprototyped '()' semantics (so the
# 1993 code still compiles) and that the compiler actually supports. Modern
# GCC/Clang take -std=gnu17; NetBSD 9's base GCC 7 only knows up to gnu11,
# which has identical K&R-() semantics. Both avoid the C23/gnu23 default where
# 'f()' means 'f(void)'.
AC_MSG_CHECKING([for a usable C standard flag])
XWPE_STDFLAG=
for ace_f in -std=gnu17 -std=gnu11; do
  ace_save_CFLAGS="$CFLAGS"
  CFLAGS="$CFLAGS $ace_f"
  AC_COMPILE_IFELSE([AC_LANG_PROGRAM([], [])], [XWPE_STDFLAG="$ace_f"])
  CFLAGS="$ace_save_CFLAGS"
  test -n "$XWPE_STDFLAG" && break
done
AS_IF([test -z "$XWPE_STDFLAG"], [AC_MSG_RESULT([none])],
  [AC_MSG_RESULT([$XWPE_STDFLAG])])
AC_SUBST([XWPE_STDFLAG])

# Warning flags.  The 1993 code needs two -Wno- flags.  A compiler that
# does not know a -Wno- flag accepts it silently (gcc) or warns on every
# compile (clang: "unknown warning option"), so each one is probed in its
# positive form with -Werror and the -Wno- form is kept only when the
# compiler knows the warning (the idiom of meson's get_supported_arguments).
#
# -Wno-incompatible-pointer-types is deliberately NOT here.  A window's
# payload is asked through the typed accessors of we_winkind.h, so a pointer
# of the wrong kind reaching one of them is exactly the bug the editor used
# to crash on, and the compiler must refuse it rather than let the build
# silence it.  tests/check-window-kind.sh keeps the word out of this file and
# XWPE_WARNFLAGS out of the generated Makefile.
AC_MSG_CHECKING([which warning flags the compiler knows])
XWPE_WARNFLAGS=
for ace_w in int-conversion old-style-declaration; do
  ace_save_CFLAGS="$CFLAGS"
  CFLAGS="$CFLAGS -Werror -W$ace_w"
  AC_COMPILE_IFELSE([AC_LANG_PROGRAM([], [])],
    [XWPE_WARNFLAGS="$XWPE_WARNFLAGS -Wno-$ace_w"])
  CFLAGS="$ace_save_CFLAGS"
done
XWPE_WARNFLAGS=${XWPE_WARNFLAGS# }
AC_MSG_RESULT([${XWPE_WARNFLAGS:-none}])
xwpe_say_warn=${XWPE_WARNFLAGS:-"none (every compile of the 1993 code prints its warnings)"}
AC_SUBST([XWPE_WARNFLAGS])

# Format checking.  -Wformat is what catches a %ld given an off_t (clang has
# it on by default; gcc only with -Wall).  On gcc it also turns on the
# truncation and overflow estimates of fixed-size string writes (22 in the
# editor, 273 in the tests, and one unbounded sprintf at we_edit.c:4162),
# which are another class of finding, so those two are left off the same
# probed way as above until that class is worked through.
AC_MSG_CHECKING([which format flags the compiler knows])
XWPE_FORMATFLAGS=-Wformat
for ace_w in format-truncation format-overflow; do
  ace_save_CFLAGS="$CFLAGS"
  CFLAGS="$CFLAGS -Werror -W$ace_w"
  AC_COMPILE_IFELSE([AC_LANG_PROGRAM([], [])],
    [XWPE_FORMATFLAGS="$XWPE_FORMATFLAGS -Wno-$ace_w"])
  CFLAGS="$ace_save_CFLAGS"
done
AC_MSG_RESULT([$XWPE_FORMATFLAGS])
AC_SUBST([XWPE_FORMATFLAGS])

# A result the editor must read is an error when it is ignored: the refusal
# of a whole formatted text (WPE_FMT_MUST_READ) and, under a fortified libc,
# the C library's own checked results.  The editor's objects only; the
# probe keeps a compiler that does not know the flag building.
AC_MSG_CHECKING([for a flag that makes an ignored result an error])
XWPE_RESULTFLAG=
ace_save_CFLAGS="$CFLAGS"
CFLAGS="$CFLAGS -Werror=unused-result"
AC_COMPILE_IFELSE([AC_LANG_PROGRAM([], [])],
  [XWPE_RESULTFLAG=-Werror=unused-result])
CFLAGS="$ace_save_CFLAGS"
AC_MSG_RESULT([${XWPE_RESULTFLAG:-no}])
AC_SUBST([XWPE_RESULTFLAG])

# A call to an undeclared function is an error, whatever the compiler's
# default: gcc 14 and clang 16 already refuse it, but NetBSD 9's gcc 7 only
# warns, and a build that only warns hides the missing header on exactly the
# system that lacks it.
AC_MSG_CHECKING([for a flag that makes an implicit declaration an error])
XWPE_DECLFLAG=
ace_save_CFLAGS="$CFLAGS"
CFLAGS="$CFLAGS -Werror=implicit-function-declaration"
AC_COMPILE_IFELSE([AC_LANG_PROGRAM([], [])],
  [XWPE_DECLFLAG=-Werror=implicit-function-declaration])
CFLAGS="$ace_save_CFLAGS"
AC_MSG_RESULT([${XWPE_DECLFLAG:-none}])
xwpe_say_decl=${XWPE_DECLFLAG:-"none (a missing header is only a warning)"}
AC_SUBST([XWPE_DECLFLAG])

# What this system provides, as facts.  Each fact is probed once here, written
# into config.h as WPE_HAS_<NAME> (always defined, to 0 or 1) and printed in
# the summary with what its absence turns off.  Sources read the fact through
# we_platform.h and never name an operating system or a system header's
# presence themselves.
AC_DEFUN([WPE_FACT],
  [AS_IF([$2], [wpe_fact_$1=1], [wpe_fact_$1=0])
   AC_DEFINE_UNQUOTED([WPE_HAS_$1], [$wpe_fact_$1],
     [1 when $3, 0 when it does not])])

# The system's own timer descriptors: the Wayland key-repeat timer is one.
AC_CACHE_CHECK([for timerfd], [xwpe_cv_timerfd],
  [AC_LINK_IFELSE([AC_LANG_PROGRAM([[#include <time.h>
#include <sys/timerfd.h>]], [[return timerfd_create(CLOCK_MONOTONIC, TFD_CLOEXEC | TFD_NONBLOCK);]])],
    [xwpe_cv_timerfd=yes], [xwpe_cv_timerfd=no])])
WPE_FACT([TIMERFD], [test "x$xwpe_cv_timerfd" = xyes], [the system has timerfd])
xwpe_say_timerfd=$xwpe_cv_timerfd
AS_IF([test "x$xwpe_cv_timerfd" != xyes],
  [xwpe_say_timerfd="no (the Wayland backend is not built)"])

# Watching folders for changes: the hold of a start that lays a private layer over a folder.
AC_CACHE_CHECK([for inotify], [xwpe_cv_inotify],
  [AC_LINK_IFELSE([AC_LANG_PROGRAM([[#include <sys/inotify.h>]],
     [[return inotify_init1(IN_CLOEXEC | IN_NONBLOCK);]])],
    [xwpe_cv_inotify=yes], [xwpe_cv_inotify=no])])
WPE_FACT([INOTIFY], [test "x$xwpe_cv_inotify" = xyes], [the system has inotify])
xwpe_say_inotify=$xwpe_cv_inotify
AS_IF([test "x$xwpe_cv_inotify" != xyes],
  [xwpe_say_inotify="no (a start with a private layer over a folder is refused: its folders cannot be watched)"])

# A memory file with no name in the file system: the Wayland shm pool.
AC_CACHE_CHECK([for memfd_create], [xwpe_cv_memfd_create],
  [AC_LINK_IFELSE([AC_LANG_PROGRAM([[#include <sys/mman.h>]],
     [[return memfd_create("x", MFD_CLOEXEC);]])],
    [xwpe_cv_memfd_create=yes], [xwpe_cv_memfd_create=no])])
WPE_FACT([MEMFD_CREATE], [test "x$xwpe_cv_memfd_create" = xyes], [the system has memfd_create])
xwpe_say_memfd=$xwpe_cv_memfd_create
AS_IF([test "x$xwpe_cv_memfd_create" != xyes],
  [xwpe_say_memfd="no (the Wayland shm pool is an unlinked file in XDG_RUNTIME_DIR)"])

# Closing the descriptors a program inherits: close_range (Linux 5.9 with
# glibc 2.34, FreeBSD 13) closes a span in one call, closefrom (the BSDs,
# glibc 2.34 as a library routine) everything above a number.  The probe
# compiles against the declaration, so a library that has the symbol and no
# prototype counts as "no".
AC_CACHE_CHECK([for close_range], [xwpe_cv_close_range],
  [AC_LINK_IFELSE([AC_LANG_PROGRAM([[#include <unistd.h>]],
     [[return close_range(3, ~0U, 0);]])],
    [xwpe_cv_close_range=yes], [xwpe_cv_close_range=no])])
WPE_FACT([CLOSE_RANGE], [test "x$xwpe_cv_close_range" = xyes], [the system has close_range])
xwpe_say_close_range=$xwpe_cv_close_range
AS_IF([test "x$xwpe_cv_close_range" != xyes],
  [xwpe_say_close_range="no (a loop over the descriptor table closes a child's inherited descriptors, closefrom for its tail where the system has it)"])

# closefrom counts only where it is a thin call into the kernel: on Solaris
# and illumos it walks /proc and may allocate memory, which a child of a
# threaded process must not do between fork and exec; Linux has no such
# system call, and glibc's library routine lists /proc and aborts the child
# when it cannot close.
AC_CACHE_CHECK([for closefrom], [xwpe_cv_closefrom],
  [AC_LINK_IFELSE([AC_LANG_PROGRAM([[#include <unistd.h>]],
     [[closefrom(3); return 0;]])],
    [xwpe_cv_closefrom=yes], [xwpe_cv_closefrom=no])])
AS_CASE([$host_os],
  [solaris*|illumos*|*linux*], [xwpe_closefrom_thin=no],
  [xwpe_closefrom_thin=yes])
WPE_FACT([CLOSEFROM],
  [test "x$xwpe_cv_closefrom" = xyes && test "x$xwpe_closefrom_thin" = xyes],
  [the system has a closefrom that is a thin call into the kernel])
xwpe_say_closefrom=$xwpe_cv_closefrom
AS_IF([test "x$xwpe_cv_closefrom" != xyes],
  [xwpe_say_closefrom="no (a loop over the descriptor table closes a child's inherited descriptors)"],
  [test "x$xwpe_closefrom_thin" != xyes],
  [xwpe_say_closefrom="not used (a library routine that walks /proc here; close_range, else a loop, closes a child's inherited descriptors)"])

# The Linux virtual console's ioctls: the keyboard-state probe and GPM's
# console check.  The headers are the Linux kernel's own.
AC_CACHE_CHECK([for the Linux console ioctls], [xwpe_cv_linux_console],
  [AC_COMPILE_IFELSE([AC_LANG_PROGRAM([[#include <sys/ioctl.h>
#include <linux/kd.h>
#include <linux/vt.h>]], [[struct vt_stat s; char c = 6;
 (void) s; (void) c; return KDGETMODE + VT_GETSTATE + TIOCLINUX;]])],
    [xwpe_cv_linux_console=yes], [xwpe_cv_linux_console=no])])
WPE_FACT([LINUX_CONSOLE], [test "x$xwpe_cv_linux_console" = xyes], [the system has the Linux console ioctls])
xwpe_say_console=$xwpe_cv_linux_console
AS_IF([test "x$xwpe_cv_linux_console" != xyes],
  [xwpe_say_console="no (no console keyboard probe, no GPM console check)"])

# The Linux routing table's own interface: one netlink dump lists every route
# of the main table, the VPN's and the bridges' included, which the sandbox's
# route table must refuse as it refuses the machine's own network.
AC_CACHE_CHECK([for netlink route dumps], [xwpe_cv_netlink_routes],
  [AC_COMPILE_IFELSE([AC_LANG_PROGRAM([[#include <sys/socket.h>
#include <linux/netlink.h>
#include <linux/rtnetlink.h>]], [[struct rtmsg r; struct nlmsghdr n; (void) r; (void) n;
 return AF_NETLINK + NETLINK_ROUTE + RTM_GETROUTE + RTA_DST + RTA_TABLE;]])],
    [xwpe_cv_netlink_routes=yes], [xwpe_cv_netlink_routes=no])])
WPE_FACT([NETLINK_ROUTES], [test "x$xwpe_cv_netlink_routes" = xyes], [the system has netlink route dumps])
xwpe_say_netlink_routes=$xwpe_cv_netlink_routes
AS_IF([test "x$xwpe_cv_netlink_routes" != xyes],
  [xwpe_say_netlink_routes="no (no sandbox network: the routes of this machine cannot be listed to be refused)"])

# Which process a pid is now, and which boot this is (we_procid.c).  Each system gives them
# its own way and the way is measured on that system alone: the Linux files are read only
# where the system is Linux.  FreeBSD, NetBSD, OpenBSD and macOS are read through sysctl; any other
# system is read as "not known".  What can be compiled against (the members, the calls) is
# probed; what a value means (uptime kept, or the wall clock kept) is not, so the system is
# named by host_os, as for closefrom above, and we_platform.h names it again by the compiler's
# macro.  Each fact needs every call its reader makes: FreeBSD reads its boot time by name
# (sysctlbyname), OpenBSD by number (sysctl), NetBSD and macOS need no boot time.  On macOS
# p_starttime is a macro for a member of a union, which the probe takes as it takes a name.
AC_CHECK_HEADERS([sys/sysctl.h sys/user.h], [], [],
  [[#include <sys/types.h>
#include <sys/param.h>]])
AC_CHECK_FUNCS([sysctl sysctlbyname])
# AIX's C library has no flock: we_platform.h stands in with a record lock.
AC_CHECK_FUNCS([flock])
AC_CHECK_MEMBERS([struct kinfo_proc.ki_start, struct kinfo_proc.p_ustart_sec, struct kinfo_proc2.p_ustart_sec, struct kinfo_proc.kp_proc.p_starttime], [], [],
  [[#include <sys/types.h>
#include <sys/param.h>
#include <sys/time.h>
#include <sys/queue.h>
#include <sys/sysctl.h>
#ifdef HAVE_SYS_USER_H
# include <sys/user.h>
#endif]])
AS_CASE([$host_os],
  [*linux*], [xwpe_proc_system=linux],
  [freebsd*], [xwpe_proc_system=freebsd],
  [netbsd*], [xwpe_proc_system=netbsd],
  [openbsd*], [xwpe_proc_system=openbsd],
  [darwin*], [xwpe_proc_system=darwin],
  [xwpe_proc_system=none])
xwpe_proc_start=no
xwpe_proc_boot=no
AS_CASE([$xwpe_proc_system],
  [linux], [xwpe_proc_start=yes; xwpe_proc_boot=yes],
  [freebsd],
    [AS_IF([test "x$ac_cv_member_struct_kinfo_proc_ki_start:$ac_cv_func_sysctl:$ac_cv_func_sysctlbyname" = xyes:yes:yes], [xwpe_proc_start=yes])
     AS_IF([test "x$ac_cv_func_sysctlbyname" = xyes], [xwpe_proc_boot=yes])],
  [darwin],
    [AS_IF([test "x$ac_cv_member_struct_kinfo_proc_kp_proc_p_starttime:$ac_cv_func_sysctl" = xyes:yes], [xwpe_proc_start=yes])
     AS_IF([test "x$ac_cv_func_sysctlbyname" = xyes], [xwpe_proc_boot=yes])],
  [netbsd],
    [AS_IF([test "x$ac_cv_member_struct_kinfo_proc2_p_ustart_sec:$ac_cv_func_sysctl" = xyes:yes], [xwpe_proc_start=yes])],
  [openbsd],
    [AS_IF([test "x$ac_cv_member_struct_kinfo_proc_p_ustart_sec:$ac_cv_func_sysctl" = xyes:yes], [xwpe_proc_start=yes])])
WPE_FACT([PROCESS_START], [test "x$xwpe_proc_start" = xyes], [the system gives a process's start time])
AS_CASE([$xwpe_proc_system:$xwpe_proc_start],
  [linux:yes],   [xwpe_say_process_start="/proc/PID/stat field 22 (Linux)"],
  [freebsd:yes], [xwpe_say_process_start="FreeBSD kinfo_proc ki_start minus kern.boottime"],
  [netbsd:yes],  [xwpe_say_process_start="NetBSD kinfo_proc2 p_ustart (the wall clock at fork)"],
  [openbsd:yes], [xwpe_say_process_start="OpenBSD kinfo_proc p_ustart minus kern.boottime"],
  [darwin:yes],  [xwpe_say_process_start="macOS kinfo_proc p_starttime (the wall clock at fork)"],
  [xwpe_say_process_start="no (a record left by an editor that ended is tied to its process number alone)"])
WPE_FACT([BOOT_ID], [test "x$xwpe_proc_boot" = xyes], [the system gives an id of this boot])
AS_CASE([$xwpe_proc_system:$xwpe_proc_boot],
  [linux:yes],   [xwpe_say_boot_id="/proc/sys/kernel/random/boot_id (Linux)"],
  [freebsd:yes], [xwpe_say_boot_id="kern.boot_id (FreeBSD)"],
  [darwin:yes],  [xwpe_say_boot_id="kern.bootsessionuuid (macOS)"],
  [netbsd:no],   [xwpe_say_boot_id="no (NetBSD has none: the start time, a wall clock, tells a process of another boot)"],
  [openbsd:no],  [xwpe_say_boot_id="no (OpenBSD has none: the start time, the uptime at fork, tells a process of another boot)"],
  [xwpe_say_boot_id="no (the start time alone tells a process of another boot)"])

# The time fields of struct stat: POSIX 2008 names them st_mtim and st_ctim,
# macOS st_mtimespec and st_ctimespec.  The built-outputs store keeps the
# nanoseconds; where neither exists it keeps whole seconds.
AC_CHECK_MEMBERS([struct stat.st_mtim, struct stat.st_ctim,
                  struct stat.st_mtimespec, struct stat.st_ctimespec],
                 [], [], [[#include <sys/types.h>
#include <sys/stat.h>]])

# What the owner of "is this the object I saw" (we_seen.c) can ask a system:
# the birth time of a file (statx and its STATX_BTIME on Linux, st_birthtim on
# FreeBSD and NetBSD, st_birthtimespec on macOS).  A system with none of them
# still builds: a touched file is then "not proven the same" and the user is
# asked.  STATX_BTIME is declared from glibc 2.28; older headers have no
# struct statx.
AC_CHECK_MEMBERS([struct stat.st_birthtim, struct stat.st_birthtimespec],
                 [], [], [[#include <sys/types.h>
#include <sys/stat.h>]])
AC_CHECK_FUNCS([statx])
# posix_fallocate: the room an in-place write reserves (OpenBSD's libc has none).
AC_CHECK_FUNCS([posix_fallocate])
# _Fork: the crash handler has a child write the crash file (no handler, no lock).
AC_CHECK_FUNCS([_Fork])
AC_CHECK_DECLS([STATX_BTIME], [], [], [[#include <fcntl.h>
#include <sys/types.h>
#include <sys/stat.h>]])
xwpe_say_birth="no birth time: a file touched in place asks before Save"
AS_IF([test "x$ac_cv_func_statx" = xyes && test "x$ac_cv_have_decl_STATX_BTIME" = xyes],
  [xwpe_say_birth="statx (a file touched in place is still told from a new one)"],
  [test "x$ac_cv_member_struct_stat_st_birthtim" = xyes],
  [xwpe_say_birth="st_birthtim (a file touched in place is still told from a new one)"],
  [test "x$ac_cv_member_struct_stat_st_birthtimespec" = xyes],
  [xwpe_say_birth="st_birthtimespec (a file touched in place is still told from a new one)"])

# The name of the file system a test ran on (tests/seen_rows.h): Linux says it
# in f_type of statfs (<sys/vfs.h>), the BSDs and macOS in f_fstypename
# (<sys/mount.h>).
AC_CHECK_HEADERS([sys/vfs.h])
# getmntent's header: the C test that plays the BSDs' table of mounts reads
# its own table with it.
AC_CHECK_HEADER([mntent.h], [have_mntent=yes], [have_mntent=no])
AM_CONDITIONAL([HAVE_MNTENT], [test "x$have_mntent" = xyes])
AC_CHECK_MEMBERS([struct statfs.f_fstypename], [], [], [[#include <sys/param.h>
#include <sys/mount.h>]])

AS_IF([test "x$ac_cv_member_struct_stat_st_mtim" = xyes],
  [xwpe_say_stat="st_mtim (nanoseconds)"],
  [test "x$ac_cv_member_struct_stat_st_mtimespec" = xyes],
  [xwpe_say_stat="st_mtimespec (nanoseconds)"],
  [xwpe_say_stat="whole seconds only (a build in the same second as an edit looks current)"])

# A stream over bytes in memory that owns them: the read owner (we_read.c)
# hands a read under a bound back as a stream whose fclose frees the bytes, so
# a caller that only closes the stream leaks nothing and a reader is given no
# byte the file does not hold.  glibc and musl give fopencookie, the BSDs and
# macOS funopen; fmemopen does neither (with a buffer of the caller's the close
# leaks it, with none of its own a read runs to the end of the buffer it was
# given, which on NetBSD hands the reader a byte the file does not hold).
# FreeBSD gives both and is asked for fopencookie first, so it takes the cookie
# branch: the same read, seek and release in the shape its own prototype asks
# for, and the FreeBSD job of the CI builds it and runs the read owner's rows.
# A system with neither (illumos, AIX) holds the bytes in a temporary file the
# stream owns, so "none" below is still a stream the caller only closes.
AC_CHECK_FUNCS([fopencookie funopen])
xwpe_say_memstream="none (a bounded read is a stream over a temporary file)"
AS_IF([test "x$ac_cv_func_fopencookie" = xyes],
  [xwpe_say_memstream="fopencookie (a bounded read is a stream the caller only closes)"],
  [test "x$ac_cv_func_funopen" = xyes],
  [xwpe_say_memstream="funopen (a bounded read is a stream the caller only closes)"])

# The math library.  we_render_cairo.c calls floor and ceil.  Linux and
# FreeBSD find them through libcairo's own dependency on libm, but OpenBSD's
# linker does not look through a dependency (the same reason freetype2 is
# named below), so libm is named directly where it is a library of its own.
# It goes into LIBM (a we_LDADD slot), not the global LIBS.
ace_save_LIBS="$LIBS"
LIBM=
AC_SEARCH_LIBS([floor], [m],
  [xwpe_say_libm="in libc"
   AS_IF([test "x$ac_cv_search_floor" != "xnone required"],
     [LIBM="$ac_cv_search_floor"; xwpe_say_libm="$LIBM"])],
  [xwpe_say_libm="not found: the link fails on floor and ceil"])
LIBS="$ace_save_LIBS"
AC_SUBST([LIBM])

# iconv: which letter a byte of an 8-bit locale is.  A wide character is
# Unicode in every locale on glibc and musl only, so the C library cannot be
# asked on macOS and the BSDs.  glibc, musl, FreeBSD and NetBSD have iconv in
# libc; macOS has it in a library of its own.  The program includes the header
# because GNU libiconv's renames the functions: header and library must match.
# OpenBSD has no iconv, and no locale that would need it.
ace_save_LIBS="$LIBS"
LIBICONV=
xwpe_say_iconv="no (letters of an 8-bit locale are the C library's wide characters)"
for xwpe_iconv_lib in "" "-liconv"; do
  LIBS="$xwpe_iconv_lib $ace_save_LIBS"
  AC_MSG_CHECKING([for iconv with "$xwpe_iconv_lib"])
  AC_LINK_IFELSE([AC_LANG_PROGRAM([[#include <iconv.h>]],
      [[iconv_t cd = iconv_open("UTF-8", "ISO-8859-15");
        return iconv_close(cd);]])],
    [AC_MSG_RESULT([yes])
     AC_DEFINE([HAVE_ICONV], [1], [Define to 1 if iconv converts between codesets.])
     LIBICONV="$xwpe_iconv_lib"
     xwpe_say_iconv="yes $xwpe_iconv_lib"
     break],
    [AC_MSG_RESULT([no])])
done
LIBS="$ace_save_LIBS"
AC_SUBST([LIBICONV])

# --- Optional: documentation tools ---
AC_CHECK_PROG([TEXI2ANY], [texi2any], [texi2any], [:])
AC_CHECK_PROG([PANDOC], [pandoc], [pandoc], [:])

# --- Required: ncursesw (wide character curses) ---
# Probe, in order: an ncursesw.pc (Linux/FreeBSD); an ncurses.pc (NetBSD pkgsrc,
# whose wide-char build ships only 'ncurses.pc' and carries the crucial
# -I.../ncurses include path + -DNCURSES_WIDECHAR); finally a direct link check
# for OpenBSD, which keeps wide-char curses (with the mouse API) in its base
# system and provides no pkg-config file.
# The summary names the one that was taken: on NetBSD and OpenBSD it is not ncursesw.
PKG_CHECK_MODULES([NCURSESW], [ncursesw], [xwpe_say_curses="ncursesw (via pkg-config)"],
  [PKG_CHECK_MODULES([NCURSESW], [ncurses], [xwpe_say_curses="ncurses (via pkg-config)"],
    [ace_save_LIBS="$LIBS"
     AC_SEARCH_LIBS([get_wch], [ncursesw curses],
       [AS_IF([test "x$ac_cv_search_get_wch" = "xnone required"],
          [NCURSESW_LIBS=""], [NCURSESW_LIBS="$ac_cv_search_get_wch"])],
       [AC_MSG_ERROR([wide-character curses (ncursesw) is required. Install libncurses-dev or ncurses-devel.])])
     LIBS="$ace_save_LIBS"
     xwpe_say_curses="the system's own ($ac_cv_search_get_wch)"
     NCURSESW_CFLAGS=""
     AC_SUBST([NCURSESW_CFLAGS])
     AC_SUBST([NCURSESW_LIBS])])])

# --- Optional: ncurses extended-colour API (init_extended_pair/_color) ---
# Drives LSP semantic-token truecolor on the console.  Present in ncurses 6
# (Linux, FreeBSD ports, NetBSD pkgsrc) but absent from OpenBSD's base curses,
# where linking it fails; probe for it and fall back to the 16-colour path when
# it is missing (see e_t_sem_tc_set in we_term.c).
ace_save_LIBS="$LIBS"
LIBS="$NCURSESW_LIBS $LIBS"
AC_CHECK_FUNCS([init_extended_pair])
# keybound() (an ncurses extension) gives the bytes behind a key code, so a
# modified key that terminfo files under another key's capability (st's
# Ctrl-End is ked) is decoded by its bytes; without it those keys do nothing.
AC_CHECK_FUNCS([keybound])
LIBS="$ace_save_LIBS"

# --- json-c: wire format for the DAP debug client (Go/Rust/Scala) ---
PKG_CHECK_MODULES([JSONC], [json-c], [],
  [AC_MSG_ERROR([json-c is required for the DAP debug client. Install libjson-c-dev.])])

# --- PCRE2: the engine Find runs on (we_rowfind.c) ---
# What the code calls is old; what moves with the version is the reading of a
# few constructs, and the dialect translator spells each of those itself.  The
# floor is the oldest system the editor is packaged for.  The summary says the
# version and whether the JIT is there, measured by running it (a cross build
# says unknown): Find answers the same either way.
PKG_CHECK_MODULES([PCRE2], [libpcre2-8 >= 10.42], [],
  [AC_MSG_ERROR([PCRE2 10.42 or later is required for Find. Install libpcre2-dev (Debian, Ubuntu), pcre2-devel (Fedora, openSUSE) or pcre2 (Arch, Homebrew, FreeBSD, OpenBSD, NetBSD).])])
xwpe_pcre2_version=`$PKG_CONFIG --modversion libpcre2-8`
xwpe_save_CFLAGS="$CFLAGS"; xwpe_save_LIBS="$LIBS"
CFLAGS="$CFLAGS $PCRE2_CFLAGS"; LIBS="$LIBS $PCRE2_LIBS"
AC_CACHE_CHECK([whether PCRE2 has a JIT here], [xwpe_cv_pcre2_jit],
  [AC_RUN_IFELSE([AC_LANG_PROGRAM([[#define PCRE2_CODE_UNIT_WIDTH 8
#include <pcre2.h>]], [[int err; PCRE2_SIZE off; pcre2_code *c =
   pcre2_compile((PCRE2_SPTR)"a+", PCRE2_ZERO_TERMINATED, 0, &err, &off, NULL);
 return c == NULL || pcre2_jit_compile(c, PCRE2_JIT_COMPLETE) != 0;]])],
    [xwpe_cv_pcre2_jit=yes], [xwpe_cv_pcre2_jit=no], [xwpe_cv_pcre2_jit=unknown])])
CFLAGS="$xwpe_save_CFLAGS"; LIBS="$xwpe_save_LIBS"
xwpe_say_find_engine="PCRE2 $xwpe_pcre2_version, JIT $xwpe_cv_pcre2_jit"

# --- Optional: build the X11 binaries against the libx11-compat shim ---
# libx11-compat (codeberg.org/mendezr/xwpe's upstream shim; canonical at
# github.com/sysprog21/libx11-compat) is a drop-in X11->SDL translation layer:
# it provides libX11/libXft/libXext on top of SDL2, so the ordinary X11 build
# runs natively on macOS (pixel-exact Retina, live-resize, mixed-DPI) with NO
# XQuartz, and on any host with SDL2.  Point --with-libx11-compat at a prefix
# whose include/ has the X11 + Xft headers and lib/ has libX11.so, libXft.so and
# libXext.so (the shim installs these as aliases of libX11-compat.so etc.).  The
# shim renders through Xft only, so this path skips the Cairo/Pango/vterm stack
# (and, transitively, the native Wayland backend).  xwpe already carries the
# optional shim hooks (the live-resize reflow registration in we_xterm.c and the
# _LIBX11_COMPAT_HIDPI_SCALE atom read in WeXterm.c); they are inert against a
# real libX11 and activate automatically when the shim provides the symbols.
AC_ARG_WITH([libx11-compat],
  [AS_HELP_STRING([--with-libx11-compat@<:@=PREFIX@:>@],
     [Build the X11 binaries against the libx11-compat X11->SDL shim (native macOS, no XQuartz)])],
  [], [with_libx11_compat=no])

libx11_compat_prefix=
AS_IF([test "x$with_libx11_compat" != xno], [
  AS_IF([test "x$with_libx11_compat" = xyes],
    [AC_MSG_ERROR([--with-libx11-compat needs a prefix: --with-libx11-compat=/path/to/libx11-compat-install])],
    [libx11_compat_prefix="$with_libx11_compat"])
  AS_IF([test ! -d "$libx11_compat_prefix/include" -o ! -d "$libx11_compat_prefix/lib"],
    [AC_MSG_ERROR([libx11-compat prefix '$libx11_compat_prefix' must contain include/ and lib/])])
])

# The shim's functions the editor calls (we_xterm.c) are weak references, so
# a build against a real libX11, which has none of them, links and finds each
# one NULL at run time.  An ELF linker leaves an absent weak reference to the
# loader by itself.  The Mach-O linker refuses it unless the symbol is named
# with -U, which turns it into a lookup at run time that comes back NULL: the
# XQuartz build on macOS did not link without it.  The AIX linker refuses it
# in any form: there the calls are left out of the build.
xwpe_shim_hooks="libx11CompatRegisterLiveResizeReflow libx11CompatSetOptionAsMeta"
xwpe_say_shim_hooks="not used (no X11)"
m4_define([WPE_WEAK_ABSENT_PROGRAM],
  [AC_LANG_PROGRAM([[extern void xwpe_weak_absent(void) __attribute__((weak));]],
     [[return xwpe_weak_absent ? 1 : 0;]])])

# --- Optional: X11 ---
AC_ARG_WITH([x],
  [AS_HELP_STRING([--without-x], [Disable X11 support])],
  [], [with_x=yes])

have_x11=no
x11_backend="none (X11 disabled)"
# What the user named with --x-includes / --x-libraries, read before
# AC_PATH_XTRA's AC_PATH_X (expanded ahead of the block below) fills both in.
xwpe_x_dirs_named=$x_includes$x_libraries
AS_IF([test "x$with_x" != xno], [
  AS_IF([test "x$with_libx11_compat" != xno], [
    # Link the X11 build against the shim instead of the system/XQuartz libX11.
    have_x11=yes
    x11_backend="libx11-compat shim ($libx11_compat_prefix)"
    X_CFLAGS="-I$libx11_compat_prefix/include"
    X_LIBS="-L$libx11_compat_prefix/lib -Wl,-rpath,$libx11_compat_prefix/lib -lX11 -lXext"
    xwpe_say_shim_hooks="linked from the shim"
  ], [
    # libX11 comes from the same pkg-config that finds Xft, Cairo and Pango
    # below, whose .pc files require x11: one X stack on the link line.
    # AC_PATH_XTRA looks elsewhere (on macOS /usr/X11, which is XQuartz's
    # own libraries), and its -L put first made -lcairo, -lfontconfig and
    # -lfreetype resolve there too while Pango brought Homebrew's, so the
    # XQuartz build loaded two Cairos and crashed in its first Pango call.
    # AC_PATH_XTRA stays for a system without x11.pc and for a user who
    # names the X directories with --x-includes or --x-libraries.
    xwpe_x11_from_pc=no
    AS_IF([test "x$xwpe_x_dirs_named" = xNONENONE],
      [PKG_CHECK_MODULES([X11PC], [x11], [xwpe_x11_from_pc=yes], [:])])
    AS_IF([test "x$xwpe_x11_from_pc" = xyes], [
      have_x11=yes
      x11_backend="system libX11 (pkg-config x11)"
      X_CFLAGS=$X11PC_CFLAGS
      X_LIBS=$X11PC_LIBS
    ], [
      AC_PATH_XTRA
      AS_IF([test "x$no_x" != xyes], [
        have_x11=yes
        x11_backend="system libX11"
        X_LIBS="$X_LIBS $X_PRE_LIBS -lX11 $X_EXTRA_LIBS"
      ])
    ])
    AS_IF([test "x$have_x11" = xyes], [
      AC_CACHE_CHECK([how a weak reference to an absent function links],
        [xwpe_cv_weak_absent],
        [xwpe_cv_weak_absent=no
         AC_LINK_IFELSE([WPE_WEAK_ABSENT_PROGRAM], [xwpe_cv_weak_absent=as-is], [
           xwpe_save_LDFLAGS=$LDFLAGS
           LDFLAGS="$LDFLAGS -Wl,-U,_xwpe_weak_absent"
           AC_LINK_IFELSE([WPE_WEAK_ABSENT_PROGRAM], [xwpe_cv_weak_absent=-U])
           LDFLAGS=$xwpe_save_LDFLAGS])])
      AS_CASE([$xwpe_cv_weak_absent],
        [as-is], [xwpe_say_shim_hooks="weak, absent here (they do nothing)"],
        [-U], [for xwpe_hook in $xwpe_shim_hooks; do
                 X_LIBS="$X_LIBS -Wl,-U,_$xwpe_hook"
               done
               xwpe_say_shim_hooks="weak, absent here, looked up at run time with -Wl,-U (they do nothing)"],
        [AC_DEFINE([NO_X11_SHIM_HOOKS], [1],
           [Define if the linker refuses a weak reference to an absent function: the libx11-compat calls are left out])
         xwpe_say_shim_hooks="left out (this linker refuses an absent weak function)"])
    ])
  ])
])
AC_SUBST([X_CFLAGS])
AC_SUBST([X_LIBS])

# libX11 1.7 and later let a program give Xlib an exit handler that returns,
# so the editor can save the user's windows before it ends when the X server
# goes away.  Older libX11 and the libx11-compat shim may lack it: the I/O
# error handler then saves and exits itself.
AS_IF([test "x$have_x11" = xyes], [
  xwpe_save_LIBS=$LIBS
  LIBS="$X_LIBS $LIBS"
  AC_CHECK_FUNCS([XSetIOErrorExitHandler])
  LIBS=$xwpe_save_LIBS
])

# Xlib's keyboard extension has its headers in a package of their own on some
# systems (AIX: X11.adt.ext), and XKBlib.h does not compile without them.  The
# editor then reads the core keyboard map.
xwpe_say_xkb="not used (no X11)"
AS_IF([test "x$have_x11" = xyes], [
  xwpe_save_CPPFLAGS=$CPPFLAGS
  CPPFLAGS="$X_CFLAGS $CPPFLAGS"
  AC_CHECK_HEADERS([X11/XKBlib.h], [xwpe_say_xkb="XKB"],
    [xwpe_say_xkb="core map (no usable X11/XKBlib.h): two layouts are read"],
    [#include <X11/Xlib.h>])
  CPPFLAGS=$xwpe_save_CPPFLAGS
])

AS_IF([test "x$have_x11" != xyes], [
  AC_DEFINE([NO_XWINDOWS], [1], [Define if X11 support is not available])
])
AM_CONDITIONAL([HAVE_X11], [test "x$have_x11" = xyes])

# --- One font stack ---
# A library that brings its own libfreetype or libfontconfig beside the ones
# in libX11's folder makes the editor load two copies of each, and an object
# made by one copy and handed to the other crashes (tests/check-one-x-stack.sh).
# NetBSD has it: X11R7 holds libX11, Xft, fontconfig and freetype, and pkgsrc
# holds Cairo and Pango with fontconfig and freetype of their own.  The
# user's PKG_CONFIG_PATH is honoured as it is.  Only when what it finds brings
# a second stack is the folder of libX11's .pc files searched first, for that
# library alone: if that gives one stack it is taken, else the library is left
# out (auto) or warned about (asked for with --with-xft or --with-cairo), and
# the summary says which.
xwpe_x11_libdir=
xwpe_note_xft=
xwpe_note_cairo=
AS_IF([test "x$xwpe_x11_from_pc" = xyes],
  [xwpe_x11_libdir=`$PKG_CONFIG --variable=libdir x11 2>/dev/null`])

# xwpe_dir_has_font_libs DIR -- DIR holds a libfreetype or a libfontconfig.
xwpe_dir_has_font_libs() {
  for xwpe_f in "$[1]"/libfreetype.* "$[1]"/libfontconfig.*; do
    test -e "$xwpe_f" && return 0
  done
  return 1
}

# xwpe_second_font_stack MODULE -- MODULE (a pkg-config name) comes from a
# folder other than libX11's, and both folders hold font libraries.
xwpe_second_font_stack() {
  test -n "$xwpe_x11_libdir" || return 1
  xwpe_mod_libdir=`$PKG_CONFIG --variable=libdir "$[1]" 2>/dev/null`
  test -n "$xwpe_mod_libdir" || return 1
  test "x$xwpe_mod_libdir" != "x$xwpe_x11_libdir" || return 1
  xwpe_dir_has_font_libs "$xwpe_mod_libdir" && xwpe_dir_has_font_libs "$xwpe_x11_libdir"
}

# xwpe_retake_beside_x11 MODULES FIRST -- look MODULES up again with the folder
# of libX11's .pc files in front of the user's PKG_CONFIG_PATH.  Succeeds when
# they are found and FIRST then comes from one stack with libX11; the flags go
# to xwpe_new_cflags and xwpe_new_libs.  PKG_CONFIG_PATH is put back as it was.
xwpe_retake_beside_x11() {
  xwpe_pc_had=${PKG_CONFIG_PATH+set}
  xwpe_pc_was=$PKG_CONFIG_PATH
  xwpe_retaken=no
  if test -d "$xwpe_x11_libdir/pkgconfig"; then
    PKG_CONFIG_PATH="$xwpe_x11_libdir/pkgconfig${xwpe_pc_was:+:$xwpe_pc_was}"
    export PKG_CONFIG_PATH
    if $PKG_CONFIG --exists $[1] 2>/dev/null && ! xwpe_second_font_stack "$[2]"; then
      xwpe_new_cflags=`$PKG_CONFIG --cflags $[1]`
      xwpe_new_libs=`$PKG_CONFIG --libs $[1]`
      xwpe_retaken=yes
    fi
    if test -n "$xwpe_pc_had"; then
      PKG_CONFIG_PATH=$xwpe_pc_was
      export PKG_CONFIG_PATH
    else
      unset PKG_CONFIG_PATH
    fi
  fi
  test "x$xwpe_retaken" = xyes
}

# --- Optional: Xft (antialiased font rendering, requires X11) ---
# Default: auto (use it when found).  --without-xft skips the probe, and the
# X11 side then runs the core font; --with-xft makes a missing library an
# error instead of a quiet "no".  The same two switches follow for Cairo.
AC_ARG_WITH([xft],
  [AS_HELP_STRING([--without-xft],
     [Do not use Xft: the X11 side runs the core font (default: auto)])],
  [], [with_xft=auto])
AC_ARG_WITH([cairo],
  [AS_HELP_STRING([--without-cairo],
     [Do not use Cairo and Pango; this also rules out the native Wayland
      backend (default: auto)])],
  [], [with_cairo=auto])

have_xft=no
AS_IF([test "x$with_xft" = xyes && test "x$have_x11" != xyes],
  [AC_MSG_ERROR([--with-xft needs X11, which this build does not have])])
AS_IF([test "x$have_x11" = xyes && test "x$with_xft" != xno], [
  AS_IF([test "x$with_libx11_compat" != xno], [
    # The shim provides Xft (libXft.so -> libXft-compat.so); take it from there
    # instead of pkg-config, which would find the system/XQuartz Xft.
    have_xft=yes
    XFT_CFLAGS="-I$libx11_compat_prefix/include"
    XFT_LIBS="-L$libx11_compat_prefix/lib -Wl,-rpath,$libx11_compat_prefix/lib -lXft"
    AC_DEFINE([HAVE_XFT], [1], [Define if Xft is available])
    AC_SUBST([XFT_CFLAGS])
    AC_SUBST([XFT_LIBS])
  ], [
    PKG_CHECK_MODULES([XFT], [xft fontconfig], [
      have_xft=yes
    ], [have_xft=no
        AS_IF([test "x$with_xft" = xyes],
          [AC_MSG_ERROR([--with-xft given but the xft and fontconfig development files were not found])])])
    AS_IF([test "x$have_xft" = xyes && xwpe_second_font_stack xft], [
      xwpe_left_dir=$xwpe_mod_libdir
      AS_IF([xwpe_retake_beside_x11 "xft fontconfig" xft], [
        XFT_CFLAGS=$xwpe_new_cflags
        XFT_LIBS=$xwpe_new_libs
        xwpe_note_xft=" (taken from $xwpe_x11_libdir beside libX11: the one in $xwpe_left_dir has its own libfreetype and libfontconfig)"
      ], [
        AS_IF([test "x$with_xft" = xyes],
          [AC_MSG_WARN([Xft in $xwpe_left_dir brings its own libfreetype and libfontconfig beside those of libX11 in $xwpe_x11_libdir: the editor will load two copies of each; use --without-xft])],
          [have_xft=no
           XFT_CFLAGS=
           XFT_LIBS=
           xwpe_note_xft=" (left out: the Xft in $xwpe_left_dir has its own libfreetype and libfontconfig beside those of libX11; core font)"])
      ])
    ])
    AS_IF([test "x$have_xft" = xyes],
      [AC_DEFINE([HAVE_XFT], [1], [Define if Xft is available])])
  ])
])

# --- Optional: Cairo + Pango (vector rendering, requires X11) ---
# freetype2 is listed explicitly: we_render_cairo.c calls the FreeType API
# directly (FT_Get_Char_Index, cairo_ft_scaled_font_lock_face), so libfreetype
# must be on the link line.  Xft/Cairo pull it transitively, but a strict
# linker (Fedora's -Wl,--no-undefined-ish ld) requires the DSO named directly.
# The same goes for fontconfig (FcDefaultSubstitute): without Xft it is no
# longer on the line through XFT_LIBS.
have_cairo=no
AS_IF([test "x$with_cairo" = xyes && test "x$have_x11" != xyes],
  [AC_MSG_ERROR([--with-cairo needs X11, which this build does not have])])
AS_IF([test "x$with_cairo" = xyes && test "x$with_libx11_compat" != xno],
  [AC_MSG_ERROR([--with-cairo cannot be combined with --with-libx11-compat: the shim build has no Cairo stack])])
AS_IF([test "x$have_x11" = xyes && test "x$with_libx11_compat" = xno && test "x$with_cairo" != xno], [
  PKG_CHECK_MODULES([CAIRO], [cairo cairo-xlib freetype2 fontconfig], [
    have_cairo=yes
  ], [have_cairo=no
      AS_IF([test "x$with_cairo" = xyes],
        [AC_MSG_ERROR([--with-cairo given but the cairo, cairo-xlib, freetype2 and fontconfig development files were not found])])])
  AS_IF([test "x$have_cairo" = xyes && xwpe_second_font_stack cairo], [
    xwpe_left_dir=$xwpe_mod_libdir
    AS_IF([xwpe_retake_beside_x11 "cairo cairo-xlib freetype2 fontconfig" cairo], [
      CAIRO_CFLAGS=$xwpe_new_cflags
      CAIRO_LIBS=$xwpe_new_libs
      xwpe_note_cairo=" (taken from $xwpe_x11_libdir beside libX11: the one in $xwpe_left_dir has its own libfreetype and libfontconfig)"
    ], [
      AS_IF([test "x$with_cairo" = xyes],
        [AC_MSG_WARN([Cairo in $xwpe_left_dir brings its own libfreetype and libfontconfig beside those of libX11 in $xwpe_x11_libdir: the editor will load two copies of each; use --without-cairo])],
        [have_cairo=no
         CAIRO_CFLAGS=
         CAIRO_LIBS=
         xwpe_note_cairo=" (left out: the Cairo in $xwpe_left_dir has its own libfreetype and libfontconfig beside those of libX11)"])
    ])
  ])
  AS_IF([test "x$have_cairo" = xyes],
    [AC_DEFINE([HAVE_CAIRO], [1], [Define if Cairo is available])])
])
have_pango=no
AS_IF([test "x$have_cairo" = xyes], [
  PKG_CHECK_MODULES([PANGO], [pangocairo], [
    have_pango=yes
    AC_DEFINE([HAVE_PANGO], [1], [Define if Pango is available])
  ], [have_pango=no
      AS_IF([test "x$with_cairo" = xyes],
        [AC_MSG_ERROR([--with-cairo given but the pangocairo development files were not found])])])
])
AM_CONDITIONAL([HAVE_CAIRO], [test "x$have_cairo" = xyes])

# --- Optional: native Wayland backend ---
# Wayland exposes no server-side font protocol, so the client renders every
# glyph itself; the native backend reuses the same Cairo+Pango stack as the X11
# path (we_render_cairo.c / we_render_wayland.c).  It is therefore only offered
# when Cairo+Pango are present.  Needs the client libraries, xkbcommon (keymap
# translation), wayland-scanner (generates the xdg-shell glue) and the
# wayland-protocols data dir (ships the xdg-shell XML).  Default: auto -- build
# it when everything is found, otherwise quietly skip (X11/XWayland still works).
AC_ARG_WITH([wayland],
  [AS_HELP_STRING([--with-wayland],
     [Enable the native Wayland backend (needs Cairo+Pango; default: auto)])],
  [], [with_wayland=auto])

have_wayland=no
# The key-repeat timer is a timerfd: a system without one cannot build the
# backend, and says so by name instead of failing in the compiler.
xwpe_wayland_probe=$with_wayland
AS_IF([test "x$with_wayland" != xno && test "x$xwpe_cv_timerfd" != xyes], [
  AS_IF([test "x$with_wayland" = xyes],
    [AC_MSG_ERROR([Wayland requested but this system has no timerfd (sys/timerfd.h)])],
    [AC_MSG_NOTICE([the native Wayland backend is skipped: this system has no timerfd])])
  xwpe_wayland_probe=no
])
AS_IF([test "x$xwpe_wayland_probe" != xno], [
  AS_IF([test "x$have_pango" = xyes], [
    PKG_CHECK_MODULES([WAYLAND], [wayland-client wayland-cursor xkbcommon >= 0.5.0], [
      AC_CHECK_PROG([WAYLAND_SCANNER], [wayland-scanner], [wayland-scanner], [:])
      PKG_CHECK_VAR([WAYLAND_PROTOCOLS_DIR], [wayland-protocols], [pkgdatadir])
      AS_IF([test "x$WAYLAND_SCANNER" != "x:" && test -n "$WAYLAND_PROTOCOLS_DIR"], [
        have_wayland=yes
        AC_DEFINE([HAVE_WAYLAND], [1], [Define if the native Wayland backend is built])
      ], [AS_IF([test "x$with_wayland" = xyes],
            [AC_MSG_ERROR([Wayland requested but wayland-scanner or wayland-protocols not found])])])
    ], [AS_IF([test "x$with_wayland" = xyes],
          [AC_MSG_ERROR([Wayland requested but wayland-client/wayland-cursor/xkbcommon not found])])])
  ], [AS_IF([test "x$with_wayland" = xyes],
        [AS_IF([test "x$with_cairo" = xno],
          [AC_MSG_ERROR([--with-wayland=yes cannot be combined with --without-cairo: the Wayland backend needs Cairo and Pango])],
          [AC_MSG_ERROR([the Wayland backend requires Cairo+Pango, which were not found])])])])
])
AM_CONDITIONAL([HAVE_WAYLAND], [test "x$have_wayland" = xyes])
AC_SUBST([WAYLAND_PROTOCOLS_DIR])

# --- Optional: libvterm (embedded VT terminal for the xwpe Alt-F5 User Screen) ---
# Pure C ANSI/CSI parser + cell grid; the panel is rendered with the existing
# Cairo/Xft backend, so it is only useful on a graphical display (X11 or
# Wayland; a Wayland build also links the X11 objects).  Without it the
# Alt-F5 User Screen falls back to focusing the Messages panel (1.6.3 behaviour).
have_vterm=no
xwpe_say_vterm=no
AS_IF([test "x$have_x11" = xyes && test "x$with_libx11_compat" = xno], [
  # NetBSD pkgsrc names the module 'vterm03' (versioned); everywhere else it is
  # 'vterm'. Try both.
  PKG_CHECK_MODULES([VTERM], [vterm], [
    have_vterm=yes
    AC_DEFINE([HAVE_VTERM], [1], [Define if libvterm is available])
  ], [PKG_CHECK_MODULES([VTERM], [vterm03], [
       have_vterm=yes
       AC_DEFINE([HAVE_VTERM], [1], [Define if libvterm is available])
     ], [have_vterm=no])])
  xwpe_say_vterm=$have_vterm
], [
  # A probe that did not run says why, instead of printing a "no" that
  # looks like a library that is missing.
  AS_IF([test "x$have_x11" != xyes],
    [xwpe_say_vterm="not probed (needs X11)"],
    [xwpe_say_vterm="not probed (the libx11-compat build has no Cairo stack)"])
])
AM_CONDITIONAL([HAVE_VTERM], [test "x$have_vterm" = xyes])

# --- Optional: GPM mouse ---
AC_ARG_WITH([gpm],
  [AS_HELP_STRING([--without-gpm], [Disable GPM mouse support])],
  [], [with_gpm=auto])

have_gpm=no
AS_IF([test "x$with_gpm" != xno], [
  AC_CHECK_LIB([gpm], [Gpm_Open],
    [have_gpm=yes
     GPM_LIBS="-lgpm"
     AC_DEFINE([HAVE_LIBGPM], [1], [Define if libgpm is available])],
    [AS_IF([test "x$with_gpm" = xyes],
       [AC_MSG_ERROR([libgpm requested but not found])])])
])
AC_SUBST([GPM_LIBS])
AM_CONDITIONAL([HAVE_LIBGPM], [test "x$have_gpm" = xyes])

# --- Required: a pseudo terminal (debugger / program pty capture) ---
# openpty() lives in libutil on Linux and the BSDs, but is part of libc on
# macOS (no separate -lutil).  AC_SEARCH_LIBS tries libc first, then -lutil, so
# both platforms configure cleanly.  A system without it (AIX) has POSIX's
# posix_openpt(), from which we_child.c makes the pair.  Save/restore LIBS so
# the link flag goes through UTIL_LIBS (the existing we_LDADD slot), not the
# global LIBS.
ace_save_LIBS="$LIBS"
UTIL_LIBS=""
AC_SEARCH_LIBS([openpty], [util],
  [AC_DEFINE([HAVE_OPENPTY], [1], [Define to 1 if you have openpty().])
   AS_IF([test "x$ac_cv_search_openpty" != "xnone required"],
     [UTIL_LIBS="$ac_cv_search_openpty"])],
  [AC_CHECK_FUNC([posix_openpt], [],
     [AC_MSG_ERROR([openpty() or posix_openpt() is required.])])])
LIBS="$ace_save_LIBS"
AC_SUBST([UTIL_LIBS])

# openpty()'s declaration lives in a different header per platform:
#   <pty.h> on glibc, <util.h> on macOS/BSD, <libutil.h> on some BSDs.
# we_platform.h picks the right one from these HAVE_*_H defines, so no
# other file names a header that exists on only some systems.
AC_CHECK_HEADERS([pty.h util.h libutil.h])
AS_IF([test "x$ac_cv_header_pty_h" = xyes], [xwpe_say_pty="pty.h"],
  [test "x$ac_cv_header_util_h" = xyes], [xwpe_say_pty="util.h"],
  [test "x$ac_cv_header_libutil_h" = xyes], [xwpe_say_pty="libutil.h"],
  [xwpe_say_pty="none (openpty is used undeclared)"])

# --- backtrace() for the crash handler ---
# backtrace()/backtrace_symbols_fd() are in libc on glibc but in libexecinfo
# (base system) on the BSDs.  Route the flag through EXECINFO_LIBS like
# UTIL_LIBS.  Not fatal if absent -- the crash handler just degrades.
ace_save_LIBS="$LIBS"
AC_SEARCH_LIBS([backtrace], [execinfo],
  [AS_IF([test "x$ac_cv_search_backtrace" = "xnone required"],
     [EXECINFO_LIBS=""], [EXECINFO_LIBS="$ac_cv_search_backtrace"])])
LIBS="$ace_save_LIBS"
AC_SUBST([EXECINFO_LIBS])
AC_CHECK_HEADERS([execinfo.h])
WPE_FACT([BACKTRACE],
  [test "x$ac_cv_header_execinfo_h" = xyes && test "x$ac_cv_search_backtrace" != xno],
  [the system can write a backtrace (execinfo.h and backtrace)])
AS_IF([test "x$wpe_fact_BACKTRACE" = x1],
  [xwpe_say_backtrace="yes${EXECINFO_LIBS:+ ($EXECINFO_LIBS)}"],
  [xwpe_say_backtrace="no (the crash file carries the signal only)"])

# --- Required: pthread_create(), pthread_kill() and pthread_sigmask() ---
# The SIGCHLD handler hands a signal that a library's thread took (Pango's
# font loader) to the editor's own thread, and the child-safety test starts a
# thread of its own.  The library that holds them differs: glibc 2.34+ and
# macOS have all three in libc, older glibc and NetBSD put them in
# libpthread, and FreeBSD's libc carries only stubs of pthread_kill and
# pthread_sigmask while pthread_create lives in libthr (-lpthread).  So the
# search asks for the call a program cannot link without, pthread_create,
# and then requires the other two to resolve with what it found.  A search
# on pthread_kill alone came back "none required" on FreeBSD and left
# PTHREAD_LIBS empty.  Every program links it (LIBS), not only those that
# list PTHREAD_LIBS: the children's owner holds SIGCHLD with pthread_sigmask
# around each start, and in a FreeBSD program without libthr that stub
# returns 0 and holds nothing, so a test program linking we_child.c raced
# where the editor does not.
ace_save_LIBS="$LIBS"
AC_SEARCH_LIBS([pthread_create], [pthread],
  [AS_IF([test "x$ac_cv_search_pthread_create" = "xnone required"],
     [PTHREAD_LIBS=""], [PTHREAD_LIBS="$ac_cv_search_pthread_create"])],
  [AC_MSG_ERROR([pthread_create() is required (libc, or libpthread/libthr).])])
LIBS="$PTHREAD_LIBS $LIBS"
AC_MSG_CHECKING([for pthread_kill and pthread_sigmask])
AC_LINK_IFELSE([AC_LANG_PROGRAM([[#include <pthread.h>
#include <signal.h>]],
    [[sigset_t s; sigemptyset(&s);
      return pthread_sigmask(SIG_BLOCK, &s, 0) + pthread_kill(pthread_self(), 0);]])],
  [AC_MSG_RESULT([yes])],
  [AC_MSG_RESULT([no])
   AC_MSG_ERROR([pthread_kill() and pthread_sigmask() are required (searched with ${PTHREAD_LIBS:-libc}).])])
LIBS="$PTHREAD_LIBS $ace_save_LIBS"
AC_SUBST([PTHREAD_LIBS])

# --- Required: zlib ---
AC_CHECK_LIB([z], [inflate], [],
  [AC_MSG_ERROR([zlib is required. Install zlib1g-dev or zlib-devel.])])

# --- A name put where none is (we_fileop.c) ---
# A copy or a move that is not to replace a name must not replace one that
# appeared meanwhile.  The owner asks the system for a rename that refuses:
# renameat2 with RENAME_NOREPLACE (Linux, glibc 2.28 and musl) or
# renameatx_np with RENAME_EXCL (macOS); where neither exists it links and
# unlinks, and as the last resort looks before it renames.
AC_CACHE_CHECK([for renameat2 with RENAME_NOREPLACE], [xwpe_cv_renameat2_noreplace],
  [AC_LINK_IFELSE([AC_LANG_PROGRAM([[#include <stdio.h>
#include <fcntl.h>]], [[return renameat2(AT_FDCWD, "a", AT_FDCWD, "b", RENAME_NOREPLACE);]])],
    [xwpe_cv_renameat2_noreplace=yes], [xwpe_cv_renameat2_noreplace=no])])
AS_IF([test "x$xwpe_cv_renameat2_noreplace" = xyes],
  [AC_DEFINE([HAVE_RENAMEAT2_NOREPLACE], [1], [Define if renameat2 takes RENAME_NOREPLACE])])
AC_CACHE_CHECK([for renameatx_np with RENAME_EXCL], [xwpe_cv_renameatx_np_excl],
  [AC_LINK_IFELSE([AC_LANG_PROGRAM([[#include <stdio.h>
#include <fcntl.h>]], [[return renameatx_np(AT_FDCWD, "a", AT_FDCWD, "b", RENAME_EXCL);]])],
    [xwpe_cv_renameatx_np_excl=yes], [xwpe_cv_renameatx_np_excl=no])])
AS_IF([test "x$xwpe_cv_renameatx_np_excl" = xyes],
  [AC_DEFINE([HAVE_RENAMEATX_NP_EXCL], [1], [Define if renameatx_np takes RENAME_EXCL])])

# --- User and mount namespaces (tests/test_rundir.c, tests/test_treedrop.c) ---
# Two C rows enter a user namespace (and one a mount namespace) to see a
# folder of "nobody" or a second device.  Only Linux has unshare(2) with
# CLONE_NEWUSER and CLONE_NEWNS and the five-argument mount(2); on macOS and
# the BSDs those rows are reported as SKIP and the rest of each test runs.
AC_CACHE_CHECK([for user and mount namespaces (unshare, CLONE_NEWUSER, CLONE_NEWNS)],
  [xwpe_cv_user_mount_namespaces],
  [AC_LINK_IFELSE([AC_LANG_PROGRAM([[#include <sched.h>
#include <sys/mount.h>]], [[return unshare(CLONE_NEWUSER | CLONE_NEWNS)
  + mount("tmpfs", "/", "tmpfs", 0, "mode=0700");]])],
    [xwpe_cv_user_mount_namespaces=yes], [xwpe_cv_user_mount_namespaces=no])])
AS_IF([test "x$xwpe_cv_user_mount_namespaces" = xyes],
  [AC_DEFINE([HAVE_USER_MOUNT_NAMESPACES], [1], [Define if unshare takes CLONE_NEWUSER and CLONE_NEWNS and mount takes five arguments])])

# --- A debugger that dies with the editor ---
# Linux has prctl(PR_SET_PDEATHSIG) and FreeBSD procctl(PROC_PDEATHSIG_CTL):
# the system sends the child a signal when its parent is killed.  The other
# systems have no such call.  we_platform.h picks the call from the
# declarations found here.
AC_CHECK_HEADERS([sys/prctl.h sys/procctl.h])
AC_CHECK_DECLS([PR_SET_PDEATHSIG], [], [],
  [[#ifdef HAVE_SYS_PRCTL_H
#include <sys/prctl.h>
#endif]])
# The reader thread of the Wayland socket names itself with prctl(PR_SET_NAME)
# where the system has it, so a process listing shows what it is.
AC_CHECK_DECLS([PR_SET_NAME], [], [],
  [[#ifdef HAVE_SYS_PRCTL_H
#include <sys/prctl.h>
#endif]])
AC_CHECK_DECLS([PROC_PDEATHSIG_CTL], [], [],
  [[#include <sys/types.h>
#ifdef HAVE_SYS_PROCCTL_H
#include <sys/procctl.h>
#endif]])
AS_IF([test "x$ac_cv_have_decl_PR_SET_PDEATHSIG" = xyes],
  [xwpe_say_pdeath=prctl],
  [test "x$ac_cv_have_decl_PROC_PDEATHSIG_CTL" = xyes],
  [xwpe_say_pdeath=procctl],
  [xwpe_say_pdeath="none (a debugger outlives an editor that is killed outright)"])
WPE_FACT([PARENT_DEATH_SIGNAL],
  [test "x$xwpe_say_pdeath" = xprctl || test "x$xwpe_say_pdeath" = xprocctl],
  [the system signals a child when its parent dies])

# --- An assistant child that can never gain privileges ---
# Linux has prctl(PR_SET_NO_NEW_PRIVS) and FreeBSD
# procctl(PROC_NO_NEW_PRIVS_CTL): after it, an exec of a set-user-ID program
# does not raise the child's rights.  The other systems have no such call,
# and the containment report then says privs=none.
AC_CHECK_DECLS([PR_SET_NO_NEW_PRIVS], [], [],
  [[#ifdef HAVE_SYS_PRCTL_H
#include <sys/prctl.h>
#endif]])
AC_CHECK_DECLS([PROC_NO_NEW_PRIVS_CTL], [], [],
  [[#include <sys/types.h>
#ifdef HAVE_SYS_PROCCTL_H
#include <sys/procctl.h>
#endif]])
AS_IF([test "x$ac_cv_have_decl_PR_SET_NO_NEW_PRIVS" = xyes],
  [xwpe_say_no_new_privs=prctl],
  [test "x$ac_cv_have_decl_PROC_NO_NEW_PRIVS_CTL" = xyes],
  [xwpe_say_no_new_privs=procctl],
  [xwpe_say_no_new_privs="none (an assistant command can gain privileges by running a set-user-ID program)"])
WPE_FACT([NO_NEW_PRIVS],
  [test "x$ac_cv_have_decl_PR_SET_NO_NEW_PRIVS" = xyes || test "x$ac_cv_have_decl_PROC_NO_NEW_PRIVS_CTL" = xyes],
  [the system lets a child give up the right to gain privileges])

# --- The helper's own restrictions: Landlock and seccomp-bpf ---
# The assistant's sandbox helper (xwpe-contain) restricts itself with the
# Linux calls landlock_create_ruleset and friends and a seccomp-bpf filter.
# The headers that declare the filter's structures, and prctl, are what the
# helper's source needs; Landlock's constants are spelled in the helper's
# own file, because an older header lacks the newer ones.  Without them the
# helper applies nothing and the report says so.
AC_CHECK_HEADERS([sys/syscall.h linux/seccomp.h linux/filter.h linux/audit.h])
AC_CHECK_DECLS([PR_SET_SECCOMP], [], [],
  [[#ifdef HAVE_SYS_PRCTL_H
#include <sys/prctl.h>
#endif]])
xwpe_lock_syscalls=no
AS_IF([test "x$ac_cv_header_sys_syscall_h" = xyes &&
       test "x$ac_cv_header_linux_seccomp_h" = xyes &&
       test "x$ac_cv_header_linux_filter_h" = xyes &&
       test "x$ac_cv_header_linux_audit_h" = xyes &&
       test "x$ac_cv_have_decl_PR_SET_SECCOMP" = xyes],
  [xwpe_lock_syscalls=yes])
AS_IF([test "x$xwpe_lock_syscalls" = xyes],
  [xwpe_say_lock_syscalls="Landlock and seccomp-bpf (the helper restricts itself)"],
  [xwpe_say_lock_syscalls="none (an assistant command is held by the namespaces alone)"])
WPE_FACT([LOCK_SYSCALLS], [test "x$xwpe_lock_syscalls" = xyes],
  [the system has the calls the sandbox helper restricts itself with])

# --- Optional: WPE_TRACE debug logging (off by default, zero-cost) ---
AC_ARG_ENABLE([trace],
  [AS_HELP_STRING([--enable-trace],
     [enable the WPE_TRACE debug logging facility (default: no)])],
  [], [enable_trace=no])
AS_IF([test "x$enable_trace" = "xyes"],
  [AC_DEFINE([WPE_TRACE], [1], [Enable the WPE_TRACE debug logging facility])])

# --- Optional: AI assistant integration (off by default) ---
# A local-first (Ollama / OpenAI-compatible / Claude) assistant grafted onto the
# existing fd-loop + LSP spine.  Default: no -- a build without it is byte-for-byte
# the classic editor, so distributions and AI-averse users are unaffected.  json-c
# (already required above) covers the wire format and the HTTP client is in-tree,
# so the plain-HTTP backends (Ollama and localhost OpenAI-compatible servers) add
# no new dependency.
AC_ARG_ENABLE([ai],
  [AS_HELP_STRING([--enable-ai],
     [build the optional AI assistant (Chat/Edit/Agent; default: no)])],
  [], [enable_ai=no])
AS_IF([test "x$enable_ai" = "xyes"],
  [AC_DEFINE([WPE_AI], [1], [Enable the optional AI assistant integration])])
AM_CONDITIONAL([WPE_AI], [test "x$enable_ai" = "xyes"])

# The egress proxy draws its session credential with getentropy (declared in
# <sys/random.h> on macOS and Linux), never from a device file opened by name.
# A build with the assistant and no getentropy has no safe source for that
# credential, so it is refused here and not at run time.
xwpe_say_entropy="not needed (no AI)"
AS_IF([test "x$enable_ai" = "xyes"],
  [AC_CHECK_HEADERS([sys/random.h])
   AC_CHECK_FUNCS([getentropy],
     [xwpe_say_entropy="getentropy"],
     [AC_MSG_ERROR([--enable-ai needs getentropy(3) for the egress credential])])])

# --- TLS for the cloud AI backends (Claude / remote OpenAI / Groq / ...) ---
# Real OpenAI-compatible providers are HTTPS, so TLS is ON BY DEFAULT whenever
# the AI assistant is built and a TLS library is present: it is auto-detected
# (libtls -- LibreSSL, the BSD default -- preferred, OpenSSL fallback).  Without
# it the assistant reaches only plain-HTTP backends (Ollama, a local bridge).
# --disable-ai-tls builds without it; --enable-ai-tls forces it (and errors if no
# library is found, rather than silently dropping HTTPS).
have_ai_tls=no
AITLS_CFLAGS=""
AITLS_LIBS=""
AS_IF([test "x$enable_ai" = "xyes"], [
  AC_ARG_ENABLE([ai-tls],
    [AS_HELP_STRING([--enable-ai-tls],
       [TLS for HTTPS AI backends like Claude/Groq/OpenAI (default: auto -- on when libtls or openssl is present; use --disable-ai-tls to force off)])],
    [], [enable_ai_tls=auto])
  AS_IF([test "x$enable_ai_tls" != "xno"], [
    PKG_CHECK_MODULES([AITLS], [libtls], [
      have_ai_tls=yes; ai_tls_impl=libtls
      AC_DEFINE([WPE_AI_TLS], [1], [Enable TLS for cloud AI backends])
      AC_DEFINE([WPE_AI_TLS_LIBTLS], [1], [Use libtls (LibreSSL) for AI TLS])
    ], [PKG_CHECK_MODULES([AITLS], [openssl], [
         have_ai_tls=yes; ai_tls_impl=openssl
         AC_DEFINE([WPE_AI_TLS], [1], [Enable TLS for cloud AI backends])
         AC_DEFINE([WPE_AI_TLS_OPENSSL], [1], [Use OpenSSL for AI TLS])
       ], [
         AS_IF([test "x$enable_ai_tls" = "xyes"],
           [AC_MSG_ERROR([--enable-ai-tls requires libtls (LibreSSL/libretls) or openssl])],
           [AC_MSG_WARN([no libtls/openssl found -- the AI assistant will reach only plain-HTTP backends; install libtls-dev or libssl-dev for HTTPS (Claude/Groq/OpenAI)])])
       ])])
  ])
])
AM_CONDITIONAL([WPE_AI_TLS], [test "x$have_ai_tls" = xyes])
AC_SUBST([AITLS_CFLAGS])
AC_SUBST([AITLS_LIBS])

# --- Optional: external agent host (run an agent CLI like Claude Code in-editor) ---
# A generic host for an external coding-agent CLI that speaks stream-json (Claude
# Code first; aider/opencode/etc. as adapters later).  The real agent runs its own
# tools; xwpe renders its stream, reflects its on-disk edits into open buffers, and
# gates it via the permission dial.  Nested under --enable-ai, default no; needs no
# extra library (the agent CLI is spawned as a subprocess).
have_ai_agent_host=no
AS_IF([test "x$enable_ai" = "xyes"], [
  AC_ARG_ENABLE([ai-agent-host],
    [AS_HELP_STRING([--enable-ai-agent-host],
       [host an external agent CLI (Claude Code) inside the editor (default: no)])],
    [], [enable_ai_agent_host=no])
  AS_IF([test "x$enable_ai_agent_host" = "xyes"], [
    have_ai_agent_host=yes
    AC_DEFINE([WPE_AI_AGENT_HOST], [1], [Enable hosting an external agent CLI])
  ])
])
AM_CONDITIONAL([WPE_AI_AGENT_HOST], [test "x$have_ai_agent_host" = "xyes"])

# --- Optional: libseccomp, for the helper's system call filter ---
# xwpe-contain refuses io_uring, foreign system call numbers and the calls that
# undo its file rules with a seccomp filter.  With libseccomp the filter is
# built by the library, which knows each architecture's differences; without it
# the helper loads a table of its own (x86-64, aarch64, i386 and arm) and says
# "table" in its report.  --without-libseccomp builds the table on purpose.
AC_ARG_WITH([libseccomp],
  [AS_HELP_STRING([--without-libseccomp],
     [build the helper's system call filter from its own table, not libseccomp (default: use libseccomp when found)])],
  [], [with_libseccomp=check])
SECCOMP_CFLAGS=
SECCOMP_LIBS=
AS_IF([test "x$with_libseccomp" != xno], [
  PKG_CHECK_MODULES([SECCOMP], [libseccomp],
    [SECCOMP_CFLAGS="$SECCOMP_CFLAGS -DWPE_HAVE_LIBSECCOMP"
     xwpe_say_seccomp=libseccomp],
    [AS_IF([test "x$with_libseccomp" = xyes],
       [AC_MSG_ERROR([--with-libseccomp given but libseccomp was not found])])
     SECCOMP_CFLAGS=
     SECCOMP_LIBS=
     xwpe_say_seccomp=table])
], [xwpe_say_seccomp=table])
AC_SUBST([SECCOMP_CFLAGS])
AC_SUBST([SECCOMP_LIBS])
AC_MSG_NOTICE([the helper's system call filter: $xwpe_say_seccomp])

# --- Optional: the xdb debugger backend (off by default) ---
# xdb ships with HP-UX and runs nowhere else: it is not in Debian and there is
# no free implementation, so the row it would take in the debugger dialog names
# a backend no user of this build can reach.  Off by default it leaves that row
# to dbx; --with-xdb builds the backend and gives both a row of their own.
AC_ARG_WITH([xdb],
  [AS_HELP_STRING([--with-xdb],
     [offer HP-UX's xdb as a debugger backend (default: no -- xdb is HP-UX's and unavailable elsewhere)])],
  [], [with_xdb=no])
AS_IF([test "x$with_xdb" = "xyes"],
  [AC_DEFINE([XDB], [1], [Offer HP-UX's xdb as a debugger backend])])

# --- What this build contains, as facts every reader sees the same way ---
# config.h defines each WPE_BUILT_* to 0 or 1 (never left undefined), the
# editor prints them (--version), and the feature lists of Makefile.am and the
# test suite use the same words.  The word is the configure option without its
# leading dashes, or the library's name where configure finds it on its own.
# Test a fact with "#if WPE_BUILT_X", never "#ifdef": it is always defined, so
# a misspelt name is a -Wundef warning and never a silent zero.
AC_DEFUN([WPE_BUILT],
  [AS_IF([$3], [wpe_built_$1=1; wpe_word_$1=yes], [wpe_built_$1=0; wpe_word_$1=no])
   AC_DEFINE_UNQUOTED([WPE_BUILT_$1], [$wpe_built_$1],
     [1 when this build has $2, 0 when it does not])
   wpe_built_line="$wpe_built_line $2=$wpe_word_$1"])
wpe_built_line=
WPE_BUILT([AI],      [enable-ai],            [test "x$enable_ai" = xyes])
WPE_BUILT([AI_HOST], [enable-ai-agent-host], [test "x$have_ai_agent_host" = xyes])
WPE_BUILT([AI_TLS],  [enable-ai-tls],        [test "x$have_ai_tls" = xyes])
WPE_BUILT([X11],     [with-x],               [test "x$have_x11" = xyes])
WPE_BUILT([WAYLAND], [with-wayland],         [test "x$have_wayland" = xyes])
WPE_BUILT([GPM],     [with-gpm],             [test "x$have_gpm" = xyes])
WPE_BUILT([XDB],     [with-xdb],             [test "x$with_xdb" = xyes])
WPE_BUILT([TRACE],   [enable-trace],         [test "x$enable_trace" = xyes])
WPE_BUILT([VTERM],   [libvterm],             [test "x$have_vterm" = xyes])
WPE_BUILT([XFT],     [xft],                  [test "x$have_xft" = xyes])
WPE_BUILT([CAIRO],   [cairo],                [test "x$have_cairo" = xyes])
WPE_BUILT([PANGO],   [pango],                [test "x$have_pango" = xyes])
WPE_BUILT([ASYNC_FORK], [async-fork],        [test "x$ac_cv_func__Fork" = xyes])

# --- Unconditional defines ---
AC_DEFINE([UNIX], [1], [Building on a Unix system])
AC_DEFINE([NCURSES], [1], [Using ncurses library])
AC_DEFINE([_XOPEN_SOURCE_EXTENDED], [1], [Enable wide character curses support])
AC_DEFINE([NCURSES_WIDECHAR], [1], [Enable ncurses wide character API])
AC_DEFINE([SELECTION], [1], [Use X Selection events])

# --- Print command (configurable) ---
AC_ARG_VAR([PRNTCMD], [Print command (default: lpr)])
test -z "$PRNTCMD" && PRNTCMD="lpr"
AC_DEFINE_UNQUOTED([PRNTCMD], ["$PRNTCMD"], [Command to print files])

# --- Feature macros that the libraries' own flags carry ---
# A library's pkg-config flags may carry feature macros of their own (Debian's
# ncursesw.pc: -D_DEFAULT_SOURCE -D_XOPEN_SOURCE=600; NetBSD's:
# -D_NETBSD_SOURCE; Homebrew's: -D_DARWIN_C_SOURCE).  config.h's macros win
# over them on glibc, macOS and NetBSD.  FreeBSD and OpenBSD have no such
# override, so a strict macro from a library file hides declarations the
# editor uses.  The flags are not stripped (the library's headers may need
# them); configure lists them and tries a declaration they could hide.
xwpe_libmacros=
xwpe_libflags=
for ace_lib in NCURSESW JSONC PCRE2 X XFT CAIRO PANGO WAYLAND VTERM AITLS; do
  eval ace_flags=\$${ace_lib}_CFLAGS
  for ace_f in $ace_flags; do
    case $ace_f in
      -D_*_SOURCE|-D_*_SOURCE=*|-D__EXTENSIONS__|-D__BSD_VISIBLE|-D__BSD_VISIBLE=*)
        xwpe_libmacros="$xwpe_libmacros $ace_f ($ace_lib)"
        xwpe_libflags="$xwpe_libflags $ace_f" ;;
    esac
  done
done
xwpe_say_libmacros=none
AS_IF([test -n "$xwpe_libflags"], [
  ace_save_CPPFLAGS="$CPPFLAGS"
  ace_save_CFLAGS="$CFLAGS"
  CPPFLAGS="$CPPFLAGS $xwpe_libflags"
  CFLAGS="$CFLAGS $XWPE_DECLFLAG"
  AC_MSG_CHECKING([whether the libraries' feature macros hide declarations the editor uses])
  AC_COMPILE_IFELSE([AC_LANG_PROGRAM([[#include <stdlib.h>]],
      [[char t[] = "/tmp/xwpeXXXXXX"; return mkdtemp(t) == 0;]])],
    [AC_MSG_RESULT([no])
     xwpe_say_libmacros="${xwpe_libmacros# } (config.h's macros override them)"],
    [AC_MSG_RESULT([yes])
     xwpe_say_libmacros="${xwpe_libmacros# } WARNING: they hide declarations the editor uses on this system"
     AC_MSG_WARN([a library's feature macros ($xwpe_libflags) hide declarations on this system; the build may fail on an undeclared function])])
  CPPFLAGS="$ace_save_CPPFLAGS"
  CFLAGS="$ace_save_CFLAGS"
])

# --- Output ---
AC_CONFIG_FILES([Makefile docs/Makefile])
AC_OUTPUT

AC_MSG_RESULT([
  xwpe $PACKAGE_VERSION configuration:
    wide curses: $xwpe_say_curses
    X11:       $have_x11
    X11 backend: $x11_backend
    shim hooks:  $xwpe_say_shim_hooks
    X11 keys:  $xwpe_say_xkb
    Xft:       $have_xft$xwpe_note_xft
    Cairo:     $have_cairo$xwpe_note_cairo
    Pango:     $have_pango$xwpe_note_cairo
    Wayland:   $have_wayland
    libvterm:  $xwpe_say_vterm
    GPM:       $have_gpm
    AI:        $enable_ai
    AI TLS:    $have_ai_tls
    AI host:   $have_ai_agent_host
    built with:$wpe_built_line
    PRNTCMD:   $PRNTCMD
    pandoc:    $PANDOC

    platform:
      math library:      $xwpe_say_libm
      iconv:             $xwpe_say_iconv
      warning flags:     $xwpe_say_warn
      format checks:     $XWPE_FORMATFLAGS
      declaration check: $xwpe_say_decl
      library feature macros: $xwpe_say_libmacros
      parent-death signal: $xwpe_say_pdeath
      no new privileges: $xwpe_say_no_new_privs
      helper restrictions: $xwpe_say_lock_syscalls
      memfd_create:      $xwpe_say_memfd
      close_range:       $xwpe_say_close_range
      closefrom:         $xwpe_say_closefrom
      timerfd:           $xwpe_say_timerfd
      inotify:           $xwpe_say_inotify
      linux console:     $xwpe_say_console
      netlink routes:    $xwpe_say_netlink_routes
      process start:     $xwpe_say_process_start
      boot id:           $xwpe_say_boot_id
      openpty header:    $xwpe_say_pty
      backtrace:         $xwpe_say_backtrace
      stat times:        $xwpe_say_stat
      birth time:        $xwpe_say_birth
      memory stream:     $xwpe_say_memstream
      Find engine:       $xwpe_say_find_engine
      egress credential: $xwpe_say_entropy
      linker --wrap:     $have_ld_wrap
])
