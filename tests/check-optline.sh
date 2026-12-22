#!/bin/sh
# check-optline.sh -- a text value reaches a settings file through one owner
# (we_optline.h).
#
# The option file is read line by line, "Key : value" to the end of the line,
# so a value with a line break written raw becomes a setting of its own: a
# model name "good<LF>AIContain : off" once saved turned the assistant's
# sandbox off for the next session.  The project file has the same shape.
# The owner refuses a text with a control byte; this script keeps the writers
# from going round it.
#
#   check-optline.sh [--srcdir DIR] [--list]
#
# Rules, on we_opt.c, we_prog.c and we_number.c:
#
#  R1. No fprintf, fputs, fwrite or fputc prints a text through a "%s" or
#      "%c" format, or a variable, into a file stream, except in the
#      functions the script names below (they print the lines a file already
#      had, or a constant of the editor).  The text goes through
#      wpe_optline_put*, e_opt_put_text, e_opt_put_name, e_opt_put_extra or
#      e_prj_put_line.
#  R2. Every key the option file's writer gives to e_opt_put_text,
#      e_opt_put_name, e_opt_put_extra, e_opt_put_key_char or
#      wpe_optline_put_encoded is in the table of tests/test_optline.c, so the
#      unit that gives every text key a line break covers it.
#
# @scenario SC-optline-10
#
# Canary: a writer that prints a text with "%s" is planted in a tree of its
# own; a scan that does not name it fails the script as blind.
#
# Exit: 0 clean, 1 offenders or a blind scanner.

SRCDIR=${srcdir:-.}
HERE=$(dirname "$0")
. "$HERE/workdir.sh"
LIST=0

while [ $# -gt 0 ]; do
  case $1 in
    --srcdir) shift; SRCDIR=$1 ;;
    --list) LIST=1 ;;
    *) echo "check-optline.sh: unknown argument $1" >&2; exit 2 ;;
  esac
  shift
done

# The functions that may print "%s": they copy the lines a file already had
# (e_opt_lines_store), print the editor's own constant refusal word
# (e_number_write) or are the owner's callers' format of a sentence.
ALLOWED_FUNCS="e_opt_lines_store e_number_write"

# scan_r1 DIR -- print "file:line: text" for each raw print of a text.
scan_r1() {
  for f in we_opt.c we_prog.c we_number.c; do
    [ -f "$1/$f" ] || continue
    only=
    # we_prog.c holds much else: only the project file's writer is held.
    [ "$f" = we_prog.c ] && only='^e_prj_'
    awk -v file="$f" -v allowed="$ALLOWED_FUNCS" -v only="$only" '
      BEGIN { n = split(allowed, a, " "); for (i = 1; i <= n; i++) ok[a[i]] = 1; fn = "" }
      /^[A-Za-z_][A-Za-z_0-9 \*]*[ \*][A-Za-z_][A-Za-z_0-9]*\(/ && !/;[ \t]*$/ {
        s = $0; sub(/\(.*/, "", s); m = split(s, w, /[ \*]/); fn = w[m]
      }
      /^[ \t]*\/\*/ { next }
      /^[ \t]*\*/ { next }
      /f(printf|puts|write|putc)[ \t]*\(/ {
        line = $0
        if (line ~ /fprintf[ \t]*\([^,]*,[ \t]*"[^"]*(%s|%c)/ || \
            line ~ /fprintf[ \t]*\([^,]*,[ \t]*[A-Za-z_]+[ \t]*"[^"]*(%s|%c)/ || \
            line ~ /fputs[ \t]*\([^,)]*,/ && line !~ /fputs[ \t]*\("[^"]*"[ \t]*,/ || \
            line ~ /fwrite[ \t]*\(/)
          if (!(fn in ok) && line !~ /VERSION/ && (only == "" || fn ~ only))
            printf "%s:%d: %s\n", file, NR, line
      }
    ' "$1/$f"
  done
}

# scan_r2 DIR -- print each key the writer names that the unit lacks.
scan_r2() {
  unit="$1/tests/test_optline.c"
  [ -f "$unit" ] || { echo "tests/test_optline.c: missing"; return; }
  grep -oE '(e_opt_put_(text|name|extra|key_char)|wpe_optline_put_encoded)\((&e_opt_w, )?opt_file,[ ]*("[A-Za-z0-9]+"|E_OPT_KEY_RUN)' "$1/we_opt.c" |
    sed -e 's/.*,[ ]*//' -e 's/E_OPT_KEY_RUN/"Run"/' | sort -u |
    while read -r key; do
      grep -q "$key" "$unit" || echo "key $key is not in the table of tests/test_optline.c"
    done
}

BAD=0
out=$(scan_r1 "$SRCDIR")
if [ -n "$out" ]; then
  echo "R1: a text printed into a settings file without the owner:"
  echo "$out"
  BAD=1
fi
out=$(scan_r2 "$SRCDIR")
if [ -n "$out" ]; then
  echo "R2: $out"
  BAD=1
fi
[ "$LIST" = 1 ] && exit 0
work_dir optline 2

# Canary: the scan must name a planted raw print, and only that one.
CAN=$WORK
cat > "$CAN/we_opt.c" <<'EOF'
int WpeWriteProgramming(ECNT *cn, char *section, FILE *opt_file)
{
 fprintf(opt_file, "Arguments : %s\n", e_prog.arguments);
 return 0;
}
static void e_opt_lines_store(FILE *fp, const char *line)
{
 fprintf(fp, "%s\n", line);
}
EOF
seen=$(scan_r1 "$CAN")
case $seen in
  *"we_opt.c:3:"*) ;;
  *) echo "check-optline.sh: blind: the planted raw print was not named"; BAD=1 ;;
esac
case $seen in
  *"we_opt.c:7:"*) echo "check-optline.sh: the allowed copy of old lines was named"; BAD=1 ;;
esac

[ "$BAD" = 0 ] && echo "check-optline.sh: ok"
exit "$BAD"
