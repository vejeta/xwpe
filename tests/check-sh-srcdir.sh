#!/bin/sh
# check-sh-srcdir.sh -- a check script finds its files by srcdir and changes
# only copies it may write.
#
# make distcheck unpacks the sources into a read-only folder and builds in
# another one.  A check that looks for a file in the folder it runs in, or
# that copies a source file and then changes the copy, passes in the source
# tree and fails there, one script after another.  The two idioms that make
# it hold are in one place, tests/workdir.sh: work_dir, and a cp that leaves
# every copy writable.  Named, over every tests/check-*.sh:
#  1. a script that calls cp and does not source tests/workdir.sh (its copy
#     of a read-only source file is read-only too);
#  2. a script that sets its source folder to the folder it runs in
#     (srcdir=. or SRCDIR=.) instead of ${srcdir:-...}, the folder make check
#     names.
# A line that carries `# srcdir:` and a reason is not named.
#
#   check-sh-srcdir.sh [--srcdir DIR] [--selftest]
#
# Exit: 0 clean, 1 offenders or a blind scanner.

HERE=$(cd "$(dirname "$0")" && pwd)
SRCDIR=${srcdir:-$HERE/..}
SELFTEST=0
while [ $# -gt 0 ]; do
  case $1 in
    --srcdir) SRCDIR=$2; shift ;;
    --selftest) SELFTEST=1 ;;
    *) echo "check-sh-srcdir: unknown argument $1" >&2; exit 2 ;;
  esac
  shift
done

# scan DIR : the offences of the check scripts of DIR, "file: what" a line each.
scan() {
  for f in "$1"/check-*.sh; do
    [ -f "$f" ] || continue
    name=${f##*/}
    if awk '
      /^[ \t]*#/ { next }
      /# srcdir:/ { next }
      /(^|[;&|(` \t])cp[ \t]/ { found = 1 }
      END { exit(found ? 0 : 1) }' "$f" && ! grep -q 'workdir\.sh' "$f"; then
      echo "$name: calls cp and does not source tests/workdir.sh"
    fi
    if grep -n '^[ 	]*[Ss][Rr][Cc][Dd][Ii][Rr]=\.[ 	]*$' "$f" | grep -v '# srcdir:' | grep -q .; then
      echo "$name: sets its source folder to ., use \${srcdir:-...}"
    fi
  done
}

selftest() {
  . "$HERE/workdir.sh"
  work_dir check-sh-srcdir 2
  mkdir "$WORK/t"
  printf '#!/bin/sh\ncp a b\n' > "$WORK/t/check-a.sh"
  printf '#!/bin/sh\n. "$(dirname "$0")/workdir.sh"\ncp a b\n' > "$WORK/t/check-b.sh"
  printf '#!/bin/sh\nsrcdir=.\n' > "$WORK/t/check-c.sh"
  printf '#!/bin/sh\nsrcdir=${srcdir:-.}\n# cp is not run here\n' > "$WORK/t/check-d.sh"
  out=$(scan "$WORK/t")
  bad=0
  case $out in *"check-a.sh: calls cp"*) ;; *) echo "check-sh-srcdir: blind: a bare cp was not named" >&2; bad=1 ;; esac
  case $out in *"check-b.sh"*) echo "check-sh-srcdir: a script that sources workdir.sh was named" >&2; bad=1 ;; esac
  case $out in *"check-c.sh: sets"*) ;; *) echo "check-sh-srcdir: blind: srcdir=. was not named" >&2; bad=1 ;; esac
  case $out in *"check-d.sh"*) echo "check-sh-srcdir: a clean script was named" >&2; bad=1 ;; esac
  return $bad
}

if [ "$SELFTEST" = 1 ]; then
  selftest
  exit $?
fi

selftest || exit 1
out=$(scan "$SRCDIR/tests")
if [ -n "$out" ]; then
  echo "$out" >&2
  echo "check-sh-srcdir: FAIL" >&2
  exit 1
fi
echo "check-sh-srcdir: ok"
exit 0
