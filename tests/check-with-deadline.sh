#!/bin/sh
# check-with-deadline.sh -- tests/with-deadline.sh ends a command that hangs.
#
# Eight rows, run under /bin/sh (dash on Debian, ksh on OpenBSD): the script
# must not need bash.
#
#   1. A command that dies on TERM, under a 1 s deadline: exit 124, the
#      TIMEOUT line, the command gone, and the script returns at about the
#      deadline.  It must NOT wait the pause that separates TERM from KILL:
#      that pause belongs to a command that ignores TERM (row 2).
#   2. A command that ignores TERM: exit 124, gone (KILL ended it), and the
#      script returns at the deadline plus the pause.
#   3. A command that ends by itself keeps its own exit status.
#   4. The script holds no pipe of the caller open after it returns: a
#      reader of its output sees the end of the stream at once.
#   5. WITH_DEADLINE_GROUP=1: a command that leaves a child behind when it
#      dies is ended with that child at the deadline, the child writes
#      nothing after the verdict, and the verdict names what was still
#      running.  A system that starts no process group for a child of its
#      /bin/sh reads SKIP: the wrapper says so in a line of its own, and the
#      row then proves nothing.
#   6. Group mode, a command that dies on TERM and leaves a child that
#      ignores TERM: KILL still reaches the child after the pause, so the
#      tree ends although its leader ended first.
#   7. Group mode reads nothing of the caller's input, as the default mode
#      does not: under bash, where job control makes the group, a command
#      that reads its input sees the end at once (with a terminal it would
#      be stopped for reading it).
#   8. Group mode through the interpreter (no setsid(1) on the PATH): the
#      command does not start with SIGPIPE or SIGXFSZ ignored, which the
#      interpreter sets for itself and exec keeps.
#
# The bounds follow from the arithmetic of the script, and are not tuned:
#
#   DEADLINE = 1 s, GRACE = the pause between TERM and KILL.
#   Row 1 returns at DEADLINE + SLACK, SLACK being what a loaded machine
#   adds to start and end two processes.  SLACK = 1 s times the scale a slow
#   machine sets for the test suite (XWPE_TEST_WAIT_SCALE, a float; the macOS
#   runner took 4 s at 1).
#   A script that waits its pause before it returns would take
#   DEADLINE + GRACE.  The row tells the two apart only while
#   GRACE > SLACK + 2 * GRAIN, so GRACE is set from SLACK and the clock's
#   grain (see below): the smallest whole number of seconds above that sum
#   (with-deadline.sh reads it from WITH_DEADLINE_GRACE).
#   Row 2 returns at DEADLINE + GRACE + SLACK, and not before DEADLINE +
#   GRACE: KILL does not come early.
#   Row 5 returns at DEADLINE + SLACK + START, START being what a group start
#   costs and measured on the machine that runs the row: the wrapper tries
#   every way of making a group on a child of its own before it runs the
#   command, and where /bin/sh has no job control and the system has no
#   setsid(1) the way that works is an interpreter start.
#
# The clock counts milliseconds where date(1) can (GNU date: %N).  Where it
# cannot (BSD date prints a literal N), it counts whole seconds, and every
# bound then allows one second more, since a start and an end read in whole
# seconds can differ from the true span by up to one second.
#
# @scenario SC-child-wait-08
#
# Exit: 0 pass, 1 a row failed.

SRCDIR=${srcdir:-.}
SCRIPT=$SRCDIR/tests/with-deadline.sh
[ -f "$SCRIPT" ] || SCRIPT=$SRCDIR/with-deadline.sh
BAD=0
. "$(dirname "$0")/workdir.sh"
work_dir check-with-deadline 1
DIR=$WORK

fail() { echo "FAIL: $1"; BAD=1; }

# The clock's grain, in milliseconds: 0 where date prints nanoseconds, 1000
# where it counts whole seconds only.
# gnu-ok: this probe is how a date without %N is found out
case $(date +%s%N 2>/dev/null) in
*[!0-9]* | "" | ??????????) GRAIN_MS=1000 ;;
*) GRAIN_MS=0 ;;
esac

