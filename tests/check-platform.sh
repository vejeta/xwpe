#!/bin/sh
# check-platform.sh -- the feature macros have one owner, configure.
#
# _GNU_SOURCE, _DEFAULT_SOURCE, _XOPEN_SOURCE and _POSIX_C_SOURCE decide
# which declarations a system header shows.  configure writes the right ones
# into config.h (AC_USE_SYSTEM_EXTENSIONS), and config.h is force-included
# before every source file.  A file that sets one of its own overrides the
# system's choice on one platform and not on another: on macOS a strict
# _XOPEN_SOURCE hid RTLD_NEXT and the test did not compile.
#
#   check-platform.sh [--srcdir DIR] [--builddir DIR]
#
# Rows:
#  1. No product source, tool or test source defines or undefines a feature
#     macro (config.h is the owner's output; tests/console/vtprobe.c is a
#     keep: it is built outside automake, on purpose, and is not scanned).
#  2. The mutation: tests/test_write_owner.c against a config.h without the
#     feature macros does not compile (on glibc nftw is declared only at the
#     extended level), and against the real config.h it does.  So config.h is
#     what makes the file compile.  On glibc this proves the mechanism.  A C
#     library whose default is already the full level (macOS, the BSDs,
#     musl) compiles the mutant too: there the row says SKIP, and only a
#     macOS run proves the Darwin claim.
#  3. tests/objsyms.sh reads the undefined and the defined symbols of every
#     system's nm (GNU "addr U name", "U name", OpenBSD's bare "name", llvm's
#     dashes, Mach-O's leading "_") alike.
#  4. An undeclared function is an error on every compiler: Makefile.am does
#     not hide it, and the configured flag wins over a compiler (gcc 7) that
#     only warns by default.
#  5. The -Wno- flags configure chose are known to the compiler in use.  The
#     clang half of this row needs clang; without it the row says SKIP.
#  6. we_unix.c prints a file size as a long long (off_t is not a long on
#     32-bit systems; only macOS and OpenBSD saw it, through -Wformat).
#  7. A program that calls floor and ceil links with configure's LIBM where
#     it does not link without it (OpenBSD: libcairo's own dependency on
#     libm is not followed by the linker).
#  8. No product source names an operating system, includes a header that
#     exists on only some systems, or tests a platform fact (WPE_HAS_*,
#     always 0 or 1) with #ifdef: we_platform.h owns those.
#  9. Every fact configure writes with WPE_FACT has a line in its summary.
# 10. Nothing measures or reads a fact about the system's regex engine: Find
#     runs on PCRE2.  (Rows 11 to 13 belonged to those facts and are gone.)
# 14. The compiler is run as configure gave it, flags and all, only through
#     tests/compiler.sh: no test quotes the variable, and the owner is proved
#     on a CC with a flag, on CC=cc, and by two mutants that must fail.
# 15. No file built on every platform calls ppoll (macOS has none);
#     pselect is the POSIX call.  The scan has a canary.
# 16. A source or a unit test that uses the place pins (we_pin.h) or names
#     O_PATH compiles where there is none, as on macOS, OpenBSD and NetBSD:
#     the header's other half has every function it calls.  The canary is a
#     call neither half has.
# 18. Only we_platform.h names st_mtim and st_ctim, which macOS calls
#     st_mtimespec and st_ctimespec.
# 19. Only we_platform.h calls fsync and fdatasync: on macOS they leave the
#     text in the drive's memory, and wpe_platform_fsync does not.
#
# Exit: 0 clean, 1 a row failed, 2 the script could not run.

SRCDIR=${srcdir:-.}
BUILDDIR=.
while [ $# -gt 0 ]; do
	case $1 in
	--srcdir) SRCDIR=$2; shift ;;
	--builddir) BUILDDIR=$2; shift ;;
	*) echo "check-platform: unknown option $1" >&2; exit 2 ;;
	esac
	shift
done

FAIL=0
fail() { echo "FAIL: $*"; FAIL=1; }

