#!/bin/sh
# check-sh-idiom.sh -- the awk inside the check scripts is linear in the size
# of what it reads.
#
# The check scripts read whole C files in awk.  A scan that walks a file one
# character at a time through `substr(all, i, 1)`, or asks `length(all)` at
# every step, costs the size of the file for each step on an awk whose
# substr and length count characters, not bytes (gawk in a UTF-8 locale, the
# one-true-awk of FreeBSD 14 and OpenBSD 7.7): the check that took 7 s under
# gawk here ran past the 300 s deadline on two BSDs.  The idiom that stays
# linear on every awk: blank comments and literals one line at a time with
# the one blanker (tests/blank-c.awk, `blank_c`), and where a whole-file
# string cannot be avoided, `split(all, ch, "")` once, `n = length(all)` once,
# and index the array.
#
#   check-sh-idiom.sh [--srcdir DIR] [--selftest]
#
# Rule 2, over every tests/check-*.sh:
#  a. substr(V, e, 1) where V is a string the script builds up across lines
#     (a line of the form `V = V ...`): a character walk over a whole file.
#  b. X = substr(V, e) on the same V: a copy of the rest of the file for
#     every step of a scan.
#  c. length( inside the condition of a for or while: the length is taken
#     again at every step.  Take it once, before the loop.
#  d. a test of the characters of a comment start ("/*" after == or in an
#     index( call): a comment blanker of the script's own.  The blanker is
#     blank_c of tests/blank-c.awk; a script reads it into BLANK_C.
# A line that carries `# linear:` and a reason (the string is one line, or
# one statement, and short) is not named.
#
# Rule 1, over every tests/*.sh and tests/*/*.sh except tests/workdir.sh
# (heredoc bodies are read as text): a script makes its work folder with
# work_dir from tests/workdir.sh and sets no trap of its own.  Named:
#  t. a line with the word trap (then trap, do trap, eval "trap, command
#     trap, a trap after ; or &&, a later EXIT trap that would replace the
#     owner's);
#  m. a mktemp that does not make its folder under "$WORK/";
#  s. work_dir after ( or $( or a backquote: the folder would be removed
#     when that subshell ends.
# A line that carries `# workdir:` and a reason (a test child that must
# ignore TERM) is not named.
#
# The unit row of rule 1 runs a child that sources the owner, under each of
# dash, bash --posix and busybox sh found, sends it TERM and then HUP, and
# requires exit 143 (129), the folder gone, no work done after the signal,
# and the folder still there after a $( ) and a pipeline.  Two mutant
# owners are run at the start of every run and must fail it: the one-line
# trap (ends the script never) and an EXIT-only trap (leaves the folder on
# dash and busybox; with no such shell that canary says SKIP).
#
# Rule 3, over every tests/*.sh, tests/*/*.sh, contrib/*.sh, contrib/*/*.sh and
# the *.sh of the top folder: a parameter expansion that strips a pattern
# (${V%P}, ${V%%P}, ${V#P}, ${V##P}) has no character in P that a shell reads
# as pattern syntax beyond the plain glob: a | (alternation in the ksh of
# OpenBSD, where ${pair%%|*} gives nothing and ${pair#*|} gives the whole
# pair; measured there, a | inside a bracket expression [|] is read the same
# way), or @( +( !( ?( (ksh extended patterns).  A | that is quoted ("|" or
# '|') or escaped (\|) is not named: the same ksh strips it right.  Split on
# a character no shell reads as syntax (a colon, a newline), or with IFS.
#
# Rule 4, over the same files: grep and sed take a basic regular expression
# unless the command says -E (sed also -r, grep also -F or -P), and \| \+ \?
# are GNU extensions of it.  The grep of OpenBSD takes \| as a literal
# bar and never matches the alternative, so a scan built on it is blind
# there with no error.  Named: a grep or sed word whose options carry none of
# those letters and whose command (up to an unquoted | ; & or a closing
# parenthesis) holds \| \+ or \?.  An awk regular expression is not read: awk
# takes \| as a literal on every system.  A command split over lines is read
# per line, so its pattern line is not tied to its options: write the pattern
# on the line of the command.
#
# Rule 5, over the same files: a case inside $( ) has its patterns in the
# POSIX form (pattern) with the leading parenthesis.  The ksh of OpenBSD counts
# parentheses inside a substitution, so the ) of a bare pattern ends it and
# the script stops with a syntax error at the following ;;.  A case that
# follows a closed $( ) on the line, or whose subject is a $( ), is not
# named.  A case split over lines inside $( ) is read per line.
#
# A line that carries `# portable:` and a reason (the text is an example, or
# the system it runs on is known) is not named by rules 3, 4 and 5.
#
# Rule 6, over the command text the tests run: every tests/*.sh,
# tests/*/*.sh, the C and Python files of tests/ (what their string
# literals hold), tests/stubs/*/*, contrib/bsd-test/*.sh and Makefile.am.
# A command that carries an option only GNU has fails on FreeBSD, NetBSD,
# OpenBSD or macOS and passes on Linux (head -c: the head of OpenBSD has no
# -c, and a test read its usage text).  The one table of such options, with
# the replacement and the measurement behind each row, is
# tests/gnu-tool-options.table.  Only a word that starts a command is read
# (first, after | ; & ) $( then do else, a VAR=value, sh -c, find -exec, or
# in a command that starts with xargs, sudo, env, time ...), so prose and
# another tool's subcommand (git rm, pip install) are not named.  A command
# split over lines is read per line.  A site that only runs on Linux
# carries `# gnu-ok: <reason>` (in C `/* gnu-ok: <reason> */`) on its line
# or alone on the line above, with a reason of two words at least; a marker
# above a line that ends in a backslash covers the lines it continues, and
# above a Makefile target (its recipe is not on that line) covers the whole
# recipe.  A marker without a reason is named.  This file is not read: it holds the
# offenders of its canaries as text.
#
# Canaries (--selftest, and at the start of every run): an offender per
# clause, on one line, and the same line with the marker and with the
# linear idiom; a scanner that does not name every offender, or names a
# clean line, fails the script as blind.  The offenders of rules 1, 3 and 4
# are built from pieces so that this file does not name itself.  The
# offenders of rule 6 are the examples of the table, planted in a shell
# file, a C file, a Python file (a list, a string and a triple-quoted
# stand-in script) and a Makefile.am; the clean lines, the comments, the
# code outside the literals and the marker forms are planted beside them,
# and the set of lines named must be the set expected.
#
# Exit: 0 clean, 1 offenders or a blind scanner.

SRCDIR=${srcdir:-.}
SELFTEST=0
while [ $# -gt 0 ]; do
  case $1 in
    --srcdir) shift; SRCDIR=$1 ;;
    --selftest) SELFTEST=1 ;;
    *) echo "check-sh-idiom: unknown argument $1" >&2; exit 1 ;;
  esac
  shift
