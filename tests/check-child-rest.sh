#!/bin/sh
# check-child-rest.sh -- what a group leaves running has one owner and one way out.
#
# A program the editor starts leads a process group, and a member of that
# group may run on after its leader has ended (a command the shell put in the
# background, a compiler the build started).  The owner of children
# (we_child.c) keeps a record of every group it started, from the fork until a
# look finds nothing of it left, so the editor's end and an asked end reach
# what is left and nothing is signalled by a number the editor does not hold.
# This script fails the build when code goes round that owner.
#
#   check-child-rest.sh [--srcdir DIR] [--list]
#
# Rules (comments and the text of string literals are blanked first; a call is
# read by name, never as a member; the function a line stands in is the last
# function header at the left margin before it):
#  forget      the word wpe_child_forget in any file but we_child.c, and a
#              definition of it there that is not static: a caller that lets
#              go of a child says wpe_child_release, and the owner keeps
#              following what it let go of.
#  one-close   wpe_child_slot_free( is called only from wpe_child_slot_close,
#              and wpe_child_slot_close calls wpe_child_rest_leader_gone: no
#              slot is freed without its group's record deciding what becomes
#              of the members.
#  one-way-out wpe_child_rest_close( is called only from wpe_child_rest_look_one
#              (the look that found nothing left) and wpe_child_rest_evict_record
#              (the eviction that says so); a write of 0 to a record's id, and a
#              memset of a record, only in wpe_child_rest_close.
#  signals     kill( in we_child.c stands only in the functions that own a
#              signal (the table below), and killpg( nowhere: a group is
#              signalled as -id, and only through a record or a slot.
#  watch       WpeChildWatch and WpeChildUnwatch in any file but we_child.c: a
#              caller that stops caring about a child releases it, and the
#              owner keeps following it; unwatching a running leader would
#              close its slot and make the editor lose its group.
#  policy      what a start leaves running is said by whoever made the spec, from
#              a table, never by a call site: every WPE_START_<KIND> of
#              we_startplan.h has a [WPE_START_<KIND>] = row in the kinds
#              table of we_startplan.c, and the kinds the capture runs
#              (print, man, unpack, probe) say WPE_CHILD_REST_WITH_LEADER, as
#              the capture's spec does; every WpeContainProfile initialiser of
#              we_contain.c is designated and names .rest and .reach; and a
#              spec's rest or reach is assigned only in the makers
#              (startplan_rest_say, contain_start_policy, wpe_contain_lane_start,
#              wpe_capture_spec) and
#              in tests/.
#  old-names   wpe_child_end_rest, WpeChildLinger and wpe_child_lingers
#              nowhere: the record of a group is WpeChildRest.
#  handler     the fields of a record the handlers read (id, kind, policy,
#              state, leader_gone, kept, keep_fd, held, group_gone) are
#              volatile sig_atomic_t; the id is the
#              last thing wpe_child_rest_fill writes and the first thing
#              wpe_child_rest_close clears, so a handler that reads it sees a
#              record whole or free.
#
# --list prints what each rule read.  Canaries plant one offence of each rule
# in a file of its own, and lines that are fine beside them (a longer name, a
# comment, a string, a member, the permitted callers themselves); a scanner
# that does not name the first or names the second fails the script as blind.
#
# Exit: 0 clean, 1 offenders or a blind scanner.

SRCDIR=${srcdir:-.}
BAD=1
LIST=0

while [ $# -gt 0 ]; do
  case $1 in
    --srcdir) shift; SRCDIR=$1 ;;
    --list) LIST=1 ;;
    *) echo "check-child-rest: unknown argument $1" >&2; exit $BAD ;;
  esac
  shift
done

. "$(dirname "$0")/workdir.sh"
work_dir child-rest $BAD

LC_ALL=C
export LC_ALL
AWK_BLANK=$(cat "$(dirname "$0")/blank-c.awk")