# The bounds, in milliseconds, from the scale and the grain.
# SLACK_MS = 1000 * scale.  GRACE is the whole seconds that keep a script
# waiting its pause (DEADLINE + GRACE - GRAIN, the shortest it can read)
# above the slowest honest return (DEADLINE + SLACK + GRAIN): GRACE >
# SLACK + 2 * GRAIN: the smallest whole number of seconds that does.
set -- $(awk -v s="${XWPE_TEST_WAIT_SCALE:-1}" -v grain="$GRAIN_MS" 'BEGIN {
	if (s + 0 <= 0 || s + 0 > 1000) s = 1
	slack = int(1000 * s + 0.999)
	g = int((slack + 2 * grain) / 1000) + 1
	printf "%d %d", slack, g
}')
SLACK_MS=$1
GRACE_S=$2
DEADLINE_MS=1000
GRACE_MS=$((GRACE_S * 1000))

# now_ms - the clock in milliseconds, or in whole seconds times 1000 where
# the system has no finer clock.
now_ms() {
	if [ "$GRAIN_MS" -eq 0 ]; then
		ns=$(date +%s%N)  # gnu-ok: reached only when the probe above saw nanoseconds
		echo $((ns / 1000000))
	else
		echo $(($(date +%s) * 1000))
	fi
}

# timed_run PIDFILE COMMAND... - run with-deadline.sh with a 1 s deadline on
# COMMAND; sets OUT, RC and ELAPSED_MS.
timed_run() {
	pidfile=$1
	shift
	START=$(now_ms)
	OUT=$(WITH_DEADLINE_GRACE=$GRACE_S /bin/sh "$SCRIPT" 1 /bin/sh -c "$@")
	RC=$?
	END=$(now_ms)
	ELAPSED_MS=$((END - START))
}

# group_run CODE - run with-deadline.sh in group mode (WITH_DEADLINE_GROUP=1)
# with a 1 s deadline on /bin/sh -c CODE; sets OUT, RC, OUTFILE and
# ELAPSED_MS.  The output goes to a file of its own, not to a command
# substitution: a child that the deadline leaves behind holds a pipe open, and
# the row must return when the wrapper does.
group_run() {
	OUTFILE=$DIR/out5
	START=$(now_ms)
	WITH_DEADLINE_GROUP=1 WITH_DEADLINE_GRACE=$GRACE_S /bin/sh "$SCRIPT" 1 \
		/bin/sh -c "$1" > "$OUTFILE" 2>&1
	RC=$?
	END=$(now_ms)
	ELAPSED_MS=$((END - START))
	OUT=$(cat "$OUTFILE")
}

# command_gone ROW PIDFILE - the command's PID, written by the command
# itself, no longer names a running process.
command_gone() {
	if [ -s "$2" ]; then
		PID=$(cat "$2")
		if kill -0 "$PID" 2>/dev/null; then
			fail "$1: the command (pid $PID) is still running"
			kill -KILL "$PID" 2>/dev/null
		fi
	else
		fail "$1: the command never started"
	fi
}

# child_running PID - PID is in the process table and is not a zombie.  A
# child of a group the deadline ended is not the wrapper's own, so whoever
# inherits it collects it, and where nothing does (a container whose pid 1
# does not reap) it stays a zombie: ended, and still in the table.
child_running() {
	kill -0 "$1" 2>/dev/null || return 1
	state=$(ps -p "$1" -o state= 2>/dev/null | awk 'NR == 1 { print $1 }')
	# kill -0 found it: an empty answer of ps is not "gone".
	case $state in
	Z*) return 1 ;;
	esac
	return 0
}

# check_timeout ROW - exit 124 and the TIMEOUT line, for the last timed_run.
check_timeout() {
	[ "$RC" -eq 124 ] || fail "$1: exit status $RC, wanted 124"
	case $OUT in
	*"TIMEOUT: "*" after 1 s"*) ;;
	*) fail "$1: no TIMEOUT line in: $OUT" ;;
	esac
}

# check_between ROW LOW HIGH - the last timed_run took LOW to HIGH ms, with
# the clock's grain allowed on both sides.
check_between() {
	low=$(($2 - GRAIN_MS))
	high=$(($3 + GRAIN_MS))
	if [ "$ELAPSED_MS" -lt "$low" ] || [ "$ELAPSED_MS" -gt "$high" ]; then
		fail "$1: took $ELAPSED_MS ms, wanted $2 to $3 ms (clock grain $GRAIN_MS ms)"
	fi
}

