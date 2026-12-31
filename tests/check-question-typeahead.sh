#!/bin/sh
# check-question-typeahead.sh -- which keys may answer a question has one owner.
#
# A question (the review of a run's changes, the approval of a command or a
# write, the consent to enable the assistant) is answered only by a key pressed
# after it was shown.  The screen's owner (we_paint.c) reads a question's
# answer with wpe_paint_ask_key: on the first read it lets the display settle
# and drops what was typed before, through one entry of the display table.  A
# place to type or move (a menu, a picker, a field, the File Manager) keeps
# wpe_paint_modal_getch and its type-ahead.  A reader that picks neither is how
# a key typed while a run ended reverted the run.
#
#   check-question-typeahead.sh [--allow FILE] [--srcdir DIR] [--selftest]
#
# Rules, each with a canary: the script plants an offender in a copy of the
# sources and fails when the rule does not name it, so a scanner gone blind
# fails instead of passing.  Scope: the top-level sources, never tests/;
# comments are blanked.
#
#  a. Default deny.  A call of wpe_paint_modal_getch outside we_paint.c, of
#     the owner's reader for a box of either kind (wpe_paint_box_key), or of a
#     wrapper that reads for others (e_opt_getch, e_opt_read_key), is in a
#     function the allow file classifies.  A new reader fails the build until
#     its author says which kind it is.
#  b. A question reads only through the owner.  A function that holds a
#     WpeAsk (a variable or a parameter) or calls wpe_paint_ask_key calls no
#     other reader of keys: not the four of rule a, not wpe_paint_take_key, not
#     any function the allow file classifies (keeps, wraps or pending).  The
#     set follows the allow file, so no list is kept here.
#  c. The drop has one caller.  e_u_type_ahead_drop is called only by the desk
#     entry e_paint_settle_and_drop (we_edit.c); the three display functions
#     (e_t_, e_x_ and e_w_type_ahead_drop) are never called, only assigned to
#     the table; tcflush( and flushinp( appear nowhere: they go around the
#     terminal's one reader (a paste's end marker and a resize are lost).  A
#     tcflush whose own second word is TCOFLUSH takes no key: it drops output.
#  d. A question is made, and measured, by its owner.  A WpeAsk is declared
#     with WPE_ASK( or WPE_ASK_SERIES( (a pointer is no declaration; a series
#     is a row of boxes the user answers on purpose and keeps its type-ahead,
#     so it is declared by name and only e_opt_kst_series does);
#     a variable named ask never
#     has .shown, .dropped or .pasted written outside we_paint.c.
#  e. Every display has the entry.  A top-level source that assigns a
#     display's key taker (e_u_key_take = e_t_key_take, e_x_..., e_w_...) also
#     assigns e_u_type_ahead_drop.
#  g. The box's gate has one door.  wpe_paint_ask_again is called only by wpe_ai_box_ask, by the
#     dialog engine after a new layout and by ai_question_drops_piece (text in one piece), and
#     ai_box_key_decision only by ai_box_answer_of, whose body counts the lines not shown
#     (wpe_box_unshown) before it asks for a decision.
#  f. An allow line is alive.  The function an allow line names still calls
#     a reader (or, for kind waits, one of the owner's three calls of a
#     waiting box).
#  h. A waiting box keeps what was typed before it, and gives it back.
#     1. Default deny.  wpe_paint_keys_hold, wpe_paint_keys_wait_key and
#        wpe_paint_keys_release are called only in a function the allow file
#        classifies as kind waits.
#     2. A waiting box never settles: a function of kind waits holds no
#        WpeAsk and calls no reader of rule a, wpe_paint_ask_settle,
#        wpe_paint_ask_key or wpe_paint_take_key.  A question, in turn, cannot
#        call the three waiting calls (rule b's set has them).
#     3. The display's two entries have one caller each.
#        e_u_type_ahead_settle and e_u_typed_take are called only by the desk
#        entries e_paint_settle_typed and e_paint_typed_take (we_edit.c); the
#        display functions (e_t_, e_x_, e_w_) are only assigned; a source
#        that assigns e_u_key_take assigns both (rule e's form).
#     4. No reader goes around the kept keys.  e_getch( appears only in
#        e_key_wait and wpe_paint_keys_next only in e_key_given_back;
#        e_paint_take_key and e_paint_handed_key ask e_key_given_back before
#        their display call, and e_u_key_take and e_u_handed_key are called
#        only there.
#
# The allow file, tests/question-typeahead.allow, has lines
#   kind|function|reason
# where kind is keeps (a place to type or move: it keeps its type-ahead),
# wraps (reads for others; its callers are classified instead, or, at the end
# of one engine's chain, the reader below says whose key it is), waits (a box
# the user waits in: it keeps what was typed before it) or pending (a
# question that a later pass moves onto the owner; it leaves the file then).
# A line that matches nothing is stale and fails.
#
# How it is made fast: one awk pass per source file (scan_file) blanks the
# comments and applies the per-file rules, and writes the file's "facts" to
# the work folder: the reader calls it holds, the offences of rules b to e, and
# whether it is a display.  The facts of the real tree are made once.  A canary
# changes one file, so only that file is scanned again and its facts replace
# the cached ones (aggregate).  The rules that need the whole tree (a, e's
# count, f) read the facts, never the sources.
#
# Limits, said plainly: a scan of the source does not see a read reached
# through a function pointer; a WpeAsk variable not named ask escapes rule d's
# second half, and the rows of tests/test_question_typeahead.py are the net
# for that.
#
# Exit: 0 clean, 1 offenders or a blind scanner.

