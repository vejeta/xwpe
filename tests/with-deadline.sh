#!/bin/sh
# with-deadline.sh SECS COMMAND [ARG...]
#
# Run COMMAND; if it is still running after SECS seconds, send it TERM, then
# KILL after a pause (two seconds; WITH_DEADLINE_GRACE sets it), print
# "TIMEOUT: <command> after SECS s" and exit 124.  Otherwise exit with the
# command's own status.  Portable POSIX sh (it runs under dash and bash, on
# Linux, macOS and the BSDs), no timeout(1) needed.
#
# A command that ends within its time but took WITH_DEADLINE_SLOW_AFTER seconds
# or more (20 unless set) prints "SLOW: <command> took N s of the S s it is
# given" after its own output, so the log of a run that passed shows the
# script that is growing toward the limit.
#
# Used as the automake test runner: LOG_COMPILER="tests/with-deadline.sh 600",
# so a test that hangs ends with a line saying which one, and the rest of
# `make check` still runs.
#
# The script returns when the command ends: at the deadline for a command
# that dies on TERM, and after the pause for one that ignores it.  It never
# waits the pause on top of a command that is already gone.  The watcher that
# keeps the clock is stopped by the parent killing the one sleep it is in,
# not by a signal the watcher must catch: a shell that does not break a wait
# for a trapped signal would otherwise hold the script for the whole pause.  The watcher has no output of its own and
# is cut off from the caller's descriptors, so a pause that outlives the
# script cannot keep the caller's pipe open (the test's `$( )` reads until
# every writer has closed).
#
# By default the signals go to the command's PID only, not to its process
# group: under dash a non-interactive shell cannot start a job as a group
# leader, and the debug adapters the tests start run in their own session
# anyway.  A child the command itself started and did not wait for can
# therefore outlive it; those are left to the runner (the CI job ends them)
# and the test's own watchdog (tests/test_watchdog.h) is what ends them in a
# normal run.
#
# WITH_DEADLINE_GROUP=1 asks for the whole tree instead of the command.  The
# command then runs in a process group of its own, the deadline signals that
# group, and the wrapper notes the processes of the group that are still
# running before it signals them and prints them with the verdict (PID and
# command name, from ps), so that the log says what hung.  A `gmake check`
# that reached its deadline used to leave its sub-make and the test it was
# running alive, and they went on writing into the log after the verdict: a
# FreeBSD run read NO SUMMARY over a log that ended with 226 passes and no
# failure.  The automake test runner does not set the variable, because a
# test's children are the test's own and its watchdog is what ends them.
#
# The group is made by the first of three ways that a child of its own
# measures to work here.  Each way is measured before it is used, because a
# shell takes an option and still refuses what the option asks for, and
# because a system may not ship the program.  The two that make a session
# come first: a session has no terminal, so nothing in the tree can be
# stopped for reading or writing one.
#   setsid   setsid(1) keeps the PID it was given when its caller does not
#       already lead a group, and forks when the caller does, which leaves the
#       number of the new group unknown to the shell.
#   python   WITH_DEADLINE_PYTHON (default python3) runs os.setsid() and then
#       execvp, so the PID stays the command's.  The BSD CI names the
#       interpreter its packages installed, which is not always on PATH as
#       python3.  macOS and the BSDs ship no setsid(1).
#   set -m   a background child of a job control shell leads a process group
#       of its own.  A shell with no controlling terminal turns job control
#       off although it takes the option (dash on Linux: "can't access tty;
#       job control turned off").  bash needs no terminal and works, but
#       hands the job its caller's input, so the command reads the empty
#       file as it does without job control.
# Where no way works there is no group to signal.  The wrapper then says NO
# PROCESS GROUP at the deadline and signals the command's PID, as it does
# without WITH_DEADLINE_GROUP.  Nothing is ever ended by name.
#
# The tree gets TERM at the deadline and KILL after the pause, like the
# command alone.  When the command ends on TERM but something of its group
# is still running, the wrapper waits the rest of the pause for it and then
# sends the group KILL: a group that still has a member keeps its number, so
# the KILL cannot reach another program's group.

