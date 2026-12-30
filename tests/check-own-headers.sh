#!/bin/sh
# check-own-headers.sh -- a file that uses these names includes their header.
#
# On Linux the C library's <stdlib.h> brings in <sys/wait.h> and
# <sys/select.h>, so a file that forgot one of them builds there and ends the
# build on FreeBSD, NetBSD and OpenBSD.  we_lsp.c did (2026-12-23): the program
# could not be built on any of the three, and nothing on Linux said so.
#
# A file is asked for the header itself, not for a header that happens to
# bring it: who includes what changes, and the build then breaks far away.
#
# And each header of the editor must compile with nothing before it.  we_procid.h
# used pid_t and brought no header for it (2026-12-30): a file that included it
# first built on Linux and ended the build on FreeBSD.
#
#   check-own-headers.sh [--selftest]
#
# Exit: 0 clean, 1 a file lacks a header or the scan is blind.

SRCDIR=${srcdir:-.}
HERE=$(dirname "$0")

BLANK_C=$(cat "$HERE/blank-c.awk")
. "$HERE/workdir.sh"
work_dir own-headers 1

WAIT_NAMES='WIFEXITED|WIFSIGNALED|WIFSTOPPED|WEXITSTATUS|WTERMSIG|WSTOPSIG|WNOHANG|WUNTRACED|waitpid'
SELECT_NAMES='FD_SET|FD_CLR|FD_ISSET|FD_ZERO|fd_set'

# lacking HEADER NAMES FILE - say the first use of one of NAMES in the code of
# FILE (comments and strings are not code) when it does not include HEADER.
lacking() {
  awk -v header="$1" -v names="$2" -v file="$3" "$BLANK_C"'
    { raw = $0; line = blank_c($0, 0) }
    raw ~ /^[ \t]*#[ \t]*include[ \t]*</ && index(raw, "<" header ">") { has = 1 }
    !use && line ~ ("(^|[^A-Za-z0-9_])(" names ")([^A-Za-z0-9_]|$)") { use = FNR }
    END { if (use && !has) printf "%s:%d: uses a name of <%s> and does not include it\n", file, use, header }' "$3"
}

# scan FILE... - every file against every header.
scan() {
  for f in "$@"; do
    [ -f "$f" ] || continue
    lacking sys/wait.h "$WAIT_NAMES" "$f"
    lacking sys/select.h "$SELECT_NAMES" "$f"
  done
}

# Headers that say in their first lines that they need edit.h before them.
NEEDS_EDIT_H="we_bars.h"

# alone HEADER... - each header that does not compile with only config.h before it.
# One that asks for a library's header this machine does not have is not judged.
alone() {
  config=
  [ -f config.h ] && config='-include config.h'
  for h in "$@"; do
    case " $NEEDS_EDIT_H " in *" ${h##*/} "*) continue ;; esac
    printf '#include "%s"\n' "${h##*/}" > "$WORK/alone_probe.c"
    # shellcheck disable=SC2086
    ${CC:-cc} -std=gnu17 -DHAVE_CONFIG_H $config $NCURSESW_CFLAGS $HEADER_CFLAGS -I. -I"$(dirname "$h")" \
      -fsyntax-only "$WORK/alone_probe.c" 2> "$WORK/alone_words" && continue
    grep -q 'fatal error:' "$WORK/alone_words" && continue
    echo "$h: does not compile with nothing before it: $(grep -m1 'error:' "$WORK/alone_words")"
  done
}

# selftest - a scan that sees nothing is not a check: each fault is named, and
# a comment, a string and a file with its header are not.
selftest() {
  printf '#include <stdlib.h>\nint f(int s) { return WIFEXITED(s); }\n' > "$WORK/wait_bad.c"
  printf '#include <stdlib.h>\nvoid f(void) { fd_set s; (void)&s; }\n' > "$WORK/select_bad.c"
  printf '#include <sys/wait.h>\nint f(int s) { return WIFEXITED(s); }\n' > "$WORK/wait_good.c"
  printf '/* waitpid is the kernel'"'"'s */\nconst char *t = "FD_SET";\n' > "$WORK/words_good.c"
  scan "$WORK"/*.c > "$WORK/found"
  grep -q 'wait_bad.c:2: .*sys/wait.h' "$WORK/found" &&
    grep -q 'select_bad.c:2: .*sys/select.h' "$WORK/found" &&
    [ "$(wc -l < "$WORK/found")" -eq 2 ] || return 1
  printf 'int f(pid_t target);\n' > "$WORK/alone_bad.h"
  printf '#include <sys/types.h>\nint f(pid_t target);\n' > "$WORK/alone_good.h"
  alone "$WORK/alone_bad.h" "$WORK/alone_good.h" > "$WORK/found"
  grep -q 'alone_bad.h: .*pid_t' "$WORK/found" && [ "$(wc -l < "$WORK/found")" -eq 1 ]
}

if ! selftest; then
  echo "check-own-headers: the scan does not see its own planted faults:"
  cat "$WORK/found"
  exit 1
fi
[ "$1" = "--selftest" ] && { echo "check-own-headers: selftest ok"; exit 0; }

scan "$SRCDIR"/*.c "$SRCDIR"/tests/*.c > "$WORK/lacking"
alone "$SRCDIR"/we_*.h >> "$WORK/lacking"
if [ -s "$WORK/lacking" ]; then
  echo "check-own-headers: FAIL: these may build on Linux only:"
  cat "$WORK/lacking"
  exit 1
fi
echo "check-own-headers: ok"