# Row 1.  The command writes its PID, then becomes the sleep: the PID is the
# command's, and the sleep dies on TERM.
PIDFILE=$DIR/pid1
timed_run "$PIDFILE" "echo \$\$ > '$PIDFILE'; exec sleep 30"
check_timeout "row 1 (dies on TERM)"
check_between "row 1 (dies on TERM)" "$DEADLINE_MS" "$((DEADLINE_MS + SLACK_MS))"
command_gone "row 1 (dies on TERM)" "$PIDFILE"

# Row 2.  The command ignores TERM (an ignored signal stays ignored through
# exec), so only KILL ends it, GRACE after TERM.
PIDFILE=$DIR/pid2
timed_run "$PIDFILE" "trap '' TERM; echo \$\$ > '$PIDFILE'; exec sleep 30"  # workdir: a test child that must ignore TERM
check_timeout "row 2 (ignores TERM)"
check_between "row 2 (ignores TERM)" "$((DEADLINE_MS + GRACE_MS))" \
	"$((DEADLINE_MS + GRACE_MS + SLACK_MS))"
command_gone "row 2 (ignores TERM)" "$PIDFILE"

# Row 3.
/bin/sh "$SCRIPT" 5 /bin/sh -c 'exit 3'
RC=$?
[ "$RC" -eq 3 ] || fail "row 3: a command that ended by itself: status $RC, wanted 3"

# Row 4.  A command that ends by itself under a long deadline: its watcher
# must not outlive the script with the caller's pipe open.  The reader here
# is a command substitution: it returns when every writer has closed.
START=$(now_ms)
OUT=$(WITH_DEADLINE_GRACE=$GRACE_S /bin/sh "$SCRIPT" 30 /bin/sh -c 'exit 0')
END=$(now_ms)
ELAPSED_MS=$((END - START))
if [ "$ELAPSED_MS" -gt "$((SLACK_MS + GRAIN_MS))" ]; then
	fail "row 4: a command that ended at once held the caller's pipe for $ELAPSED_MS ms (wanted at most $SLACK_MS ms)"
fi

# What a group start costs on this machine: the wrapper measures every way of
# making a group on a child of its own before it runs the command (see its
# header), so row 5 allows that cost on top of the deadline.
START=$(now_ms)
WITH_DEADLINE_GROUP=1 /bin/sh "$SCRIPT" 30 /bin/sh -c 'exit 0' > /dev/null 2>&1
END=$(now_ms)
GROUP_START_MS=$((END - START))

# Row 5.  Group mode ends the whole tree.  The command leaves a child behind
# when it dies, so a deadline that reaches the command only leaves that child
# to write on after the verdict: what the BSD CI printed as NO SUMMARY over a
# log that went on filling.  In group mode both end at the deadline, the child
# writes nothing, and the verdict names what was still running.  The child is
# a script of its own so that the word it writes is nowhere in the command
# text, which the TIMEOUT line prints.
PIDFILE=$DIR/pid5
GCPID=$DIR/gcpid5
LATE=$DIR/late5
INNER=$DIR/inner5
cat > "$INNER" <<EOF
echo \$\$ > '$GCPID'
sleep 2
echo late > '$LATE'
echo late
EOF
group_run "echo \$\$ > '$PIDFILE'; /bin/sh '$INNER' & exec sleep 30"
GROUP_ROW="and in group mode ends the child a hung command leaves behind"
check_timeout "row 5 (group mode)"
check_between "row 5 (group mode)" "$DEADLINE_MS" \
	"$((DEADLINE_MS + SLACK_MS + GROUP_START_MS))"
command_gone "row 5 (group mode)" "$PIDFILE"
CHILD=$(cat "$GCPID" 2>/dev/null)
case $OUT in
*"NO PROCESS GROUP"*)
	echo "SKIP: row 5 (group mode): this system starts no process group for a child of /bin/sh, so the deadline reached the command only"
	GROUP_ROW="and group mode was not measured here"
	[ -n "$CHILD" ] && kill -KILL "$CHILD" 2>/dev/null
	;;
