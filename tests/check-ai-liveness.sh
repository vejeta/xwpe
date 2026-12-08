#!/bin/sh
# check-ai-liveness.sh -- what the editor says while it waits has one owner.
#
# The words of a long wait, the probe of the server and the reading of the
# stream's phase are decided in one place each (we_ai_live.c, the probe in
# we_ai.c, one function of we_ai_ui.c).  A second place that words a notice
# or reads the phase drifts from the first: the notice and AIAnswerTimeout
# end up disagreeing about what the stream is doing, or a retry counter is
# spent from two paths and a run is retried without bound.
#
#   check-ai-liveness.sh [--srcdir DIR]
#
# Rules, over the top level we_*.c of DIR, with comments blanked and string
# contents kept:
#  a. The path of the server's list of loaded models ("/api/ps") is written
#     in we_ai.c only, in one function (ai_ps_path), and nowhere else.  Two
#     literals on one line ("/api" "/ps") count as one.  Not seen: a path
#     split across lines or built by a macro or at run time; the probe is the
#     only caller of the helper, and the row of tests/test_ai_waiting_notice.py
#     that reads the path from a server is the net for that.
#  b. The stream's phase and silence (wpe_ai_stream_phase, wpe_ai_stream_
#     silence_ms) are read outside we_ai.c from one function of we_ai_ui.c at
#     most, and by no other file.
#  c. The retry counter (stall_retries) is assigned in one function at most.
#  d. The words of the notice ("Alt-G W", "Alt-G L", "keep waiting", "retry with
#     less context", "stream stopped for", "no answer for", "process alive")
#     are written in we_ai_live.c only.  The keys themselves are spelled by the
#     key table: the caller reads them there and hands the owner the labels.
#  e. AIStallPolicy (e_ai_stall_policy) is read outside we_ai.c and we_opt.c
#     from one function at most, and the owner's decision (wpe_ai_live_policy_
#     act) is asked from one function at most: a second place that applies the
#     policy decides a stall differently from the first.
#  f. The hosted engine's silence (wpe_host_last_output_ms) is read from one
#     function of we_ai_ui.c at most, and by no file other than we_ai_host.c.
#
# The self-test always runs first: it feeds fixtures with one offence of each
# rule and a clean tree, and fails unless each offence is named under its
# rule and the clean tree is not.  The scan over the real tree follows.
# Exit: 0 clean, 1 offenders or a blind scanner.

HERE=$(dirname "$0")
SRCDIR=${srcdir:-$HERE/..}

while [ $# -gt 0 ]; do
  case $1 in
    --srcdir) shift; SRCDIR=$1 ;;
    *) echo "check-ai-liveness: unknown argument $1" >&2; exit 1 ;;
  esac
  shift
done

. "$HERE/workdir.sh"
work_dir ai-liveness 1

BLANK_C=$(cat "$HERE/blank-c.awk")