OWNER=we_child.c
# The functions of we_child.c that may call kill(: each owns one kind of signal.
KILL_OWNERS='wpe_child_led_hangup wpe_child_kill_all_once wpe_child_rest_kill_at_end wpe_child_rest_empty wpe_child_rest_number_reused wpe_child_number_gone wpe_child_rest_signal_group wpe_child_signal wpe_child_signal_pid wpe_child_signal_named wpe_child_start wpe_child_end_named wpe_child_keeper_tell'
SLOT_FREE_OWNERS='wpe_child_slot_close'
REST_CLOSE_OWNERS='wpe_child_rest_look_one wpe_child_rest_evict_record'
RECORD_FIELDS='id kind policy state leader_gone kept keep_fd held group_gone'
# An assignment to a member called rest or reach, on any lvalue (a variable
# of any name, a pointer, a designated initialiser) so a spec cannot be
# renamed out of the rule.  Outside the makers, only the profile initialisers
# of we_contain.c and an assignment of NULL (another struct's reach) pass.
SPEC_ASSIGN='(->|[.])(rest|reach)[ \t]*=[^=]'
# The functions that may assign a spec's rest and reach: its makers.
SPEC_MAKERS='startplan_rest_say contain_start_policy wpe_contain_lane_start wpe_capture_spec'
# The kinds of start plan the capture runs for the editor's own use.
CAPTURED_KINDS='WPE_START_PRINT WPE_START_MAN WPE_START_UNPACK WPE_START_PROBE'

