#!/bin/sh
# check-fd-reads.sh -- a blocking read of a line or a name has one owner.
#
# A read that waits on a descriptor outside the main loop holds the editor
# for as long as the writer likes, and a read a signal interrupts, taken for
# the end of what the writer sent, hands the editor half a name: the terminal
# of a debugged program was read one byte a `read` and a signal ended it as
# "/dev/pts/" for "/dev/pts/12".  The one place that reads a line from a
# descriptor outside the loop's dispatch is wpe_fd_read_line (we_fdloop.c):
# it asks poll first, within a deadline, asks again after a signal, and
# answers whole or not at all.  Every other read of a descriptor is either
# the loop's (the descriptor does not wait), a file's, the keyboard's, or a
# counted exception with its reason.
#
#   check-fd-reads.sh [--allow FILE] [--srcdir DIR] [--nm NM] [--selftest]
#                     [OBJECT...]
#
# Scope: the top-level *.c, never tests/.  Comments are blanked, literals
# kept.  A function starts at a line in column 0 that holds "(" and does not
# end in ";".  A "read call" is read, pread, readv, recv, recvfrom, recvmsg
# or the 64 spellings of read and pread, as a call, or taken as a value
# (= read;).
#
#  R1 default deny.  A function with a read call is a line of the allow file.
#     Second net, from `nm -u` of the editor's objects: an object that imports
#     a read symbol (read, pread, readv, recv, recvfrom, recvmsg, their 64
#     spellings and their fortified twins __read_chk, __pread_chk, ...) has a
#     line in the allow file for its source, so a macro cannot hide a read.
#  R2 a `loop` line cannot wait.  Its function sets O_NONBLOCK (| O_NONBLOCK
#     in a set; never only `& ~O_NONBLOCK`, and naming EAGAIN alone is not
#     enough) or asks wpe_fd_readable_now( first, or its witness names a
#     function that exists and sets O_NONBLOCK.
#  R3 no reader by hand.  A read call whose length is 1 (1, 1U, 1L, or sizeof
#     of a char variable of the function) is only in a function of kind owner,
#     keyboard or pass:*.  A length held in a named constant is not seen.
#  R4 wpe_fd_read_line( is called by e_d_read_tty_name only, once.
#  R5 the owner is whole: fd_line_wait names EINTR, poll( and wpe_clock_ms(;
#     fd_line_byte names EINTR; wpe_fd_read_line refuses a negative deadline
#     (deadline_ms < 0, which is WPE_WAIT_FOREVER too).
#  R6 a line is alive: its function exists and calls a read as often as it
#     says; the count may only fall.
#  R7 a descriptor of a debugger session (rfildes, wfildes, efildes) is closed
#     by e_d_close_fd, or its number is reset on the same line: a close that
#     keeps the number is closed again by the rollback of a refused start,
#     after the loop may have given the number to something else.
#
# The allow file, tests/fd-reads.allow, has lines
#   file|function|count|kind|witness|reason
# kind: owner (the one reader of lines, the one reader of files), child (the
# children's owner, which retries), loop (a descriptor that does not wait,
# read from the loop; witness names the function that makes it so, empty when
# the function does it itself), file (a regular file), keyboard (the
# terminal's keys, `keep`), handshake (a helper process's channel), pass:NAME
# (an exception that is to go, with what brings it back).
#
# Limits, said plainly: the scan cannot prove that a witness set O_NONBLOCK on
# this very descriptor (the review of an allow line holds that); stdio readers
# (getc, fgets, fread, getline on an fdopen'ed descriptor) and SSL_read are
# not read calls here; a length in a named constant is not length 1; a read
# behind a macro that renames it, or made by syscall(SYS_read, ...), is seen
# only by the object net (R1), which works per object, so in a file that
# already has a listed read it is not seen.
#
# Environment (set by `make check`): NM, ONE_OWNER_OBJECTS, srcdir.
# Exit: 0 clean, 1 offenders or a blind scanner.

SRCDIR=${srcdir:-.}
HERE=$(cd "$(dirname "$0")" && pwd)
BAD=1
ALLOW=
SELFTEST=0
NMTOOL=${NM:-nm}
OBJECTS=

. "$HERE/objsyms.sh"
. "$HERE/workdir.sh"

