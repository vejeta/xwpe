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
# Rules:
#
#  R1. In we_opt.c, we_prog.c and we_number.c the stream of a settings file
#      (a variable called opt_file or fp) may be given only to the owner's
#      functions (wpe_optline_*, e_opt_put_*, e_prj_put_*), to the writers
#      that only hand it on, to fprintf with a format of one literal and
#      numbers only, to fputs of a literal and fputc of a character literal.
#      Anything else that names the stream is an offender by default, in
#      whatever form (a format on the next line or in a macro, "%.200s",
#      vfprintf, dprintf, write, a loop of fputc, a helper of another name,
#      a function that is not called e_prj_*).  A function that copies the
#      lines a file already had, or writes a script that is no settings file,
#      is listed in ALLOWED_FUNCS.
#  R2. Every key the option file's writer gives to e_opt_put_text,
#      e_opt_put_name, e_opt_put_extra, e_opt_put_key_char or
#      wpe_optline_put_encoded is in the table of tests/test_optline.c, so the
#      unit that gives every text key a line break covers it.
#  R3. Only the sources named in OPENER_SOURCES open a stream for writing
#      through the write owner; a new one must be added here on purpose.
#
# Canaries: a planted writer for each form named in R1 and one for R3, in a
# tree of its own; a scan that does not name each of them fails the script as
# blind, and the allowed code must not be named.
#
# @scenario SC-optline-10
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

# What may have the stream besides the owner.
HELPERS="WpeWriteGeneral WpeWriteColor WpeWriteProgramming WpeWriteLanguage e_opt_write_contain e_opt_write_waits e_opt_write_key_addresses e_opt_write_providers e_opt_write_provider_name e_opt_save_languages e_prj_print_list e_number_write"
QUIET="fclose fgets fgetc getc ungetc rewind fseek ftell feof ferror fflush wpe_write_stream_close"
OPENERS="wpe_write_stream_open wpe_write_stream_open_flags wpe_write_stream_open_own e_prj_write_open open_memstream wpe_read_stream_open e_opt_open_file e_opt_open_installed e_opt_open_options fdopen fopen"
# The functions that copy the lines a file already had, or write a script that
# is no settings file.
ALLOWED_FUNCS="e_opt_lines_load e_print_arg e_number_write"
# The sources that open a stream for writing through the write owner.
OPENER_SOURCES="we_opt.c we_prog.c we_write.c we_ai_ui.c"

# scan_r1 DIR -- print "file:line: in function: why" for each stream given to what may not have it.
scan_r1() {
  for f in we_opt.c we_prog.c we_number.c; do
    [ -f "$1/$f" ] || continue
    awk -v file="$f" -v helpers="$HELPERS" -v quiet="$QUIET" -v openers="$OPENERS" \
        -v allowed="$ALLOWED_FUNCS" -f "$HERE/optline-scan.awk" "$1/$f"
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

# scan_r3 DIR -- print each source that opens a stream for writing and is not named.
scan_r3() {
  for f in "$1"/we_*.c; do
    b=$(basename "$f")
    case " $OPENER_SOURCES " in *" $b "*) continue ;; esac
    if grep -qE 'wpe_write_stream_open(_flags|_own)?[ ]*\(' "$f"; then
      echo "$b: opens a stream for writing and is not in OPENER_SOURCES"
    fi
  done
}

BAD=0
out=$(scan_r1 "$SRCDIR")
if [ -n "$out" ]; then
  echo "R1: the stream of a settings file given to what may not have it:"
  echo "$out"
  BAD=1
fi
out=$(scan_r2 "$SRCDIR")
if [ -n "$out" ]; then
  echo "R2: $out"
  BAD=1
fi
out=$(scan_r3 "$SRCDIR")
if [ -n "$out" ]; then
  echo "R3: $out"
  BAD=1
fi
[ "$LIST" = 1 ] && exit 0
work_dir optline 2