# The scan: prints one line per offence, "file:line: rule X: why".  The
# function a line belongs to is the name on the last file-level header line
# before the "{" that opened it.
SCAN_AWK='
FNR == 1 { blank_incom = 0; fn = ""; hdr = ""; file = FILENAME; sub(/.*\//, "", file) }
{
  line = blank_c($0, 1)
  if (line ~ /^[A-Za-z_]/ && line ~ /\(/ && line !~ /;[ \t]*$/) hdr = line
  if (line ~ /^\{/) {
    name = hdr; sub(/\(.*/, "", name); sub(/.*[^A-Za-z0-9_]/, "", name); fn = name
  }
  if (line ~ /^\}/) fn = ""
  joined = line
  gsub(/"[ \t]*"/, "", joined)      # "/api" "/ps" on one line is one literal
  if (index(joined, "/api/ps")) {
    if (file != "we_ai.c")
      print file ":" FNR ": rule a: the path of the loaded-models list belongs to we_ai.c (ai_ps_path)"
    else if (fn != "ai_ps_path")
      print file ":" FNR ": rule a: in we_ai.c the path is written in ai_ps_path only, not in " fn
  }
  if (line ~ /wpe_ai_stream_(phase|silence_ms)[ \t]*\(/ && file != "we_ai.c") {
    if (file != "we_ai_ui.c")
      print file ":" FNR ": rule b: the stream phase is read from we_ai_ui.c only"
    else {
      if (!(fn in seen_fn)) { seen_fn[fn] = 1; nfn++; first_fn = (nfn == 1) ? fn : first_fn }
      if (fn != first_fn)
        print file ":" FNR ": rule b: the stream phase is read from one function (" first_fn "), not also " fn
    }
  }
  if (line ~ /wpe_host_last_output_ms[ \t]*\(/ && file != "we_ai_host.c") {
    if (file != "we_ai_ui.c")
      print file ":" FNR ": rule f: the hosted engine silence is read from we_ai_ui.c only"
    else {
      if (!(fn in host_fn)) { host_fn[fn] = 1; nhost++; host_first = (nhost == 1) ? fn : host_first }
      if (fn != host_first)
        print file ":" FNR ": rule f: the hosted engine silence is read from one function (" host_first "), not also " fn
    }
  }
  if (line ~ /(^|[^A-Za-z0-9_])stall_retries[ \t]*(\+\+|--|[-+*\/]?=[^=])/ ||
      line ~ /(\+\+|--)[ \t]*[A-Za-z0-9_>.-]*stall_retries/) {
    if (!(fn in retry_fn)) { retry_fn[fn] = 1; nretry++; retry_first = (nretry == 1) ? fn : retry_first }
    if (fn != retry_first)
      print file ":" FNR ": rule c: stall_retries is assigned in one function (" retry_first "), not also " fn
  }
  if (file != "we_ai_live.c" &&
      line ~ /Alt-G W|Alt-G L|stream stopped for|no answer for|process alive|keep waiting|retry with less context/)
    print file ":" FNR ": rule d: the words of the notice are written in we_ai_live.c only"
  if (line ~ /(^|[^A-Za-z0-9_])e_ai_stall_policy([^A-Za-z0-9_]|$)/ &&
      file != "we_ai.c" && file != "we_opt.c") {
    if (!(fn in pol_fn)) { pol_fn[fn] = 1; npol++; pol_first = (npol == 1) ? fn : pol_first }
    if (fn != pol_first)
      print file ":" FNR ": rule e: AIStallPolicy is read in one function (" pol_first "), not also " fn
  }
  if (line ~ /wpe_ai_live_policy_act[ \t]*\(/ && file != "we_ai_live.c") {
    if (!(fn in act_fn)) { act_fn[fn] = 1; nact++; act_first = (nact == 1) ? fn : act_first }
    if (fn != act_first)
      print file ":" FNR ": rule e: the policy is applied in one function (" act_first "), not also " fn
  }
}
'

# scan DIR: the offences of the we_*.c at the top of DIR.
scan() {
  for f in "$1"/we_*.c; do
    [ -f "$f" ] && printf '%s\n' "$f"
  done | while read -r f; do
    awk "$BLANK_C""$SCAN_AWK" "$f"
  done
}

problems=0
problem() { echo "check-ai-liveness: $*"; problems=$((problems + 1)); }

# selftest_expect DIR WORDS WHAT: the scan of fixture DIR names an offence whose
# line holds WORDS.  Every branch of a rule has a fixture of its own, so a
# branch that is switched off is red here and not hidden by another one.
selftest_expect() {
  dir=$1; words=$2; text=$3
  out=$(scan "$dir")
  case $out in
    *"$words"*) ;;
    *) problem "canary: the scan did not name \"$words\" for $text" ;;
  esac
}

# fixture_file DIR NAME: one fixture source, its text on standard input.
fixture_file() {
  mkdir -p "$1"
  cat > "$1/$2"
}

selftest() {
  clean=$WORK/clean; bad=$WORK/bad
  mkdir -p "$clean" "$bad"
  cat > "$clean/we_ai.c" <<'EOF'
static void ai_ps_path(char *out)
{
 copy(out, "/api/ps");
}
int wpe_ai_stream_phase(int st)
{
 return st;
}
EOF
  cat > "$clean/we_ai_ui.c" <<'EOF'
/* a comment that says /api/ps and Alt-G W is blanked */
static void ai_live_tick(int op)
{
 int p = wpe_ai_stream_phase(op);
 int s = wpe_ai_stream_silence_ms(op, 0);
 op->stall_retries++;
 int act = wpe_ai_live_policy_act(&p);
 int pol = e_ai_stall_policy;
}
static void host_live_read_session(int h)
{
 long t = wpe_host_last_output_ms(h);
}
EOF
  cat > "$clean/we_ai_live.c" <<'EOF'
static void words(char *b)
{
 copy(b, "stream stopped for");
 copy(b, "%s keep waiting");
}
EOF
  out=$(scan "$clean")
  [ -z "$out" ] || problem "canary: the clean fixture is named: $out"
  # rule a, branch 1: the path in a file other than we_ai.c
  fixture_file "$bad/a1" we_ai_ui.c <<'EOF'
static void f(int op)
{
 get("/api/ps");
}
EOF
  # rule a, branch 2: the path in we_ai.c outside ai_ps_path
  fixture_file "$bad/a2" we_ai.c <<'EOF'
static void other(char *out)
{
 copy(out, "/api/ps");
}
EOF
  # rule a, a literal split in two on one line
  fixture_file "$bad/a3" we_ai_ui.c <<'EOF'
static void f(int op)
{
 get("/api" "/ps");
}
EOF
  # rule b, branch 1: the phase read from a file other than we_ai_ui.c
  fixture_file "$bad/b1" we_ai_http.c <<'EOF'
static void third(int op)
{
 int p = wpe_ai_stream_phase(op);
}
EOF
  # rule b, branch 2: the phase read from two functions of we_ai_ui.c
  fixture_file "$bad/b2" we_ai_ui.c <<'EOF'
static void first(int op)
{
 int p = wpe_ai_stream_phase(op);
}
static void second(int op)
{
 int s = wpe_ai_stream_silence_ms(op, 0);
}
EOF
  fixture_file "$bad/c" we_ai_ui.c <<'EOF'
static void first(int op)
{
 op->stall_retries++;
}
static void second(int op)
{
 op->stall_retries = 0;
}
EOF
  fixture_file "$bad/d" we_ai.c <<'EOF'
static void second(int op)
{
 say("Alt-G L retry");
}
EOF
  fixture_file "$bad/d2" we_ai_ui.c <<'EOF'
static void second(int op)
{
 say("retry with less context");
}
EOF
  fixture_file "$bad/e1" we_ai_ui.c <<'EOF'
static void first(int op)
{
 int a = e_ai_stall_policy;
}
static void second(int op)
{
 int b = e_ai_stall_policy;
}
EOF
  fixture_file "$bad/e2" we_ai_ui.c <<'EOF'
static void first(int op)
{
 int a = wpe_ai_live_policy_act(&p);
}
static void second(int op)
{
 int b = wpe_ai_live_policy_act(&p);
}
EOF
  selftest_expect "$bad/d2" "rule d" "the retry words outside we_ai_live.c"
  selftest_expect "$bad/e1" "AIStallPolicy is read in one function" "the policy read from two functions"
  selftest_expect "$bad/e2" "the policy is applied in one function" "the policy applied from two functions"
  fixture_file "$bad/f1" we_ai_http.c <<'EOF'
static void third(int h)
{
 long t = wpe_host_last_output_ms(h);
}
EOF
  fixture_file "$bad/f2" we_ai_ui.c <<'EOF'
static void first(int h)
{
 long t = wpe_host_last_output_ms(h);
}
static void second(int h)
{
 long t = wpe_host_last_output_ms(h);
}
EOF
  selftest_expect "$bad/f1" "rule f: the hosted engine silence is read from we_ai_ui.c only" "rule f, the silence read in another file"
  selftest_expect "$bad/f2" "rule f: the hosted engine silence is read from one function" "rule f, the silence read from two functions"
  selftest_expect "$bad/a1" "belongs to we_ai.c" "rule a, the path in another file"
  selftest_expect "$bad/a2" "in ai_ps_path only" "rule a, the path in we_ai.c outside ai_ps_path"
  selftest_expect "$bad/a3" "belongs to we_ai.c" "rule a, a split literal"
  selftest_expect "$bad/b1" "from we_ai_ui.c only" "rule b, the phase read in another file"
  selftest_expect "$bad/b2" "from one function" "rule b, the phase read from two functions"
  selftest_expect "$bad/c" "rule c" "the retry counter assigned in two functions"
  selftest_expect "$bad/d" "rule d" "the notice words outside we_ai_live.c"
}

selftest
out=$(scan "$SRCDIR")
if [ -n "$out" ]; then
  echo "$out"
  problem "the waiting words, the probe or the stream phase are not where they belong"
fi
if [ $problems -ne 0 ]; then
  echo "check-ai-liveness: $problems problem(s)"
  exit 1
fi
echo "check-ai-liveness: ok"
exit 0