*)
	if [ -z "$CHILD" ]; then
		fail "row 5 (group mode): the child never started"
	elif child_running "$CHILD"; then
		fail "row 5 (group mode): the child (pid $CHILD) outlived the deadline"
		# It is still there: let it write, so the row shows the write
		# that follows the verdict, then end it.
		TRIES=0
		while [ $TRIES -lt 3 ] && [ ! -e "$LATE" ]; do
			sleep 1
			TRIES=$((TRIES + 1))
		done
		kill -KILL "$CHILD" 2>/dev/null
		OUT=$(cat "$OUTFILE")
	fi
	if [ -e "$LATE" ]; then
		fail "row 5 (group mode): the child the deadline left wrote after the verdict"
	fi
	case $OUT in
	*late*) fail "row 5 (group mode): the child the deadline left printed late after the verdict" ;;
	esac
	if [ -n "$CHILD" ] &&
		! printf '%s\n' "$OUT" | awk -v p="$CHILD" '$1 == p { found = 1 } END { exit !found }'; then
		fail "row 5 (group mode): the verdict does not name the child (pid $CHILD) that was still running; the verdict read: $(printf '%s' "$OUT" | tr '\n' '|')"
	fi
	;;
esac

# Row 6.  The leader dies on TERM, its child ignores TERM (an ignored signal
# stays ignored through exec).  The wrapper sees its command gone at once, and
# the child must still get KILL after the pause.
PIDFILE=$DIR/pid6
GCPID=$DIR/gcpid6
INNER=$DIR/inner6
cat > "$INNER" <<EOF
trap '' TERM  # workdir: a test child that must ignore TERM
echo \$\$ > '$GCPID'
exec sleep 30
EOF
group_run "echo \$\$ > '$PIDFILE'; /bin/sh '$INNER' & exec sleep 30"
check_timeout "row 6 (group mode, child ignores TERM)"
command_gone "row 6 (group mode, child ignores TERM)" "$PIDFILE"
CHILD=$(cat "$GCPID" 2>/dev/null)
case $OUT in
*"NO PROCESS GROUP"*)
	echo "SKIP: row 6 (group mode, child ignores TERM): no process group here"
	[ -n "$CHILD" ] && kill -KILL "$CHILD" 2>/dev/null
	;;
*)
	if [ -z "$CHILD" ]; then
		fail "row 6 (group mode, child ignores TERM): the child never started"
	elif child_running "$CHILD"; then
		fail "row 6 (group mode, child ignores TERM): the child (pid $CHILD) outlived the pause after its leader ended"
		# What the wrapper's own listing says about the group, whole, so
		# a system whose ps refuses a keyword or an option shows it here.
		echo "ps -p: $(ps -p "$CHILD" -o pid= -o pgid= -o state= -o comm= 2>&1 | tr '\n' '|')"
		echo "ps -A: $(ps -A -o pid= -o pgid= -o state= -o comm= 2>&1 | awk -v c="$CHILD" 'NR <= 3 || $1 == c' | tr '\n' '|')"
		kill -KILL "$CHILD" 2>/dev/null
	fi
	;;
esac

# Row 7.  Group mode under bash, with no setsid(1) and no interpreter on the
# PATH it gets, so that job control is the way: the command's input is the
# empty file, as an asynchronous command's is without job control.  bash
# hands a job its caller's input, and a command that reads a terminal from a
# background group is stopped.
BASH_BIN=$(command -v bash 2>/dev/null)
if [ -z "$BASH_BIN" ]; then
	echo "SKIP: row 7 (group mode, input): no bash here"
else
	mkdir "$DIR/bin7"
	for tool in sh ps awk mktemp dirname sleep rm cat; do  # workdir: the tools the wrapper itself runs, on a PATH of their own
		ln -s "$(command -v "$tool")" "$DIR/bin7/$tool"
	done
	OUT=$(echo caller-input | PATH=$DIR/bin7 WITH_DEADLINE_GROUP=1 \
		WITH_DEADLINE_PYTHON=$DIR/no-interpreter "$BASH_BIN" "$SCRIPT" 5 \
		/bin/sh -c 'read -r x; echo "input=[$x]"' 2>&1)
	case $OUT in
	*"input=[]"*) ;;
	*) fail "row 7 (group mode, input): the command read the caller's input: $OUT" ;;
	esac
fi