# Row 1: text.
HITS=$(cd "$SRCDIR" && grep -nE '^[[:space:]]*#[[:space:]]*(define|undef)[[:space:]]+_(GNU|DEFAULT|XOPEN|POSIX_C)_SOURCE' \
	./*.c ./*.h tools/*.c tools/*.h tests/*.c tests/*.h 2>/dev/null | grep -vE '^\./config\.h:')
if [ -n "$HITS" ]; then
	fail "a source sets a feature macro of its own (configure owns them):"
	echo "$HITS"
fi

# Row 2: mutation.
CONFIG="$BUILDDIR/config.h"
. "$(dirname "$0")/workdir.sh"
work_dir platform 2
if [ ! -f "$CONFIG" ]; then
	echo "check-platform: no $CONFIG" >&2
	exit 2
fi
# The one owner of the compiler call (tests/compiler.sh); row 14 holds it.
HERE=$(dirname "$0")
. "$HERE/compiler.sh"
test_cc_require
SRC="$SRCDIR/tests/test_write_owner.c"

mkdir "$WORK/mutant"
grep -vE '^[[:space:]]*#[[:space:]]*define[[:space:]]+_[A-Z0-9_]+_SOURCE|^[[:space:]]*#[[:space:]]*define[[:space:]]+__EXTENSIONS__|^[[:space:]]*#[[:space:]]*define[[:space:]]+_ALL_SOURCE|^[[:space:]]*#[[:space:]]*define[[:space:]]+_TANDEM_SOURCE|^[[:space:]]*#[[:space:]]*define[[:space:]]+_POSIX_PTHREAD_SEMANTICS' \
	"$CONFIG" > "$WORK/mutant/config.h"

# The library's include folders only: its -D flags may carry feature macros
# of their own (Debian's ncursesw.pc sets _XOPEN_SOURCE=600), which would
# hide what config.h does.
INCFLAGS=
for f in $NCURSESW_CFLAGS; do
	case $f in -I*) INCFLAGS="$INCFLAGS $f" ;; esac
done

compile() { # config.h, output file
	test_cc -fsyntax-only -include "$1" -I"$SRCDIR" -I"$BUILDDIR" $INCFLAGS "$SRC" > "$2" 2>&1
}

if ! compile "$CONFIG" "$WORK/real.out"; then
	fail "tests/test_write_owner.c does not compile against the real config.h:"
	head -5 "$WORK/real.out"
fi
ROWS=2
printf '#include <limits.h>\n#ifndef __GLIBC__\n#error not glibc\n#endif\n' > "$WORK/glibc.c"
if compile "$WORK/mutant/config.h" "$WORK/mutant.out"; then
	if test_cc -fsyntax-only "$WORK/glibc.c" > /dev/null 2>&1; then
		fail "tests/test_write_owner.c compiles without the feature macros in config.h: the row is blind"
	else
		echo "SKIP: row 2: this C library declares nftw at its default level, so the mutant compiles and proves nothing here"
		ROWS=1
	fi
elif ! grep -q 'nftw' "$WORK/mutant.out"; then
	fail "the mutant failed, but not at nftw:"
	head -5 "$WORK/mutant.out"
fi

# Row 3: nm -u is read the same on every system's nm output.
. "$SRCDIR/tests/objsyms.sh"
printf '                 U poll\n                 U e_write@GLIBC_2.2.5\n0000000000000000 T main\n' > "$WORK/nm-gnu"
printf 'U poll\nU e_write@GLIBC_2.2.5\n' > "$WORK/nm-ucol"
printf 'poll\ne_write@GLIBC_2.2.5\n' > "$WORK/nm-bare"
printf '\nwe_fdloop.o:\n                 U poll\n                 U e_write@GLIBC_2.2.5\n' > "$WORK/nm-hdr"
printf 'poll\ne_write@GLIBC_2.2.5\n' > "$WORK/nm-want"
for fmt in gnu ucol bare hdr; do
	nm_undefined_names < "$WORK/nm-$fmt" > "$WORK/nm-$fmt.out"
	if ! cmp -s "$WORK/nm-$fmt.out" "$WORK/nm-want"; then
		fail "nm_undefined_names misreads the $fmt format of nm -u:"
		cat "$WORK/nm-$fmt.out"
	fi
done
# Mach-O, bare (cctools) and with a U column (llvm-nm): the source's name
# is among the names the scripts compare.
printf '_poll\n_e_write\n' > "$WORK/nm-macho"
printf '                 U _poll\n                 U _e_write\n' > "$WORK/nm-machou"
for fmt in macho machou; do
	nm_undefined_source_names < "$WORK/nm-$fmt" > "$WORK/nm-$fmt.out"
	for want in poll e_write; do
		if ! grep -qx "$want" "$WORK/nm-$fmt.out"; then
			fail "nm_undefined_source_names gives no $want from the $fmt format of nm -u:"
			cat "$WORK/nm-$fmt.out"
		fi
	done
done
# The defined side, from the lines each system's nm -g printed in the BSD CI
# runs (FreeBSD and NetBSD: 16 hex digits and a type letter; OpenBSD: 8 hex
# digits, weak retguard cookies among the definitions and an address-less
# undefined column), and the formats of GNU, llvm and Mach-O.  A definition
# is a line with a hex address and a type letter that is not U; a weak
# undefined symbol (w, v) and an llvm undefined line (dashes) are not.
printf '                 U fclose\n00000000000002c0 T wpe_paint_modal_getch\n0000000000000100 t wpe_paint_desk_set\n' > "$WORK/nmd-freebsd"
printf '         U fclose\n00000000 W __retguard_1122\n00000000 T wpe_paint_modal_getch\n' > "$WORK/nmd-openbsd"
printf '000000000000042d T wpe_paint_modal_getch\n                 U fopen\n' > "$WORK/nmd-netbsd"
printf '                 U poll\n                 w __gmon_start__\n                 v __weak_ref\n0000000000000000 T main\n0000000000000010 B counter@@VER_1\n0000000000000020 W wpe_paint_modal_getch\n' > "$WORK/nmd-gnu"
printf '0000000000000000 T main\n---------------- U poll\n---------------- w __gmon_start__\n0000000000000008 D wpe_paint_modal_getch\n' > "$WORK/nmd-llvm"
printf '\nwe_paint.o:\n0000000000000000 T _main\n                 U _poll\n0000000000000040 T _wpe_paint_modal_getch\n' > "$WORK/nmd-macho"
for fmt in freebsd openbsd netbsd gnu llvm macho; do
	nm_defined_names < "$WORK/nmd-$fmt" > "$WORK/nmd-$fmt.out"
	case $fmt in
	macho) want="main _main wpe_paint_modal_getch" ;;
	openbsd) want="__retguard_1122 wpe_paint_modal_getch" ;;
	freebsd) want="wpe_paint_modal_getch wpe_paint_desk_set" ;;
	gnu) want="main counter wpe_paint_modal_getch" ;;
	llvm) want="main wpe_paint_modal_getch" ;;
	*) want="wpe_paint_modal_getch" ;;
	esac
	for w in $want; do
		if ! grep -qx "$w" "$WORK/nmd-$fmt.out"; then
			fail "nm_defined_names gives no $w from the $fmt format of nm -g:"
			cat "$WORK/nmd-$fmt.out"
		fi
	done
	for u in fclose fopen poll _poll __gmon_start__ __weak_ref; do
		if grep -qx "$u" "$WORK/nmd-$fmt.out"; then
			fail "nm_defined_names reads the undefined $u as defined, in the $fmt format of nm -g"
		fi
	done
done
ROWS=$((ROWS + 1))

# Row 4: an undeclared function is an error on every compiler, and the
# source says so in one place.
if grep -n -e '-Wno-implicit-function-declaration' "$SRCDIR/Makefile.am" > "$WORK/noimpl.out"; then
	fail "Makefile.am hides implicit declarations (-Wno-implicit-function-declaration):"
	cat "$WORK/noimpl.out"
fi
for v in AM_CFLAGS TEST_CFLAGS; do
	if ! awk -v v="$v" '
		$1 == v && $2 == "=" { on = 1 }
		on && /\$\(XWPE_DECLFLAG\)/ { found = 1 }
		on && !/\\$/ { on = 0 }
		END { exit !found }' "$SRCDIR/Makefile.am"; then
		fail "Makefile.am: $v does not carry \$(XWPE_DECLFLAG)"
	fi
done
DECLFLAG=$(sed -n 's/^XWPE_DECLFLAG = //p' "$BUILDDIR/Makefile")
printf 'int main(void) { return undeclared_call(1); }\n' > "$WORK/impl.c"
printf 'int x;\n' > "$WORK/empty.c"
if [ -z "$DECLFLAG" ] &&
   test_cc -Werror -Werror=implicit-function-declaration -fsyntax-only "$WORK/empty.c" > /dev/null 2>&1; then
	fail "configure chose no declaration flag, but $CC accepts -Werror=implicit-function-declaration (the probe is broken)"
elif [ -z "$DECLFLAG" ]; then
	echo "SKIP: row 4: this compiler has no flag that makes an implicit declaration an error"
else
	# gcc 7 (NetBSD 9) only warns by default: -Wno-error= puts that default
	# back, and the configured flag has to win over it.
	if test_cc -fsyntax-only -Wno-error=implicit-function-declaration "$WORK/impl.c" > /dev/null 2>&1 &&
	   ! test_cc -fsyntax-only -Wno-error=implicit-function-declaration $DECLFLAG "$WORK/impl.c" > /dev/null 2>&1; then
		ROWS=$((ROWS + 1))
	elif ! test_cc -fsyntax-only -Wno-error=implicit-function-declaration "$WORK/impl.c" > /dev/null 2>&1; then
		echo "SKIP: row 4: this compiler refuses an implicit declaration even when told not to; the flag cannot be shown to matter here"
	else
		fail "the configured flag $DECLFLAG does not make an undeclared call an error"
	fi
fi

# Row 5: the -Wno- flags configure chose are all known to the compiler, so a
# compile prints no "unknown warning option" (clang prints one per flag per
# file otherwise).
WARNFLAGS=$(sed -n 's/^XWPE_WARNFLAGS = //p' "$BUILDDIR/Makefile")
test_cc -fsyntax-only $WARNFLAGS "$WORK/empty.c" > "$WORK/warn.out" 2>&1
if grep -Eqi 'unknown warning option|unrecognized command.line option' "$WORK/warn.out"; then
	fail "$CC does not know the warning flags configure chose ($WARNFLAGS):"
	cat "$WORK/warn.out"
elif test_cc --version 2>/dev/null | grep -qi clang; then
	ROWS=$((ROWS + 1))
else
	# gcc accepts an unknown -Wno- flag in silence, so only clang can fail here.
	echo "SKIP: row 5: $CC is not clang (the macOS and BSD runs are the proof)"
fi

# Row 6: off_t is printed as a long long (it is not a long on 32-bit systems).
if grep -n '%6ld' "$SRCDIR/we_unix.c" > "$WORK/offt.out"; then
	fail "we_unix.c prints a size with %ld:"
	cat "$WORK/offt.out"
else
	ROWS=$((ROWS + 1))
fi

# Row 7: where floor and ceil live in libm and a link does not find them
# without it, configure names libm (LIBM) and the link with it succeeds.
LIBM=$(sed -n 's/^LIBM = //p' "$BUILDDIR/Makefile")
printf '#include <math.h>\nvolatile double v = 1.5;\nint main(void) { return (int) floor(v) + (int) ceil(v); }\n' > "$WORK/libm.c"
if test_cc -o "$WORK/libm-bare" "$WORK/libm.c" > /dev/null 2>&1; then
	echo "SKIP: row 7: floor and ceil link without -lm on this system, so only OpenBSD shows the need"
elif test_cc -o "$WORK/libm-named" "$WORK/libm.c" $LIBM > "$WORK/libm.out" 2>&1; then
	ROWS=$((ROWS + 1))
else
	fail "floor and ceil need libm and configure's LIBM ($LIBM) does not provide it:"
	head -5 "$WORK/libm.out"
fi

# Row 8: no product source names an operating system, includes a header that
# exists on only some systems, or tests a platform fact with #ifdef.  They
# live in we_platform.h, the one place that may.
PRODUCT=$(cd "$SRCDIR" && ls ./*.c ./*.h tools/*.c tools/*.h 2>/dev/null | grep -v '^\./we_platform\.h$' | grep -v '^\./config\.h$')
OSHITS=$(cd "$SRCDIR" && grep -nE '__(linux|linux__|gnu_linux|APPLE|MACH|FreeBSD|NetBSD|OpenBSD|DragonFly|sun|osf|CYGWIN|GLIBC)__|_AIX' $PRODUCT 2>/dev/null)
if [ -n "$OSHITS" ]; then
	fail "a product source names an operating system (we_platform.h owns that):"
	echo "$OSHITS"
fi
HDR_RE='^[[:space:]]*#[[:space:]]*include[[:space:]]*<(linux/|sys/prctl\.h|sys/procctl\.h|sys/event\.h|sys/syscall\.h|pty\.h|util\.h|libutil\.h|execinfo\.h|sys/timerfd\.h|sys/epoll\.h|sys/inotify\.h|sys/sysmacros\.h|sys/sysctl\.h|sys/user\.h|sys/proc\.h|libproc\.h)'
HDRHITS=$(cd "$SRCDIR" && grep -nE "$HDR_RE" $PRODUCT 2>/dev/null)
# The canary: a planted include of each header that tells a process table or a process's start time
# (the readers of we_procid.c ask we_platform.h for them) is seen by the scan, so dropping one from the list fails here.
for hdr in sys/sysctl.h sys/user.h sys/proc.h libproc.h; do
	printf '#include <%s>\n' "$hdr" > "$WORK/plant-hdr.c"
	if ! grep -qE "$HDR_RE" "$WORK/plant-hdr.c"; then
		fail "row 8: the header scan does not see a planted #include <$hdr> in a product source (blind)"
	fi
done
if [ -n "$HDRHITS" ]; then
	fail "a product source includes a header that exists on only some systems (we_platform.h owns that):"
	echo "$HDRHITS"
fi
IFDEFHITS=$(cd "$SRCDIR" && grep -nE '#[[:space:]]*(ifdef|ifndef)[[:space:]]+WPE_(HAS|REGEX)_|defined[[:space:]]*\(?[[:space:]]*WPE_(HAS|REGEX)_' $PRODUCT tests/*.c tests/*.h 2>/dev/null)
if [ -n "$IFDEFHITS" ]; then
	fail "a platform fact is tested with #ifdef; it is always defined, use #if:"
	echo "$IFDEFHITS"
fi
ROWS=$((ROWS + 1))

# Row 9: every fact configure writes into config.h (WPE_FACT) has a line in
# its summary, so a "no" always says what it turns off.
for fact in $(sed -n 's/.*WPE_FACT(\[\([A-Z_]*\)\].*/\1/p' "$SRCDIR/configure.ac"); do
	say=$(echo "$fact" | tr 'A-Z' 'a-z')
	case $fact in
	PARENT_DEATH_SIGNAL) say=pdeath ;;
	LINUX_CONSOLE) say=console ;;
	MEMFD_CREATE) say=memfd ;;
	esac
	if ! grep -q "xwpe_say_$say" "$SRCDIR/configure.ac" ||
	   ! sed -n '/^AC_MSG_RESULT(\[$/,$p' "$SRCDIR/configure.ac" | grep -q "xwpe_say_$say"; then
		fail "configure's summary has no line for the fact WPE_HAS_$fact"
	fi