# scan_calls NAMES FILE... - "file:line<TAB>function<TAB>name" for each call of
# one of NAMES (an alternation) that stands inside a function body.  A member
# call (after . or >) is not one.  The header of a function is not a call of
# itself: it stands outside the body, where the function is "-".
scan_calls() {
  names=$1
  shift
  NAMES=$names awk "$AWK_BLANK"'
    FNR == 1 { blank_incom = 0; cur = ""; cand = "" }
    {
      s = blank_c($0, 0)
      if (s ~ /^\{/) { cur = cand; cand = ""; next }
      if (s ~ /^\}/) { cur = ""; next }
      if (s ~ /^[A-Za-z_]/ && s !~ /;[ \t]*$/ && match(s, /[A-Za-z_][A-Za-z0-9_]*[ \t]*\(/)) {
        cand = substr(s, RSTART, RLENGTH); sub(/[ \t]*\($/, "", cand)
      }
      if (cur == "") next
      rest = s
      while (match(rest, "(^|[^A-Za-z0-9_.>])(" ENVIRON["NAMES"] ")[ \t]*\\(")) {
        hit = substr(rest, RSTART, RLENGTH)
        sub(/^[^A-Za-z0-9_]/, "", hit); sub(/[ \t]*\($/, "", hit)
        print FILENAME ":" FNR "\t" cur "\t" hit
        rest = substr(rest, RSTART + RLENGTH)
      }
    }' "$@"
}

# scan_regex RE FILE... - "file:line<TAB>function<TAB>text" for each line, inside
# a function body or not, whose blanked text matches RE.
scan_regex() {
  regex=$1
  shift
  RE=$regex awk "$AWK_BLANK"'
    FNR == 1 { blank_incom = 0; cur = ""; cand = "" }
    {
      s = blank_c($0, 0)
      if (s ~ /^\{/) { cur = cand; cand = ""; next }
      if (s ~ /^\}/) { cur = ""; next }
      if (s ~ /^[A-Za-z_]/ && s !~ /;[ \t]*$/ && match(s, /[A-Za-z_][A-Za-z0-9_]*[ \t]*\(/)) {
        cand = substr(s, RSTART, RLENGTH); sub(/[ \t]*\($/, "", cand)
      }
      if (s ~ ENVIRON["RE"]) {
        t = s; gsub(/^[ \t]+/, "", t)
        print FILENAME ":" FNR "\t" (cur == "" ? "-" : cur) "\t" t
      }
    }' "$@"
}

# outside FOUND OK... - the lines of FOUND (scan_calls or scan_regex output)
# whose function is none of OK.
outside() {
  found=$1
  shift
  printf '%s\n' "$found" | OK=" $* " awk -F'\t' '
    NF == 0 { next }
    { if (index(ENVIRON["OK"], " " $2 " ") == 0) print }'
}

# sources - every C source and header of the top level and of tests/.
sources() {
  ls "$SRCDIR"/*.c "$SRCDIR"/*.h "$SRCDIR"/tests/*.c "$SRCDIR"/tests/*.h 2>/dev/null
}

# without_owner - the paths on stdin, minus we_child.c.
without_owner() {
  while read -r f; do
    [ "${f##*/}" = "$OWNER" ] && continue
    echo "$f"
  done
}

# rule_forget OWNERFILE OTHERFILE... - offenders of the forget rule: the word in
# any other file, a definition in the owner that is not static.
rule_forget() {
  owner=$1
  shift
  if [ $# -gt 0 ]; then
    scan_regex '(^|[^A-Za-z0-9_])wpe_child_forget([^A-Za-z0-9_]|$)' "$@"
  fi
  scan_regex '^[A-Za-z_].*(^|[^A-Za-z0-9_])wpe_child_forget[ \t]*\(' "$owner" | awk -F'\t' '$3 !~ /^static[ \t]/'
}

# rule_watch FILE... - offenders of the watch rule: the pid-based watch named
# in a file that is not the owner's.
rule_watch() {
  if [ $# -gt 0 ]; then
    scan_regex '(^|[^A-Za-z0-9_])(WpeChildWatch|WpeChildUnwatch)([^A-Za-z0-9_]|$)' "$@"
  fi
}

# rule_one_close FILE - offenders of the one-close rule in the owner's file.
rule_one_close() {
  found=$(scan_calls wpe_child_slot_free "$1")
  outside "$found" $SLOT_FREE_OWNERS
  scan_calls 'wpe_child_rest_leader_gone' "$1" | awk -F'\t' '$2 == "wpe_child_slot_close" { n++ } END { if (!n) print "wpe_child_slot_close does not call wpe_child_rest_leader_gone" }'
}

# rule_one_way_out FILE - offenders of the one-way-out rule.
rule_one_way_out() {
  found=$(scan_calls wpe_child_rest_close "$1")
  outside "$found" $REST_CLOSE_OWNERS
  found=$(scan_regex '(->|[.])id[ \t]*=[ \t]*0[ \t]*;|memset[ \t]*\([ \t]*&?(r|wpe_child_rests)[ \t]*[,[]' "$1")
  outside "$found" wpe_child_rest_close
}

# rule_signals FILE - offenders of the signals rule.
rule_signals() {
  found=$(scan_calls kill "$1")
  outside "$found" $KILL_OWNERS
  scan_calls killpg "$1"
}

# product_sources - every C source and header of the top level, no test's.
product_sources() {
  ls "$SRCDIR"/*.c "$SRCDIR"/*.h 2>/dev/null
}

# rule_policy_kinds HEADER TABLE - offenders of the policy rule's first half:
# a kind of start with no row in the kinds table, and a captured kind whose
# row does not say WPE_CHILD_REST_WITH_LEADER.
rule_policy_kinds() {
  for kind in $(grep -Eo '^#define[[:space:]]+WPE_START_[A-Z_]+' "$1" | awk '{ print $2 }'); do
    grep -Eq "\[$kind\][[:space:]]*=" "$2" ||
      echo "$2: $kind has no [$kind] = row in the kinds table"
  done
  for kind in $CAPTURED_KINDS; do
    grep -Eq "\[$kind\][[:space:]]*=[[:space:]]*\{[[:space:]]*WPE_CHILD_REST_WITH_LEADER" "$2" ||
      echo "$2: $kind is run by the capture and must say WPE_CHILD_REST_WITH_LEADER"
  done
}

# rule_policy_profiles FILE... - offenders of the policy rule's second half: a
# WpeContainProfile initialiser that does not name both .rest and .reach.
rule_policy_profiles() {
  awk "$AWK_BLANK"'
    FNR == 1 { blank_incom = 0; inblock = 0 }
    {
      s = blank_c($0, 0)
      if (!inblock && s ~ /^const[ \t]+WpeContainProfile[ \t]+[A-Za-z_0-9]+[ \t]*=/) {
        inblock = 1; block = ""; first = FNR; name = s
      }
      if (inblock) {
        block = block s "\n"
        if (s ~ /;[ \t]*$/) {
          inblock = 0
          if (block !~ /[.]rest[ \t]*=/ || block !~ /[.]reach[ \t]*=/)
            print FILENAME ":" first "\t-\t" name
        }
      }
    }' "$@"
}

# rule_policy_assign FILE... - offenders of the policy rule's third half: a
# spec's rest or reach assigned in a function that is not one of its makers.
rule_policy_assign() {
  found=$(scan_regex "$SPEC_ASSIGN" "$@" | awk -F'\t' '$3 !~ /=[ \t]*NULL[ \t]*;/')
  outside "$found" - $SPEC_MAKERS
  printf '%s\n' "$found" | awk -F'\t' '$2 == "-" && $1 !~ /(^|\/)we_contain\.c:/'
}

# rule_old_names FILE... - offenders of the old-names rule.
rule_old_names() {
  scan_regex '(^|[^A-Za-z0-9_])(wpe_child_end_rest|WpeChildLinger|wpe_child_lingers)([^A-Za-z0-9_]|$)' "$@"
}

# rule_handler FILE - offenders of the handler rule: a field a handler reads
# that is not volatile sig_atomic_t, the id not written last when a record is
# filled, the id not cleared first when it is closed.
rule_handler() {
  for field in $RECORD_FIELDS; do
    grep -Eq "^[[:space:]]*volatile[[:space:]]+sig_atomic_t[[:space:]]+$field[[:space:]]*;" "$1" ||
      echo "$1: the record's $field is not volatile sig_atomic_t"
  done
  FN=wpe_child_rest_fill awk "$AWK_BLANK"'
    FNR == 1 { blank_incom = 0 }
    { s = blank_c($0, 0) }
    s ~ "^[A-Za-z_].*" ENVIRON["FN"] "[ \t]*\\(" && s !~ /;[ \t]*$/ { want = 1; next }
    want && s ~ /^\{/ { inbody = 1; next }
    inbody && s ~ /^\}/ { inbody = 0; want = 0; found = 1; if (last !~ /->id[ \t]*=[ \t]*id[ \t]*;/) print FILENAME ": " ENVIRON["FN"] " does not write the id last"; next }
    inbody && s ~ /[^ \t]/ { last = s }
    END { if (!found) print FILENAME ": no function " ENVIRON["FN"] }' "$1"
  FN=wpe_child_rest_close awk "$AWK_BLANK"'
    FNR == 1 { blank_incom = 0 }
    { s = blank_c($0, 0) }
    s ~ "^[A-Za-z_].*" ENVIRON["FN"] "[ \t]*\\(" && s !~ /;[ \t]*$/ { want = 1; next }
    want && s ~ /^\{/ { inbody = 1; next }
    inbody && s ~ /[^ \t]/ { found = 1; if (s !~ /->id[ \t]*=[ \t]*0[ \t]*;/) print FILENAME ": " ENVIRON["FN"] " does not clear the id first"; inbody = 0; want = 0 }
    END { if (!found) print FILENAME ": no function " ENVIRON["FN"] }' "$1"
}

fail=0

OWNER_FILE=$SRCDIR/$OWNER
if [ ! -f "$OWNER_FILE" ]; then
  echo "check-child-rest: no $OWNER_FILE" >&2
  exit $BAD
fi
# shellcheck disable=SC2046
others=$(sources | without_owner)

if [ $LIST -eq 1 ]; then
  echo "kill( in $OWNER:"
  scan_calls kill "$OWNER_FILE"
  echo "wpe_child_slot_free( in $OWNER:"
  scan_calls wpe_child_slot_free "$OWNER_FILE"
  echo "wpe_child_rest_close( in $OWNER:"
  scan_calls wpe_child_rest_close "$OWNER_FILE"
  echo "a spec's rest or reach assigned, by function:"
  # shellcheck disable=SC2046
  scan_regex "$SPEC_ASSIGN" $(product_sources)
  exit 0
fi

# shellcheck disable=SC2086
report() {
  name=$1
  found=$2
  if [ -n "$found" ]; then
    echo "check-child-rest: $name:"
    printf '%s\n' "$found"
    fail=1
  fi
}

# shellcheck disable=SC2086
report forget "$(rule_forget "$OWNER_FILE" $others)"
report one-close "$(rule_one_close "$OWNER_FILE")"
report one-way-out "$(rule_one_way_out "$OWNER_FILE")"
report signals "$(rule_signals "$OWNER_FILE")"
# shellcheck disable=SC2086
report watch "$(rule_watch $others)"
# shellcheck disable=SC2086
report old-names "$(rule_old_names $others "$OWNER_FILE")"
report handler "$(rule_handler "$OWNER_FILE")"
report policy-kinds "$(rule_policy_kinds "$SRCDIR/we_startplan.h" "$SRCDIR/we_startplan.c")"
report policy-profiles "$(rule_policy_profiles "$SRCDIR/we_contain.c")"
# shellcheck disable=SC2046
report policy-assign "$(rule_policy_assign $(product_sources))"

# --- canaries -------------------------------------------------------------
# canary NAME SCANFUNC CODE EXPECT - plant CODE in a file of its own; EXPECT is
# 1 when SCANFUNC must name something, 0 when it must stay silent.
canary() {
  printf '%s\n' "$3" > "$WORK/planted.c"
  got=$($2 "$WORK/planted.c")
  if [ "$4" = 1 ] && [ -z "$got" ]; then
    echo "canary $1: a planted offender was not found: $3"
    return 1
  fi
  if [ "$4" = 0 ] && [ -n "$got" ]; then
    echo "canary $1: a line that is fine was named: $3 -> $got"
    return 1
  fi
  return 0
}
c_forget() { rule_forget "$1"; }
c_forget_other() { rule_forget "$WORK/none.c" "$1"; }
c_one_close() { rule_one_close "$1"; }
c_way_out() { rule_one_way_out "$1"; }
c_signals() { rule_signals "$1"; }
c_old() { rule_old_names "$1"; }
c_watch() { rule_watch "$1"; }
c_handler() { rule_handler "$1"; }
c_profiles() { rule_policy_profiles "$1"; }
c_assign() { rule_policy_assign "$1"; }
# The kinds rule reads two files: the planted text is the header, the table
# is one the canary wrote beside it.
c_kinds() { rule_policy_kinds "$1" "$WORK/table.c"; }
c_capture() { rule_policy_kinds "$WORK/header.h" "$1"; }

blind=0
printf '\n' > "$WORK/none.c"

# forget: a call in a file that is not the owner, a non-static definition in it.
canary forget-call c_forget_other 'void f(WpeChild *c)
{
 wpe_child_forget(c);
}' 1 || blind=1
canary forget-decl c_forget_other 'void wpe_child_forget(WpeChild *c);' 1 || blind=1
canary forget-define c_forget 'void wpe_child_forget(WpeChild *c)
{
 c->pid = 0;
}' 1 || blind=1
canary forget-static c_forget 'static void wpe_child_forget(WpeChild *c)
{
 c->pid = 0;
}' 0 || blind=1
canary forget-longer c_forget_other 'void f(WpeChild *c)
{
 wpe_child_forgetful(c);
 wpe_child_release(c);
}' 0 || blind=1
canary forget-text c_forget_other 'void f(void)
{
 /* wpe_child_forget(c) */
 puts("wpe_child_forget(c)");
}' 0 || blind=1

# one-close: a slot freed outside slot_close; slot_close without the record.
canary free-elsewhere c_one_close 'static void wpe_child_slot_close(WpeChildSlot *w)
{
 wpe_child_slot_free(w);
 wpe_child_rest_leader_gone(r);
}
static void other(WpeChildSlot *w)
{
 wpe_child_slot_free(w);
}' 1 || blind=1
canary free-no-record c_one_close 'static void wpe_child_slot_close(WpeChildSlot *w)
{
 wpe_child_slot_free(w);
}' 1 || blind=1
canary free-ok c_one_close 'static void wpe_child_slot_free(WpeChildSlot *w)
{
 w->pid = 0;
}
static void wpe_child_slot_close(WpeChildSlot *w)
{
 wpe_child_slot_free(w);
 wpe_child_rest_leader_gone(r);
}' 0 || blind=1

# one-way-out: a close in a function that did not look; an id zeroed; a memset.
canary close-elsewhere c_way_out 'static void other(WpeChildRest *r)
{
 wpe_child_rest_close(r);
}' 1 || blind=1
canary close-id c_way_out 'static void other(WpeChildRest *r)
{
 r->id = 0;
}' 1 || blind=1
canary close-memset c_way_out 'static void other(void)
{
 memset(&wpe_child_rests[0], 0, sizeof wpe_child_rests[0]);
}' 1 || blind=1
canary close-ok c_way_out 'static int wpe_child_rest_look_one(WpeChildRest *r)
{
 wpe_child_rest_close(r);
}
static void wpe_child_rest_evict_record(WpeChildRest *r)
{
 wpe_child_rest_close(r);
}
static void wpe_child_rest_close(WpeChildRest *r)
{
 r->id = 0;
 r->kind = 0;
}
static void f(void)
{
 memset(buf, 0, sizeof buf);
 slot->id = 1;
}' 0 || blind=1

# signals: a kill in a function that owns no signal, a killpg anywhere.
canary kill-group c_signals 'static void other(int pgid)
{
 kill(-pgid, SIGKILL);
}' 1 || blind=1
canary kill-pid c_signals 'static void other(int pid)
{
 kill(pid, SIGTERM);
}' 1 || blind=1
canary killpg c_signals 'static void wpe_child_signal(int pgid)
{
 killpg(pgid, SIGKILL);
}' 1 || blind=1
canary kill-owners c_signals 'static int wpe_child_rest_empty(const WpeChildRest *r)
{
 return(kill(-r->id, 0));
}
static void wpe_child_signal_named(int pid)
{
 kill(pid, SIGINT);
}' 0 || blind=1
canary kill-words c_signals 'static void other(void)
{
 my_kill(1, 2);
 d->kill(1);
 /* kill(1, 9) */
 puts("kill(1, 9)");
}' 0 || blind=1

# watch: the pid-based watch outside the owner.
canary watch-unwatch c_watch 'static void f(int pid)
{
 WpeChildUnwatch(pid);
}' 1 || blind=1
canary watch-call c_watch 'static void f(int pid)
{
 WpeChildWatch(pid, cb, 0);
}' 1 || blind=1
canary watch-decl c_watch 'void WpeChildUnwatch(int pid);' 1 || blind=1
canary watch-other c_watch 'static void f(WpeChild *c)
{
 /* WpeChildUnwatch(pid) */
 puts("WpeChildWatch");
 wpe_child_release(c);
 WpeChildWatcher(1);
}' 0 || blind=1

# old names.
canary old-end-rest c_old 'void f(void) { wpe_child_end_rest(1, 2); }' 1 || blind=1
canary old-linger c_old 'static WpeChildLinger wpe_child_lingers[4];' 1 || blind=1
canary old-text c_old 'void f(void) { /* WpeChildLinger */ puts("wpe_child_lingers"); wpe_child_rest_end(1, 2); }' 0 || blind=1

# handler: fields not volatile, an id not written last or cleared first.
canary handler-plain c_handler 'typedef struct {
 int id;
 volatile sig_atomic_t kind;
 volatile sig_atomic_t policy;
 volatile sig_atomic_t state;
 volatile sig_atomic_t leader_gone;
 volatile sig_atomic_t kept;
 volatile sig_atomic_t keep_fd;
 volatile sig_atomic_t held;
 volatile sig_atomic_t group_gone;
} WpeChildRest;
static void wpe_child_rest_fill(WpeChildRest *r, int id)
{
 r->id = id;
}
static void wpe_child_rest_close(WpeChildRest *r)
{
 r->id = 0;
}' 1 || blind=1
canary handler-id-first c_handler 'typedef struct {
 volatile sig_atomic_t id;
 volatile sig_atomic_t kind;
 volatile sig_atomic_t policy;
 volatile sig_atomic_t state;
 volatile sig_atomic_t leader_gone;
 volatile sig_atomic_t kept;
 volatile sig_atomic_t keep_fd;
 volatile sig_atomic_t held;
 volatile sig_atomic_t group_gone;
} WpeChildRest;
static void wpe_child_rest_fill(WpeChildRest *r, int id)
{
 r->id = id;
 r->kind = 1;
}
static void wpe_child_rest_close(WpeChildRest *r)
{
 r->id = 0;
}' 1 || blind=1
canary handler-id-late c_handler 'typedef struct {
 volatile sig_atomic_t id;
 volatile sig_atomic_t kind;
 volatile sig_atomic_t policy;
 volatile sig_atomic_t state;
 volatile sig_atomic_t leader_gone;
 volatile sig_atomic_t kept;
 volatile sig_atomic_t keep_fd;
 volatile sig_atomic_t held;
 volatile sig_atomic_t group_gone;
} WpeChildRest;
static void wpe_child_rest_fill(WpeChildRest *r, int id)
{
 r->id = id;
}
static void wpe_child_rest_close(WpeChildRest *r)
{
 r->kind = 0;
 r->id = 0;
}' 1 || blind=1
canary handler-ok c_handler 'typedef struct {
 volatile sig_atomic_t id;
 volatile sig_atomic_t kind;
 volatile sig_atomic_t policy;
 volatile sig_atomic_t state;
 volatile sig_atomic_t leader_gone;
 volatile sig_atomic_t kept;
 volatile sig_atomic_t keep_fd;
 volatile sig_atomic_t held;
 volatile sig_atomic_t group_gone;
} WpeChildRest;
static void wpe_child_rest_fill(WpeChildRest *r, int id, int kind)
{
 r->kind = kind;
 r->id = id;
}
static void wpe_child_rest_close(WpeChildRest *r)
{
 r->id = 0;
 r->kind = 0;
}' 0 || blind=1

# policy, kinds: a kind of start with no row in the table; a captured kind
# that does not say WITH_LEADER.
KINDS_TABLE_OK='static const StartplanRest startplan_rest_of[] = {
 [WPE_START_PRINT] = { WPE_CHILD_REST_WITH_LEADER, WPE_CHILD_REACH_GROUP },
 [WPE_START_MAN] = { WPE_CHILD_REST_WITH_LEADER, WPE_CHILD_REACH_GROUP },
 [WPE_START_UNPACK] = { WPE_CHILD_REST_WITH_LEADER, WPE_CHILD_REACH_GROUP },
 [WPE_START_PROBE] = { WPE_CHILD_REST_WITH_LEADER, WPE_CHILD_REACH_GROUP },
 [WPE_START_BUILD] = { WPE_CHILD_REST_USERS, WPE_CHILD_REACH_GROUP },
};'
printf '%s\n' "$KINDS_TABLE_OK" > "$WORK/table.c"
canary kind-row c_kinds '#define WPE_START_BUILD   1   /* a build */
#define WPE_START_NEW     2   /* a kind nobody gave a row */' 1 || blind=1
canary kind-rows-ok c_kinds '#define WPE_START_BUILD   1   /* a build */
#define WPE_START_PRINT   3   /* print */
/* #define WPE_START_COMMENTED 9 */' 0 || blind=1
printf '#define WPE_START_PRINT   3\n' > "$WORK/header.h"
canary capture-users c_capture 'static const StartplanRest startplan_rest_of[] = {
 [WPE_START_PRINT] = { WPE_CHILD_REST_USERS, WPE_CHILD_REACH_GROUP },
 [WPE_START_MAN] = { WPE_CHILD_REST_WITH_LEADER, WPE_CHILD_REACH_GROUP },
 [WPE_START_UNPACK] = { WPE_CHILD_REST_WITH_LEADER, WPE_CHILD_REACH_GROUP },
 [WPE_START_PROBE] = { WPE_CHILD_REST_WITH_LEADER, WPE_CHILD_REACH_GROUP },
};' 1 || blind=1
canary capture-ok c_capture "$KINDS_TABLE_OK" 0 || blind=1

