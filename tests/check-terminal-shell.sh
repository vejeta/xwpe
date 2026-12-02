#!/bin/sh
# check-terminal-shell.sh -- a terminal that runs the editor's script uses
# the editor's own sh, never the user's login shell.
#
# The debugger's helper contains sh syntax.  Handing its path to $SHELL -c
# makes a csh login shell parse it, and passing the path as shell text also
# makes quoting part of its meaning.  The shared terminal carrier instead
# names WPE_STARTPLAN_SHELL and the script as separate words.
#
#   check-terminal-shell.sh [--srcdir DIR]
#
# Rules:
#  1. user_shell has no consumer outside we_main.c and the interactive
#     WPE_WORD_PROGRAM line of e_shell_plan in we_fl_unix.c.  Its declaration
#     in a header is not a consumer.
#  2. no terminal carrier has a bare "-c": neither a WPE_WORD_CARRIER word
#     nor a carrier array may ask a shell to parse a script path.
#  3. the /bin/sh interpreter is spelled WPE_STARTPLAN_SHELL.  The macro's
#     definition and a script's #!/bin/sh line are not interpreter spellings.
#
# Canaries: each scan must name planted offenders and leave the allowed
# interactive shell, WPE_STARTPLAN_SHELL_OPT, non-carrier shell commands,
# macro definition, shebang and comments alone.
#
# Exit: 0 clean, 1 offender or a wrong scanner.

SRCDIR=${srcdir:-.}
while [ $# -gt 0 ]; do
  case $1 in
    --srcdir) shift; SRCDIR=$1 ;;
    *) echo "check-terminal-shell: unknown argument $1" >&2; exit 1 ;;
  esac
  shift
done

# Prints login-shell consumers other than the definition/read in we_main.c
# and the one interactive program word of e_shell_plan.
scan_login_shell() {
  grep -HnE '(^|[^A-Za-z0-9_])user_shell([^A-Za-z0-9_]|$)' "$@" 2>/dev/null |
    grep -vE '^(|.+/)we_main\.c:[0-9]+:' |
    grep -vE '^(|.+/)we_fl_unix\.c:[0-9]+:[[:space:]]*wpe_startplan_word\(plan, user_shell, WPE_WORD_PROGRAM, WPE_FROM_USER, NULL\);'
}

# Prints a bare -c in a start-plan carrier or in a carrier word array.  The
# named option macro and an ordinary, non-carrier argv are both allowed.
scan_carrier_option() {
  grep -HnE '"-c".*WPE_WORD_CARRIER|WPE_WORD_CARRIER.*"-c"|carrier.*"-c"|"-c".*carrier' "$@" 2>/dev/null
}

# Prints a literal /bin/sh interpreter outside its one macro definition.
# Comment lines and the different, complete #!/bin/sh script line are quiet.
scan_interpreter() {
  grep -HnF '"/bin/sh"' "$@" 2>/dev/null |
    grep -vE '^[^:]*:[0-9]+:[[:space:]]*(/\*|\*|//)' |
    grep -vE '^(|.+/)we_startplan\.h:[0-9]+:[[:space:]]*#define[[:space:]]+WPE_STARTPLAN_SHELL[[:space:]]+"/bin/sh"'
}

. "$(dirname "$0")/workdir.sh"
work_dir check-terminal-shell 1

# canary NAME RULE FILE TEXT EXPECT - plant one C or header line and require
# the selected scan to name it (EXPECT=hit) or leave it alone (EXPECT=quiet).
canary() {
  c_name=$1
  c_rule=$2
  c_file=$3
  c_text=$4
  c_expect=$5
  printf '%s\n' "$c_text" > "$WORK/$c_file"
  case $c_rule in
    login) c_got=$(scan_login_shell "$WORK/$c_file") ;;
    carrier) c_got=$(scan_carrier_option "$WORK/$c_file") ;;
    interpreter) c_got=$(scan_interpreter "$WORK/$c_file") ;;
  esac
  if [ "$c_expect" = hit ] && [ -z "$c_got" ]; then
    echo "check-terminal-shell: $c_name: planted offender was not named: $c_text" >&2
    return 1
  fi
  if [ "$c_expect" = quiet ] && [ -n "$c_got" ]; then
    echo "check-terminal-shell: $c_name: allowed line was named: $c_got" >&2
    return 1
  fi
  return 0
}

blind=0
canary login-other login other.c ' wpe_startplan_word(plan, user_shell, WPE_WORD_CARRIER, WPE_FROM_USER, NULL);' hit || blind=1
canary login-wrong-use login we_fl_unix.c ' char *shell = user_shell;' hit || blind=1
canary login-main-quiet login we_main.c 'char *e_hlp, *user_shell;' quiet || blind=1
canary login-plan-quiet login we_fl_unix.c '  wpe_startplan_word(plan, user_shell, WPE_WORD_PROGRAM, WPE_FROM_USER, NULL);' quiet || blind=1
canary carrier-word-hit carrier other.c ' wpe_startplan_word(plan, "-c", WPE_WORD_CARRIER, WPE_FROM_EDITOR, NULL);' hit || blind=1
canary carrier-list-hit carrier other.c ' char *carrier[] = { WPE_STARTPLAN_SHELL, "-c", script, NULL };' hit || blind=1
canary carrier-option-quiet carrier other.c ' wpe_startplan_word(plan, WPE_STARTPLAN_SHELL_OPT, WPE_WORD_CARRIER, WPE_FROM_EDITOR, NULL);' quiet || blind=1
canary non-carrier-quiet carrier other.c ' char *argv[] = { WPE_STARTPLAN_SHELL, "-c", script, NULL };' quiet || blind=1
canary interpreter-hit interpreter other.c ' argv[0] = "/bin/sh";' hit || blind=1
canary interpreter-macro-quiet interpreter we_startplan.h '#define WPE_STARTPLAN_SHELL     "/bin/sh"' quiet || blind=1
canary interpreter-use-quiet interpreter other.c ' argv[0] = WPE_STARTPLAN_SHELL;' quiet || blind=1
canary interpreter-shebang-quiet interpreter other.c ' fputs("#!/bin/sh\n", f);' quiet || blind=1
canary interpreter-comment-quiet interpreter other.c ' /* argv[0] = "/bin/sh"; */' quiet || blind=1
if [ "$blind" -ne 0 ]; then
  echo "check-terminal-shell: the scanner is wrong" >&2
  exit 1
fi

cd "$SRCDIR" || exit 1
[ -f we_main.c ] && [ -f we_fl_unix.c ] && [ -f we_startplan.h ] || {
  echo "check-terminal-shell: source files are missing under $SRCDIR" >&2
  exit 1
}
FOUND=$(scan_login_shell *.c)
if [ -n "$FOUND" ]; then
  echo "check-terminal-shell: user_shell is only for File > Shell's interactive WPE_WORD_PROGRAM:" >&2
  echo "$FOUND" >&2
  exit 1
fi
FOUND=$(scan_carrier_option *.c)
if [ -n "$FOUND" ]; then
  echo "check-terminal-shell: pass the script as its own carrier word, never as shell text after -c:" >&2
  echo "$FOUND" >&2
  exit 1
fi
FOUND=$(scan_interpreter *.c *.h)
if [ -n "$FOUND" ]; then
  echo "check-terminal-shell: spell the interpreter WPE_STARTPLAN_SHELL:" >&2
  echo "$FOUND" >&2
  exit 1
fi
echo "check-terminal-shell: ok"
exit 0
