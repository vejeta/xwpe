#!/bin/sh
# check-contain-face.sh -- the command line of xwpe-contain has no
# implementation of its own.
#
# A lane's command is held by the owner of the assistant's own commands
# (we_contain.c): what a shape holds, which places are allowed and what a
# refusal says are decided there.  A command line that built its own sandbox
# vector, set its own limits or started a child itself would hold a lane by a
# second piece of code, and a lane's result could no longer be compared with an
# editor's.  This face reads words and asks the owner.
#
#   check-contain-face.sh [--srcdir DIR]
#
# Rule 1: we_contain_face.c names none of the sandbox's own words: bwrap, pasta,
# Landlock, seccomp, exec*, fork, setrlimit, prctl, and starts no child through
# wpe_child_start, wpe_child_capture or wpe_contain_start (comment lines are not
# read).
# Rule 2: it starts the lane's command through wpe_contain_lane_start, the
# owner's one start for a lane, and nowhere else.
# Rule 3: the helper's main reaches the face only for a line that is neither
# --stage2 nor --probe: wpe_face_wanted gates wpe_face_main in xwpe-contain.c,
# so the sandbox's own forms never run a lane's code.
#
# Canaries: the scan over planted offenders must name each, and over a planted
# comment and a clean line must not; a scan that fails either is wrong and fails
# the script.
#
# Exit: 0 clean, 1 offender or a wrong scanner.
#
# @scenario SC-ai-contain-face-owner

SRCDIR=${srcdir:-.}
while [ $# -gt 0 ]; do
  case $1 in
    --srcdir) shift; SRCDIR=$1 ;;
    *) echo "check-contain-face: unknown argument $1" >&2; exit 1 ;;
  esac
  shift
done

PATTERN='(bwrap|pasta|landlock|seccomp|[^a-z_]exec[a-z]*[[:space:]]*\(|[^a-z_]fork[[:space:]]*\(|setrlimit|prctl|[^a-z_]system[[:space:]]*\(|posix_spawn|[^a-z_]vfork[[:space:]]*\(|popen|[^a-z_]clone[[:space:]]*\(|wpe_child_start|wpe_child_capture|wpe_contain_start)'

# Prints "file:line: text" for each offending line of the files given.
scan() {
  grep -HnE "$PATTERN" "$@" 2>/dev/null |
    grep -vE '^[^:]*:[0-9]+:[[:space:]]*(/\*|\*|//)'
}

. "$(dirname "$0")/workdir.sh"
work_dir check-contain-face 1
TMP=$WORK
for canary in ' argv = bwrap_vector(lane);' \
              ' pid = fork();' \
              ' execv(argv[0], argv);' \
              ' setrlimit(RLIMIT_FSIZE, &r);' \
              ' rc = wpe_child_start(&spec, &c, ended, data);' \
              ' rc = wpe_contain_start(p, &spec, &c, ended, data);' \
              ' rc = system("true");' \
              ' rc = posix_spawn(&pid, p, 0, 0, argv, env);' \
              ' pid = vfork();' \
              ' fp = popen("true", "r");' \
              ' pid = clone(fn, stack, flags, 0);' \
              ' ctx = seccomp_init(0);'; do
  printf '%s\n' "$canary" > "$TMP/canary.c"
  if [ -z "$(scan "$TMP/canary.c")" ]; then
    echo "check-contain-face: the scan does not see a planted offender (blind): $canary" >&2
    exit 1
  fi
done
for quiet in ' * the owner builds the bwrap vector' \
             '/* fork is the owner'"'"'s */' \
             ' rc = wpe_contain_lane_start(lane, &spec, &c, face_on_ended, &run);'; do
  printf '%s\n' "$quiet" > "$TMP/quiet.c"
  if [ -n "$(scan "$TMP/quiet.c")" ]; then
    echo "check-contain-face: the scan names a line that makes no such call: $quiet" >&2
    exit 1
  fi
done

FACE="$SRCDIR/we_contain_face.c"
HELPER="$SRCDIR/xwpe-contain.c"
if [ ! -f "$FACE" ] || [ ! -f "$HELPER" ]; then
  echo "check-contain-face: we_contain_face.c or xwpe-contain.c is missing" >&2
  exit 1
fi
FOUND=$(scan "$FACE")
if [ -n "$FOUND" ]; then
  echo "check-contain-face: the command line implements what the owner holds:" >&2
  echo "$FOUND" >&2
  exit 1
fi
if ! grep -q 'wpe_contain_lane_start(' "$FACE"; then
  echo "check-contain-face: the command line does not start the lane's command through the owner" >&2
  exit 1
fi
WANTED=$(grep -n 'wpe_face_wanted(argc, argv)' "$HELPER" | head -1 | cut -d: -f1)
STAGE2=$(grep -n 'WPE_LOCK_OPT_PROBE' "$HELPER" | head -1 | cut -d: -f1)
if [ -z "$WANTED" ] || [ -z "$STAGE2" ] || [ "$WANTED" -ge "$STAGE2" ]; then
  echo "check-contain-face: the helper's main does not ask wpe_face_wanted before it reads its own forms" >&2
  exit 1
fi
PROTO="$SRCDIR/we_contain_proto.h"
STAGE2_WORD=$(sed -n 's/^#define WPE_CONTAIN_HELPER_STAGE2[[:space:]]*"\(.*\)".*/\1/p' "$PROTO")
PROBE_WORD=$(sed -n 's/^#define WPE_CONTAIN_HELPER_PROBE[[:space:]]*"\(.*\)".*/\1/p' "$PROTO")
if [ -z "$STAGE2_WORD" ] || [ -z "$PROBE_WORD" ] || \
   ! grep -q 'strcmp(argv\[1\], WPE_CONTAIN_HELPER_STAGE2)' "$FACE" || \
   ! grep -q 'strcmp(argv\[1\], WPE_CONTAIN_HELPER_PROBE)' "$FACE"; then
  echo "check-contain-face: wpe_face_wanted does not leave the helper's own forms (the words of we_contain_proto.h) to the helper" >&2
  exit 1
fi
if grep -nE "\"($STAGE2_WORD|$PROBE_WORD)\"" "$FACE" | grep -vE '^[0-9]+:[[:space:]]*(/\*|\*|//)' | grep -q .; then
  echo "check-contain-face: the face spells a helper word as a literal: use the constant" >&2
  exit 1
fi
echo "check-contain-face: ok"
exit 0
