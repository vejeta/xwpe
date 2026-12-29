#!/bin/sh
# check-contain-words.sh -- what a command's result holds has one owner: the
# sandbox's last stage and the child owner.
#
# A command's result is read from the descriptor the command writes.  The
# programs the sandbox puts in front of it (the network wrapper, the route
# shell, bubblewrap, the helper) write on descriptor 2 as they were started,
# the helper stream, which the editor reads apart and sends to its trace.  A
# second place that writes descriptor 2 in the helper, that runs the command
# before its streams are made, or that reads the stream into something the
# model sees, is how a wrapper's sentence gets back into a result, one site
# after another.
#
#   check-contain-words.sh [--srcdir DIR]
#
# Rules (comment lines are not read):
#  1. In xwpe-contain.c, descriptor 2 is named only in helper_say (the one
#     sayer) and helper_command_streams (the one place the command's standard
#     error is made): STDERR_FILENO, stderr, a literal 2 given to write,
#     writev, pwrite, dprintf, vdprintf, fcntl or close or as the target of
#     dup2 or dup3, and perror, psignal, err, errx, warn, warnx and their v forms.
#  2. In xwpe-contain.c, execv is called only in helper_run_command, after the
#     call of helper_command_streams, and in helper_become_program, the start of
#     a hosted engine: that helper makes no streams (the engine keeps the three
#     it was started with) and only becomes the program; and in helper_become_git,
#     the program under the name git, which makes no streams either.
#  3. In we_child.c, wpe_child_helper_stream_take( is called only by
#     wpe_child_helper_stream_trace, and that one only by wpe_child_deliver:
#     the stream is read at one place, at the end of a child, into the trace.
#     A whole WpeChild record is copied (*d = *c) only in wpe_child_detach,
#     which also moves the descriptors the owner holds out of the original.
#  4. No top-level *.c but we_child.c names helper_stream, and no we_ai*.c
#     names words_apart or err_fd: the assistant's code never touches the
#     stream.
#  5. words_apart is assigned only in we_contain.c.
#  6. In we_contain.c the helper's stream options and the shell form each
#     have one place: WPE_CONTAIN_OPT_ERR_OUT, WPE_CONTAIN_OPT_ERR_NULL are
#     used once, and the text 2>&1 appears once (the shell form's #define),
#     and no literal --err-out or --err-null is spelled there.
#
# Canaries: each rule's scan over a planted offender must name it, and over a
# planted well-formed file must not; a scan that fails either is wrong and
# fails the script.
#
# Exit: 0 clean, 1 offender or a wrong scanner.

SRCDIR=${srcdir:-.}
while [ $# -gt 0 ]; do
  case $1 in
    --srcdir) shift; SRCDIR=$1 ;;
    *) echo "check-contain-words: unknown argument $1" >&2; exit 1 ;;
  esac
  shift
done

# Every way the helper can name descriptor 2: its constant, the stdio stream,
# a literal 2 given to write or dprintf, and perror (which writes there).
FD2_WRITE='STDERR_FILENO|(^|[^A-Za-z_])stderr([^A-Za-z_]|$)'
FD2_WRITE="$FD2_WRITE|(^|[^A-Za-z_])(perror|psignal|err|errx|verr|verrx|warn|warnx|vwarn|vwarnx)[[:space:]]*[(]"
FD2_WRITE="$FD2_WRITE|(^|[^A-Za-z_])(write|writev|pwrite|dprintf|vdprintf|fcntl|close)[[:space:]]*[(][[:space:]]*2[[:space:]]*[,)]"
FD2_WRITE="$FD2_WRITE|(^|[^A-Za-z_])(dup2|dup3)[[:space:]]*[(][^,]*,[[:space:]]*2[[:space:]]*[,)]"

# outside FILE REGEX FUNCTIONS: the lines of FILE that match REGEX outside
# the functions named in FUNCTIONS (a "|"-separated list), as "file:line: text".
# A function's definition line counts as inside it.  Comment lines are not read.
outside() {
  awk -v re="$2" -v ok="|$3|" -v file="$1" '
    /^[[:space:]]*(\/\*|\/\/|\*([[:space:]\/]|$))/ { next }
    /^}/ { fn = ""; next }
    match($0, /^[a-z][A-Za-z_0-9 \*]*[ \*][a-z_][a-z_0-9]*\(/) && $0 !~ /;[[:space:]]*$/ {
      head = substr($0, 1, RLENGTH - 1)
      n = split(head, parts, /[ \*]/)
      fn = parts[n]
    }
    $0 ~ re && index(ok, "|" fn "|") == 0 { printf "%s:%d: %s\n", file, NR, $0 }
  ' "$1"
}