SRCDIR=${srcdir:-.}
BAD=1
ALLOW=
SELFTEST=0
HERE=$(cd "$(dirname "$0")" && pwd)

while [ $# -gt 0 ]; do
  case $1 in
    --srcdir) shift; SRCDIR=$1 ;;
    --allow) shift; ALLOW=$1 ;;
    --selftest) SELFTEST=1 ;;
    *) echo "check-question-typeahead: unknown argument $1" >&2; exit $BAD ;;
  esac
  shift
done
[ -n "$ALLOW" ] || ALLOW=$HERE/question-typeahead.allow

OWNER=we_paint.c
OWNER_HEADER=we_paint.h
DESK_ENTRY_FILE=we_edit.c
DESK_ENTRY=e_paint_settle_and_drop
KEPT_CALLS='wpe_paint_keys_hold wpe_paint_keys_wait_key wpe_paint_keys_release'
DOOR_FILE=we_edit.c
DOOR_GIVE=e_key_given_back
DOOR_WAIT=e_key_wait
READERS='wpe_paint_modal_getch wpe_paint_window_getch wpe_paint_panel_getch wpe_paint_field_getch wpe_paint_tip_getch wpe_paint_field_window_getch wpe_paint_field_panel_getch wpe_paint_letter_getch wpe_paint_box_key e_opt_getch e_opt_read_key'

. "$(dirname "$0")/workdir.sh"
work_dir question-typeahead $BAD
: > "$WORK/problems"
problem() { echo "$*" >> "$WORK/problems"; }

# The one blanker of comments and literals (tests/blank-c.awk).
BLANK_C=$(cat "$HERE/blank-c.awk")