if [ $# -lt 2 ]; then
	echo "usage: with-deadline.sh SECS COMMAND [ARG...]" >&2
	exit 2
fi
secs=$1
shift

grace=${WITH_DEADLINE_GRACE:-2}
SLOW_AFTER=${WITH_DEADLINE_SLOW_AFTER:-20}
case $grace in
*[!0-9]* | "") grace=2 ;;
esac

group=${WITH_DEADLINE_GROUP:-0}
case $group in
*[!0-9]* | "") group=0 ;;
esac
[ "$group" -gt 0 ] || group=0
python_bin=${WITH_DEADLINE_PYTHON:-python3}

. "$(dirname "$0")/workdir.sh"
work_dir with-deadline 2
flag=$WORK

# The python way: a new session, then the command in the interpreter's place,
# so the PID the shell was given is the command's.  A caller that already
# leads a group cannot leave it (setsid answers EPERM) and has no need to: its
# group is its own.
GROUP_PY='import os, signal, sys
# The interpreter ignores SIGPIPE and SIGXFSZ for itself when it starts, and
# an ignored signal stays ignored through exec: the command would run with
# the size limit and the broken pipe turned into errors, which no setsid(1)
# or job control start does.  They go back to their default.
for name in ("SIGPIPE", "SIGXFSZ"):
	if hasattr(signal, name):
		signal.signal(getattr(signal, name), signal.SIG_DFL)
try:
	os.setsid()
except OSError:
	pass
os.execvp(sys.argv[1], sys.argv[1:])'

# group_pgid PID - the process group of PID, or nothing when ps cannot say.
group_pgid() {
	ps -o pgid= -p "$1" 2>/dev/null | awk 'NR == 1 { print $1 }'
}

# group_running PGID - the processes of the group PGID that are still running,
# PID and command name only.  A zombie has ended: only its parent's reaping
# is left, and a member that outlived its parent is reaped by whoever
# inherits it.  One -o for each keyword: BSD ps reads "-o a=,b=" as the one
# keyword "a=,b=".  A ps that answers nothing at all (it always lists itself)
# did not look, so the status is 2 and the group is not "gone".
group_running() {
	all_ps=$(ps -A -o pid= -o pgid= -o state= -o comm= 2>/dev/null)
	[ -n "$all_ps" ] || return 2
	printf '%s\n' "$all_ps" |
		awk -v g="$1" '$2 == g && $3 !~ /^Z/ { print $1, $4 }'
}

# tree_left - the group the deadline signalled still has a running member.
# It stays empty in the default mode, where no group is signalled.
tree_left() {
	[ -s "$flag/pgid" ] || return 1
	read -r left_pgid < "$flag/pgid"
	left_now=$(group_running "$left_pgid")
	[ $? -eq 2 ] && return 0
	[ -n "$left_now" ]
}

# group_probe STARTER... - a child that STARTER runs leads a process group of
# its own.  The child reports its PID and its group and ends, and the probe
# waits for it, so a starter that makes the group only after its own start (an
# interpreter) is not measured too early.  The report goes to a file of the
# flag folder: a probe child that outlives the probe holds no descriptor of
# the caller, and a starter that forks (setsid(1) does, when its caller
# already leads a group) leaves the probe with a report that never came, which
# is the answer the probe owes.
group_probe() {
	: > "$flag/probe"
	"$@" /bin/sh -c 'echo $$; ps -o pgid= -p $$' > "$flag/probe" 2>/dev/null &
	probe=$!
	wait "$probe" 2>/dev/null
	awk 'NR == 1 { pid = $1 } NR == 2 { pgid = $1 }
		END { exit !(pid != "" && pid == pgid) }' < "$flag/probe"
}

# group_way - the name of the way that makes a group here: jobctl, setsid,
# python, or nothing when this system has no way.  Each is probed in a
# subshell, so what a way needs (job control) does not reach the caller before
# the way is chosen.
group_way() {
	if command -v setsid > /dev/null 2>&1 &&
		(group_probe setsid) 2>/dev/null; then
		echo setsid
		return 0
	fi
	if command -v "$python_bin" > /dev/null 2>&1 &&
		(group_probe "$python_bin" -c "$GROUP_PY") 2>/dev/null; then
		echo python
		return 0
	fi
	if (set -m 2>/dev/null; group_probe) 2>/dev/null; then
		echo jobctl
		return 0
	fi
	return 1
}

