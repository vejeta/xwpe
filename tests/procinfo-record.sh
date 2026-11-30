#!/bin/sh
# procinfo-record.sh -- what this system's own tools say about one known process.
#
# The readers of tests/procinfo.py answer from the base tools of each system,
# and a reader written from a manual's description is a guess: a column that
# does not exist, a dialect of fstat nobody measured, a mask in another
# numbering.  This script makes the evidence.  It starts the witness
# (tests/procwitness.c), a process whose state it knows, runs this system's
# tools with the witness's pid only, and saves what each of them printed into
# one folder, beside the witness's own report and `uname -a`.  A reader is then
# written against that folder and proven on the system it reads.
#
#   sh tests/procinfo-record.sh FOLDER [--session] [--cwd]
#
# FOLDER is made when it is missing, and nothing outside it is written.  The
# tools are ps, lsof, fstat and procstat: only those this system has are run,
# each command into a file of its own named "<tool>-<what>.txt".  A command the
# tool refuses is saved as the tool answered it, refusal and all, because which
# spelling a system takes is one of the things the recording is for;
# commands.txt records every command and its status, `absent` for a tool this
# system does not have.
#
# The one command that reads the whole process table (ps -A) is filtered to the
# rows of the witness's own tree before it is written, so no other process of
# this machine reaches a file or a CI log.  The witness is ended by closing its
# input, and no process is looked up by its name: the only pid this script
# knows is the one it started.
#
# Environment: PROCWITNESS names the witness to run, for a mutation of it; the
# default is the one `make check` built beside the sources.
#
# Exit: 0 the witness reported and every tool this system has was run,
# 1 the witness could not be started or never said it was ready,
# 2 the arguments are not the ones above.

set -u

HERE=$(dirname "$0")
BUILD=$HERE/..
WITNESS=${PROCWITNESS:-$BUILD/procwitness}
WITNESS_IN=.witness-input
WITNESS_OUT=.witness-output
READY_WORD=ready

# Every tool answers in its C locale: a reader parses one spelling of a month
# or a state, not the runner's language.
LC_ALL=C
export LC_ALL