# policy, profiles: an initialiser that names neither or only one of the fields,
# a positional one; a designated one that names both.
canary profile-none c_profiles 'const WpeContainProfile wpe_contain_new =
 { "new", WPE_CONTAIN_ENGINE_NONE, 0, 0 };' 1 || blind=1
canary profile-no-reach c_profiles 'const WpeContainProfile wpe_contain_new = {
 .name = "new", .rest = WPE_CHILD_REST_WITH_LEADER };' 1 || blind=1
canary profile-ok c_profiles 'const WpeContainProfile wpe_contain_new = {
 .name = "new", .rest = WPE_CHILD_REST_WITH_LEADER,
 .reach = WPE_CHILD_REACH_GROUP };
/* const WpeContainProfile wpe_contain_commented = { "x" }; */
const WpeContainProfile *wpe_contain_pointer = NULL;' 0 || blind=1

# policy, assign: a spec's rest or reach assigned by a call site; by a maker; a
# comparison, a comment and a string.
canary assign-rest c_assign 'static void other(WpeChildSpec *spec)
{
 spec->rest = WPE_CHILD_REST_USERS;
}' 1 || blind=1
canary assign-reach c_assign 'static void other(WpeChildSpec spec)
{
 spec.reach = WPE_CHILD_REACH_TREE;
}' 1 || blind=1
canary assign-makers c_assign 'static void startplan_rest_say(WpeChildSpec *spec)
{
 spec->rest = a;
 spec->reach = b;
}
static void contain_start_policy(WpeChildSpec *spec, const WpeContainProfile *p)
{
 spec->rest = p->rest;
}
static void wpe_capture_spec(WpeChildSpec *spec)
{
 spec->reach = WPE_CHILD_REACH_GROUP;
}' 0 || blind=1
canary assign-renamed c_assign 'static void other(void)
{
 WpeChildSpec run_spec;
 run_spec.rest = WPE_CHILD_REST_WITH_LEADER;
}' 1 || blind=1
canary assign-pointer c_assign 'static void other(void)
{
 WpeChildSpec run_spec;
 (&run_spec)->reach = WPE_CHILD_REACH_TREE;
}' 1 || blind=1
canary assign-initialiser c_assign 'static void other(void)
{
 WpeChildSpec made = { .rest = WPE_CHILD_REST_USERS, .reach = WPE_CHILD_REACH_GROUP };
}' 1 || blind=1
canary assign-file-scope c_assign 'static const WpeChildSpec made = { .rest = WPE_CHILD_REST_USERS };' 1 || blind=1
canary assign-null c_assign 'static void other(struct widget *w)
{
 w->reach = NULL;
}' 0 || blind=1
canary assign-words c_assign 'static int other(const WpeChildSpec *spec)
{
 /* spec->rest = x; */
 puts("spec->reach = y");
 if (spec->rest == WPE_CHILD_REST_USERS || spec->reach != WPE_CHILD_REACH_TREE)
  return 1;
 return 0;
}' 0 || blind=1

# The owner still has the calls the rules read, so they are not reading nothing.
[ -n "$(scan_calls kill "$OWNER_FILE")" ] || { echo "canary scope: no kill( found in $OWNER"; blind=1; }
[ -n "$(scan_calls wpe_child_slot_free "$OWNER_FILE")" ] || { echo "canary scope: no wpe_child_slot_free( found in $OWNER"; blind=1; }
[ -n "$(scan_calls wpe_child_rest_close "$OWNER_FILE")" ] || { echo "canary scope: no wpe_child_rest_close( found in $OWNER"; blind=1; }
[ -n "$(scan_regex "$SPEC_ASSIGN" "$SRCDIR/we_startplan.c")" ] || { echo "canary scope: no spec rest assigned in we_startplan.c"; blind=1; }
grep -q '^const WpeContainProfile wpe_contain_' "$SRCDIR/we_contain.c" || { echo "canary scope: no profile initialiser found in we_contain.c"; blind=1; }

if [ $blind -ne 0 ]; then
  echo "check-child-rest: the scanner is blind"
  exit $BAD
fi

[ $fail -eq 0 ] && echo "check-child-rest: clean"
exit $fail
