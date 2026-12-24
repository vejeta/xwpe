#!/bin/sh
# check-assistant-focus.sh -- the assistant never changes the window the user types in.
#
# The window in front changes only by the user's key, click or command, in the
# step of that key.  A run that ends, a review that is ready or an answer that
# arrives writes where its window stands and says on the status row which key
# shows it: a pane raised over a user who types takes his letters, and an Enter
# sends a line of his code to the model.
#
# One rule: a window comes in front when the desk's window list is written.
# The names are collected, not listed here.  A function of the editor that
# writes the list (`->f[n] =`) is one, and so is a function that names one of
# them, up to STEPS steps away (e_switch_window, e_window_raise, the openers,
# e_p_show_messages, the writers of Messages, the File Manager).  This script
# names a function of an assistant's file (we_ai*.c) that names one of them,
# that writes the list itself, or that names an assistant's function which
# raises (a door), unless tests/assistant-focus.allow has it with the command
# of the user it is part of.
#
#   check-assistant-focus.sh [--srcdir DIR] [--allow FILE] [--list]
#
# The allow file, one line for each function and name:
#
#   file function names count reason
#
# The count is exact: a line that matches nothing is stale and fails.

LC_ALL=C; export LC_ALL          # sort and comm in one order everywhere
HERE=$(cd "$(dirname "$0")" && pwd)
SRCDIR=$(cd "$HERE/.." && pwd)
ALLOW="$HERE/assistant-focus.allow"
LIST=0
while [ $# -gt 0 ]; do
  case $1 in
    --srcdir) SRCDIR=$2; shift ;;
    --allow) ALLOW=$2; shift ;;
    --list) LIST=1 ;;
  esac
  shift
done
. "$HERE/workdir.sh"
work_dir assistant-focus 99
BLANK_C=$(cat "$HERE/blank-c.awk")

# How far a raise is followed through the editor's own functions.  Four steps
# reach every way a window comes in front today; the fifth reaches the painters
# of a row, which move nothing.
STEPS=4
BY_HAND='the-window-list'