usage() {
  cat <<'EOF'
usage: procinfo-record.sh FOLDER [--session] [--cwd]

  FOLDER      where the recording goes; made when it is missing
  --session   the witness becomes the leader of a session of its own
  --cwd       the witness works in the folder it holds open

Saves, in FOLDER: witness.txt (the witness's own report), witness.err,
uname-a.txt, one "<tool>-<what>.txt" per command of a tool this system has,
and commands.txt (every command and its status).
EOF
}

usage_exit() {
  usage >&2
  exit 2
}

fail() {
  echo "procinfo-record: $1" >&2
  exit 1
}

# note_command NAME TOOL STATUS ARGUMENTS - one line of the record of what was
# run, so a reader of the folder knows the command that produced each file and
# whether the tool accepted it.
note_command() {
  printf '%s ## %s %s ## %s\n' "$1" "$2" "$4" "$3" >> "$FOLDER/commands.txt"
}

# have TOOL - does this system run the tool at all.
have() {
  command -v "$1" > /dev/null 2>&1
}

# record NAME TOOL [ARGUMENTS] - run one tool command for the witness and save
# what it printed, the refusal of a command a system does not have included.
record() {
  name=$1
  tool=$2
  shift
  shift
  if ! have "$tool"; then
    note_command "$name" "$tool" absent "$*"
    return 0
  fi
  "$tool" "$@" > "$FOLDER/$name.txt" 2>&1
  note_command "$name" "$tool" "$?" "$*"
}

# record_table NAME TOOL [ARGUMENTS] - the one command that reads the whole
# process table, saved with the rows of the witness's own tree in it and
# nothing else: another process of this machine is nobody's evidence and its
# name does not belong in a file or a log.
record_table() {
  name=$1
  tool=$2
  shift
  shift
  if ! have "$tool"; then
    note_command "$name" "$tool" absent "$*"
    return 0
  fi
  "$tool" "$@" > "$FOLDER/$name.raw" 2>&1
  status=$?
  awk -v pid="$PID" '$1 == pid || $2 == pid' "$FOLDER/$name.raw" > "$FOLDER/$name.txt"
  rm -f "$FOLDER/$name.raw"
  note_command "$name" "$tool" "$status" "$*"
}

# Every ps column below is asked with an -o of its own.  "-o a=,b=,c=" makes ONE
# column on FreeBSD and NetBSD, where the text after the first "=" becomes that
# column's header, and one -o per column gives the same columns on all five
# systems.  A keyword a system's ps does not have is asked anyway, once, and the
# refusal it answers with is recorded: which system says what is evidence in the
# folder, never a list of system names written here.

# record_ps_facts SESSION_KEYWORD - the table's one row about the witness, with
# the columns every system has and the session column spelled the way the
# argument says: Linux, FreeBSD and NetBSD take sid, macOS and OpenBSD sess.
# The working folder is a command of its own, because a ps with no such keyword
# refuses the whole command and would take the eight good columns with it.
record_ps_facts() {
  record ps-facts ps -p "$PID" \
    -o pid= -o ppid= -o pgid= -o "$1=" -o tty= \
    -o lstart= -o time= -o state= -o comm=
  record ps-cwd ps -p "$PID" -o cwd=
}

# record_shared_tools - the tools that answer about descriptors, and the two
# that only some systems have: each is asked, and the folder says which of them
# this system answered.
record_shared_tools() {
  record lsof-fd lsof -p "$PID" -F f
  record lsof-detail lsof -nP -p "$PID" -F fdin
  record lsof-cwd lsof -a -p "$PID" -d cwd -Fn
  record lsof-internet lsof -nP -a -p "$PID" -i -F fn
  record fstat-p fstat -p "$PID"
  record fstat-n-p fstat -n -p "$PID"
  record procstat-f procstat -f "$PID"
  record procstat-t procstat -t "$PID"
  record procstat-j procstat -j "$PID"
  record procstat-t-json procstat --libxo json -t "$PID"
  record procstat-j-json procstat --libxo json -j "$PID"
}

record_linux() {
  record_table ps-A-table ps -A -o pid= -o ppid= -o state= -o comm=
  record_ps_facts sid
  record ps-signals ps -p "$PID" -o sigignore= -o sigcatch= -o sigmask=
  # Both thread spellings, because they do not answer alike: -T lists every
  # thread with its name and its mask, while -H beside -p lists the main thread
  # only (measured on procps-ng, three threads and one row).
  record ps-threads ps -T -p "$PID" -o tid= -o comm= -o sigmask=
  record ps-threads-H ps -H -p "$PID" -o tid= -o comm= -o sigmask=
  record ps-nlwp ps -p "$PID" -o nlwp=
  record_shared_tools
}

record_darwin() {
  record_table ps-A-table ps -A -o pid= -o ppid= -o state= -o comm=
  record_ps_facts sess
  record ps-signals ps -p "$PID" -o ignored= -o caught= -o blocked=
  record ps-threads ps -M -p "$PID"
  record_shared_tools
}

record_freebsd() {
  record_table ps-A-table ps -A -o pid= -o ppid= -o state= -o comm=
  record_ps_facts sid
  record ps-signals ps -p "$PID" -o sigignore= -o sigcatch= -o sigmask=
  record ps-threads ps -H -p "$PID" -o lwp= -o tdname=
  record_shared_tools
}

record_netbsd() {
  record_table ps-A-table ps -A -o pid= -o ppid= -o state= -o comm=
  record_ps_facts sid
  record ps-signals ps -p "$PID" -o sigignore= -o sigcatch= -o sigmask=
  record ps-threads ps -s -p "$PID" -o lid= -o lname= -o sigmask=
  record_shared_tools
}

record_openbsd() {
  record_table ps-A-table ps -A -o pid= -o ppid= -o state= -o comm=
  record_ps_facts sess
  record ps-signals ps -p "$PID" -o sigignore= -o sigcatch= -o sigmask=
  record ps-threads ps -H -p "$PID" -o tid= -o comm= -o sigmask=
  record_shared_tools
}

# record_system NAME - the commands of one system, from the table of what each
# of its tools is asked.  A system nobody measured gets the Linux spellings and
# says so in the record, so the folder is still evidence of what it refused.
record_system() {
  case $1 in
    Linux)   record_linux ;;
    Darwin)  record_darwin ;;
    FreeBSD) record_freebsd ;;
    NetBSD)  record_netbsd ;;
    OpenBSD) record_openbsd ;;
    *)
      echo "procinfo-record: no command list for $1, recording the Linux spellings" >&2
      record_linux
      ;;
  esac
}

