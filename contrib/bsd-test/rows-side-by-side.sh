#!/bin/sh
# rows-side-by-side.sh OUT JOBS SECS FILE...
#
# Run pytest on each test FILE in a process of its own, at most JOBS at a time.
#
#   OUT    the folder of the logs: rows-<name>.log for each file
#   JOBS   how many run at once: the machine's CPUs
#   SECS   the most each file may take, by its own deadline
#   PY     (environment) the Python interpreter; WPE_BIN as pytest needs it
#
# FILE:K/N is every Nth row of FILE from the Kth on (tests/conftest.py): give
# all N parts of a file that is too long for one process.  A list that lacks
# one is wrong use, and nothing runs: its rows would be missing unseen.
#
# Give the files that take longest first: a long one that starts last runs on
# alone.  The verdict names every file, in the order given, with pytest's own
# summary, or with the deadline it reached and the row it was in, so a file
# that hangs does not hide the rows of another.
#
# Exit status: 0 every file passed, 1 one did not, 2 wrong use.
#
# The jobs are kept by `xargs -P`, which FreeBSD, OpenBSD, NetBSD, macOS and
# GNU have: POSIX sh cannot wait for the first of several children.  xargs
# starts this script again, as `:one OUT SECS FILE`.

here=$(cd "$(dirname "$0")" && pwd)
DEADLINE=$here/../../tests/with-deadline.sh

# log_name FILE - the name of a file's log and status, without the ending.
log_name() {
  name=rows-$(basename "${1%%:*}" .py)
  case $1 in
    *:*) echo "$name-${1#*:}" | tr / - ;;
    *) echo "$name" ;;
  esac
}

# run_one OUT SECS FILE - the rows of one file; its status goes to a file, so
# xargs goes on whatever it was.
run_one() {
  part=
  case $3 in *:*) part=${3#*:} ;; esac
  XWPE_TEST_ROWS_PART=$part WITH_DEADLINE_GROUP=1 \
    sh "$DEADLINE" "$2" "$PY" -m pytest -v -rs -p no:cacheprovider "${3%%:*}" \
    < /dev/null > "$1/$(log_name "$3").log" 2>&1
  echo $? > "$1/$(log_name "$3").status"
}

# say_one OUT SECS FILE - the verdict of one file; returns 1 when it is not good.
say_one() {
  log=$1/$(log_name "$3").log
  status=$(cat "$1/$(log_name "$3").status" 2>/dev/null)
  summary=$(grep -E '(passed|failed|error|skipped|no tests ran).* in [0-9.]+s' "$log" 2>/dev/null | tail -1)
  case $status in
    0) echo "ROWS ok: $3: $summary"; return 0 ;;
    "") echo "ROWS NOT RUN: $3" ;;
    124) echo "ROWS TIMEOUT: $3 reached its $2 s in: $(grep '^tests/.*::' "$log" | tail -1 | cut -c1-200)" ;;
    *) echo "ROWS FAILED: $3: exit $status: ${summary:-no summary}" ;;
  esac
  grep -E '(^(FAILED|ERROR) |::.* (FAILED|ERROR) )' "$log" 2>/dev/null | head -40
  [ -n "$summary" ] || tail -5 "$log" 2>/dev/null
  return 1
}

# missing_parts FILE... - name each part K/N that the list lacks of a file
# given in parts; says nothing when every file is whole.
missing_parts() {
  printf '%s\n' "$@" | awk '
    { colon = index($0, ":") }
    colon {
      file = substr($0, 1, colon - 1)
      if (split(substr($0, colon + 1), part, "/") != 2 || part[1] !~ /^[0-9]+$/ || part[2] !~ /^[0-9]+$/ ||
          part[1] + 0 < 1 || part[1] + 0 > part[2] + 0) {
        print $0 " (no part K/N)"
        next
      }
      given[file ":" part[1] + 0 "/" part[2] + 0] = 1
      wanted[file ":" part[2] + 0] = part[2] + 0
    }
    END {
      for (set in wanted) {
        file = set
        sub(/:[0-9]+$/, "", file)
        for (k = 1; k <= wanted[set]; k++)
          if (!((file ":" k "/" wanted[set]) in given))
            print file ":" k "/" wanted[set]
      }
    }'
}

if [ "$1" = :one ]; then
  run_one "$2" "$3" "$4"
  exit 0
fi

if [ $# -lt 4 ] || [ -z "$PY" ]; then
  echo "usage: PY=python rows-side-by-side.sh OUT JOBS SECS FILE..." >&2
  exit 2
fi
out=$1
jobs=$2
secs=$3
shift 3
missing=$(missing_parts "$@")
if [ -n "$missing" ]; then
  echo "ROWS NOT RUN: the list lacks a part:" $missing >&2
  exit 2
fi

for file in "$@"; do
  rm -f "$out/$(log_name "$file").status"      # of an earlier run
done
printf '%s\n' "$@" | xargs -n 1 -P "$jobs" sh "$0" :one "$out" "$secs"
bad=0
for file in "$@"; do
  say_one "$out" "$secs" "$file" || bad=1
done
exit $bad