done

. "$(dirname "$0")/workdir.sh"
work_dir sh-idiom 1

# scan FILE... - "file:line: clause: text" for each line of rule 2.
scan() {
  for f in "$@"; do
    awk -v file="$f" '
      function code_of(s) {
        sub(/^[ \t]+/, "", s)
        return s
      }
      function note_builder(line,   rest, name) {
        rest = line
        while (match(rest, /[A-Za-z_][A-Za-z0-9_]*[ \t]=[ \t][A-Za-z_][A-Za-z0-9_]*/)) {
          name = substr(rest, RSTART, RLENGTH)
          split(name, parts, /[ \t]=[ \t]/)
          if (parts[1] == parts[2]) built[parts[1]] = 1
          rest = substr(rest, RSTART + RLENGTH)
        }
      }
      FNR == NR { note_builder($0); next }
      {
        text = code_of($0)
        if (text ~ /^#/ || $0 ~ /#[ \t]*linear:/) next
        for (v in built) {
          if ($0 ~ ("substr\\([ \t]*" v "[ \t]*,[^,]*,[ \t]*1[ \t]*\\)"))
            print file ":" FNR ": a. character walk over " v ": " text
          else if ($0 ~ ("=[ \t]*substr\\([ \t]*" v "[ \t]*,[^,)]*\\)"))
            print file ":" FNR ": b. copy of the rest of " v ": " text
        }
        if ($0 ~ /(while|for)[ \t]*\(.*length\(/)
          print file ":" FNR ": c. length( in a loop condition: " text
        if ($0 ~ /(==|index\([^)]*,)[ \t]*"\/\*"/)
          print file ":" FNR ": d. a comment blanker of its own, use blank_c of tests/blank-c.awk: " text
      }' "$f" "$f"
  done
}

# canary NAME CODE EXPECT - CODE is a line of awk inside a script that builds
# V by appending; EXPECT is the clause letter the scan must name, or "none".
canary() {
  printf '%s\n' '    { all = all $0 " " }' "$2" > "$WORK/plant.sh"
  got=$(scan "$WORK/plant.sh")
  if [ "$3" = none ]; then
    [ -z "$got" ] || { echo "canary $1: a clean line was named: $got"; return 1; }
    return 0
  fi
  case $got in
    *": $3. "*) return 0 ;;
  esac
  echo "canary $1: the offender was not named (wanted clause $3, got: $got)"
  return 1
}

# scan_workdir FILE... - "file:line: clause: text" for each line of rule 1.
# Comment lines and lines with the marker `# workdir: <reason>` are not read.
scan_workdir() {
  for f in "$@"; do
    awk -v file="$f" '
      {
        text = $0
        sub(/^[ \t]+/, "", text)
        if (text ~ /^#/) next
        if ($0 ~ /#[ \t]*workdir:[ \t]*[^ \t]/) next
        if ($0 ~ /(^|[^A-Za-z0-9_.-])trap([ \t]|$)/)
          print file ":" FNR ": t. a signal handler of its own, use work_dir: " text
        if ($0 ~ /mk[t]emp/ && $0 !~ /"\$WORK\//)
          print file ":" FNR ": m. a work folder made outside work_dir: " text
        if ($0 ~ /[(`][ \t]*work_dir([ \t]|$)/)
          print file ":" FNR ": s. work_dir inside a subshell: " text
      }' "$f"
  done
}

# canary1 NAME CODE EXPECT - CODE is one line of shell; EXPECT is the clause
# letter scan_workdir must name, or "none".
canary1() {
  printf '%s\n' "$2" > "$WORK/plant1.sh"
  got=$(scan_workdir "$WORK/plant1.sh")
  if [ "$3" = none ]; then
    [ -z "$got" ] || { echo "canary $1: a clean line was named: $got"; return 1; }
    return 0
  fi
  case $got in
    *": $3. "*) return 0 ;;
  esac
  echo "canary $1: the offender was not named (wanted clause $3, got: $got)"
  return 1
}

# scan_portable FILE... - "file:line: clause: text" for each line of rules 3
# and 4.  Comment lines and lines with the marker `# portable: <reason>` are
# not read.  Every loop is over one line, so the cost is linear in the file.
scan_portable() {
  for f in "$@"; do
    awk -v file="$f" '
      # The pattern of a strip expansion that starts at character i of the
      # line, as the shell reads it: what is quoted, escaped or inside a
      # bracket expression is dropped, so what is left is what is pattern
      # syntax.  It ends at the closing brace of the expansion.
      function pattern_chars(i,   out, c, depth, q) {
        out = ""; depth = 0
        while (i <= n) {
          c = ch[i]
          if (c == "\\") { i += 2; continue }
          if (c == "\047" || c == "\"") {
            q = c; i++
            while (i <= n && ch[i] != q) {
              if (q == "\"" && ch[i] == "\\") i++
              i++
            }
            i++
            continue
          }
          if (c == "$" && ch[i + 1] == "{") { depth++; i += 2; continue }
          if (c == "}") {
            if (depth == 0) break
            depth--; i++
            continue
          }
          out = out c; i++
        }
        return out
      }
      function pattern_hazards(   s, off, at, pat) {
        s = $0; off = 0
        while (match(s, /\$\{[A-Za-z0-9_]+(%%|%|##|#)/)) {
          at = off + RSTART + RLENGTH
          pat = pattern_chars(at)
          if (pat ~ /[|]/ || pat ~ /[@+!?][(]/)
            print file ":" FNR ": 3. a | or an extended pattern in a strip expansion (ksh reads it as syntax): " text
          off = at - 1
          s = substr($0, at)
        }
      }
      # The text of the command whose words start at character i: up to an
      # unquoted | ; & or ) or the end of the line.
      function command_text(i,   out, c, q) {
        out = ""
        while (i <= n) {
          c = ch[i]
          if (c == "\\") { out = out c ch[i + 1]; i += 2; continue }
          if (c == "\047" || c == "\"") {
            q = c; out = out c; i++
            while (i <= n && ch[i] != q) {
              if (q == "\"" && ch[i] == "\\") { out = out ch[i]; i++ }
              out = out ch[i]; i++
            }
            out = out q; i++
            continue
          }
          if (c == "|" || c == ";" || c == "&" || c == ")") break
          out = out c; i++
        }
        return out
      }
      # 1 when an option of the command makes its expression extended or
      # literal: -E -F -P (grep), -E -r (sed), and their long names.
      function says_extended(word, cmd,   nt, tk, k) {
        nt = split(cmd, tk, /[ \t]+/)
        for (k = 1; k <= nt; k++) {
          if (tk[k] ~ /^--(extended-regexp|regexp-extended|fixed-strings|perl-regexp)$/) return 1
          if (word == "grep" && tk[k] ~ /^-[A-Za-z]*[EFP][A-Za-z]*$/) return 1
          if (word == "sed" && tk[k] ~ /^-[A-Za-z]*[Er][A-Za-z]*$/) return 1
        }
        return 0
      }
      function gnu_bre(   s, off, w, at, cmd) {
        s = $0; off = 0
        while (match(s, /(^|[^A-Za-z0-9_.\/-])(grep|sed)([ \t]|$)/)) {
          w = substr(s, RSTART, RLENGTH)
          sub(/^[^gs]*/, "", w)
          sub(/[ \t]+$/, "", w)
          at = off + RSTART + RLENGTH
          cmd = command_text(at)
          if (cmd ~ /\\[|+?]/ && !says_extended(w, cmd))
            print file ":" FNR ": 4. a GNU \\| \\+ or \\? in a basic expression (write -E, or the plain pattern): " text
          off = at - 1
          s = substr($0, at)
        }
      }
      # 1 when the text of a $( ) before position upto already closes it: a
      # ) with no ( before it.
      function subst_closed_before(inner, upto,   pc, m, k, d) {
        m = split(substr(inner, 1, upto - 1), pc, "")
        d = 0
        for (k = 1; k <= m; k++) {
          if (pc[k] == "(") d++
          else if (pc[k] == ")") { d--; if (d < 0) return 1 }
        }
        return 0
      }
      # 1 when a case pattern (the first, or one after a ;;) of this text has
      # no leading ( : the word after in, or after ;; , starts with anything
      # but ( and is not esac.
      function bare_case_pattern(inner,   t, w) {
        if (!match(inner, /(^|[^A-Za-z0-9_])case[ \t][^;]*[ \t]in[ \t]*/)) return 0
        t = substr(inner, RSTART + RLENGTH)
        if (t !~ /^\(/ && t !~ /^esac/ && t != "") return 1
        while (match(t, /;;[ \t]*/)) {
          t = substr(t, RSTART + RLENGTH)
          if (t !~ /^\(/ && t !~ /^esac/ && t != "") return 1
        }
        return 0
      }
      # Rule 5: a case inside $( ) whose pattern has no leading ( : the ksh of
      # OpenBSD counts parentheses and ends the substitution at the ) of the pattern.
      function case_in_subst(   s, at, inner) {
        s = $0
        while ((at = index(s, "$(")) > 0) {
          inner = substr(s, at + 2)
          if (match(inner, /(^|[^A-Za-z0-9_])case[ \t]/) && !subst_closed_before(inner, RSTART) && bare_case_pattern(inner))
            print file ":" FNR ": 5. a case pattern without its leading ( inside $( ) (the ksh of OpenBSD ends the substitution at its ) ): " text
          s = inner
        }
      }
      {
        text = $0
        sub(/^[ \t]+/, "", text)
        if (text ~ /^#/) next
        if ($0 ~ /#[ \t]*portable:[ \t]*[^ \t]/) next
        n = split($0, ch, "")
        pattern_hazards()
        gnu_bre()
        case_in_subst()
      }' "$f"
  done
}

# canary_portable NAME CODE EXPECT - CODE is one line of shell; EXPECT is the
# rule (3 or 4) scan_portable must name, or "none".
canary_portable() {
  printf '%s\n' "$2" > "$WORK/plant3.sh"
  got=$(scan_portable "$WORK/plant3.sh")
  if [ "$3" = none ]; then
    [ -z "$got" ] || { echo "canary $1: a clean line was named: $got"; return 1; }
    return 0
  fi
  case $got in
    *": $3. "*) return 0 ;;
  esac
  echo "canary $1: the offender was not named (wanted rule $3, got: $got)"
  return 1
}

# scan_gnu TABLE FILE... - "file:line: 6. utility: text [replacement]" for
# each line of rule 6.  TABLE is tests/gnu-tool-options.table.  A file of C
# or Python is read for what its string literals hold (a Python file also
# for the body of a triple-quoted string, where the tests write stand-in
# scripts); any other file is read whole.  Comment lines are not read.  The
# command text of a utility is its words up to the first | ; or &.
scan_gnu() {
  g_table=$1
  shift
  awk -v table="$g_table" '
    # kind_of PATH - c, py, or sh (every other file, read whole).
    function kind_of(path) {
      if (path ~ /\.[ch]$/) return "c"
      if (path ~ /\.py$/) return "py"
      return "sh"
    }
    # excused LINE - 1 when the line carries gnu-ok and a reason of two words.
    function excused(s) {
      return s ~ /gnu-ok:[ \t]*[^ \t*\/][^ \t*\/]*[ \t]+[^ \t*\/]/
    }
    # literals S - the text of the string literals of one line of C or
    # Python, each preceded by a blank.  A comment ends the line.
    function literals(s,   n, ch, i, c, q, out) {
      n = split(s, ch, "")
      out = ""
      q = ""
      for (i = 1; i <= n; i++) {
        c = ch[i]
        if (q == "") {
          if (c == "\042" || c == "\047") { q = c; out = out " " }
          else if (kind == "py" && c == "#") break
          else if (kind == "c" && c == "/" && (ch[i + 1] == "/" || ch[i + 1] == "*")) break
        } else if (c == "\\") {
          if (ch[i + 1] ~ /[ntr]/) out = out " "
          else out = out c ch[i + 1]
          i++
        } else if (c == q) q = ""
        else out = out c
      }
      return out
    }
    # body S - what one line of the file says as command text.  A Python
    # line that opens or closes a triple-quoted string changes in_triple.
    function body(s,   pd, ps, p, before, after, q2) {
      if (kind == "sh") return s
      if (kind == "c") return literals(s)
      if (in_triple) {
        p = index(s, tq)
        if (p == 0) return s
        in_triple = 0
        return substr(s, 1, p - 1) " " literals(substr(s, p + 3))
      }
      pd = index(s, "\042\042\042")
      ps = index(s, "\047\047\047")
      if (pd == 0 || (ps > 0 && ps < pd)) { p = ps; tq = "\047\047\047" }
      else { p = pd; tq = "\042\042\042" }
      if (p == 0) return literals(s)
      before = substr(s, 1, p - 1)
      after = substr(s, p + 3)
      q2 = index(after, tq)
      if (q2 == 0) {
        in_triple = 1
        return literals(before) " " after
      }
      return literals(before) " " substr(after, 1, q2 - 1) " " literals(substr(after, q2 + 3))
    }
    # starts_command TK I - 1 when word I of TK starts a command: it is the
    # first word, or follows a | (; & ) end a command too), a keyword, an
    # assignment, a $( , the -c of a shell, a -exec, a duration, or only
    # options, numbers and assignments stand between it and a wrapper such
    # as xargs or sudo.  Words that follow the own words of another command
    # (git rm, pip install, make install, sudo apt-get install) or prose do
    # not start one.
    function starts_command(tk, i,   p, j) {
      p = (i > 1) ? tk[i - 1] : ""
      if (p == "" || p == "|") return 1
      if (p ~ /^(then|do|else|elif|if|while|until|!|-exec|-execdir|-ok)$/) return 1
      if (p ~ /\$$/ || p ~ /^[A-Za-z_][A-Za-z0-9_]*=/) return 1
      if (p ~ /^-[A-Za-z]*c$/ || p ~ /^[0-9.]+[smhd]?$/) return 1
      j = i - 1
      while (j >= 1 && (tk[j] ~ /^-/ || tk[j] ~ /^[0-9.]+[smhd]?$/ || tk[j] ~ /^[A-Za-z_][A-Za-z0-9_]*=/)) j--
      return (j >= 1 && tk[j] ~ /^(xargs|sudo|env|nohup|nice|time|command|exec|stdbuf|taskset)$/)
    }
    # scan_commands T SHOWN - name each use of a utility of the table in the
    # command text T whose words match the ERE of a row.
    function scan_commands(t, shown,   nt, tk, i, j, u, cmd, r, k) {
      gsub(/[)|;&]+/, " | ", t)
      gsub(/[][({},@`\042\047]/, " ", t)
      nt = split(t, tk)
      for (i = 1; i <= nt; i++) {
        u = tk[i]
        sub(/^.*\//, "", u)
        if (!(u in nrows) || !starts_command(tk, i)) continue
        cmd = ""
        for (j = i + 1; j <= nt && tk[j] != "|"; j++) cmd = cmd " " tk[j]
        if (cmd == "") cmd = " "
        for (k = 1; k <= nrows[u]; k++) {
          r = rowof[u, k]
          if (cmd ~ row_re[r])
            print FILENAME ":" FNR ": 6. " u ": " shown " [" row_fix[r] "]"
        }
      }
    }
    BEGIN {
      nr = 0
      while ((getline row < table) > 0) {
        if (row ~ /^[ \t]*(#|$)/) continue
        nf = split(row, fld, " ## ")
        if (nf != 5) {
          print table ": 6. a row without its five fields: " row
          continue
        }
        nu = split(fld[1], us, ",")
        for (k = 1; k <= nu; k++) {
          nr++
          nrows[us[k]]++
          rowof[us[k], nrows[us[k]]] = nr
          row_re[nr] = fld[2]
          row_fix[nr] = fld[4]
        }
      }
      close(table)
      if (nr == 0) print table ": 6. no row read, the scan would be blind"
    }
    FNR == 1 { kind = kind_of(FILENAME); in_triple = 0; excuse_next = 0; excuse_recipe = 0 }
    {
      text = $0
      sub(/^[ \t]+/, "", text)
      if ($0 ~ /gnu-ok:/ && !excused($0))
        print FILENAME ":" FNR ": 6. a gnu-ok marker needs a reason of two words: " text
      if (kind == "c") comment = (text ~ /^(\/\/|\/\*)/ || text ~ /^\*([ \t\/]|$)/)
      else comment = (text ~ /^#/)
      if (comment) {
        if (excused($0)) excuse_next = 1
        next
      }
      in_recipe = (excuse_recipe && ($0 ~ /^\t/ || text == ""))
      if (!in_recipe) excuse_recipe = 0
      marked = (excused($0) || excuse_next)
      skip = (marked || in_recipe)
      excuse_next = (marked && $0 ~ /\\[ \t]*$/)
      if (marked && text ~ /^[A-Za-z0-9_.%\/-]+[ \t]*:([^=]|$)/) excuse_recipe = 1
      shown = body($0)
      if (skip) next
      scan_commands(shown, text)
    }' "$@"
}

# gnu_plant TABLE DIR - write in DIR the files plant.sh, plant.c, plant.py
# and plant.am, and the manifest of the lines scan_gnu must name.  Every
# example of the table, for every utility of its row, is planted in each
# kind of file: alone, after a pipe, inside $( ), in a string literal, in a
# list of literals, in a triple-quoted stand-in script, in a Makefile.am
# recipe.  Beside them go the lines that must stay unnamed (the commands the
# replacements write, comments, code outside the literals, the marker on the
# line and on the line above) and the lines with a marker that has no
# reason, which must be named.
gnu_plant() {
  awk -v table="$1" -v dir="$2" '
    function put_sh(s, hit) { print s > sh; n_sh++; if (hit) print sh ":" n_sh > man }
    function put_c(s, hit) { print s > cf; n_c++; if (hit) print cf ":" n_c > man }
    function put_py(s, hit) { print s > py; n_py++; if (hit) print py ":" n_py > man }
    function put_am(s, hit) { print s > am; n_am++; if (hit) print am ":" n_am > man }
    # words E - the words of E as a list of literals: "a", "b".
    function words(e,   n, w, i, out) {
      n = split(e, w)
      out = ""
      for (i = 1; i <= n; i++) out = out (i > 1 ? ", " : "") "\042" w[i] "\042"
      return out
    }
    # plant_hits E - E must be named in every form.
    function plant_hits(e) {
      put_sh(e, 1)
      put_sh("echo x | " e, 1)
      put_sh("r=$(" e ")", 1)
      put_sh("echo x | xargs -0 -r " e, 1)
      put_sh("sh -c \042" e "\042", 1)
      put_sh("find . -exec " e " {} +", 1)
      put_c("system(\042" e "\042);", 1)
      put_c("char *av[] = {" words(e) "};", 1)
      put_c("run(\042echo x | " e "\\n\042);", 1)
      put_py("subprocess.run(\042" e "\042, shell=True)", 1)
      put_py("subprocess.run([" words(e) "])", 1)
      put_py("s = \042\042\042", 0)
      put_py(e, 1)
      put_py("\042\042\042", 0)
      put_py("t = \042\042\042" e "\042\042\042", 1)
      put_am("\t@" e, 1)
      put_am("\t$(AM_V_GEN)echo x && " e, 1)
    }
    # plant_clean - lines that must stay unnamed.
    function plant_clean(   n, cl, i) {
      n = split("head -n 5 f|tail -c 5 f|tail -c +5 f|sed -i.bak s/a/b/ f|sed -n 1p f|grep -o x f|grep -E x f|readlink -f f|dd if=a of=b bs=1 count=5|getconf NPROCESSORS_ONLN|sort -u f|find . -maxdepth 1 -name x|cp -p a b|ls -ld f|date +%s|date -u +%s|stat -f %z f|xargs -0 echo|tar -cf t.tar f|echo -e a|x=headc|ps -o etime= -p 1|sleep 0.2|sleep 5|seq 3|sed -r s/a/b/ f|grep -q x f|git rm --cached x|pip install --quiet x|echo see head -c 5 f", cl, "|")
      for (i = 1; i <= n; i++) {
        put_sh(cl[i], 0)
        put_c("puts(\042" cl[i] "\042);", 0)
        put_py("subprocess.run(\042" cl[i] "\042)", 0)
        put_am("\t@" cl[i], 0)
      }
      put_sh("head -n 5 f | tail -c 3", 0)
      put_sh("# head -c 5 f", 0)
      put_sh("# nproc", 0)
      put_c("int n = head -c;", 0)
      put_c("n = nproc;", 0)
      put_c("/* head -c 5 f */", 0)
      put_c("// nproc", 0)
      put_c(" * head -c 5 f", 0)
      put_py("x = head - c", 0)
      put_py("nproc = 3", 0)
      put_py("# nproc", 0)
      put_py("subprocess.run([\042head\042, \042-n\042, \0425\042, \042f\042])", 0)
      put_am("# head -c 5 f", 0)
    }
    # plant_markers E - the marker forms around the example E.
    function plant_markers(e) {
      put_sh(e "  # gnu-ok: runs on Linux hosts only", 0)
      put_sh("# gnu-ok: runs on Linux hosts only", 0)
      put_sh(e, 0)
      put_sh(e, 1)
      put_sh(e "  # gnu-ok:", 1)
      put_sh(e "  # gnu-ok: x", 1)
      put_sh("# gnu-ok: x", 1)
      put_sh(e, 1)
      put_sh("# gnu-ok: runs on Linux hosts only", 0)
      put_sh(e " \\", 0)
      put_sh("  more args", 0)
      put_sh(e, 1)
      put_c("system(\042" e "\042); /* gnu-ok: runs on Linux hosts only */", 0)
      put_c("// gnu-ok: runs on Linux hosts only", 0)
      put_c("system(\042" e "\042);", 0)
      put_c("system(\042" e "\042);", 1)
      put_c("system(\042" e "\042); /* gnu-ok: */", 1)
      put_c("system(\042" e "\042); /* gnu-ok: x */", 1)
      put_c("/* gnu-ok: x */", 1)
      put_c("system(\042" e "\042);", 1)
      put_py("subprocess.run(\042" e "\042)  # gnu-ok: runs on Linux hosts only", 0)
      put_py("# gnu-ok: runs on Linux hosts only", 0)
      put_py("subprocess.run(\042" e "\042)", 0)
      put_py("subprocess.run(\042" e "\042)", 1)
      put_py("subprocess.run(\042" e "\042)  # gnu-ok:", 1)
      put_py("subprocess.run(\042" e "\042)  # gnu-ok: x", 1)
      put_am("\t@" e "  # gnu-ok: runs on Linux hosts only", 0)
      put_am("\t@" e "  # gnu-ok:", 1)
      put_am("# gnu-ok: runs on Linux hosts only", 0)
      put_am("excused-target:", 0)
      put_am("\t@" e, 0)
      put_am("\t@" e " \\", 0)
      put_am("\t  more", 0)
      put_am("", 0)
      put_am("next-target:", 0)
      put_am("\t@" e, 1)
    }
    BEGIN {
      sh = dir "/plant.sh"; cf = dir "/plant.c"; py = dir "/plant.py"
      am = dir "/plant.am"; man = dir "/manifest"
      while ((getline row < table) > 0) {
        if (row ~ /^[ \t]*(#|$)/) continue
        if (split(row, fld, " ## ") != 5) continue
        nu = split(fld[1], us, ",")
        for (k = 1; k <= nu; k++) {
          ex = fld[3]
          gsub(/%U/, us[k], ex)
          plant_hits(ex)
          if (first == "") first = ex
        }
      }
      plant_clean()
      plant_markers(first)
    }'
}

# gnu_canaries TABLE - plant the offenders (gnu_plant) and require that
# scan_gnu names exactly the lines of the manifest: a line expected and not
# named is a blind spot, a line named and not expected is a false alarm.
# Status 0 when they agree; the differences are printed.
gnu_canaries() {
  gc_dir=$WORK/gnu
  mkdir "$gc_dir" || return 1
  gnu_plant "$1" "$gc_dir"
  if [ ! -s "$gc_dir/manifest" ]; then
    echo "canary gnu: the table $1 planted nothing"
    return 1
  fi
  scan_gnu "$1" "$gc_dir/plant.sh" "$gc_dir/plant.c" "$gc_dir/plant.py" "$gc_dir/plant.am" > "$gc_dir/named"
  awk -F: '{ print $1 ":" $2 }' "$gc_dir/named" | sort -u > "$gc_dir/found"
  sort -u "$gc_dir/manifest" > "$gc_dir/expected"
  gc_bad=0
  for gc_key in $(comm -23 "$gc_dir/expected" "$gc_dir/found"); do
    gc_text=$(awk -v n="${gc_key##*:}" 'NR == n' "${gc_key%:*}")
    printf '%s\n' "canary gnu: not named: ${gc_key##*/}: $gc_text"
    gc_bad=1
  done
  for gc_key in $(comm -13 "$gc_dir/expected" "$gc_dir/found"); do
    gc_text=$(awk -v n="${gc_key##*:}" 'NR == n' "${gc_key%:*}")
    printf '%s\n' "canary gnu: a clean or excused line was named: ${gc_key##*/}: $gc_text"
    gc_bad=1
  done
  return $gc_bad
}

# The words of the offenders are cut in two so this file does not hold them.
TR=tr
MK=mk
WK=w
GR=gr
EP=ep
SD=s
ED=ed
CS=cas
CE=e
PC='%%'
PC1='%'
HS='#'
BAR='|'
TAB=$(printf '\t')

# unit_write_child FILE - the child of the unit row.  It takes the owner's
# path as $1 and an output folder as $2, makes its folder, runs a $( ) and a
# pipeline (an inherited EXIT trap in a subshell would remove the folder
# there), says the folder is still there, then works for about four seconds
# in a wait a signal can break, and says it ran on if it gets that far.
unit_write_child() {
  {
    printf '%s\n' '. "$1"' 'work_dir unit' 'echo "$WORK" > "$2/folder"'
    printf '%s\n' 'x=$(echo a); echo b | cat > /dev/null'
    printf '%s\n' 'if [ -d "$WORK" ]; then : > "$2/alive"; fi'
    printf '%s\n' 'i=0' 'while [ $i -lt 4 ]; do' '  sleep 1 & wait $!' '  i=$((i + 1))' 'done'
    printf '%s\n' ': > "$2/ran-on"'
  } > "$1"
}

# unit_wait_for FILE - wait up to ten seconds for FILE to exist.
unit_wait_for() {
  w=0
  while [ ! -e "$1" ] && [ $w -lt 50 ]; do
    sleep 0.2 2> /dev/null || sleep 1
    w=$((w + 1))
  done
  [ -e "$1" ]
}

# unit_run SHELL OWNER SIGNAL - run the child under SHELL (words) with OWNER
# sourced, send SIGNAL (TERM or HUP) to its exact PID once it has made and
# used its folder, and check: exit 143 or 129, the folder gone, no work after
# the signal, the folder there after the $( ) and the pipeline.  Status 0
# when all hold; UNIT_WHY says what failed.
unit_run() {
  u_out=$(mktemp -d "$WORK/unit.XXXXXX") || { UNIT_WHY="no folder"; return 1; }
  mkdir "$u_out/tmp"
  unit_write_child "$u_out/child.sh"
  # $1 is split on purpose: "bash --posix" is two words.
  # shellcheck disable=SC2086
  TMPDIR=$u_out/tmp $1 "$u_out/child.sh" "$2" "$u_out" > /dev/null 2>&1 < /dev/null &
  u_pid=$!
  case $3 in
    TERM) u_want=143 ;;
    *) u_want=129 ;;
  esac
  if ! unit_wait_for "$u_out/folder"; then
    kill "$u_pid" 2> /dev/null
    wait "$u_pid" 2> /dev/null
    UNIT_WHY="the child did not make its folder"
    return 1
  fi
  unit_wait_for "$u_out/alive" || :
  kill -"$3" "$u_pid"
  wait "$u_pid" 2> /dev/null
  u_rc=$?
  u_folder=$(cat "$u_out/folder")
  UNIT_WHY=
  if [ ! -e "$u_out/alive" ]; then
    UNIT_WHY="the folder was gone after a \$( ) and a pipeline"
  elif [ $u_rc -ne $u_want ]; then
    UNIT_WHY="exit status $u_rc, wanted $u_want"
  elif [ -d "$u_folder" ]; then
    UNIT_WHY="the folder was left behind"
  elif [ -e "$u_out/ran-on" ]; then
    UNIT_WHY="the script ran on after the signal"
  fi
  [ -z "$UNIT_WHY" ]
}

# hup_ignored - return 0 when SIGHUP is ignored in this process, 1 otherwise.
# POSIX: a shell cannot trap a signal ignored at entry.  The portable probe
# runs a child that sends HUP to itself; if it survives, HUP was ignored.
hup_ignored() {
  # The child kills its own PID with HUP.  If HUP is ignored, the echo runs
  # and we see "alive".  If HUP is not ignored, the child dies and we see nothing.
  sh -c 'kill -HUP $$; echo alive' 2>/dev/null | grep -q alive
}

# unit_shell_words NAME - the words that run shell NAME, or nothing when it
# is not installed.
unit_shell_words() {
  command -v "$1" > /dev/null 2>&1 || return 0
  case $1 in
    bash) echo "bash --posix" ;;
    busybox) echo "busybox sh" ;;
    *) echo "$1" ;;
  esac
}

# unit_second_call SHELL OWNER - a second work_dir is refused before it makes
# a folder: exit 7 (the STATUS given), nothing after it runs, nothing left.
unit_second_call() {
  u2=$(mktemp -d "$WORK/unit2.XXXXXX") || return 1
  mkdir "$u2/tmp"
  printf '%s\n' '. "$1"' 'work_dir one' 'work_dir two 7' ': > "$2/went-on"' > "$u2/child.sh"
  # shellcheck disable=SC2086
  TMPDIR=$u2/tmp $1 "$u2/child.sh" "$2" "$u2" > /dev/null 2>&1 < /dev/null
  u2_rc=$?
  [ $u2_rc -eq 7 ] && [ ! -e "$u2/went-on" ] && [ -z "$(ls "$u2/tmp")" ]
}

# unit_base SHELL OWNER - WORK_BASE decides where the folder is made.
unit_base() {
  u3=$(mktemp -d "$WORK/unit3.XXXXXX") || return 1
  mkdir "$u3/base"
  printf '%s\n' '. "$1"' "WORK_BASE=\$2/base" 'work_dir x' 'echo "$WORK" > "$2/where"' > "$u3/child.sh"
  # shellcheck disable=SC2086
  $1 "$u3/child.sh" "$2" "$u3" > /dev/null 2>&1 < /dev/null
  case $(cat "$u3/where" 2> /dev/null) in
    "$u3/base/x."?*) return 0 ;;
  esac
  return 1
}

# unit_mutant NAME BODY - write the mutant owner NAME with the given trap
# line(s) in work_dir; the folder is made as in the owner.
unit_mutant() {
  {
    printf '%s\n' 'work_dir() {'
    printf '%s\n' '  WORK=$('"$MK"'temp -d "${TMPDIR:-/tmp}/$1.XXXXXX") || exit 2'
    printf '%s\n' "$2"
    printf '%s\n' '}'
  } > "$WORK/mutant-$1.sh"
}

unit_blind=0
unit_shells=
for name in dash bash busybox; do
  unit_shells="$unit_shells$(unit_shell_words $name)|"
done
OWNER_LIB=$SRCDIR/tests/workdir.sh
if [ ! -f "$OWNER_LIB" ]; then
  echo "check-sh-idiom: $OWNER_LIB is missing"
  unit_blind=1
fi
# The owner, under every shell found, for TERM and HUP.
if [ $unit_blind -eq 0 ]; then
  oldifs=$IFS
  IFS='|'
  for words in $unit_shells; do
    IFS=$oldifs
    [ -n "$words" ] || continue
    if ! unit_run "$words" "$OWNER_LIB" TERM; then
      echo "unit: tests/workdir.sh under $words, TERM: $UNIT_WHY"
      unit_blind=1
    fi
    if hup_ignored; then
      echo "skip: HUP rows, SIGHUP is ignored in this run (started under nohup?)"
    else
      if ! unit_run "$words" "$OWNER_LIB" HUP; then
        echo "unit: tests/workdir.sh under $words, HUP: $UNIT_WHY"
        unit_blind=1
      fi
    fi
    unit_second_call "$words" "$OWNER_LIB" || { echo "unit: $words: a second work_dir is not refused before it makes a folder"; unit_blind=1; }
    unit_base "$words" "$OWNER_LIB" || { echo "unit: $words: WORK_BASE is not where the folder is made"; unit_blind=1; }
    IFS='|'
    first_shell=${first_shell:-$words}
  done
  IFS=$oldifs
fi
# The canaries: the one-line trap never ends the script; an EXIT-only trap
# leaves the folder on dash and busybox.  Each must fail the unit run.
unit_mutant oneline "  $TR"'ap '"'"'rm -rf "$WORK"'"'"' EXIT HUP INT TERM'
unit_mutant exitonly "  $TR"'ap '"'"'rm -rf "$WORK"'"'"' EXIT'
if [ -n "$first_shell" ] && [ $unit_blind -eq 0 ]; then
  if unit_run "$first_shell" "$WORK/mutant-oneline.sh" TERM; then
    echo "canary: the one-line handler passes the unit run under $first_shell: the row is blind"
    unit_blind=1
  fi
  exit_only_seen=0
  for words in "dash" "busybox sh"; do
    case $unit_shells in
      *"$words|"*) ;;
      *) continue ;;
    esac
    exit_only_seen=1
    if unit_run "$words" "$WORK/mutant-exitonly.sh" TERM; then
      echo "canary: an EXIT-only handler passes the unit run under $words: the row is blind"
      unit_blind=1
    fi
  done
  if [ $exit_only_seen -eq 0 ]; then
    echo "SKIP: canary for an EXIT-only trap: no dash or busybox sh here, bash --posix removes the folder anyway"
  fi
fi

blind=0
canary1 trap-exit   "${TR}ap 'rm -rf \"\$WORK\"' EXIT" t || blind=1
canary1 trap-indent "  ${TR}ap 'exit 130' INT" t || blind=1
canary1 trap-semi   "x=1; ${TR}ap 'exit 1' EXIT" t || blind=1
canary1 trap-then   "if x; then ${TR}ap 'exit 1' EXIT; fi" t || blind=1
canary1 trap-do     "for i in a; do ${TR}ap 'exit 1' EXIT; done" t || blind=1
canary1 trap-bang   "! ${TR}ap 'exit 1' EXIT" t || blind=1
canary1 trap-eval   "eval \"${TR}ap 'exit 1' EXIT\"" t || blind=1
canary1 trap-cmd    "command ${TR}ap 'exit 1' EXIT" t || blind=1
canary1 trap-bslash "\\${TR}ap 'exit 1' EXIT" t || blind=1
canary1 trap-quoted "echo \"a; ${TR}ap b\"" t || blind=1
canary1 trap-tab    "${TR}ap${TAB}'exit 1' EXIT" t || blind=1
canary1 folder-out  "W=\$(${MK}temp -d /tmp/x.XXXXXX)" m || blind=1
canary1 sub-dollar  "x=\$(${WK}ork_dir foo)" s || blind=1
canary1 sub-paren   "(${WK}ork_dir foo)" s || blind=1
canary1 comment-ok  "# ${TR}ap 'exit 1' EXIT" none || blind=1
canary1 marked-ok   "run \"${TR}ap '' TERM\"  # workdir: a test child that must ignore TERM" none || blind=1
canary1 call-ok     "${WK}ork_dir foo 1" none || blind=1
canary1 call-ok2    "  ${WK}ork_dir foo \$BAD" none || blind=1
canary1 folder-ok   "x=\$(${MK}temp -d \"\$WORK/a.XXXXXX\")" none || blind=1
canary1 name-ok     "n_${TR}ap_count=1" none || blind=1
canary walk       '      for (i = 1; i <= n; i++) { c = substr(all, i, 1)' a || blind=1
canary walk-sp    '      c = substr(all , j, 1)' a || blind=1
canary rest       '        rest = substr(all, pos)' b || blind=1
canary rest-expr  '        rest = substr(all, at + plen)' b || blind=1
canary loop-for   '      for (i = from; i <= length(s); i++) {' c || blind=1
canary loop-while '      while (pos <= length(body)) {' c || blind=1
canary marked     '      c = substr(all, i, 1)  # linear: one line' none || blind=1
canary marked-len '      while (i <= length(s)) {  # linear: one line' none || blind=1
canary index-ok   '      c = ch[i]' none || blind=1
canary once-ok    '      n = length(all); for (i = 1; i <= n; i++) { c = ch[i] }' none || blind=1
canary slice-ok   '      after = substr(all, pos, 160)' none || blind=1
canary line-ok    '      c = substr(line, i, 1)' none || blind=1
canary comment-ok '      # for (i = 1; i <= length(all); i++) c = substr(all, i, 1)' none || blind=1
canary blanker-walk  '        if (d == "/*") { incom = 1; i += 2; continue }' d || blind=1
canary blanker-index '        a = index(line, "/*"); b = index(line, "//")' d || blind=1
canary blanker-ok    '      out = blank_c($0, 1)' none || blind=1
# Rule 3: a pattern character in a strip expansion.
canary_portable bar-long    "x=\${p${PC}${BAR}*}" 3 || blind=1
canary_portable bar-short   "y=\${p${HS}*${BAR}}" 3 || blind=1
canary_portable bar-alt     "y=\${p${HS}${HS}(a${BAR}b)*}" 3 || blind=1
canary_portable ext-at      "y=\${p${HS}@(x)}" 3 || blind=1
canary_portable ext-plus    "y=\${p${PC1}+(x)}" 3 || blind=1
canary_portable ext-bang    "y=\${p${PC1}!(x)}" 3 || blind=1
canary_portable ext-query   "y=\${p${PC1}?(x)}" 3 || blind=1
canary_portable bar-inline  "echo \"\${p${PC}${BAR}*}\" \"\${p${HS}*${BAR}}\"" 3 || blind=1
canary_portable bar-quoted  "x=\${p${PC}\"${BAR}\"*}" none || blind=1
canary_portable bar-single  "x=\${p${PC}'${BAR}'*}" none || blind=1
canary_portable bar-bracket "x=\${p${PC}[${BAR}]*}" 3 || blind=1
canary_portable bar-escaped "x=\${p${PC}\\${BAR}*}" none || blind=1
canary_portable strip-slash "x=\${0${HS}${HS}*/} y=\${f${HS}\"\$1\"/}" none || blind=1
canary_portable strip-plain "x=\${p${PC}:*} y=\${p${HS}*:} z=\${#p}" none || blind=1
canary_portable alt-default "x=\${p:-a${BAR}b}" none || blind=1
canary_portable bar-marked  "x=\${p${PC}${BAR}*}  # portable: the shell is known" none || blind=1
canary_portable bar-comment "# x=\${p${PC}${BAR}*}" none || blind=1
# Rule 4: a GNU escape in a basic expression.
canary_portable bre-alt     "${GR}${EP} -q 'a\\|b' \"\$f\"" 4 || blind=1
canary_portable bre-plus    "${SD}${ED} -n '/a\\+/p' f" 4 || blind=1
canary_portable bre-query   "${GR}${EP} 'ab\\?' f" 4 || blind=1
canary_portable bre-pipe    "cat f | ${GR}${EP} 'a\\|b'" 4 || blind=1
canary_portable bre-subst   "n=\$(${GR}${EP} -c 'a\\|b' f)" 4 || blind=1
canary_portable bre-and     "${GR}${EP} -q 'a\\|b' f && x=1" 4 || blind=1
canary_portable bre-sed     "${SD}${ED} 's/\\(a\\)\\+/b/' f" 4 || blind=1
canary_portable ere-ok      "${GR}${EP} -qE 'a|b' f" none || blind=1
canary_portable ere-escaped "${GR}${EP} -E 'a\\|b' f" none || blind=1
canary_portable fixed-ok    "${GR}${EP} -F 'a\\|b' f" none || blind=1
canary_portable sed-ere-ok  "${SD}${ED} -E 's/a\\+/b/' f" none || blind=1
canary_portable sed-r-ok    "${SD}${ED} -nr '/a\\+/p' f" none || blind=1
canary_portable awk-ok      "awk '/\\|=/ { print }' f" none || blind=1
canary_portable after-pipe  "${GR}${EP} -q a f | awk '/\\|/'" none || blind=1
canary_portable plain-ok    "${GR}${EP} -q 'a.b' f" none || blind=1
canary_portable word-ok     "egrep 'a\\|b' f" none || blind=1
# Rule 5: a case pattern with no leading ( inside $( ).
canary_portable case-bare    "OTH=\$(for f in a; do ${CS}${CE} \$f in a${BAR}b) ;; *) echo x ;; esac; done)" 5 || blind=1
canary_portable case-paren   "OTH=\$(for f in a; do ${CS}${CE} \$f in (a${BAR}b) ;; (*) echo x ;; esac; done)" none || blind=1
canary_portable case-before  "${CS}${CE} \$(cmd) in a${BAR}b) echo x ;; esac" none || blind=1
canary_portable case-outside "x=\$(cmd); ${CS}${CE} \$y in a) ;; esac" none || blind=1
canary_portable case-second  "OTH=\$(${CS}${CE} \$f in (a) ;; b) echo x ;; esac)" 5 || blind=1
canary_portable bre-marked  "${GR}${EP} -q 'a\\|b' f  # portable: an example" none || blind=1
# Rule 6: the table's own examples, in every kind of file.
GNU_TABLE=$SRCDIR/tests/gnu-tool-options.table
if [ ! -f "$GNU_TABLE" ]; then
  echo "check-sh-idiom: $GNU_TABLE is missing"
  blind=1
else
  gnu_canaries "$GNU_TABLE" || blind=1
fi
if [ $blind -ne 0 ] || [ $unit_blind -ne 0 ]; then
  echo "check-sh-idiom: the scanner is blind"
  exit 1
fi
if [ $SELFTEST -eq 1 ]; then
  echo "check-sh-idiom: canaries ok"
  exit 0
fi

# Rule 1 reads every shell script of the test folders, this one too (its
# canaries are built from pieces) but not the owner.
wfiles=$(ls "$SRCDIR"/tests/*.sh "$SRCDIR"/tests/*/*.sh 2>/dev/null | grep -v '/workdir\.sh$')
if [ -z "$wfiles" ]; then
  echo "check-sh-idiom: no scripts under $SRCDIR/tests" >&2
  exit 1
fi
# shellcheck disable=SC2086
wfound=$(scan_workdir $wfiles)
if [ -n "$wfound" ]; then
  echo "check-sh-idiom: a work folder or a trap outside tests/workdir.sh (call work_dir NAME [STATUS] once, or mark the line '# workdir: <reason>'):"
  printf '%s\n' "$wfound"
  exit 1
fi

# Rules 3 and 4 read the same files and the build scripts of contrib/ and the
# top folder.  This script is read too: its canaries are built from pieces.
pfiles=$(ls "$SRCDIR"/tests/*.sh "$SRCDIR"/tests/*/*.sh "$SRCDIR"/contrib/*.sh "$SRCDIR"/contrib/*/*.sh "$SRCDIR"/*.sh 2>/dev/null)
# shellcheck disable=SC2086
pfound=$(scan_portable $pfiles)
if [ -n "$pfound" ]; then
  echo "check-sh-idiom: a shell or grep idiom that is not portable (quote the bar, split on a colon, write grep -E; or mark the line '# portable: <reason>'):"
  printf '%s\n' "$pfound"
  exit 1
fi

# Rule 6 reads the command text of the tests, the stand-in scripts, the build
# scripts the BSD CI job runs and Makefile.am.  The folders of sample sources
# for the editor (tests/inputs), the transcripts and tests/eval are not
# command text.
gfiles=
for gf in "$SRCDIR"/tests/*.sh "$SRCDIR"/tests/*/*.sh "$SRCDIR"/tests/*.c "$SRCDIR"/tests/*.h \
  "$SRCDIR"/tests/*.py "$SRCDIR"/tests/console/*.py "$SRCDIR"/tests/console/*.c \
  "$SRCDIR"/tests/edit_model/*.py "$SRCDIR"/tests/harness/*.py "$SRCDIR"/tests/x11/*.py \
  "$SRCDIR"/tests/wayland/*.py "$SRCDIR"/tests/stubs/*/* "$SRCDIR"/contrib/bsd-test/*.sh \
  "$SRCDIR"/Makefile.am; do
  case $gf in
    */tests/inputs/* | */tests/eval/* | */tests/check-sh-idiom.sh) continue ;;
  esac
  [ -f "$gf" ] && gfiles="$gfiles $gf"
done
# shellcheck disable=SC2086
gfound=$(scan_gnu "$GNU_TABLE" $gfiles)
if [ -n "$gfound" ]; then
  echo "check-sh-idiom: an option only GNU has, in a command the tests run (the replacement is in brackets, the evidence in tests/gnu-tool-options.table; or mark the line 'gnu-ok: <reason>'):"
  printf '%s\n' "$gfound"
  exit 1
fi

# Rule 2: this script holds the offenders of its canaries as text, so it is not read.
files=$(ls "$SRCDIR"/tests/check-*.sh 2>/dev/null | grep -v '/check-sh-idiom\.sh$')
if [ -z "$files" ]; then
  echo "check-sh-idiom: no check scripts under $SRCDIR/tests" >&2
  exit 1
fi
# shellcheck disable=SC2086
found=$(scan $files)
if [ -n "$found" ]; then
  echo "check-sh-idiom: awk that is not linear (blank per line with blank_c, split once, index the array):"
  printf '%s\n' "$found"
  exit 1
fi
echo "check-sh-idiom: clean"
exit 0