while [ $# -gt 0 ]; do
  case $1 in
    --srcdir) shift; SRCDIR=$1 ;;
    --allow) shift; ALLOW=$1 ;;
    --nm) shift; NMTOOL=$1 ;;
    --selftest) SELFTEST=1 ;;
    -*) echo "check-fd-reads: unknown argument $1" >&2; exit $BAD ;;
    *) OBJECTS="$OBJECTS $1" ;;
  esac
  shift
done
[ -n "$ALLOW" ] || ALLOW=$HERE/fd-reads.allow
[ $SELFTEST -eq 1 ] || [ -n "$OBJECTS" ] || OBJECTS=$ONE_OWNER_OBJECTS

OWNER_FILE=we_fdloop.c
OWNER_FN=wpe_fd_read_line
LINE_CALLER=e_d_read_tty_name

work_dir fd-reads $BAD
: > "$WORK/problems"
problem() { echo "$*" >> "$WORK/problems"; }

# The one blanker of comments and literals (tests/blank-c.awk).
BLANK_C=$(cat "$HERE/blank-c.awk")

# scan_file FILE BASE - the facts of one source file on stdout, one record a
# function, tab separated:
#   FN file function reads len1 nbset eagain rnow linecalls eintr poll clock neg
# and the offences the scan itself names (R1, R7) as lines "Rn: text".
# BASE is the name the file goes by (a canary scans a changed copy).
scan_file() {
  awk -v file="$2" "$BLANK_C"'
    BEGIN { fn = ""; nchv = 0 }
    FNR == 1 { blank_incom = 0 }

    function header_name(line,   head, parts, k) {
      head = line
      sub(/\(.*/, "", head)
      sub(/[^A-Za-z0-9_]+$/, "", head)
      k = split(head, parts, /[^A-Za-z0-9_]+/)
      return parts[k]
    }
    function count_calls(line, name,   tmp, re) {
      if (!index(line, name)) return 0
      tmp = line
      re = "(^|[^A-Za-z0-9_])" name "[ \t]*[(]"
      return gsub(re, "&", tmp)
    }
    function has_word(line, name,   re) {
      if (!index(line, name)) return 0
      re = "(^|[^A-Za-z0-9_])" name "([^A-Za-z0-9_]|$)"
      return (line ~ re)
    }
    function flush_fn() {
      if (fn == "") return
      printf "FN\t%s\t%s\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%d\n", file, fn, reads, len1, nbset, eagain, rnow, lcalls, eintr, pollc, clockc, neg
    }
    function begin_fn(name) {
      flush_fn()
      fn = name; reads = 0; len1 = 0; nbset = 0; eagain = 0; rnow = 0
      lcalls = 0; eintr = 0; pollc = 0; clockc = 0; neg = 0
      for (k in chv) delete chv[k]
    }
    # note_chars - the char variables (not pointers, not arrays) the line declares.
    function note_chars(line,   rest, name) {
      rest = line
      while (match(rest, /char[ \t]+[A-Za-z_][A-Za-z0-9_]*[ \t]*[;,=)]/)) {
        name = substr(rest, RSTART, RLENGTH)
        sub(/^char[ \t]+/, "", name)
        sub(/[ \t]*[;,=)]$/, "", name)
        chv[name] = 1
        rest = substr(rest, RSTART + RLENGTH)
      }
    }
    # third_arg - the third argument of the call that starts at the start of
    # TEXT (just after the opening parenthesis), blank when there is none.
    function third_arg(text,   n, i, c, depth, arg, cur) {
      n = length(text); depth = 0; arg = 1; cur = ""
      for (i = 1; i <= n; i++) {
        c = substr(text, i, 1)
        if (c == "(") depth++
        if (c == ")") { if (depth == 0) break; depth-- }
        if (c == "," && depth == 0) { arg++; continue }
        if (arg == 3) cur = cur c
      }
      gsub(/^[ \t]+|[ \t]+$/, "", cur)
      return cur
    }
    # is_length_one - Whether ARG is a length of one byte.
    function is_length_one(arg,   name) {
      if (arg ~ /^1[uUlL]*$/) return 1
      if (arg ~ /^sizeof[ \t]*[(]?[ \t]*[A-Za-z_][A-Za-z0-9_]*[ \t]*[)]?$/) {
        name = arg
        sub(/^sizeof[ \t]*[(]?[ \t]*/, "", name)
        sub(/[ \t]*[)]?$/, "", name)
        if (name in chv) return 1
      }
      return 0
    }
    # sets_nonblock - Whether the line makes a descriptor non-blocking: the
    # flag is or-ed into a set (| O_NONBLOCK), or given to a call that takes
    # it (open, openat, socket, accept4, pipe2, timerfd_create, F_SETFL).  A
    # test (== O_NONBLOCK), a clear (& ~O_NONBLOCK), an #ifdef or a string
    # naming the flag does not make a descriptor wait less.
    function sets_nonblock(line,   flag) {
      flag = "(O|SOCK|TFD)_NONBLOCK"
      gsub("[~&][ \t]*" flag, "", line)
      if (line !~ flag) return 0
      if (line ~ ("[|][ \t]*" flag)) return 1
      if (line ~ /F_SETFL/) return 1
      if (line ~ /(^|[^A-Za-z0-9_.>])(open|openat|socket|accept4|pipe2|timerfd_create|eventfd|signalfd)[ \t]*[(]/) return 1
      return 0
    }
    # note_args - the reads taken as an argument (f(fd, read)), which a
    # call-shaped scan does not see.
    function note_args(line,   names, rest) {
      names = "(read|pread|readv|recv|recvfrom|recvmsg|read64|pread64)"
      rest = line
      while (match(rest, "[,(][ \t]*[&]?" names "[ \t]*[,)]")) {
        reads++
        rest = substr(rest, RSTART + RLENGTH - 1)
      }
    }
    # note_reads - every read call of the line, and the ones of length one.
    function note_reads(line,   rest, tail, plen, names) {
      names = "(read|pread|readv|recv|recvfrom|recvmsg|read64|pread64)"
      rest = line
      while (match(rest, "(^|[^A-Za-z0-9_.>])" names "[ \t]*[(]")) {
        tail = substr(rest, RSTART + RLENGTH)
        reads++
        if (is_length_one(third_arg(tail))) len1++
        rest = tail
      }
      rest = line
      while (match(rest, "=[ \t]*[&]?" names "[ \t]*[;,)]")) {
        reads++
        rest = substr(rest, RSTART + RLENGTH)
      }
    }
    {
      line = blank_c($0, 0)
      is_head = 0
      if (line ~ /^[A-Za-z_]/ && line ~ /\(/ && line !~ /;[ \t]*$/ &&
          line !~ /^(typedef|struct|union|enum|extern)[ \t]/) {
        begin_fn(header_name(line))
        is_head = 1
      }
      if (fn != "") {
        note_chars(line)
        note_reads(line)
        note_args(line)
        if (sets_nonblock(line)) nbset = 1
        if (has_word(line, "EAGAIN") || has_word(line, "EWOULDBLOCK")) eagain = 1
        rnow += count_calls(line, "wpe_fd_readable_now")
        if (!is_head) lcalls += count_calls(line, "wpe_fd_read_line")
        if (has_word(line, "EINTR")) eintr = 1
        pollc += count_calls(line, "poll")
        clockc += count_calls(line, "wpe_clock_ms")
        if (line ~ /deadline_ms[ \t]*<[ \t]*0/) neg = 1
      }
      if (file == "we_debug.c" &&
          line ~ /(^|[^A-Za-z0-9_])close[ \t]*[(][ \t]*(r|w|e)fildes[ \t]*[[]/ &&
          line !~ /=[ \t]*-1/)
        print "R7: we_debug.c:" FNR " closes a session descriptor and keeps its number; use e_d_close_fd"
    }
    END { flush_fn() }' "$1"
}

# aggregate FACTS ALLOW OUT - the rules that look at the whole tree.  FACTS is
# the facts of every file (FN records and the offences of the scan), ALLOW the
# allow file as tab separated "file function count kind witness".
aggregate() {
  awk -F'\t' -v allowed="$2" -v owner_file="$OWNER_FILE" -v owner_fn="$OWNER_FN" \
      -v line_caller="$LINE_CALLER" '
    function add(rule, text) { out[rule, ++count[rule]] = text }
    BEGIN {
      while ((getline line < allowed) > 0) {
        split(line, a, "\t"); ++nallow
        al_file[nallow] = a[1]; al_fn[nallow] = a[2]; al_count[nallow] = a[3]
        al_kind[nallow] = a[4]; al_wit[nallow] = a[5]
        listed[a[1], a[2]] = nallow
      }
    }
    $1 ~ /^R[0-9]:/ { add(substr($1, 1, 2), $0); next }
    $1 == "FN" {
      nfn++
      f = $2; g = $3
      ord_f[nfn] = f; ord_g[nfn] = g
      seen[f, g] = 1
      reads[f, g] = $4; len1[f, g] = $5; nbset[f, g] = $6; eagain[f, g] = $7
      rnow[f, g] = $8; lcalls[f, g] = $9; eintr[f, g] = $10; pollc[f, g] = $11
      clockc[f, g] = $12; neg[f, g] = $13
      if ($6 == 1) sets_nb[g] = 1
      exists[g] = 1
      next
    }
    function by_hand_ok(kind) {
      return (kind == "owner" || kind == "keyboard" || kind ~ /^pass:/)
    }
    END {
      if (nfn == 0) add("R1", "R1: no function found in the scanned tree (the scan is blind)")
      if (!((owner_file, owner_fn) in seen))
        add("R5", "R5: " owner_fn " not found in " owner_file " (the scan is blind)")
      for (i = 1; i <= nfn; i++) {
        f = ord_f[i]; g = ord_g[i]
        key = f SUBSEP g
        if (reads[key] > 0 && !(key in listed))
          add("R1", "R1: " f ":" g " reads a descriptor " reads[key] " time(s); classify it in the allow file")
        if (len1[key] > 0) {
          if (!(key in listed))
            add("R3", "R3: " f ":" g " reads one byte at a time by hand; use wpe_fd_read_line")
          else if (!by_hand_ok(al_kind[listed[key]]))
            add("R3", "R3: " f ":" g " reads one byte at a time by hand and is kind " al_kind[listed[key]])
        }
        if (lcalls[key] > 0 && !(f == owner_file) && g != line_caller)
          add("R4", "R4: " f ":" g " calls " owner_fn "; only " line_caller " may")
        if (g == line_caller && lcalls[key] != 1)
          add("R4", "R4: " line_caller " calls " owner_fn " " lcalls[key] " time(s), once is the rule")
      }
      if (!((owner_file, "fd_line_wait") in seen)) add("R5", "R5: fd_line_wait is gone from " owner_file)
      else {
        k2 = owner_file SUBSEP "fd_line_wait"
        if (eintr[k2] == 0) add("R5", "R5: fd_line_wait does not ask again after EINTR")
        if (pollc[k2] == 0) add("R5", "R5: fd_line_wait does not poll")
        if (clockc[k2] == 0) add("R5", "R5: fd_line_wait does not measure the deadline on wpe_clock_ms")
      }
      if (!((owner_file, "fd_line_byte") in seen)) add("R5", "R5: fd_line_byte is gone from " owner_file)
      else if (eintr[owner_file SUBSEP "fd_line_byte"] == 0)
        add("R5", "R5: fd_line_byte does not ask again after EINTR")
      if (((owner_file, owner_fn) in seen) && neg[owner_file SUBSEP owner_fn] == 0)
        add("R5", "R5: " owner_fn " does not refuse a negative deadline (WPE_WAIT_FOREVER)")
      for (k = 1; k <= nallow; k++) {
        f = al_file[k]; g = al_fn[k]; key = f SUBSEP g
        if (!(key in seen)) { add("R6", "R6: stale allow line, delete it: " f ":" g); continue }
        if (reads[key] == 0) { add("R6", "R6: stale allow line, " f ":" g " no longer reads"); continue }
        if (reads[key] > al_count[k] + 0)
          add("R1", "R1: " f ":" g " reads " reads[key] " time(s), the allow file says " al_count[k])
        if (reads[key] < al_count[k] + 0)
          add("R6", "R6: lower the count of " f ":" g " to " reads[key] " (it says " al_count[k] ")")
        kind = al_kind[k]
        if (kind !~ /^(owner|child|loop|file|keyboard|handshake|pass:[A-Za-z0-9_-]+)$/)
          add("R6", "R6: " f ":" g " has kind \"" kind "\", not one the file defines")
        if (kind == "loop") {
          w = al_wit[k]
          if (w == "") {
            if (nbset[key] == 0 && rnow[key] == 0)
              add("R2", "R2: " f ":" g " is a loop line but neither sets O_NONBLOCK nor asks wpe_fd_readable_now, and names no witness")
          } else if (!(w in exists))
            add("R2", "R2: " f ":" g " names witness " w ", which does not exist")
          else if (!(w in sets_nb))
            add("R2", "R2: " f ":" g " names witness " w ", which does not set O_NONBLOCK")
        }
      }
      nrules = split("R1 R2 R3 R4 R5 R6 R7", ordr, " ")
      for (r = 1; r <= nrules; r++)
        for (k = 1; k <= count[ordr[r]]; k++) print out[ordr[r], k]
    }' "$1" > "$3"
}

# nm_net OBJECTLIST ALLOWTSV - rule R1, the second net: an object that imports
# a read symbol has an allow line for its source.  Reads the imports of each
# object through nm; the names are normalised as the source spells them.
# The shared reader gives a fortified import under both its names, so each
# read name is printed once.
nm_read_names() {
  nm_undefined_names | awk '
    {
      n = $0
      sub(/@.*/, "", n)
      sub(/\$.*/, "", n)
      if (n ~ /^_[^_]/) sub(/^_/, "", n)
      if (n ~ /^__.*_chk$/) { sub(/^__/, "", n); sub(/_chk$/, "", n) }
      sub(/64$/, "", n)
      if (n ~ /^(read|pread|readv|recv|recvfrom|recvmsg)$/ && !seen[n]++) print n
    }'
}

# object_reads OBJECT - 1 when the object imports a read symbol.
object_reads() {
  or_n=$("$NMTOOL" -u "$1" 2> /dev/null | nm_read_names | wc -l)
  if [ "$or_n" -gt 0 ]; then
    echo 1
  else
    echo 0
  fi
}

# net_check ALLOWTSV - every listed object that imports a read symbol must
# have a line for its source in the allow file.
net_check() {
  for o in $OBJECTS; do
    if [ -f "$o" ]; then
      path=$o
    elif [ -f "$SRCDIR/$o" ]; then
      path=$SRCDIR/$o
    else
      problem "listed object $o is not on disk: build the editor first (the scan is blind)"
      continue
    fi
    [ "$(object_reads "$path")" = 1 ] || continue
    src=${o##*/}
    src=${src%.o}.c
    if ! awk -F'\t' -v f="$src" '$1 == f { found = 1 } END { exit !found }' "$1"; then
      problem "R1: $o imports a read symbol and $src has no line in the allow file (a macro hides a read)"
    fi
  done
}

# scan_tree DIR OUT - the facts of every top-level source of DIR into OUT.
scan_tree() {
  : > "$2"
  for st_f in "$1"/*.c; do
    [ -f "$st_f" ] || continue
    scan_file "$st_f" "${st_f##*/}" >> "$2"
  done
}

# plant_text FILE TEXT - copy FILE to the work folder with TEXT appended.
plant_text() {
  mkdir -p "$WORK/plant"
  cp "$SRCDIR/$1" "$WORK/plant/$1"
  printf '%b\n' "$2" >> "$WORK/plant/$1"
}

# plant_cut FILE PATTERN - copy FILE without the lines that hold PATTERN.
plant_cut() {
  mkdir -p "$WORK/plant"
  grep -v -E "$2" "$SRCDIR/$1" > "$WORK/plant/$1"
}

# facts_changed FILE - the facts of the tree with the changed copy of FILE.
facts_changed() {
  scan_file "$WORK/plant/$1" "$1" > "$WORK/plant.facts"
  tab=$(printf '\t')
  grep -v -E "^FN${tab}$1${tab}|^R7: $1:" "$WORK/facts" > "$WORK/changed.facts"
  cat "$WORK/plant.facts" >> "$WORK/changed.facts"
}

# canary RULE FILE TEXT [ALLOWTSV] - the rule must name the offender planted in
# a copy of FILE.
canary() {
  rule=$1; file=$2; text=$3; al=${4:-$WORK/allow.tsv}
  if [ ! -f "$SRCDIR/$file" ]; then
    problem "canary $rule: $file not found under $SRCDIR (the scan is blind)"
    return
  fi
  plant_text "$file" "$text"
  facts_changed "$file"
  aggregate "$WORK/changed.facts" "$al" "$WORK/canary.out"
  grep -q "^$rule:" "$WORK/canary.out" ||
    problem "canary $rule: a planted offender in $file was not named (the rule is blind)"
  CANARIES=$((CANARIES + 1))
}

# canary_cut RULE FILE PATTERN - the rule must name the absence of the lines of
# a copy of FILE that hold PATTERN.
canary_cut() {
  rule=$1; file=$2; pattern=$3
  if [ ! -f "$SRCDIR/$file" ]; then
    problem "canary $rule: $file not found under $SRCDIR (the scan is blind)"
    return
  fi
  plant_cut "$file" "$pattern"
  facts_changed "$file"
  aggregate "$WORK/changed.facts" "$WORK/allow.tsv" "$WORK/canary.out"
  grep -q "^$rule:" "$WORK/canary.out" ||
    problem "canary $rule: cutting $pattern from $file was not named (the rule is blind)"
  CANARIES=$((CANARIES + 1))
}

# The allow file: file|function|count|kind|witness|reason, parsed into
# "file TAB function TAB count TAB kind TAB witness".
: > "$WORK/allow.tsv"
if [ -f "$ALLOW" ]; then
  awk -F'|' -v out="$WORK/allow.tsv" '
    /^#/ || /^[ \t]*$/ { next }
    NF >= 6 && $1 != "" && $2 != "" && $3 ~ /^[0-9]+$/ && $4 != "" && $6 != "" \
      { print $1 "\t" $2 "\t" $3 "\t" $4 "\t" $5 > out; next }
    { print "bad line " NR " in the allow file: " $0 > "/dev/stderr"; bad = 1 }
    END { exit bad }' "$ALLOW" ||
    problem "the allow file $ALLOW has malformed lines"
else
  problem "no allow file at $ALLOW"
fi

CANARIES=0
if [ ! -f "$SRCDIR/$OWNER_FILE" ]; then
  problem "$OWNER_FILE not found under $SRCDIR (the scan is blind)"
else
  scan_tree "$SRCDIR" "$WORK/facts"
  aggregate "$WORK/facts" "$WORK/allow.tsv" "$WORK/real.out"
  if [ "$SELFTEST" = 0 ]; then
    cat "$WORK/real.out" >> "$WORK/problems"
    [ -z "$OBJECTS" ] || net_check "$WORK/allow.tsv"
  fi
  # R1, R3: a hand-made byte reader in a source that has none.
  canary R1 we_prog.c 'static int rogue(int fd)\n{\n char c;\n while (read(fd, &c, 1) == 1)\n  ;\n return 0;\n}'
  canary R3 we_prog.c 'static int rogue(int fd)\n{\n char c;\n while (read(fd, &c, 1) == 1)\n  ;\n return 0;\n}'
  canary R3 we_prog.c 'static int rogue_u(int fd)\n{\n char c;\n return pread(fd, &c, 1U, 0);\n}'
  canary R3 we_prog.c 'static int rogue_sizeof(int fd)\n{\n char c;\n return read(fd, &c, sizeof c);\n}'
  canary R1 we_prog.c 'static int rogue_recvmsg(int fd)\n{\n return recvmsg(fd, 0, 0);\n}'
  canary R1 we_prog.c 'static int rogue_pointer(void)\n{\n ssize_t (*f)(int, void *, size_t) = read;\n return f != 0;\n}'
  # R2: a loop line whose function only names EAGAIN, with no witness.
  cp "$WORK/allow.tsv" "$WORK/allow.loop"
  printf 'we_prog.c\trogue_loop\t1\tloop\t\n' >> "$WORK/allow.loop"
  canary R2 we_prog.c 'static int rogue_loop(int fd)\n{\n char b[4];\n if (errno == EAGAIN)\n  return 0;\n return read(fd, b, 4);\n}' "$WORK/allow.loop"
  cp "$WORK/allow.tsv" "$WORK/allow.nowit"
  printf 'we_prog.c\trogue_loop\t1\tloop\te_d_nb_clear_only\n' >> "$WORK/allow.nowit"
  canary R2 we_prog.c 'static int rogue_loop(int fd)\n{\n char b[4];\n return read(fd, b, 4);\n}\nstatic void e_d_nb_clear_only(int fd)\n{\n fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) & ~O_NONBLOCK);\n}' "$WORK/allow.nowit"
  # R2: a witness that only tests the flag, or names it in a directive.
  canary R2 we_prog.c 'static int rogue_loop(int fd)\n{\n char b[4];\n return read(fd, b, 4);\n}\nstatic void e_d_nb_clear_only(int fd)\n{\n int flags = fcntl(fd, F_GETFL);\n if (flags == O_NONBLOCK)\n  flags = 0;\n}' "$WORK/allow.nowit"
  canary R2 we_prog.c 'static int rogue_loop(int fd)\n{\n char b[4];\n return read(fd, b, 4);\n}\nstatic void e_d_nb_clear_only(int fd)\n{\n#ifdef O_NONBLOCK\n fd = 0;\n#endif\n}' "$WORK/allow.nowit"
  # R1: a read handed over as an argument.
  canary R1 we_prog.c 'static int rogue_pass(int fd)\n{\n return rogue_use(fd, read);\n}'
  # R4: a second caller of the line reader.
  canary R4 we_prog.c 'static void rogue_line(int fd)\n{\n char b[4];\n wpe_fd_read_line(fd, b, sizeof b, 10, 100L, 0);\n}'
  # R5: the owner without its parts.
  canary_cut R5 we_fdloop.c 'deadline_ms < 0'
  canary_cut R5 we_fdloop.c 'errno == EINTR'
  canary_cut R5 we_fdloop.c 'poll[(]&pfd'
  # R7: a close that keeps the number.
  canary R7 we_debug.c 'static void rogue_close(void)\n{\n close(wfildes[0]);\n}'
  canary R7 we_debug.c 'static void rogue_close_spaced(void)\n{\n close (wfildes [0]);\n}'
  # R6: a line of the allow file that matches nothing, and a count too high.
  cp "$WORK/allow.tsv" "$WORK/allow.stale"
  printf 'we_prog.c\tno_such_function_anywhere\t1\tloop\t\n' >> "$WORK/allow.stale"
  aggregate "$WORK/facts" "$WORK/allow.stale" "$WORK/stale.out"
  grep -q '^R6: stale allow line' "$WORK/stale.out" ||
    problem "canary R6: a stale allow line was not named"
  cp "$WORK/allow.tsv" "$WORK/allow.high"
  printf 'we_fdloop.c\tfd_line_byte\t9\towner\t\n' >> "$WORK/allow.high"
  aggregate "$WORK/facts" "$WORK/allow.high" "$WORK/high.out"
  grep -q '^R[16]:' "$WORK/high.out" ||
    problem "canary R6: a count above the function's own was not named"
  # The nm net reads a fortified twin and a 64 spelling as a read.
  printf '                 U __read_chk\n' > "$WORK/nm.fort"
  printf '                 U pread64\n' > "$WORK/nm.64"
  printf '                 U poll\n' > "$WORK/nm.none"
  [ "$(nm_read_names < "$WORK/nm.fort")" = read ] ||
    problem "canary net: __read_chk was not read as read"
  [ "$(nm_read_names < "$WORK/nm.64")" = pread ] ||
    problem "canary net: pread64 was not read as pread"
  [ -z "$(nm_read_names < "$WORK/nm.none")" ] ||
    problem "canary net: poll was read as a read"
  # A scanner with no tree under it is blind, and says so.
  : > "$WORK/blind.facts"
  aggregate "$WORK/blind.facts" "$WORK/allow.tsv" "$WORK/blind.out"
  grep -q 'the scan is blind' "$WORK/blind.out" ||
    problem "canary blind: an empty tree was not called blind"
  # A clean copy is quiet.
  if [ "$SELFTEST" = 1 ] && [ -s "$WORK/real.out" ]; then
    problem "the clean copy is not quiet:"
    cat "$WORK/real.out" >> "$WORK/problems"
  fi
fi

if [ -s "$WORK/problems" ]; then
  echo "check-fd-reads: FAIL"
  cat "$WORK/problems"
  exit $BAD
fi
echo "check-fd-reads: ok (7 rules, $CANARIES canaries)"
exit 0