# scan_file FILE BASE LIST - write to stdout the facts of one source file, in
# one pass.  BASE is the file's name (a canary scans a changed copy that keeps
# the name of the original), LIST the readers rule b forbids in a question.
# Records, tab separated:
#   R TAB file TAB line TAB function TAB reader   a reader call (rule a, f)
#   DISP TAB file                                  the file is a display (rule e)
#   X: text                                        an offence of rule b, c, d or e
# The function is the last one whose header, a line from column 0 holding a
# "(" and not ending in ";", was seen.  Comments are blanked, string literals
# kept, one output line per input line.
scan_file() {
  awk -v file="$2" -v owner="$OWNER" -v owner_header="$OWNER_HEADER" \
      -v entry_file="$DESK_ENTRY_FILE" -v entry="$DESK_ENTRY" \
      -v readers="$READERS" -v blist="$3" -v waitfns="$WAIT_FNS" \
      -v hlist="$H_LIST" -v kept="$KEPT_CALLS" -v door_file="$DOOR_FILE" \
      -v door_give="$DOOR_GIVE" -v door_wait="$DOOR_WAIT" "$BLANK_C"'
    BEGIN {
      FS = " "
      n_a = split(readers, want_a, " ")
      n_b = split(blist, want_b, " ")
      n_h = split(hlist, want_h, " ")
      n_k = split(kept, want_k, " ")
      n_w = split(waitfns, wf, " ")
      for (wi = 1; wi <= n_w; wi++) wait_set[wf[wi]] = 1
      is_c = (substr(file, length(file)) == "c")
      is_owner = (file == owner)
      fn = ""
    }
    FNR == 1 { blank_incom = 0 }

    # header_name - the function a header line defines.
    function header_name(line,   head, parts, k) {
      head = line
      sub(/\(.*/, "", head)
      sub(/[^A-Za-z0-9_]+$/, "", head)
      k = split(head, parts, /[^A-Za-z0-9_]+/)
      return parts[k]
    }

    # note_header - when the line is a function header, make it the current
    # function; return its name, or "" for any other line.
    function note_header(line) {
      if (line ~ /^[A-Za-z_]/ && line ~ /\(/ && line !~ /;[ \t]*$/ &&
          line !~ /^(typedef|struct|union|enum|extern)[ \t]/) {
        fn = header_name(line)
        return fn
      }
      return ""
    }

    # note_reader - a call of a reader (rule a and f facts).
    function note_reader(pat, rest) {
      printf "R\t%s\t%d\t%s\t%s\n", file, NR, fn, pat
    }

    # note_question_call - a call from the current function of a reader that a
    # question must not use (rule b); reported in END if the function holds a
    # question.
    function note_question_call(pat, rest) {
      if (fn == "") return
      calls[fn, ++ncalls[fn]] = NR "\t" pat
      fns[fn] = 1
    }

    # note_wait_call - a call of a reader from the current function; an
    # offence of rule h2 when the function is a waiting box.
    function note_wait_call(pat) {
      if (fn in wait_set)
        print "H: " file ":" NR " " fn " is a waiting box and calls " pat " (a waiting box never settles or reads a question'"'"'s way)"
    }

    # note_kept_call - a call of the owner'"'"'s waiting-box calls (rule h1 and f facts).
    function note_kept_call(pat) {
      printf "W\t%s\t%d\t%s\t%s\n", file, NR, fn, pat
    }

    # calls_of - call the handler (1 = reader, 2 = question call, 3 = a
    # waiting box'"'"'s forbidden call, 4 = a waiting-box call) for each
    # call of a name of LIST in the line, but not the definition of the
    # called function itself (own).
    function calls_of(line, want, n, own, handler,   j, pat, text, at, before, rest) {
      for (j = 1; j <= n; j++) {
        pat = want[j]; text = line
        while ((at = index(text, pat)) > 0) {
          before = at > 1 ? substr(text, at - 1, 1) : ""
          rest = substr(text, at + length(pat))
          if (before !~ /[A-Za-z0-9_]/ && rest ~ /^[ \t]*\(/ && pat != own) {
            if (handler == 1) note_reader(pat, rest)
            else if (handler == 3) note_wait_call(pat)
            else if (handler == 4) note_kept_call(pat)
            else note_question_call(pat, rest)
          }
          text = substr(text, at + length(pat))
        }
      }
    }

    # rule_b_line - a function holds a question when it has a WpeAsk, as a
    # variable or a parameter, or calls wpe_paint_ask_key.
    function rule_b_line(line, own) {
      if (fn == "") return
      if (line ~ /(^|[^A-Za-z0-9_])(WpeAsk[ \t*]|wpe_paint_ask_key[ \t]*\()/)
        holds[fn] = 1
      calls_of(line, want_b, n_b, own, 2)
    }

    # rule_c_line - the drop has one caller; tcflush and flushinp go around
    # the terminal reader.
    function rule_c_line(line,    typed) {
      typed = line
      gsub(/(^|[^A-Za-z0-9_])tcflush[ \t]*\([A-Za-z0-9_]+,[ \t]*TCOFLUSH\)/, " ", typed)
      if (typed ~ /(^|[^A-Za-z0-9_])(tcflush|flushinp)[ \t]*\(/)
        print "C: tcflush or flushinp goes around the terminal reader: " file ":" NR
      if (line ~ /e_u_type_ahead_drop/ && line !~ /^[ \t]*(extern[ \t]+)?int[ \t]*\(\*e_u_type_ahead_drop\)/ &&
          line !~ /e_u_type_ahead_drop[ \t]*=[^=]/ && line ~ /e_u_type_ahead_drop\)?[ \t]*\(/ &&
          !(file == entry_file && fn == entry))
        print "C: the display drop is called outside " entry ": " file ":" NR
      if (line ~ /e_[txw]_type_ahead_drop[ \t]*\(/ && line !~ /^(static[ \t]+)?int[ \t]+e_[txw]_type_ahead_drop[ \t]*\(/)
        print "C: a display drop function is called, not assigned to the table: " file ":" NR
    }

    # rule_d_line - a question is made, and measured, by its owner.
    function rule_d_line(line) {
      if (line ~ /(^|[^A-Za-z0-9_])WpeAsk[ \t]+[A-Za-z_]/ && line !~ /WpeAsk[ \t]+[A-Za-z_][A-Za-z0-9_]*[ \t]*=[ \t]*WPE_ASK(_SERIES)?\(/)
        print "D: a WpeAsk is not made with WPE_ASK or WPE_ASK_SERIES: " file ":" NR
      if (line ~ /WPE_ASK_SERIES[ \t]*\(/ && !(file == "we_opt.c" && fn == "e_opt_kst_series"))
        print "D: a series question is made outside e_opt_kst_series: " file ":" NR
      if (!is_owner && line ~ /(^|[^A-Za-z0-9_])ask(\.|->)(shown|dropped|pasted)[ \t]*(=[^=]|\+\+|--|\+=|-=)/)
        print "D: a question'"'"'s fields are written outside " owner ": " file ":" NR
    }

    # rule_g_line - the one box takes a key that writes only after it counted the lines not shown.
    # wpe_paint_ask_again is called only by wpe_ai_box_ask (the one box of the assistant: its lines are
    # drawn after it opened), by e_opt_settle_after_reflow (the dialog engine, whose words and buttons
    # were built again for a new screen size: a key sent with the size was typed before they were drawn)
    # and by ai_question_drops_piece (text that came in one piece: the rest of it is dropped with its first key).
    # ai_box_key_decision is called only by ai_box_answer_of, which tests wpe_box_unshown( before it asks
    # for a decision.
    function rule_g_line(line) {
      if (line ~ /wpe_box_unshown[ \t]*\(/) saw_unshown[fn] = 1
      if (!is_owner && line ~ /(^|[^A-Za-z0-9_])wpe_paint_ask_again[ \t]*\(/ &&
          !(fn == "wpe_ai_box_ask" || (file == "we_ai_ui.c" && fn == "ai_question_drops_piece") ||
            (file == "we_opt.c" && fn == "e_opt_settle_after_reflow")))
        print "G: wpe_paint_ask_again is called outside wpe_ai_box_ask, ai_question_drops_piece and e_opt_settle_after_reflow: " file ":" NR
      if (line ~ /(^|[^A-Za-z0-9_])ai_box_key_decision[ \t]*\(/ && line !~ /^(static[ \t]+)?int[ \t]+ai_box_key_decision[ \t]*\(/) {
        if (fn != "ai_box_answer_of")
          print "G: ai_box_key_decision is called outside ai_box_answer_of: " file ":" NR
        else if (!(fn in saw_unshown))
          print "G: ai_box_answer_of asks for a decision before it counts the lines not shown: " file ":" NR
      }
    }

    # rule_e_line - remember whether the file assigns a display key taker and
    # the drop entry.
    function rule_e_line(line) {
      if (line ~ /e_u_key_take[ \t]*=[ \t]*e_[a-z]_key_take/) is_display = 1
      if (line ~ /e_u_type_ahead_drop[ \t]*=[^=]/) has_drop = 1
      if (line ~ /e_u_type_ahead_settle[ \t]*=[^=]/) has_settle = 1
      if (line ~ /e_u_typed_take[ \t]*=[^=]/) has_typed = 1
    }

    # rule_h_line - a waiting box keeps what was typed before it.  h2: a waiting
    # box holds no WpeAsk.  h3: the display'"'"'s two entries have one caller each.
    # h4: no reader goes around the kept keys.
    function rule_h_line(line,   entry_call, is_header) {
      if ((fn in wait_set) && line ~ /(^|[^A-Za-z0-9_])WpeAsk[ \t*]/)
        print "H: " file ":" NR " " fn " is a waiting box and holds a WpeAsk"
      entry_call = line ~ /e_u_(type_ahead_settle|typed_take)\)?[ \t]*\(/ &&
        line !~ /^[ \t]*(extern[ \t]+)?(int|void)[ \t]*\(\*e_u_/ && line !~ /e_u_(type_ahead_settle|typed_take)[ \t]*=[^=]/
      if (entry_call && !(file == entry_file && (fn == "e_paint_settle_typed" || fn == "e_paint_typed_take")))
        print "H: a display entry of the kept keys is called outside its desk entry: " file ":" NR
      if (line ~ /e_[txw]_(type_ahead_settle|typed_take)[ \t]*\(/ &&
          line !~ /^(static[ \t]+)?(int|void)[ \t]+e_[txw]_(type_ahead_settle|typed_take)[ \t]*\(/)
        print "H: a display entry of the kept keys is called, not assigned to the table: " file ":" NR
      if (line !~ /^[ \t]*#/ && line ~ /(^|[^A-Za-z0-9_])e_getch[ \t]*\(/ && !(file == door_file && fn == door_wait))
        print "H: e_getch is called outside " door_wait ": " file ":" NR
      if (!is_owner && line ~ /(^|[^A-Za-z0-9_])wpe_paint_keys_next[ \t]*\(/ && !(file == door_file && fn == door_give))
        print "H: wpe_paint_keys_next is called outside " door_give ": " file ":" NR
      if (file != door_file) return
      is_header = line ~ /^(static[ \t]+)?int[ \t]/
      if (!is_header && line ~ /(^|[^A-Za-z0-9_])e_key_given_back[ \t]*\(/ && !(fn in given_line)) given_line[fn] = NR
      if (line ~ /e_u_(key_take|handed_key)\)?[ \t]*\(/ && line !~ /^[ \t]*(extern[ \t]+)?int[ \t]*\(\*e_u_/) {
        if (fn != "e_paint_take_key" && fn != "e_paint_handed_key")
          print "H: the display'"'"'s key reader is called outside the desk readers: " file ":" NR
        else if (!(fn in disp_line)) disp_line[fn] = NR
      }
    }

    {
      line = blank_c($0, 1)
      own = note_header(line)
      if (is_c) {
        if (!is_owner) {
          calls_of(line, want_a, n_a, own, 1)
          rule_b_line(line, own)
          calls_of(line, want_k, n_k, own, 4)
          calls_of(line, want_h, n_h, own, 3)
        }
        rule_c_line(line)
        rule_e_line(line)
        rule_g_line(line)
        rule_h_line(line)
      }
      if (file != owner_header) rule_d_line(line)
    }

    END {
      if (is_display) {
        print "DISP\t" file
        if (!has_drop)
          print "E: " file " is a display (it assigns e_u_key_take) and does not assign e_u_type_ahead_drop"
        if (!has_settle)
          print "E: " file " is a display (it assigns e_u_key_take) and does not assign e_u_type_ahead_settle"
        if (!has_typed)
          print "E: " file " is a display (it assigns e_u_key_take) and does not assign e_u_typed_take"
      }
      if (file == door_file) {
        split("e_paint_take_key e_paint_handed_key", doors, " ")
        for (di = 1; di <= 2; di++) {
          df = doors[di]
          if (!(df in disp_line))
            print "H: " df " has no display call: the scan is blind or the reader moved: " file
          else if (!(df in given_line) || given_line[df] > disp_line[df])
            print "H: " df " does not ask " door_give " before its display call: " file ":" disp_line[df]
        }
      }
      for (g in fns) {
        if (!(g in holds)) continue
        for (i = 1; i <= ncalls[g]; i++) {
          split(calls[g, i], parts, "\t")
          print "B: " file ":" parts[1] " " g " holds a question and reads a key with " parts[2] " instead of wpe_paint_ask_key"
        }
      }
    }' "$1"
}

# aggregate FACTSDIR REPLACED_BASE REPLACED_FACTS ALLOWTSV OUT - run the rules
# that look at the whole tree over the facts of every file in FACTSDIR, except
# that the facts of REPLACED_BASE (when given) are taken from REPLACED_FACTS.
# Lines of rule a, b, c, d, e, f are written to OUT in that order.
#   a. a reader call in a function the allow file does not classify.
#   e. fewer than three displays.
#   f. an allow line whose function calls no reader.
aggregate() {
  agg_dir=$1; agg_base=$2; agg_facts=$3; agg_allow=$4; agg_out=$5
  : > "$agg_out"
  [ -f "$agg_dir/$OWNER" ] || echo "blind: $OWNER not found in the scanned tree" >> "$agg_out"
  {
    for agg_f in "$agg_dir"/*; do
      [ -f "$agg_f" ] || continue
      [ "${agg_f##*/}" = "$agg_base" ] && continue
      cat "$agg_f"
    done
    [ -n "$agg_facts" ] && cat "$agg_facts"
  } | awk -F'\t' -v allowed="$agg_allow" '
    function add(rule, text) { out[rule, ++count[rule]] = text }
    BEGIN {
      while ((getline line < allowed) > 0) {
        split(line, a, "\t"); known[a[1]] = 1; kind_of[a[1]] = a[2]
        ++nallow; allow_fn[nallow] = a[1]; allow_kind[nallow] = a[2]
      }
    }
    $1 == "R" {
      seen++; have[$4] = 1
      if (!($4 in known))
        add("A", "A: " $2 ":" $3 " " $4 " reads keys with " $5 " and the allow file does not say which kind it is")
      next
    }
    $1 == "W" {
      seen_w++; have[$4] = 1
      if (kind_of[$4] != "waits")
        add("H", "H: " $2 ":" $3 " " $4 " calls " $5 " and the allow file does not classify it as kind waits")
      next
    }
    $1 == "DISP" { displays++; next }
    { add(substr($0, 1, 1), $0) }
    END {
      if (seen == 0) add("A", "A: no reader call found outside the owner (the scan is blind)")
      if (displays < 3) add("E", "E: fewer than three displays found (the scan is blind)")
      if (seen_w == 0) add("H", "H: no call of the waiting box'"'"'s owner found outside it (the scan is blind)")
      for (k = 1; k <= nallow; k++)
        if (!(allow_fn[k] in have))
          add("F", "F: stale allow line, delete it: " allow_kind[k] " " allow_fn[k])
      nrules = split("A B C D E F G H", order, " ")
      for (r = 1; r <= nrules; r++)
        for (k = 1; k <= count[order[r]]; k++) print out[order[r], k]
    }' >> "$agg_out"
}

# scan_tree DIR FACTSDIR - write the facts of every top-level source of DIR
# into FACTSDIR, one file per source, named like the source.
scan_tree() {
  mkdir -p "$2"
  for st_f in "$1"/*.c "$1"/*.h; do
    [ -f "$st_f" ] || continue
    st_base=${st_f##*/}
    scan_file "$st_f" "$st_base" "$B_LIST" > "$2/$st_base"
  done
}

# plant_text FILE TEXT - copy FILE to the work folder with TEXT appended, the
# changed file of a canary.
plant_text() {
  mkdir -p "$WORK/plant"
  cp "$SRCDIR/$1" "$WORK/plant/$1"
  printf '%b\n' "$2" >> "$WORK/plant/$1"
}

# plant_cut FILE PATTERN - copy FILE to the work folder without the lines that
# hold PATTERN.
plant_cut() {
  mkdir -p "$WORK/plant"
  grep -v -E "$2" "$SRCDIR/$1" > "$WORK/plant/$1"
}

# scan_changed FILE - the rules on the real tree with the changed copy of
# FILE (in the work folder) in the place of the original.
scan_changed() {
  scan_file "$WORK/plant/$1" "$1" "$B_LIST" > "$WORK/plant.facts"
  aggregate "$WORK/facts" "$1" "$WORK/plant.facts" "$WORK/allow.tsv" "$WORK/canary.out"
}

# canary RULE FILE TEXT - the rule must name the offender planted in a copy.
canary() {
  rule=$1; file=$2; text=$3
  if [ ! -f "$SRCDIR/$file" ]; then
    problem "canary $rule: $file not found under $SRCDIR (the scan is blind)"
    return
  fi
  plant_text "$file" "$text"
  scan_changed "$file"
  grep -q "^$rule:" "$WORK/canary.out" ||
    problem "canary $rule: a planted offender in $file was not named (the rule is blind)"
}

# canary_cut RULE FILE PATTERN - the rule must name the absence of the
# lines of a copy of FILE that hold PATTERN.
canary_cut() {
  rule=$1; file=$2; pattern=$3
  if [ ! -f "$SRCDIR/$file" ]; then
    problem "canary $rule: $file not found under $SRCDIR (the scan is blind)"
    return
  fi
  plant_cut "$file" "$pattern"
  scan_changed "$file"
  grep -q "^$rule:" "$WORK/canary.out" ||
    problem "canary $rule: cutting $pattern from $file was not named (the rule is blind)"
}

# The allow file: kind|function|reason, parsed into "function TAB kind".
: > "$WORK/allow.tsv"
if [ -f "$ALLOW" ]; then
  awk -F'|' -v out="$WORK/allow.tsv" '
    /^#/ || /^[ \t]*$/ { next }
    ($1 == "keeps" || $1 == "wraps" || $1 == "waits" || $1 == "pending") && NF >= 3 && $2 != "" && $3 != "" \
      { print $2 "\t" $1 > out; next }
    { print "bad line " NR " in the allow file: " $0 > "/dev/stderr"; bad = 1 }
    END { exit bad }' "$ALLOW" ||
    problem "the allow file $ALLOW has malformed lines"
else
  problem "no allow file at $ALLOW"
fi

# Rule b's list: the readers, the taker of the owner, the three calls of a
# waiting box and every function the allow file classifies, whatever its kind.
B_LIST="$READERS wpe_paint_take_key $KEPT_CALLS $(awk -F'\t' '{ print $1 }' "$WORK/allow.tsv" | tr '\n' ' ')"
# Rule h2's lists: the functions of kind waits, and what none of them may call.
WAIT_FNS=$(awk -F'\t' '$2 == "waits" { print $1 }' "$WORK/allow.tsv" | tr '\n' ' ')
H_LIST="$READERS wpe_paint_ask_settle wpe_paint_ask_key wpe_paint_take_key"

if [ ! -f "$SRCDIR/$OWNER" ]; then
  problem "$OWNER not found under $SRCDIR (the scan is blind)"
else
  scan_tree "$SRCDIR" "$WORK/facts"
  aggregate "$WORK/facts" "" "" "$WORK/allow.tsv" "$WORK/real.out"
  if [ "$SELFTEST" = 0 ]; then
    cat "$WORK/real.out" >> "$WORK/problems"
  fi
  canary A we_ai_ui.c 'static int planted_reader(void)\n{\n return wpe_paint_modal_getch();\n}'
  canary A we_ai_ui.c 'static int planted_window_reader(void)\n{\n return wpe_paint_window_getch();\n}'
  canary A we_ai_ui.c 'static int planted_box_key(void)\n{\n return wpe_paint_box_key(0);\n}'
  canary A we_opt.c 'static int planted_dialog_key(void)\n{\n return e_opt_getch();\n}'
  canary B we_ai_ui.c 'static int planted_yes_no(WpeAsk *ask)\n{\n int c = ask ? e_prefix_read_letter(0) : wpe_paint_take_key(0);\n return c;\n}'
  canary B we_ai_ui.c 'static int planted_take(void)\n{\n WpeAsk ask = WPE_ASK("planted");\n (void)ask;\n return wpe_paint_take_key(0);\n}'
  canary C we_ai_ui.c 'static void planted_flush(void)\n{\n tcflush(0, TCIFLUSH);\n}'
  canary C we_ai_ui.c 'static void planted_flush_both(void)\n{\n tcflush(0, TCOFLUSH); tcflush(0, TCIOFLUSH);\n}'
  canary C we_ai_ui.c 'static void planted_flushinp(void)\n{\n flushinp();\n}'
  canary C we_ai_ui.c 'static void planted_drop(void)\n{\n int p;\n (*e_u_type_ahead_drop)(&p);\n}'
  canary C we_term.c 'static void planted_call(void)\n{\n int p;\n e_t_type_ahead_drop(&p);\n}'
  canary D we_ai_ui.c 'static void planted_ask(void)\n{\n WpeAsk ask;\n (void)ask;\n}'
  canary D we_ai_ui.c 'static void planted_field(WpeAsk *ask)\n{\n ask->shown = 1;\n}'
  canary D we_ai_ui.c 'static void planted_series(void)\n{\n WpeAsk keeps = WPE_ASK_SERIES("planted");\n (void)keeps;\n}'
  canary G we_ai_ui.c 'static void planted_again(WpeAsk *ask)\n{\n wpe_paint_ask_again(ask);\n}'
  canary G we_opt.c 'static void planted_dialog_again(WpeAsk *ask)\n{\n wpe_paint_ask_again(ask);\n}'
  canary G we_ai_ui.c 'static int planted_decide(const WpeBoxAsk *ask)\n{\n return ai_box_key_decision(13, ask, 0);\n}'
  canary_cut E we_xterm.c 'e_u_type_ahead_drop[[:space:]]*='
  canary_cut E we_wayland.c 'e_u_type_ahead_drop[[:space:]]*='
  canary_cut E we_xterm.c 'e_u_type_ahead_settle[[:space:]]*='
  canary_cut E we_wayland.c 'e_u_typed_take[[:space:]]*='
  # Rule h: a waiting box keeps what was typed before it.
  canary H we_ai_ui.c 'static void planted_hold(void)\n{\n wpe_paint_keys_hold("planted");\n}'
  canary H we_ai_wait.c 'static int ai_wait_keys(void)\n{\n WpeAsk ask = WPE_ASK("planted");\n (void)ask;\n return 0;\n}'
  canary H we_ai_wait.c 'static void ai_wait_open(void)\n{\n WpeAsk later;\n wpe_paint_ask_settle(&later);\n}'
  canary H we_ai_ui.c 'static void planted_entry(void)\n{\n int k;\n (*e_u_typed_take)(&k);\n}'
  canary H we_term.c 'static void planted_display_call(void)\n{\n int k;\n e_t_typed_take(&k);\n}'
  canary H we_edit.c 'static int planted_getch(void)\n{\n return e_getch();\n}'
  canary H we_edit.c 'static void planted_next(WpeTypedKey *k)\n{\n wpe_paint_keys_next(k);\n}'
  canary H we_edit.c 'static int planted_key(void)\n{\n return (*e_u_key_take)(0);\n}'
  canary_cut H we_edit.c 'e_key_given_back\(&c\)'
  # A line of the allow file that matches nothing must be named as stale.
  cp "$WORK/allow.tsv" "$WORK/allow.stale"
  printf 'no_such_function_anywhere\tkeeps\n' >> "$WORK/allow.stale"
  aggregate "$WORK/facts" "" "" "$WORK/allow.stale" "$WORK/stale.out"
  grep -q '^F: stale allow line' "$WORK/stale.out" ||
    problem "canary F: a stale allow line was not named"
  # A scanner without the owner under it is blind, and says so.
  mkdir -p "$WORK/blind"
  aggregate "$WORK/blind" "" "" "$WORK/allow.tsv" "$WORK/blind.out"
  grep -q '^blind:' "$WORK/blind.out" ||
    problem "canary blind: a tree without $OWNER was not called blind"
  # A clean copy is quiet.
  if [ "$SELFTEST" = 1 ] && [ -s "$WORK/real.out" ]; then
    problem "the clean copy is not quiet:"
    cat "$WORK/real.out" >> "$WORK/problems"
  fi
fi

if [ -s "$WORK/problems" ]; then
  echo "check-question-typeahead: FAIL"
  cat "$WORK/problems"
  exit $BAD
fi
echo "check-question-typeahead: ok (8 rules, 29 canaries)"
exit 0