# Canary: every plant_* writer must be named, the allowed and fine code not.
cat > "$WORK/we_opt.c" <<'EOF'
int plant_format_next_line(FILE *opt_file)
{
 fprintf(opt_file,
         "Arguments : %s\n", e_prog.arguments);
 return 0;
}
#define FMT "Arguments : %s\n"
int plant_format_in_macro(FILE *opt_file)
{
 fprintf(opt_file, FMT, e_prog.arguments);
 return 0;
}
int plant_second_string(FILE *opt_file)
{
 fprintf(opt_file, "Arguments : %d" "%s\n", 1, e_prog.arguments);
 return 0;
}
int plant_precision(FILE *opt_file)
{
 fprintf(opt_file, "Arguments : %.200s\n", e_prog.arguments);
 return 0;
}
int plant_vfprintf(FILE *opt_file, va_list ap)
{
 vfprintf(opt_file, "x", ap);
 return 0;
}
int plant_dprintf(FILE *opt_file)
{
 dprintf(fileno(opt_file), "Arguments : %s\n", e_prog.arguments);
 return 0;
}
int plant_write(FILE *fp)
{
 write(fileno(fp), e_prog.arguments, 3);
 return 0;
}
int plant_fputc_loop(FILE *opt_file, const char *t)
{
 for (; *t; t++)
  fputc(*t, opt_file);
 return 0;
}
int plant_helper(FILE *opt_file)
{
 e_opt_put_text(opt_file, "Arguments", "x");
 put_it_somehow(opt_file, e_prog.arguments);
 return 0;
}
int plant_fputs_variable(FILE *fp)
{
 fputs(e_prog.arguments, fp);
 return 0;
}
int plant_other_name(FILE *fp)
{
 fprintf(fp, "x : %s\n", e_prog.arguments);
 return 0;
}
static int e_opt_lines_load(const char *path, FILE *fp)
{
 fprintf(fp, "%s\n", "an old line");
 return 0;
}
int plant_round_the_stream(FILE *opt_file)
{
 e_opt_put_text(opt_file, "Arguments", "x");
 dprintf(2, "Arguments : %s\n", e_prog.arguments);
 return 0;
}
int plant_stream_by_another_function(const char *path)
{
 FILE *fp;

 fp = open_it_somehow(path);
 fprintf(fp, "x : %d\n", 1);
 return 0;
}
int plant_alias(FILE *opt_file)
{
 FILE *g = opt_file;

 fprintf(g, "x : %s\n", e_prog.arguments);
 fputs("[x]\n", opt_file);
 return 0;
}
int fine_numbers_and_literals(FILE *opt_file)
{
 fprintf(opt_file, "Autosave : %d\n", 1);
 fputs("[x]\n", opt_file);
 fputc('\n', opt_file);
 e_opt_put_text(opt_file, "Arguments", e_prog.arguments);
 return 0;
}
EOF
cp "$WORK/we_opt.c" "$WORK/we_prog.c"
cat > "$WORK/we_planted.c" <<'EOF'
void p(void) { FILE *f = wpe_write_stream_open("x", &o); }
EOF
seen=$(scan_r1 "$WORK" | grep '^we_opt.c')
for fn in plant_format_next_line plant_format_in_macro plant_second_string plant_precision \
          plant_vfprintf plant_dprintf plant_write plant_fputc_loop plant_helper \
          plant_fputs_variable plant_other_name plant_round_the_stream \
          plant_stream_by_another_function plant_alias; do
  case $seen in
    *"in $fn:"*) ;;
    *) echo "check-optline.sh: blind: the planted $fn was not named"; BAD=1 ;;
  esac
done
for fn in e_opt_lines_load fine_numbers_and_literals; do
  case $seen in
    *"in $fn:"*) echo "check-optline.sh: the allowed code $fn was named"; BAD=1 ;;
  esac
done
case $(scan_r3 "$WORK") in
  *we_planted.c*) ;;
  *) echo "check-optline.sh: blind: a source that opens a stream was not named"; BAD=1 ;;
esac

[ "$BAD" = 0 ] && echo "check-optline.sh: ok"
exit "$BAD"
