#!/bin/sh
# check-name-service.sh -- the editor never looks a user up by name itself.
#
# A name service (LDAP, sssd) can take seconds to answer, or not answer.  A
# look from the editor's thread holds the screen and Esc does not reach it: an
# alias "!~name/x" in a repository's config once held it for 42 seconds over
# three writes (2026-12-28).  git is asked instead, in its box.
#
#   check-name-service.sh [--selftest]
#
# Exit: 0 clean, 1 a file looks a name up or the scan is blind.

SRCDIR=${srcdir:-.}
HERE=$(dirname "$0")

BLANK_C=$(cat "$HERE/blank-c.awk")
. "$HERE/workdir.sh"
work_dir name-service 1

LOOKS='getpwnam|getpwnam_r|getgrnam|getgrnam_r'

# scan FILE... - say every call in the code of each FILE (comments and strings are not code).
scan() {
  for f in "$@"; do
    [ -f "$f" ] || continue
    awk -v names="$LOOKS" -v file="$f" "$BLANK_C"'
      { line = blank_c($0, 0) }
      line ~ ("(^|[^A-Za-z0-9_])(" names ")[ \t]*\\(") { printf "%s:%d: looks a name up\n", file, FNR }' "$f"
  done
}

# selftest - a scan that sees nothing is not a check: the call is named, a comment and a string are not.
selftest() {
  printf 'void *f(const char *n) { return getpwnam(n); }\n' > "$WORK/call_bad.c"
  printf '/* getpwnam(n) is slow */\nconst char *t = "getpwnam(n)";\n' > "$WORK/words_good.c"
  scan "$WORK"/*.c > "$WORK/found"
  grep -q 'call_bad.c:1: ' "$WORK/found" && [ "$(wc -l < "$WORK/found")" -eq 1 ]
}

if ! selftest; then
  echo "check-name-service: the scan does not see its own planted faults:"
  cat "$WORK/found"
  exit 1
fi
[ "$1" = "--selftest" ] && { echo "check-name-service: selftest ok"; exit 0; }

scan "$SRCDIR"/*.c > "$WORK/looks"
if [ -s "$WORK/looks" ]; then
  echo "check-name-service: FAIL: ask git, which the user can stop with Esc:"
  cat "$WORK/looks"
  exit 1
fi
echo "check-name-service: ok"