# Row 8.  Group mode starts the command with the signals as the caller has
# them, whichever way makes the group.  With no setsid(1) on the PATH the
# interpreter does, and an interpreter ignores SIGPIPE and SIGXFSZ for itself:
# the BSD CI ran every test with the size limit ignored, so rows that ask
# whether the editor puts it back found it ignored from the start.
. "$(dirname "$0")/compiler.sh"
PY_BIN=$(command -v python3 2>/dev/null)
SIGSTATE_C=$SRCDIR/tests/sigstate.c
if [ -z "$PY_BIN" ] || [ ! -f "$SIGSTATE_C" ]; then
	echo "SKIP: row 8 (group mode, signals): no python3 or no sigstate.c here"
elif ! test_cc -o "$DIR/sigstate" "$SIGSTATE_C" > /dev/null 2>&1; then
	echo "SKIP: row 8 (group mode, signals): sigstate.c does not build here"
else
	mkdir "$DIR/bin8"
	for tool in sh ps awk mktemp dirname sleep rm cat; do  # workdir: the tools the wrapper itself runs, on a PATH of their own
		ln -s "$(command -v "$tool")" "$DIR/bin8/$tool"
	done
	OUT=$(PATH=$DIR/bin8 WITH_DEADLINE_GROUP=1 WITH_DEADLINE_PYTHON=$PY_BIN \
		/bin/sh "$SCRIPT" 5 "$DIR/sigstate" 2>&1)
	case $OUT in
	*"IGNORED:"*) ;;
	*) fail "row 8 (group mode, signals): sigstate said nothing: $OUT" ;;
	esac
	case $OUT in
	*"IGNORED:"*XFSZ* | *"IGNORED:"*PIPE*)
		fail "row 8 (group mode, signals): the command started with a signal ignored: $OUT" ;;
	esac
fi

# Row 9.  A ps that answers nothing is not "gone".  The wrapper must not read
# an empty listing as a group with no member: the child that ignores TERM
# still gets KILL after the pause, and the command still ends 124.
mkdir "$DIR/bin9"
for tool in sh awk mktemp dirname sleep rm cat kill setsid; do  # workdir: the tools the wrapper runs, on a PATH of their own
	[ -n "$(command -v "$tool")" ] && ln -s "$(command -v "$tool")" "$DIR/bin9/$tool"
done
REAL_PS=$(command -v ps)
printf '#!/bin/sh\ncase " $* " in *" -A "*) exit 0 ;; esac\nexec %s "$@"\n' "$REAL_PS" > "$DIR/bin9/ps"
chmod +x "$DIR/bin9/ps"
GCPID9=$DIR/gcpid9
INNER9=$DIR/inner9
cat > "$INNER9" <<EOF
trap '' TERM  # workdir: a test child that must ignore TERM
echo \$\$ > '$GCPID9'
exec sleep 30
EOF
# The output goes to a file: a child that outlives the pause would hold a
# pipe and keep $(...) waiting until it ended by itself.
PATH=$DIR/bin9 WITH_DEADLINE_GROUP=1 WITH_DEADLINE_GRACE=1 \
	/bin/sh "$SCRIPT" 1 /bin/sh -c "/bin/sh '$INNER9' & exec sleep 30" > "$DIR/out9" 2>&1
RC=$?
OUT=$(cat "$DIR/out9")
CHILD=$(cat "$GCPID9" 2>/dev/null)
case $OUT in
*"NO PROCESS GROUP"*)
	echo "SKIP: row 9 (ps answers nothing): no process group here"
	[ -n "$CHILD" ] && kill -KILL "$CHILD" 2>/dev/null
	;;
*)
	[ "$RC" -eq 124 ] || fail "row 9 (ps answers nothing): exit status $RC, wanted 124: $OUT"
	if [ -z "$CHILD" ]; then
		fail "row 9 (ps answers nothing): the child never started"
	elif child_running "$CHILD"; then
		fail "row 9 (ps answers nothing): the child (pid $CHILD) outlived the pause after its leader ended"
		kill -KILL "$CHILD" 2>/dev/null
	fi
	;;
esac

if [ "$BAD" -eq 0 ]; then
	echo "PASS: with-deadline.sh ends a hung command (124, TIMEOUT line, gone) at the deadline, waits the pause only for a command that ignores TERM, keeps a normal status, $GROUP_ROW"
fi
exit "$BAD"