done
ROWS=$((ROWS + 1))

# Row 10: the search over a row asks nothing of the system's regex engine, so
# configure measures nothing of it and nobody reads such a measure.  Find runs
# on PCRE2 through one translator, the same on every system: a fact about
# regcomp, a flag for its word escapes or a macro that stands for one would be
# a second reading of the text.  The rows that belonged to those facts (the
# probes of the GNU escapes, of reading UTF-8, of the word-boundary escapes
# and of the text before a start, each read and each run) are gone with them.
# The rules, each with a planted offender:
#  - configure.ac has no regcomp( or regexec( call and no regex fact, config.h
#    defines none, and no source, script, test or workflow names one;
#  - Makefile.am lists the builds of the owner's test (the interpreter, the
#    engine's own text check and the split of wide brackets) in check_PROGRAMS
#    and in TESTS.
# The C comments are taken out of the sources first, so a comment that tells
# why a fact is gone does not stand for reading it.
BLANK_C=$(cat "$HERE/blank-c.awk")
strip_comments() { # file: C comments blanked, string literals kept (blank_strings takes their text out)
	awk "$BLANK_C"'
		BEGIN { blank_incom = 0 }
		{ print blank_c($0, 1) }' "$1"
}
blank_strings() { # file: the text of each "string literal" taken out, so a message that names a fact is no read of it
	awk '{ gsub(/"([^"\\]|\\.)*"/, "\"\""); print }' "$1"
}
REGEX_NAMES='WPE_HAS_REGEX_|WPE_REGEX_WORD_ESCAPES|xwpe_cv_regex_|xwpe_say_regex|xwpe_regex_flag|WPE_ROWFIND_(START_CONTEXT|BOUNDARY|BACKREF|CLASS_ESCAPES|BOUND_ESCAPES|HAS_LOCALES|ENGINE_START_CONTEXT)'
REGEX_CALLS='(^|[^A-Za-z0-9_])(regcomp|regexec)[[:space:]]*\('
regex_names_in() { # file...: the lines that name a fact about the system's regex, comments of C taken out
	for f in "$@"; do
		case $f in
		*.c|*.h) strip_comments "$f" | blank_strings /dev/stdin ;;
		*) cat "$f" ;;
		esac
	done | grep -cE "$REGEX_NAMES"
}
cat > "$WORK/regexfixture.c" <<'EOF'
#if WPE_HAS_REGEX_MULTIBYTE
/* WPE_HAS_REGEX_GNU_ESCAPES in a comment */
 puts("WPE_REGEX_WORD_ESCAPES in a string");
 plain code that names nothing