# scan FILE...: "file function named count" for each function of an assistant's file (we_ai*.c) that names
# something that raises a window.
scan() {
  awk -v steps="$STEPS" -v by_hand="$BY_HAND" "$BLANK_C"'
    FNR == 1 {
      fn = ""; blank_incom = 0
      file = FILENAME; sub(/.*\//, "", file)
      ai = (file ~ /^we_ai/)
    }
    {
      line = blank_c($0, 0)
      if (line ~ /^#/) next
      if (line ~ /^[A-Za-z_]/ && line ~ /[(]/) {
        if (line ~ /;[ \t]*$/) next                 # a prototype
        head = line; sub(/[(].*/, "", head)
        k = split(head, w, /[^A-Za-z0-9_]+/)
        while (k > 0 && w[k] == "") k--
        if (k > 0) { fn = w[k]; if (!ai) editor[fn] = 1 }
        sub(/^[^(]*[(]/, "", line)
      }
      if (fn == "") next
      if (line ~ /->f\[[^\]]*\][ \t]*=[^=]/) {
        if (ai) hits[file " " fn " " by_hand]++
        else raises[fn] = 1
      }
      k = split(line, w, /[^A-Za-z0-9_]+/)
      for (i = 1; i <= k; i++) {
        if (w[i] !~ /^[A-Za-z_]/ || w[i] == fn) continue
        if (ai) named[file " " fn " " w[i]]++
        else uses[fn " " w[i]] = 1
      }
    }
    END {
      for (s = 1; s <= steps; s++) {
        for (u in uses) { split(u, p, " "); if ((p[2] in raises) && !(p[1] in raises)) more[p[1]] = 1 }
        for (m in more) { raises[m] = 1; delete more[m] }
      }
      # A door: an assistant function that moves a window itself.
      for (n in named) { split(n, p, " "); if (p[3] == "e_switch_window" || p[3] == "e_window_raise") door[p[2]] = 1 }
      for (n in named) {
        split(n, p, " ")
        if ((p[3] in raises) || (p[3] in door)) hits[n] = named[n]
      }
      for (h in hits) print h " " hits[h]
    }
  ' "$@" | sort
}

problems=0
fail() {
  echo "check-assistant-focus: $1"
  problems=$((problems + 1))
}

scan "$SRCDIR"/*.c > "$WORK/found"
if [ "$LIST" -eq 1 ]; then
  cat "$WORK/found"
  exit 0
fi
grep -v '^#' "$ALLOW" | awk 'NF >= 5 { print $1 " " $2 " " $3 " " $4 }' | sort > "$WORK/allowed"
grep -q ' ai_chat_go_to_pane e_window_raise ' "$WORK/found" || fail "blind: the scan does not see the pane come in front"
comm -23 "$WORK/found" "$WORK/allowed" > "$WORK/offenders"
while read -r line; do
  fail "$line: a window comes in front outside a command of the user (file function names count)"
done < "$WORK/offenders"
stale=$(comm -13 "$WORK/found" "$WORK/allowed")
[ -z "$stale" ] || fail "stale allow line: $stale"

# The canaries, one for each way: a raise, a raise through a function of
# another file, the list written by hand, a door, a queued raise and a line by
# the writer that opens Messages in front are named.  A call in a comment, in a
# string, of a longer name, and a read of the list are not.
mkdir "$WORK/tree"
cat > "$WORK/tree/we_desk.c" <<'EOF'
void e_switch_window(int num, FENSTER *f)
{
 cn->f[i] = ft;
}

void e_window_raise(ECNT *cn, FENSTER *w)
{
 e_switch_window(1, w);
}

int e_p_show_messages(FENSTER *f)
{
 e_window_raise(f->ed, f);
}

static int e_p_message_now(char *str, FENSTER *f, int sw)
{
 e_p_show_messages(f);
}

int e_d_p_message(char *str, FENSTER *f, int sw)
{
 wpe_pmsg_say(str, f, sw, e_p_message_now);
}

int e_window_slot(ECNT *cn, FENSTER *w)
{
 return cn->f[1] == w;
}
EOF
cat > "$WORK/tree/we_ai_off.c" <<'EOF'
static void planted_raise(ECNT *cn, FENSTER *w)
{
 e_window_raise(cn, w);
}

static void planted_other_file(FENSTER *f)
{
 e_p_show_messages(f);
}

static void planted_by_hand(ECNT *cn, FENSTER *w)
{
 cn->f[cn->mxedt] = w;
}

static void planted_door(FENSTER *f)
{
 planted_raise(f->ed, f);
}

static void planted_line(char *line, FENSTER *f)
{
 e_d_p_message(line, f, 0);
}

static void planted_late(void)
{
 wpe_paint_show(e_switch_window, 0, "a kept switch");
}

static void planted_good(FENSTER *f)
{
 /* e_switch_window(1, f) is not called here */
 say("e_window_raise(cn, f)");
 wpe_ai_message("x", f);
 e_window_raise_later_name(f);
 if (f->ed->f[1] == f)
  e_window_slot(f->ed, f);
}
EOF
want="we_ai_off.c planted_by_hand $BY_HAND 1
we_ai_off.c planted_door planted_raise 1
we_ai_off.c planted_late e_switch_window 1
we_ai_off.c planted_line e_d_p_message 1
we_ai_off.c planted_other_file e_p_show_messages 1
we_ai_off.c planted_raise e_window_raise 1"
got=$(scan "$WORK"/tree/*.c)
[ "$got" = "$want" ] || fail "canary: the scan names: $got"

if [ "$problems" -ne 0 ]; then
  echo "check-assistant-focus: FAIL ($problems)"
  exit 1
fi
echo "check-assistant-focus: ok ($(wc -l < "$WORK/found") place(s), each in the step of a user's key or behind his window)"
exit 0