# remove_a_pipe_of_an_earlier_run PATH - the two pipes of a run that was
# interrupted, by their own path: a folder recorded twice holds the recording,
# not the plumbing of the run before it.
remove_a_pipe_of_an_earlier_run() {
  if [ -e "$1" ]; then
    rm -f "$1"
  fi
}

# start_the_witness - the witness in the background, its report through a FIFO
# this script reads and its input through a FIFO this script holds open.  The
# redirections are in this order because the witness opens them in this order
# before it runs: its report first, then its input, each meeting the open below.
start_the_witness() {
  remove_a_pipe_of_an_earlier_run "$FOLDER/$WITNESS_OUT"
  remove_a_pipe_of_an_earlier_run "$FOLDER/$WITNESS_IN"
  mkfifo "$FOLDER/$WITNESS_OUT" || fail "cannot make the report pipe"
  mkfifo "$FOLDER/$WITNESS_IN" || fail "cannot make the input pipe"
  # The flags are words of the witness's own command, so they are not quoted.
  "$WITNESS" hold --dir "$FOLDER/held" $WITNESS_FLAGS \
    > "$FOLDER/$WITNESS_OUT" 2> "$FOLDER/witness.err" < "$FOLDER/$WITNESS_IN" &
  WITNESS_PID=$!
  exec 8< "$FOLDER/$WITNESS_OUT"
  exec 9> "$FOLDER/$WITNESS_IN"
}

# read_the_report - the witness's own lines, saved as they arrive, up to the
# one that says every fact of the report is in place.  No clock and no poll: a
# witness that ends before that line closes the pipe and the read ends with it.
read_the_report() {
  : > "$FOLDER/witness.txt"
  while IFS= read -r line <&8; do
    printf '%s\n' "$line" >> "$FOLDER/witness.txt"
    if [ "$line" = "$READY_WORD" ]; then
      WITNESS_READY=yes
      return 0
    fi
  done
  WITNESS_READY=no
}

# end_the_witness - close its input, which is the only thing it waits for, and
# wait for it by the pid this script started: no name is ever looked up.
end_the_witness() {
  exec 9>&-
  exec 8<&-
  wait "$WITNESS_PID"
  note_command witness-exit procwitness "$?" "hold --dir $FOLDER/held $WITNESS_FLAGS"
  rm -f "$FOLDER/$WITNESS_IN" "$FOLDER/$WITNESS_OUT"
}

# witness_pid - the pid the witness printed, which must be the pid this script
# started: a tool run against another process's pid would record evidence about
# a process nobody knows.
witness_pid() {
  awk '$1 == "pid" { print $2; exit }' "$FOLDER/witness.txt"
}

FOLDER=${1:-}
if [ -z "$FOLDER" ]; then
  usage_exit
fi
shift
WITNESS_FLAGS=
for argument in "$@"; do
  case $argument in
    --session) WITNESS_FLAGS="$WITNESS_FLAGS --session" ;;
    --cwd) WITNESS_FLAGS="$WITNESS_FLAGS --cwd" ;;
    *) usage_exit ;;
  esac
done

if [ ! -x "$WITNESS" ]; then
  echo "procinfo-record: no witness at $WITNESS (make check builds it)" >&2
  exit 1
fi
mkdir -p "$FOLDER" || fail "cannot make $FOLDER"
mkdir -p "$FOLDER/held" || fail "cannot make $FOLDER/held"
: > "$FOLDER/commands.txt"

record uname-a uname -a
SYSTEM=$(uname -s) || fail "uname -s"
start_the_witness
read_the_report
if [ "$WITNESS_READY" != yes ]; then
  echo "procinfo-record: the witness never said $READY_WORD; its stderr:" >&2
  cat "$FOLDER/witness.err" >&2
  end_the_witness
  exit 1
fi
PID=$(witness_pid)
if [ "$PID" != "$WITNESS_PID" ]; then
  echo "procinfo-record: the witness says pid $PID, the shell started $WITNESS_PID" >&2
  end_the_witness
  exit 1
fi
record_system "$SYSTEM"
end_the_witness
echo "procinfo-record: $SYSTEM, witness $PID, recording in $FOLDER"
exit 0