EOF
cat > "$WORK/regexfixture.ac" <<'EOF'
AC_CACHE_CHECK([x], [xwpe_cv_regex_gnu_escapes], [AC_RUN_IFELSE([[ rc = regcomp(&re, pat, 0); ]])])
 plain text that names nothing
EOF
if [ "$(regex_names_in "$WORK/regexfixture.c")" != 1 ] || [ "$(regex_names_in "$WORK/regexfixture.ac")" != 1 ] ||
   [ "$(grep -cE "$REGEX_CALLS" "$WORK/regexfixture.ac")" != 1 ]; then
	fail "row 10: the rule that looks for the regex facts does not name exactly the planted lines in its fixtures (a name in code, a name in configure, a regcomp( call; not a comment or a string): the rule is blind or too wide"
fi
regex_names_in_scripts() { # root: the scripts, tests, workflows and packaging files under @root that name such a fact
	(cd "$1" && {
		grep -lE "$REGEX_NAMES" configure.ac Makefile.am tests/*.sh tests/*.py .github/workflows/*.yml contrib/*.sh 2>/dev/null
		grep -rlE "$REGEX_NAMES" tests/x11 tests/wayland tests/harness contrib 2>/dev/null
	} | sort -u | grep -v '^tests/check-platform.sh$')
}
# The planted offenders: one in each of the directories the scan reads beyond
# the top level of tests/ (the graphical tests, the harness, the packaging).
mkdir -p "$WORK/regexroot/tests/x11" "$WORK/regexroot/tests/wayland" "$WORK/regexroot/tests/harness" \
	"$WORK/regexroot/contrib/distro-packaging/deb"
echo "WPE_HAS_REGEX_MULTIBYTE" > "$WORK/regexroot/tests/x11/planted.py"
echo "WPE_HAS_REGEX_MULTIBYTE" > "$WORK/regexroot/tests/wayland/planted.py"
echo "xwpe_cv_regex_gnu_escapes" > "$WORK/regexroot/tests/harness/planted.json"
echo "WPE_REGEX_WORD_ESCAPES" > "$WORK/regexroot/contrib/distro-packaging/deb/planted.rules"
echo "nothing" > "$WORK/regexroot/tests/x11/clean.py"
if [ "$(regex_names_in_scripts "$WORK/regexroot" | wc -l | tr -d ' ')" != 4 ]; then
	fail "row 10: the scan of the graphical tests, the harness and the packaging does not name exactly the four planted files: the rule is blind or too wide"
fi
HITS=$(cd "$SRCDIR" && for f in ./*.c ./*.h tests/*.c tests/*.h tools/*.c tools/*.h; do
	[ -f "$f" ] && [ "$(regex_names_in "$f")" != 0 ] && echo "$f"
done)
HITS="$HITS
$(regex_names_in_scripts "$SRCDIR")"
HITS=$(printf '%s\n' "$HITS" | sed '/^$/d')
if [ -n "$HITS" ]; then
	fail "a file names a fact about the system's regex engine, which Find no longer reads:"
	echo "$HITS"
fi
if grep -qE "$REGEX_CALLS" "$SRCDIR/configure.ac"; then
	fail "configure.ac calls regcomp or regexec: it measures an engine Find does not use"
fi
if grep -qE "$REGEX_NAMES" "$CONFIG"; then
	fail "config.h defines a fact about the system's regex engine:"
	grep -E "$REGEX_NAMES" "$CONFIG"
fi
for build in test_rowfind_nojit test_rowfind_utfcheck test_rowfind_split; do
	LISTED=$(grep -E "^[^#]*[[:space:]]$build([[:space:]]|\$)" "$SRCDIR/Makefile.am" | grep -vE '_(SOURCES|CFLAGS|CPPFLAGS|LDADD)[[:space:]]*=' | wc -l | tr -d ' ')
	if [ "$LISTED" -lt 2 ]; then
		fail "row 10: Makefile.am's check_PROGRAMS and TESTS do not both list $build"
	fi
done
echo "ok: row 10 (no fact about the system's regex is measured or read)"
ROWS=$((ROWS + 1))

# Row 14: the compiler is run as configure gave it, flags and all, and only
# through tests/compiler.sh.  macOS configures CC="gcc -std=gnu23"; a call
# that quotes the variable looks for a program of that whole name and fails
# "command not found", and a check that tests for the program first and
# skips passes having tested nothing.  Three parts:
#  a. text: no tests/*.sh quotes the compiler variable (CC, cc, MAINT_CC),
#     asks command -v about it, or assigns another variable from CC outside
#     compiler.sh; no tests/*.py reads CC without shlex.split.  Comment lines
#     are not read.  run-tests.sh and check-child-exec.sh use their compiler
#     variable unquoted, so they split it already and are not named.
#  b. unit: compiler.sh works with a CC that carries a flag, and with CC=cc
#     (through a shim, so it holds on a host where cc is a program): a
#     function named cc would call itself without end there.
#  c. text: compiler.sh defines no function named like a word CC can take
#     (cc, gcc, clang, c99, or the first word of the real CC, such as
#     gcc-14 or c89), seen as "w()", "w ()", "w ( )" and "function w", and
#     test_cc() is not flagged.  The text rules of part a are run on samples
#     of each form (quoted defaults, local, mid-line, Python single quotes,
#     getenv) and on harmless ones (CCACHE_DIR).  Never run: such a
#     function recurses without end, and a shell with no depth limit (macOS
#     /bin/sh) grows until the job is killed.  A copy of compiler.sh that
#     quotes the variable must fail the unit check (it ends at once).
#     Every run of the unit script is held by tests/with-deadline.sh.
# The patterns are built from pieces so this row does not match itself.
Q='"'
S="'"
D='$'
# A quoted use: "$CC", "${CC}", "${CC:-cc}", "${CC-cc}".  An empty default
# ("${MAINT_CC:-}") only asks whether the variable is set, and is not one.
P_QUOTED="${Q}"'\$(\{(CC|cc|MAINT_CC)(:?[-=+?][^}]+)?\}|(CC|cc|MAINT_CC))'"${Q}"
P_COMMAND_V='command -v "?\$\{?(CC|cc)'
# Another variable set from CC: at the start of a line (after local, export,
# readonly or declare) or after ; & | ( on the same line.  CCACHE_DIR is not CC.
P_FROM_CC='[A-Za-z_][A-Za-z0-9_]*=\$\{?(CC|MAINT_CC)([^A-Za-z0-9_]|$)'
P_ASSIGN="(^|[;&|({]|(^|[[:space:]])(then|do|else|if|while|until|!))[[:space:]]*((local|export|readonly|declare)[[:space:]]+)?${P_FROM_CC}"
P_COMMENT='^[^:]*:[0-9]+:[[:space:]]*#'
P_PY='(environ(\.get\(|\[)|getenv\()[[:space:]]*['"${Q}${S}"'](CC|MAINT_CC)['"${Q}${S}"']'
COMPILER_OFFENDERS=
for f in "$SRCDIR"/tests/*.sh; do
	PAT="$P_QUOTED|$P_COMMAND_V"
	if [ "${f##*/}" != compiler.sh ]; then
		PAT="$PAT|$P_ASSIGN"
	fi
	COMPILER_OFFENDERS="$COMPILER_OFFENDERS$(grep -nHE "$PAT" "$f" | grep -vE "$P_COMMENT")"
done
if [ -n "$COMPILER_OFFENDERS" ]; then
	fail "row 14: a test script handles the compiler variable itself instead of test_cc:"
	echo "$COMPILER_OFFENDERS"
fi
# The text rules are run on samples, with the same pattern variables: each
# form must be seen, and the harmless ones must not be.  The samples are made
# from pieces so this file does not contain them as text.
# text_sees PATTERN TEXT - status 0 when PATTERN matches TEXT.
text_sees() {
	printf '%s\n' "$2" | grep -qE "$1"
}
TEXT_BLIND=0
for sample in \
	"X=${D}{CC:-cc}" \
	"${Q}${D}CC${Q} -c x.c" \
	"${Q}${D}{CC}${Q} -c x.c" \
	"${Q}${D}{CC:-cc}${Q} -c x.c" \
	"${Q}${D}{CC-cc}${Q} -c x.c" \
	"local cc=${D}CC" \
	"export cc=${D}CC" \
	"if true; then c=${D}CC; fi" \
	"a=1; b=${D}{CC}" \
	"true && c=${D}CC" \
	"if c=${D}CC; then :; fi" \
	"while c=${D}CC; do :; done" \
	"until c=${D}CC; do :; done" \
	"! c=${D}CC" \
	"command -v ${D}CC" \
	"x=1; cc=${D}CC" \
	"${Q}${D}{CC:-cc}${Q}"; do
	if ! text_sees "$P_QUOTED|$P_COMMAND_V|$P_ASSIGN" "$sample"; then
		fail "row 14: the text rule does not see \"$sample\": the row is blind"
		TEXT_BLIND=1
	fi
done
for sample in \
	"X=${D}CCACHE_DIR" \
	"X=${D}{CCACHE_DIR:-x}" \
	"${Q}${D}CCACHE${Q}" \
	"[ -z ${Q}${D}{MAINT_CC:-}${Q} ]" \
	"test_cc -c x.c" \
	"${Q}${D}XCC${Q}"; do
	if text_sees "$P_QUOTED|$P_COMMAND_V|$P_ASSIGN" "$sample"; then
		fail "row 14: the text rule flags \"$sample\", which is not the compiler variable"
		TEXT_BLIND=1
	fi
done
for sample in \
	"os.environ.get(${S}CC${S})" \
	"os.environ.get(${Q}CC${Q})" \
	"os.environ.get(${Q}CC${Q}, ${Q}cc${Q})" \
	"os.environ[${S}CC${S}]" \
	"os.environ[${Q}CC${Q}]" \
	"os.getenv(${Q}CC${Q})" \
	"os.environ.get(${Q}MAINT_CC${Q})" \
	"os.getenv(${S}CC${S}, ${Q}cc${Q})"; do
	if ! text_sees "$P_PY" "$sample"; then
		fail "row 14: the Python rule does not see \"$sample\": the row is blind"
		TEXT_BLIND=1
	fi
done
for sample in "os.environ.get(${Q}CCACHE_DIR${Q})" "os.getenv(${Q}CXX${Q})"; do
	if text_sees "$P_PY" "$sample"; then
		fail "row 14: the Python rule flags \"$sample\", which is not CC"
		TEXT_BLIND=1
	fi
done
if [ $TEXT_BLIND -eq 0 ]; then
	echo "ok: row 14 (the text rules see every form and miss the harmless ones)"
fi
PY_OFFENDERS=$(grep -nHE "$P_PY" "$SRCDIR"/tests/*.py | grep -v 'shlex\.split')
if [ -n "$PY_OFFENDERS" ]; then
	fail "row 14: a test reads CC without shlex.split, so a CC with flags is not found:"
	echo "$PY_OFFENDERS"
fi

# The unit script: FILE sourced with CC given, both calls must succeed.  It
# runs as its own program under tests/with-deadline.sh, so a compiler that
# waits for input or a loop that does not end is a named FAIL after
# UNIT_LIMIT seconds, not a job killed after ten minutes.
UNIT_LIMIT=20
cat > "$WORK/unit.sh" <<'UNIT'
#!/bin/sh
ulimit -c 0 2> /dev/null
CC=$2
. "$1"
test_cc_require && test_cc --version && test_cc -c -o /dev/null "$3"
UNIT
# owner_unit FILE CC - status 0 when the unit script passes, 124 on timeout.
owner_unit() {
	"$HERE/with-deadline.sh" "$UNIT_LIMIT" sh "$WORK/unit.sh" "$1" "$2" "$WORK/empty.c" < /dev/null > /dev/null 2>&1
}
# owner_unit_as_cc FILE - the same with CC=cc, where cc is a shim for the
# configured compiler first in PATH.
owner_unit_as_cc() {
	(
		PATH="$WORK/shim:$PATH"
		owner_unit "$1" cc
	)
}
# unit_fail TEXT STATUS - the FAIL line, naming a timeout as one.
unit_fail() {
	if [ "$2" -eq 124 ]; then
		fail "row 14: $1: no end after $UNIT_LIMIT s"
	else
		fail "row 14: $1"
	fi
}
# compiler_words CCSTRING - the words CC can take, as an ERE alternation: the
# fixed list and the basename of the first word of CCSTRING (gcc-14, clang-18,
# c89, a full path), each character that is not a letter, digit or _ in a
# bracket so it is read literally.
compiler_words() {
	if [ $# -gt 0 ]; then
		set -- $1
	else
		set -- $CC
	fi
	first=${1##*/}
	literal=$(printf '%s' "$first" | sed 's/[^A-Za-z0-9_]/[&]/g')
	if [ -n "$literal" ]; then
		echo "cc|gcc|clang|c99|$literal"
	else
		echo "cc|gcc|clang|c99"
	fi
}
# owner_defines_word FILE [CCSTRING] - status 0 when FILE defines a function
# named like a word CC can take (the fixed list and CCSTRING's first word):
# "cc()", "cc ()", "cc ( )" or "function cc".  Such a function would be called
# by "$CC" when CC is that word, forever.
owner_defines_word() {
	if [ $# -gt 1 ]; then
		words=$(compiler_words "$2")
	else
		words=$(compiler_words)
	fi
	grep -qE "^[[:space:]]*(function[[:space:]]+($words)([[:space:]]|\\(|\\{|\$)|($words)[[:space:]]*\\([[:space:]]*\\))" "$1"
}
mkdir "$WORK/shim"
set -- $CC
REAL_CC_PATH=$(command -v "$1")
shift
printf '#!/bin/sh\nexec %s %s "$@" < /dev/null\n' "$REAL_CC_PATH" "$*" > "$WORK/shim/cc"
chmod +x "$WORK/shim/cc"
printf 'int x;\n' > "$WORK/empty.c"
OWNER="$HERE/compiler.sh"
if [ ! -f "$OWNER" ]; then
	fail "row 14: $OWNER is missing"
else
	owner_unit "$OWNER" "$CC -O0"
	rc=$?
	if [ $rc -ne 0 ]; then
		unit_fail "tests/compiler.sh does not run a CC that carries a flag (CC=\"$CC -O0\")" $rc
	else
		echo "ok: row 14 (a CC with a flag)"
	fi
	owner_unit_as_cc "$OWNER"
	rc=$?
	if [ $rc -ne 0 ]; then
		unit_fail "tests/compiler.sh does not run with CC=cc" $rc
	else
		echo "ok: row 14 (CC=cc)"
	fi
	if owner_defines_word "$OWNER"; then
		fail "row 14: tests/compiler.sh defines a function named like a compiler word (cc, gcc, clang, c99, or the first word of CC: $CC): it would call itself when CC is that word"
	else
		echo "ok: row 14 (no function named like a compiler)"
	fi
	# The static check must see each spelling, for the fixed words and for the
	# first word of a CC outside the list, and must not see test_cc().  The
	# mutants are only read, never run: such a function does not end.
	MUTANT_BLIND=0
	# Each pair is the CC to read, a colon, the spelling; a colon is no pattern
	# character in any shell (a bar is alternation in the ksh of OpenBSD).
	for pair in 'cc:cc() {' 'cc:cc () {' 'cc:cc ( ) {' 'cc:function cc {' \
		'gcc-14 -std=gnu23:gcc-14() {' 'clang-18:clang-18 ( ) {' \
		'/usr/bin/c89:function c89 {' 'c89:c89 () {' 'x86_64-linux-gnu-gcc:x86_64-linux-gnu-gcc() {' \
		'g++:function g++ {'; do
		mutant_cc=${pair%%:*}
		spelling=${pair#*:}
		printf '%s\n\t$CC "$@"\n}\n' "$spelling" > "$WORK/mutant-function-cc.sh"
		if ! owner_defines_word "$WORK/mutant-function-cc.sh" "$mutant_cc"; then
			fail "row 14: the check for a function named like CC (CC=$mutant_cc) does not see \"$spelling\": the row is blind"
			MUTANT_BLIND=1
		fi
	done
	for spelling in 'test_cc() {' 'test_cc ( ) {' 'mycc() {' 'function test_cc {'; do
		printf '%s\n\t$CC "$@"\n}\n' "$spelling" > "$WORK/mutant-function-cc.sh"
		if owner_defines_word "$WORK/mutant-function-cc.sh" "gcc-14 -O2"; then
			fail "row 14: the check for a function named like CC flags \"$spelling\", which is not a compiler word"
			MUTANT_BLIND=1
		fi
	done
	if [ $MUTANT_BLIND -eq 0 ]; then
		echo "ok: row 14 (the function-name check sees cc(), cc (), cc ( ), function cc and the first word of CC, and not test_cc())"
	fi
	MUT_CALL='\$CC "\$@"'
	MUT_QUOTED="${Q}\$CC${Q} ${Q}\$@${Q}"
	sed "s/$MUT_CALL/$MUT_QUOTED/" "$OWNER" > "$WORK/mutant-quoted.sh"
	if cmp -s "$OWNER" "$WORK/mutant-quoted.sh"; then
		fail "row 14: the quoting mutant is the owner unchanged: the row is blind"
	else
		owner_unit "$WORK/mutant-quoted.sh" "$CC -O0"
		rc=$?
		if [ $rc -eq 0 ]; then
			fail "row 14: a compiler.sh that quotes the variable passes the unit check: the row is blind"
		elif [ $rc -eq 124 ]; then
			fail "row 14: the quoting mutant did not end after $UNIT_LIMIT s"
		else
			echo "ok: row 14 (the quoting mutant fails the unit check)"
		fi
	fi
fi
ROWS=$((ROWS + 1))

# Row 15: macOS has no ppoll (Linux and the BSDs do).  Every program is built
# on every platform, so none may call it, in a source or in a header's inline; pselect is the POSIX call with the
# same atomic signal mask.  PPOLL_LINUX_ONLY lists the files that are Linux
# only by construction (none today).  The canary shows the scan sees a call
# in each spelling and not a longer name or pselect.
PPOLL_LINUX_ONLY=""
PPOLL_CALL='(^|[^A-Za-z0-9_])ppoll[[:space:]]*\('
ppoll_hits() { # files...
	grep -nE "$PPOLL_CALL" "$@" 2>/dev/null
}
printf 'int f(void) { return ppoll(&p, 1, 0, &m); }\n' > "$WORK/ppoll-a.c"
printf 'int f(void) { return ppoll (&p, 1, 0, &m); }\n' > "$WORK/ppoll-b.c"
printf 'int f(void) { return pselect(1, &r, 0, 0, 0, &m) + my_ppoll(1) + ppoll_ready; }\n' > "$WORK/ppoll-c.c"
if [ -z "$(ppoll_hits "$WORK/ppoll-a.c")" ] || [ -z "$(ppoll_hits "$WORK/ppoll-b.c")" ]; then
	fail "row 15: the ppoll scan misses a call: the row is blind"
elif [ -n "$(ppoll_hits "$WORK/ppoll-c.c")" ]; then
	fail "row 15: the ppoll scan flags pselect or a longer name"
else
	PPOLL_FILES=$(cd "$SRCDIR" && ls ./*.c ./*.h tools/*.c tools/*.h tests/*.c tests/*.h 2>/dev/null)
	for f in $PPOLL_LINUX_ONLY; do
		PPOLL_FILES=$(echo "$PPOLL_FILES" | grep -vxF "./$f")
	done
	PPOLLHITS=$(cd "$SRCDIR" && ppoll_hits $PPOLL_FILES)
	if [ -n "$PPOLLHITS" ]; then
		fail "a file built on every platform calls ppoll (use pselect, which is POSIX):"
		echo "$PPOLLHITS"
	else
		ROWS=$((ROWS + 1))
	fi
fi

# Row 16: O_PATH is Linux's, so half of we_pin.h is never compiled by a run
# here, and a function added to the other half alone breaks the build of
# OpenBSD and NetBSD after the push.  The macro is taken away behind the
# header that defines it, which is what those systems look like to the source.
printf '#include "config.h"\n#include <fcntl.h>\n#undef O_PATH\n' > "$WORK/no-o-path.h"
# The source is compiled as the build compiles it (MAINT_FLAGS: the definitions, the standard and the
# warning flags of make): a call a system declares only under the build's own flags (fdatasync on macOS)
# is then declared here too.  Run by hand, with no MAINT_FLAGS, the row keeps its plain line.
compiles_without_o_path() { # source, output file
	cop_src=$1
	cop_out=$2
	# The flags carry the quotes make wrote (-DLIBRARY_DIR=\"...\"): the shell reads them once more.
	eval "set -- ${MAINT_FLAGS:-}"
	# -DWPE_AI: a source of the assistant is read whole in a build that was
	# configured without it, as it is in one that was configured with it.
	test_cc -fsyntax-only "$@" -Werror=implicit-function-declaration -include "$WORK/no-o-path.h" \
		-DWPE_AI=1 -I"$SRCDIR" -I"$BUILDDIR" $INCFLAGS "$cop_src" > "$cop_out" 2>&1
}
printf '#include "we_pin.h"\nint f(void) { return wpe_pin_no_such_call(0); }\n' > "$WORK/pin-canary.c"
# The unit tests are built there too, by make check: one that names the macro
# or the header's Linux half stops every other test of those systems.
PIN_USERS=$(cd "$SRCDIR" && grep -lE '^#[[:space:]]*include "(\.\./)?we_pin\.h"|(^|[^A-Z_])O_PATH([^A-Z_]|$)' ./we_*.c tests/*.c)
if [ -z "$PIN_USERS" ]; then
	fail "row 16: no source includes we_pin.h: the row is blind"
elif compiles_without_o_path "$WORK/pin-canary.c" "$WORK/pin.out"; then
	fail "row 16: a call to a function that does not exist compiles: the row is blind"
else
	PIN_BAD=
	for f in $PIN_USERS; do
		if ! compiles_without_o_path "$SRCDIR/$f" "$WORK/pin.out"; then
			fail "$f does not compile where there is no O_PATH:"
			grep 'error' "$WORK/pin.out" | head -5
			PIN_BAD=yes
		fi
	done
	[ -n "$PIN_BAD" ] || ROWS=$((ROWS + 1))
fi

# Row 17: some libc calls exist on Linux and not on every system the editor is built
# on (posix_fallocate: OpenBSD and macOS; memfd_create: NetBSD, OpenBSD and macOS;
# renameat2 has its own guard in we_fileop.c).  A file that calls one names the guard that
# says the system has it in the same file, or the build of the systems without it
# stops at an implicit declaration.  The table is the system's facts a Linux run
# cannot see: a name added to it is found wherever it is called without its guard.
# LIBC_SOME_LACK lines: call|systems that lack it|a pattern the file must hold.
LIBC_SOME_LACK='posix_fallocate|OpenBSD, macOS|HAVE_POSIX_FALLOCATE
memfd_create|NetBSD, OpenBSD, macOS|HAVE_MEMFD|we_platform\.h'
libc_unguarded() { # file... : "file: call (lacking systems)" for each call without its guard
	for lu_f in "$@"; do
		printf '%s\n' "$LIBC_SOME_LACK" | while IFS='|' read -r lu_fn lu_sys lu_guard lu_more; do
			[ -n "$lu_more" ] && lu_guard="$lu_guard|$lu_more"
			grep -qE "(^|[^A-Za-z0-9_])${lu_fn}[[:space:]]*\(" "$lu_f" 2>/dev/null || continue
			grep -qE "$lu_guard" "$lu_f" 2>/dev/null || echo "$lu_f: $lu_fn ($lu_sys have none)"
		done
	done
}
printf 'int f(int fd) { return posix_fallocate(fd, 0, 8); }\n' > "$WORK/libc-a.c"
printf '#ifdef HAVE_POSIX_FALLOCATE\nint f(int fd) { return posix_fallocate(fd, 0, 8); }\n#endif\n' > "$WORK/libc-b.c"
printf 'int f(void) { return my_posix_fallocate(1) + posix_fallocate_room; }\n' > "$WORK/libc-c.c"
if [ -z "$(libc_unguarded "$WORK/libc-a.c")" ]; then
	fail "row 17: a call to posix_fallocate with no guard is not named: the row is blind"
elif [ -n "$(libc_unguarded "$WORK/libc-b.c" "$WORK/libc-c.c")" ]; then
	fail "row 17: a guarded call or a longer name is named"
else
	LIBC_FILES=$(cd "$SRCDIR" && ls ./*.c ./*.h tools/*.c tools/*.h tests/*.c tests/*.h 2>/dev/null)
	LIBC_HITS=$(cd "$SRCDIR" && libc_unguarded $LIBC_FILES)
	if [ -n "$LIBC_HITS" ]; then
		fail "a libc call that some system lacks has no guard in its file (configure checks it, the file tests the macro):"
		echo "$LIBC_HITS"
	else
		ROWS=$((ROWS + 1))
	fi
fi

# Row 18: a file's time as a struct timespec has another name on macOS (st_mtimespec),
# so WPE_STAT_MTIM and WPE_STAT_CTIM of we_platform.h are the only place that says it.
# A unit that named st_mtim itself did not compile there and took every unit's run with it.
stat_time_named()
{
	grep -nE '(\.|->)st_[amc]tim(espec)?([^a-z_e]|$)' "$@" /dev/null | grep -vE '^(\./)?we_platform\.h:'
}
printf 'struct timespec f(struct stat *s) { return s->st_mtim; }\n' > "$WORK/time-a.c"
printf 'time_t f(struct stat *s) { return s->st_mtime; }\n' > "$WORK/time-b.c"
if [ -z "$(stat_time_named "$WORK/time-a.c")" ]; then
	fail "row 18: a file that names st_mtim is not found: the row is blind"
elif [ -n "$(stat_time_named "$WORK/time-b.c")" ]; then
	fail "row 18: st_mtime, which every system has, is named"
else
	TIME_HITS=$(cd "$SRCDIR" && stat_time_named ./*.c ./*.h tools/*.c tools/*.h tests/*.c tests/*.h 2>/dev/null)
	if [ -n "$TIME_HITS" ]; then
		fail "a file's time is named as one system names it (use WPE_STAT_MTIM or WPE_STAT_CTIM):"
		echo "$TIME_HITS"
	else
		ROWS=$((ROWS + 1))
	fi
fi

# Row 19: on macOS fsync leaves the text in the drive's memory, which a power cut empties.
# wpe_platform_fsync goes on to the disk, so no product source calls the system's by itself.
bare_flush()
{
	grep -nE '(^|[^A-Za-z0-9_])(fsync|fdatasync)[[:space:]]*\(' "$@" /dev/null | grep -vE '^(\./)?we_platform\.h:'
}
printf 'int f(int fd) { return fsync(fd); }\n' > "$WORK/flush-a.c"
printf 'int f(int fd) { return wpe_platform_fsync(fd) | wpe_platform_fdatasync(fd); }\n' > "$WORK/flush-b.c"
if [ -z "$(bare_flush "$WORK/flush-a.c")" ]; then
	fail "row 19: a file that calls fsync is not found: the row is blind"
elif [ -n "$(bare_flush "$WORK/flush-b.c")" ]; then
	fail "row 19: the owner's own names are taken for the system's"
else
	FLUSH_HITS=$(cd "$SRCDIR" && bare_flush ./*.c ./*.h tools/*.c tools/*.h 2>/dev/null)
	if [ -n "$FLUSH_HITS" ]; then
		fail "a text is flushed with the system's call (use wpe_platform_fsync or wpe_platform_fdatasync):"
		echo "$FLUSH_HITS"
	else
		ROWS=$((ROWS + 1))
	fi
fi

# ROWS counts the rows that proved their claim; a SKIP line leaves its row
# out.  The total is the "# Row N:" comments of this file, so it cannot drift.
ROWS_TOTAL=$(grep -c '^# Row [0-9][0-9]*:' "$0")
if [ $FAIL -eq 0 ]; then
	echo "PASS: platform decisions have one owner ($ROWS_TOTAL rows, $((ROWS_TOTAL - ROWS)) skipped here)"
fi
exit $FAIL