way=
if [ "$group" -gt 0 ]; then
	way=$(group_way)
fi

started=$(date +%s)
case $way in
jobctl) set -m 2>/dev/null; "$@" < /dev/null & ;;
setsid) setsid "$@" & ;;
python) "$python_bin" -c "$GROUP_PY" "$@" & ;;
*) "$@" & ;;
esac
pid=$!

(
	# pause SECS - sleep, and tell the parent which sleep this is so that it
	# can end it.  Returns 1 when the parent said nothing is left to end:
	# the parent writes $flag/cut first and reads $flag/sleeper after, this
	# side writes $flag/sleeper first and reads $flag/cut after, so at
	# least one of them sees the other, whichever runs first.
	pause() {
		sleep "$1" &
		sleeper=$!
		echo "$sleeper" > "$flag/sleeper"
		[ -e "$flag/cut" ] && kill "$sleeper" 2>/dev/null
		wait "$sleeper" 2>/dev/null
		: > "$flag/sleeper"
		[ -e "$flag/cut" ] && return 1
		return 0
	}
	# end_it SIGNAL - the group when the command leads one of its own, the
	# command's PID when it does not.  A signal to a group that is the
	# caller's would end the caller, and a signal to a number that no group
	# answers would end nothing, so the only group this script signals is
	# one whose number is the command's own PID.
	end_it() {
		if [ -n "$pgid" ]; then
			kill -"$1" "-$pgid" 2>/dev/null
		else
			kill -"$1" "$pid" 2>/dev/null
		fi
	}
	pause "$secs" || exit 0
	: > "$flag/fired"
	# The group is read here and not when the command starts: setsid(1) and
	# an interpreter make it after the fork, and a read at the start can see
	# the command still in the caller's group.
	pgid=
	if [ -n "$way" ]; then
		pgid=$(group_pgid "$pid")
		[ "$pgid" = "$pid" ] || pgid=
	fi
	# What the deadline found goes to the flag folder and not to a
	# descriptor of the caller: the watcher holds none of them (see the
	# header), so the parent is what prints it with the verdict.
	if [ -n "$pgid" ]; then
		running=$(group_running "$pgid")
		if [ -n "$running" ]; then
			echo "STILL RUNNING at the deadline, in the group of pid $pgid (pid, command):" > "$flag/running"
			printf '%s\n' "$running" >> "$flag/running"
		fi
	elif [ "$group" -gt 0 ]; then
		echo "NO PROCESS GROUP: the command led no group of its own here, so pid $pid alone was signalled and what it started may still be running" > "$flag/running"
	fi
	[ -n "$pgid" ] && echo "$pgid" > "$flag/pgid"
	end_it TERM
	pause "$grace" || exit 0
	# A command the parent has collected may have left its number to
	# another program; its group is signalled only while a member keeps
	# that number taken.
	if [ ! -e "$flag/done" ] || tree_left; then
		end_it KILL
	fi
) >/dev/null 2>&1 </dev/null &
watcher=$!

wait "$pid"
rc=$?

: > "$flag/done"
# A tree that outlived its command keeps the rest of the pause and then
# gets KILL; otherwise the watcher has nothing left to end.
if ! tree_left; then
	: > "$flag/cut"
	sleeper=
	# The watcher may remove the record between the test and the read.
	{ read -r sleeper < "$flag/sleeper"; } 2>/dev/null
	[ -n "$sleeper" ] && kill "$sleeper" 2>/dev/null
fi
wait "$watcher" 2>/dev/null

if [ -e "$flag/fired" ]; then
	[ -s "$flag/running" ] && cat "$flag/running"
	echo "TIMEOUT: $* after $secs s"
	exit 124
fi
# A command that took long says so in its own log, with the limit beside it, so that one that grows is
# seen in the logs of a run that passed, before a slower machine ends it at the limit.
elapsed=$(( $(date +%s) - started ))
if [ "$elapsed" -ge "$SLOW_AFTER" ]; then
	echo "SLOW: $* took $elapsed s of the $secs s it is given"
fi
exit "$rc"