# exec_order FILE: an exec call that does not follow the streams' call in
# helper_run_command, or that is made elsewhere.
exec_order() {
  outside "$1" '(^|[^a-z_])execv[a-z]*[[:space:]]*[(]' 'helper_run_command|helper_become_program|helper_become_git'
  awk -v file="$1" '
    /^[[:space:]]*(\/\*|\/\/|\*([[:space:]\/]|$))/ { next }
    /^}/ { fn = ""; next }
    match($0, /^[a-z][A-Za-z_0-9 \*]*[ \*][a-z_][a-z_0-9]*\(/) && $0 !~ /;[[:space:]]*$/ {
      head = substr($0, 1, RLENGTH - 1)
      n = split(head, parts, /[ \*]/)
      fn = parts[n]
    }
    fn == "helper_run_command" && /helper_command_streams\(/ && !streams { streams = NR }
    fn == "helper_run_command" && /(^|[^a-z_])execv[a-z]*[[:space:]]*\(/ && !streams {
      printf "%s:%d: the command is executed before its streams are made: %s\n", file, NR, $0
    }
  ' "$1"
}

# literal FILE REGEX: every non-comment line of FILE that matches REGEX.
literal() {
  grep -HnE "$2" "$1" 2>/dev/null | grep -vE '^[^:]*:[0-9]+:[[:space:]]*(/\*|//|\*([[:space:]/]|$))'
}

helper_stderr()  { outside "$1" "$FD2_WRITE" 'helper_say|helper_command_streams'; }
stream_reader()  { outside "$1" 'wpe_child_helper_stream_take[(]' 'wpe_child_helper_stream_take|wpe_child_helper_stream_trace'
                   outside "$1" 'wpe_child_helper_stream_trace[(]' 'wpe_child_helper_stream_trace|wpe_child_deliver'; }
assigned()       { literal "$1" 'words_apart[[:space:]]*=[^=]'; }
whole_copy()     { outside "$1" '^[[:space:]]*[*][a-z_]+[[:space:]]*=[[:space:]]*[*][a-z_]+;' wpe_child_detach; }
named_field()    { literal "$1" '(^|[^a-z_])helper_stream([^a-z_]|$)'; }
named_ai_field() { literal "$1" '(words_apart|err_fd)'; }
spelled_option() { literal "$1" '"--err-(out|null)"'; }
shell_form()     { literal "$1" '2>&1'; }

. "$(dirname "$0")/workdir.sh"
work_dir check-contain-words 1
TMP=$WORK

expect_named() {   # expect_named WHAT FILE SCAN...: the scan must name the planted file
  what=$1; file=$2; shift 2
  if [ -z "$("$@" "$file")" ]; then
    echo "check-contain-words: the scan does not see a planted offender (blind): $what" >&2
    exit 1
  fi
}
expect_quiet() {   # expect_quiet WHAT FILE SCAN...: the scan must not name the well-formed file
  what=$1; file=$2; shift 2
  if [ -n "$("$@" "$file")" ]; then
    echo "check-contain-words: the scan names a well-formed file: $what" >&2
    exit 1
  fi
}

cat_file() { printf '%s\n' "$2" > "$TMP/$1"; echo "$TMP/$1"; }

OTHER_WRITES=$(cat_file c1.c 'static void helper_other(void)
{
 write(STDERR_FILENO, "x", 1);
}')
EXEC_FIRST=$(cat_file c2.c 'static void helper_run_command(void)
{
 execv(a, b);
 helper_command_streams(s);
}')
EXEC_ELSEWHERE=$(cat_file c3.c 'static int helper_wait(void)
{
 execv(a, b);
}')
READS_ELSEWHERE=$(cat_file c4.c 'static void wpe_child_say_it(WpeChild *c)
{
 kept = wpe_child_helper_stream_take(c->err_fd, buf, 4, &d);
}')
TRACES_ELSEWHERE=$(cat_file c5.c 'static void wpe_child_end_it(WpeChild *c)
{
 wpe_child_helper_stream_trace(c);
}')
ASSIGNED=$(cat_file c6.c ' c.words_apart = 1;')
WELL_FORMED=$(cat_file ok.c '/* STDERR_FILENO is written in helper_say, execv(a, b) is called after the streams. */
static void helper_say(const char *t)
{
 write(STDERR_FILENO, t, 1);
}
static void helper_command_streams(const HelperStreams *s)
{
 dup2(STDOUT_FILENO, STDERR_FILENO);
}
static void helper_run_command(char **argv)
{
 helper_command_streams(s);
 execv(a, b);
}
static void wpe_child_helper_stream_trace(WpeChild *c)
{
 kept = wpe_child_helper_stream_take(c->err_fd, buf, 4, &d);
}
static void wpe_child_deliver(WpeChildSlot *w)
{
 wpe_child_helper_stream_trace(c);
}
static WpeChild *wpe_child_detach(WpeChild *c)
{
 *d = *c;
}
 x = (words_apart == 1);')
expect_named 'a write on descriptor 2 in another helper function' "$OTHER_WRITES" helper_stderr
for form in 'write(2, "x", 1);' 'fprintf(stderr, "x");' 'perror("x");' 'dprintf(2, "x");' 'fputs("x", stderr);' \
            'err(1, "x");' 'errx(1, "x");' 'warn("x");' 'warnx("x");' 'psignal(1, "x");' \
            'dup2(fd, 2);' 'dup3(fd, 2, 0);' 'fcntl(2, F_SETFL, 0);' 'close(2);' \
            'writev(2, v, 1);' 'vdprintf(2, "x", ap);' 'verr(1, "x", ap);'; do
  FD2_OFFENDER=$(cat_file c0.c "static void helper_other(void)
{
 $form
}")
  expect_named "descriptor 2 named without STDERR_FILENO: $form" "$FD2_OFFENDER" helper_stderr
done
expect_named 'an exec before the streams are made' "$EXEC_FIRST" exec_order
expect_named 'an exec in another function' "$EXEC_ELSEWHERE" exec_order
expect_named 'the stream read outside the one reader' "$READS_ELSEWHERE" stream_reader
expect_named 'the stream traced outside the child owner'"'"'s end' "$TRACES_ELSEWHERE" stream_reader
expect_named 'words_apart assigned' "$ASSIGNED" assigned
WHOLE_COPY=$(cat_file c11.c 'static void wpe_child_other(WpeChild *c)
{
 *d = *c;
}')
expect_named 'a whole child record copied outside wpe_child_detach' "$WHOLE_COPY" whole_copy
FIELD_NAMED=$(cat_file c7.c ' if (c->helper_stream) close(c->err_fd);')
AI_FIELD=$(cat_file c8.c ' c.words_apart = 0; fd = c.err_fd;')
SPELLED=$(cat_file c9.c ' contain_vec_add(a, "--err-out");')
TWO_SHELL_FORMS=$(cat_file c10.c ' "exec \"$@\" 2>&1"
 "exec cat 2>&1"')
QUIET_AI=$(cat_file ok2.c '/* a comment that names words_apart and err_fd */
 x = wpe_child_helper_stream_trace(c);')
expect_named 'the stream field named outside the child owner' "$FIELD_NAMED" named_field
expect_named 'a stream field named in the assistant'"'"'s code' "$AI_FIELD" named_ai_field
expect_named 'a stream option spelled out' "$SPELLED" spelled_option
expect_named 'a second shell form' "$TWO_SHELL_FORMS" shell_form
if [ "$(shell_form "$TWO_SHELL_FORMS" | wc -l | tr -d ' ')" != 2 ]; then
  echo "check-contain-words: the shell form scan does not count the planted second form" >&2
  exit 1
fi
for quiet in helper_stderr exec_order stream_reader assigned whole_copy; do
  expect_quiet "$quiet" "$WELL_FORMED" "$quiet"
done
for quiet in named_field named_ai_field spelled_option shell_form; do
  expect_quiet "$quiet" "$QUIET_AI" "$quiet"
done

HELPER="$SRCDIR/xwpe-contain.c"
CHILD="$SRCDIR/we_child.c"
CONTAIN="$SRCDIR/we_contain.c"
for f in "$HELPER" "$CHILD" "$CONTAIN"; do
  if [ ! -f "$f" ]; then
    echo "check-contain-words: $f is missing" >&2
    exit 1
  fi
done

BAD=$(helper_stderr "$HELPER"; exec_order "$HELPER"; stream_reader "$CHILD"; whole_copy "$CHILD")
if [ -n "$BAD" ]; then
  echo "check-contain-words: the helper's or the child owner's stream is handled outside its owner:" >&2
  echo "$BAD" >&2
  exit 1
fi

BAD=$(cd "$SRCDIR" && for f in *.c; do
  [ "$f" = we_child.c ] || named_field "$f"
  # the open parenthesis of the pattern keeps the case whole inside $( ):
  # OpenBSD's ksh ends the command substitution at a pattern's bare ")"
  case $f in (we_ai*.c) named_ai_field "$f" ;; esac
  [ "$f" = we_contain.c ] || assigned "$f"
done)
if [ -n "$BAD" ]; then
  echo "check-contain-words: the stream's fields are named or assigned outside their owners:" >&2
  echo "$BAD" >&2
  exit 1
fi

OPTS_ERR_OUT=$(grep -c 'WPE_CONTAIN_OPT_ERR_OUT' "$CONTAIN")
OPTS_ERR_NULL=$(grep -c 'WPE_CONTAIN_OPT_ERR_NULL' "$CONTAIN")
SHELL_FORM=$(shell_form "$CONTAIN" | wc -l | tr -d ' ')
LITERAL_OPTS=$(spelled_option "$CONTAIN" | wc -l | tr -d ' ')
if [ "$OPTS_ERR_OUT" != 1 ] || [ "$OPTS_ERR_NULL" != 1 ] || [ "$SHELL_FORM" != 1 ] || [ "$LITERAL_OPTS" != 0 ]; then
  echo "check-contain-words: the helper's stream options or the shell form are not in one place in we_contain.c" >&2
  echo "  --err-out used $OPTS_ERR_OUT times, --err-null $OPTS_ERR_NULL, 2>&1 $SHELL_FORM, spelled out $LITERAL_OPTS (each is 1, 1, 1, 0)" >&2
  exit 1
fi
echo "check-contain-words: ok"
exit 0
