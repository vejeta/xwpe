#!/bin/sh
# check-engine-start.sh -- no process of a hosted session before its checkpoint.
#
# The review says what a run changed by what stood in the folder at the
# checkpoint.  An engine that runs before that writes into the list of what
# was there: its files are taken for the user's and r cannot put his back.
#
#   E1  wpe_host_start is called in one place, host_start_session
#   E2  host_start_session is called in one place, host_session_opens
#   E3  in host_session_opens the first call that names the checkpoint
#       (host_checkpoint_lets_start) stands before host_start_session
#
#   check-engine-start.sh [--srcdir DIR]
#
# Exit: 0 clean, 1 offenders or a canary that is not seen.

LC_ALL=C; export LC_ALL
HERE=$(cd "$(dirname "$0")" && pwd)
SRCDIR=$(cd "$HERE/.." && pwd)
[ "$1" = --srcdir ] && SRCDIR=$2
. "$HERE/workdir.sh"
work_dir engine-start 99
BLANK_C=$(cat "$HERE/blank-c.awk")

# scan FILE...: one line for each offence.
scan() {
  awk "$BLANK_C"'
    function calls(line, name) { return line ~ ("(^|[^A-Za-z0-9_])" name "[ \t]*[(]") }
    FNR == 1 { fn = ""; blank_incom = 0; file = FILENAME; sub(/.*\//, "", file) }
    {
      line = blank_c($0, 0)
      if (line ~ /^#/) next
      if (line ~ /^[A-Za-z_]/ && line ~ /[(]/) {
        if (line ~ /;[ \t]*$/) next                 # a prototype
        head = line; sub(/[(].*/, "", head)
        k = split(head, w, /[^A-Za-z0-9_]+/)
        while (k > 0 && w[k] == "") k--
        if (k > 0) fn = w[k]
        next                                        # its own name is no call
      }
      if (calls(line, "wpe_host_start")) {
        starts++
        if (fn != "host_start_session") print "E1: " file ":" FNR ": " fn " starts the engine itself"
      }
      if (calls(line, "host_checkpoint_lets_start") && fn == "host_session_opens") covered = 1
      if (calls(line, "host_start_session")) {
        opens++
        if (fn != "host_session_opens") print "E2: " file ":" FNR ": " fn " opens a session without its checkpoint"
        else if (!covered) print "E3: " file ":" FNR ": the engine is started before the checkpoint is taken"
      }
    }
    END {
      if (starts != 1) print "E1: wpe_host_start is called " starts + 0 " times, not once"
      if (opens != 1) print "E2: host_start_session is called " opens + 0 " times, not once"
    }' "$@"
}

fail=0

# The canaries: each breaks one rule, and the scan must say so.
start='static wpe_host *host_start_session(FENSTER *f)
{
 return wpe_host_start("wpe_host_start(");  /* host_start_session( */
}'
canary() {     # canary WANT SOURCE: the scan of SOURCE says WANT, or nothing for "clean"
  printf '%s\n' "$2" > "$WORK/canary.c"
  said=$(scan "$WORK/canary.c")
  case $1 in
    clean) [ -z "$said" ] && return ;;
    *) case $said in *"$1:"*) return ;; esac ;;
  esac
  echo "check-engine-start: the canary for $1 is not seen (${said:-nothing said})"
  fail=1
}
canary clean "$start
static int host_session_opens(FENSTER *f)
{
 if (!host_checkpoint_lets_start(f)) return 0;
 g_host = host_start_session(f);
}"
canary E3 "$start
static int host_session_opens(FENSTER *f)
{
 g_host = host_start_session(f);
 if (!host_checkpoint_lets_start(f)) return 0;
}"
canary E2 "$start
int e_ai_host(FENSTER *f)
{
 g_host = host_start_session(f);
}"
canary E1 "$start
static int host_session_opens(FENSTER *f)
{
 if (!host_checkpoint_lets_start(f)) return 0;
 g_host = host_start_session(f);
 if (!g_host) g_host = wpe_host_start(f);
}"

scan "$SRCDIR"/we_ai*.c > "$WORK/found"
if [ -s "$WORK/found" ]; then
  cat "$WORK/found"
  fail=1
fi
if [ "$fail" = 1 ]; then
  echo "check-engine-start: FAIL"
  exit 1
fi
echo "check-engine-start: ok (one start of the engine, behind the checkpoint; 4 canaries)"
