#!/bin/sh
# check-contain-names.sh -- what the open network gives a command for names has
# one owner: the names decision and the one place that spells pasta's options.
#
# With the network open a command asks its names of one address inside
# pasta's own link, forwarded to the machine's first IPv4 resolver (ports 53
# and 853).  That is the one exception to "nothing of the machine is mapped
# in".  It stays one exception only while the words that make it, and the
# options that keep everything else out, stay where the owner put them.
#
#   check-contain-names.sh [--srcdir DIR]
#
# Rules (comment lines are not read):
#  1. In we_contain.c the system's resolver file (CONTAIN_RESOLV_FILE) is
#     named only in contain_dns_system.
#  2. The three pasta option words (--dns, --dns-forward, --dns-host) are
#     spelled once each, in their #define, and the macros that hold them are
#     used only in contain_argv_dns_options.
#  3. In contain_argv_dns_options `--dns none` is added before the forward
#     and the host: after them it switches the forward off.
#  4. contain_pasta_flags still holds, as written, --no-map-gw,
#     --map-host-loopback none, --map-guest-addr none, -t none, -u none,
#     -U none, and the forwarded-port word of -T stays "none" (never auto or a
#     range): no mapping of the machine, no forwarded port.
#  5. CONTAIN_DNS_ADDR lies inside pasta's own network (the -a and -n of the
#     flags) and inside no entry of contain_refused_v4.
#  6. The identity handed to git work (a name and an address, personal data)
#     is named by no trace, pane or format call: no such call names the
#     fields that hold it (user_name, user_email, contain_identity_name,
#     contain_identity_email), and the one function that hands it traces
#     only a count (a trace line in it has no %s).
#
# Canaries: each rule's scan over a planted offender must name it, and over a
# planted well-formed file must not; a scan that fails either is wrong and
# fails the script.
#
# Exit: 0 clean, 1 offender or a wrong scanner.

SRCDIR=${srcdir:-.}
while [ $# -gt 0 ]; do
  case $1 in
    --srcdir) shift; SRCDIR=$1 ;;
    *) echo "check-contain-names: unknown argument $1" >&2; exit 1 ;;
  esac
  shift
done

# outside FILE REGEX FUNCTIONS: the lines of FILE that match REGEX outside the
# functions named in FUNCTIONS (a "|"-separated list), as "file:line: text".
# A #define line and a comment are not read.
outside() {
  awk -v re="$2" -v ok="|$3|" -v file="$1" '
    /^[[:space:]]*(\/\*|\/\/|\*([[:space:]\/]|$))/ { next }
    /^[[:space:]]*#[[:space:]]*define/ { next }
    /^}/ { fn = ""; next }
    match($0, /^[a-z][A-Za-z_0-9 \*]*[ \*][a-z_][a-z_0-9]*\(/) && $0 !~ /;[[:space:]]*$/ {
      head = substr($0, 1, RLENGTH - 1)
      n = split(head, parts, /[ \*]/)
      fn = parts[n]
    }
    $0 ~ re && index(ok, "|" fn "|") == 0 { printf "%s:%d: %s\n", file, NR, $0 }
  ' "$1"
}

# literal FILE REGEX: every non-comment line of FILE that matches REGEX.
literal() {
  grep -HnE "$2" "$1" 2>/dev/null | grep -vE '^[^:]*:[0-9]+:[[:space:]]*(/\*|//|\*([[:space:]/]|$))'
}

resolver_file()  { outside "$1" 'CONTAIN_RESOLV_FILE' contain_dns_system; }
option_macros()  { outside "$1" 'CONTAIN_DNS_OPT_(NONE|FORWARD|HOST)' contain_argv_dns_options; }
# the option words spelled out anywhere but a #define: the quoted word alone
option_spelled() { literal "$1" '"--dns(-forward|-host)?"' | grep -v '#[[:space:]]*define'; }
# a line that adds --dns none after one that adds the forward or the host, in the options function
dns_order() {
  awk -v file="$1" '
    /^[[:space:]]*(\/\*|\/\/|\*([[:space:]\/]|$))/ { next }
    /^}/ { fn = ""; next }
    match($0, /^[a-z][A-Za-z_0-9 \*]*[ \*][a-z_][a-z_0-9]*\(/) && $0 !~ /;[[:space:]]*$/ {
      head = substr($0, 1, RLENGTH - 1)
      n = split(head, parts, /[ \*]/)
      fn = parts[n]
    }
    fn == "contain_argv_dns_options" && /CONTAIN_DNS_OPT_(FORWARD|HOST)/ { later = NR }
    fn == "contain_argv_dns_options" && /CONTAIN_DNS_OPT_NONE/ && later {
      printf "%s:%d: --dns none comes after the forward options: %s\n", file, NR, $0
    }
  ' "$1"
}

# identity_said FILE: a trace, pane or format call that names a field holding the identity, or a trace
# call with a %s inside the function that hands it.
identity_said() {
  awk -v file="$1" '
    /^[[:space:]]*(\/\*|\/\/|\*([[:space:]\/]|$))/ { next }
    /^}/ { fn = ""; next }
    match($0, /^[a-z][A-Za-z_0-9 \*]*[ \*][a-z_][a-z_0-9]*\(/) && $0 !~ /;[[:space:]]*$/ {
      head = substr($0, 1, RLENGTH - 1)
      n = split(head, parts, /[ \*]/)
      fn = parts[n]
    }
    /(wpe_ai_trace|wpe_child_trace_note|ai_pane[a-z_]*|wpe_ai_pane_[a-z]+|WPE_FMT_SHOWN|wpe_fmt_shown|snprintf)[[:space:]]*\(.*[^A-Za-z_](user_name|user_email|contain_identity_name|contain_identity_email)([^A-Za-z_]|$)/ {
      printf "%s:%d: a call names the identity: %s\n", file, NR, $0
    }
    fn == "wpe_ai_git_identity_hand" && /wpe_ai_trace[[:space:]]*\(.*%s/ {
      printf "%s:%d: the identity function traces a text: %s\n", file, NR, $0
    }
  ' "$1"
}

# flags_missing FILE: the words contain_pasta_flags must hold, each as written, that it does not.
flags_missing() {
  block=$(awk '/contain_pasta_flags\[\] *=/ { on = 1 } on { print } on && /};/ { exit }' "$1" | tr -d '\n')
  for want in '"--no-map-gw"' '"--map-host-loopback", "none"' '"--map-guest-addr", "none"' \
              '"-t", "none"' '"-u", "none"' '"-U", "none"'; do
    case $block in
      *"$want"*) ;;
      *) echo "$1: contain_pasta_flags no longer holds $want" ;;
    esac
  done
  if ! grep -qE '^#define CONTAIN_PASTA_NO_PORT[[:space:]]+"none"' "$1"; then
    echo "$1: the forwarded-port word is no longer \"none\""
  fi
}

# The whole flag table, as it is expected to be: nothing added at the end (pasta takes the last of a repeated
# option, so a second --map-host-loopback would map the machine back in), nothing changed.
FLAGS_EXPECTED='"--config-net", "--quiet", "--foreground", "--no-map-gw", "--map-host-loopback", "none", "--map-guest-addr", "none", "-4", "-a", "192.0.2.2", "-n", "24", "-g", "192.0.2.1", "-t", "none", "-u", "none", "-U", "none", NULL'

# flags_exact FILE: the flag table is not the expected one, however many times an option is given in it.
flags_exact() {
  block=$(awk '/contain_pasta_flags\[\] *=/ { on = 1; next } on && /};/ { exit } on { print }' "$1" | tr '\n' ' ' | tr -s ' ' | sed 's/^ //; s/ $//')
  if [ "$block" != "$FLAGS_EXPECTED" ]; then
    echo "$1: contain_pasta_flags is not the expected table: $block"
  fi
}

# option_counts FILE: each pasta option word is spelled exactly once in FILE, defines included.
option_counts() {
  for word in '"--dns"' '"--dns-forward"' '"--dns-host"' '"--map-host-loopback"' '"--map-guest-addr"' '"--no-map-gw"'; do
    count=$(grep -c -F -e "$word" "$1")
    if [ "$count" != 1 ]; then
      echo "$1: $word is spelled $count times, once is the rule"
    fi
  done
}

# option_elsewhere DIR: another C file of the editor that spells a pasta option.
option_elsewhere() {
  for f in "$1"/*.c; do
    case $f in */we_contain.c) continue ;; esac
    grep -HnF -e '"--dns' -e '"--map-host-loopback"' -e '"--map-guest-addr"' -e '"--no-map-gw"' "$f" 2>/dev/null
  done
}

# addr_text FILE: the forward address, as text.
addr_text() { sed -n 's/^#define CONTAIN_DNS_ADDR[[:space:]]*"\([0-9.]*\)".*/\1/p' "$1"; }

# to_int A.B.C.D: the address as a number.
to_int() {
  IFS=. read -r a b c d <<EOF
$1
EOF
  echo $(( (a << 24) | (b << 16) | (c << 8) | d ))
}

# in_prefix ADDRESS PREFIX/LENGTH: 0 when the address lies inside the prefix.
in_prefix() {
  p=${2%/*}; len=${2#*/}
  mask=$(( (0xFFFFFFFF << (32 - len)) & 0xFFFFFFFF ))
  [ $(( $(to_int "$1") & mask )) -eq $(( $(to_int "$p") & mask )) ]
}

# addr_scope FILE: where the forward address is wrong: outside pasta's network or inside a refused range.
addr_scope() {
  addr=$(addr_text "$1")
  if [ -z "$addr" ]; then
    echo "$1: CONTAIN_DNS_ADDR is not defined as a plain address"
    return
  fi
  guest=$(grep -A4 'contain_pasta_flags\[\] *=' "$1" | sed -n 's/.*"-a", "\([0-9.]*\)", "-n", "\([0-9]*\)".*/\1\/\2/p')
  if [ -z "$guest" ]; then
    echo "$1: the flags' -a and -n are not found"
  elif ! in_prefix "$addr" "$guest"; then
    echo "$1: $addr is outside pasta's own network $guest"
  fi
  for range in $(awk '/contain_refused_v4\[\] *=/ { on = 1 } on { print } on && /NULL/ { exit }' "$1" | grep -oE '"[0-9.]+/[0-9]+"' | tr -d '"'); do
    if in_prefix "$addr" "$range"; then
      echo "$1: $addr lies inside the refused range $range"
    fi
  done
}

. "$(dirname "$0")/workdir.sh"
work_dir check-contain-names 1
TMP=$WORK

expect_named() {   # expect_named WHAT FILE SCAN...: the scan must name the planted file
  what=$1; file=$2; shift 2
  if [ -z "$("$@" "$file")" ]; then
    echo "check-contain-names: the scan does not see a planted offender (blind): $what" >&2
    exit 1
  fi
}
expect_quiet() {   # expect_quiet WHAT FILE SCAN...: the scan must not name the well-formed file
  what=$1; file=$2; shift 2
  if [ -n "$("$@" "$file")" ]; then
    echo "check-contain-names: the scan names a well-formed file: $what" >&2
    exit 1
  fi
}

cat_file() { printf '%s\n' "$2" > "$TMP/$1"; echo "$TMP/$1"; }

# swap FROM TO: standard input with the first FROM of each line (a plain text, no pattern) replaced by TO.
swap() {
  awk -v from="$1" -v to="$2" '{ at = index($0, from); if (at) $0 = substr($0, 1, at - 1) to substr($0, at + length(from)); print }'
}

FLAGS_OK='static const char *const contain_pasta_flags[] = {
 "--config-net", "--quiet", "--foreground", "--no-map-gw",
 "--map-host-loopback", "none", "--map-guest-addr", "none", "-4",
 "-a", "192.0.2.2", "-n", "24", "-g", "192.0.2.1",
 "-t", "none", "-u", "none", "-U", "none", NULL
};
#define CONTAIN_PASTA_NO_PORT   "none"
static const char *const contain_refused_v4[] = {
 "0.0.0.0/8", "10.0.0.0/8", "100.64.0.0/10", "192.168.0.0/16", NULL
};
#define CONTAIN_DNS_ADDR        "192.0.2.3"'

WELL_FORMED=$(cat_file ok.c "/* CONTAIN_RESOLV_FILE and \"--dns\" in a comment */
#define CONTAIN_DNS_OPT_NONE \"--dns\"
static int contain_dns_system(WpeContainDns *n, int on)
{
 return contain_dns_decide(n, CONTAIN_RESOLV_FILE, contain_state, on);
}
static int contain_argv_dns_options(ContainVec *a, const WpeContainView *v)
{
 if (contain_vec_add2(a, CONTAIN_DNS_OPT_NONE, CONTAIN_PASTA_NO_PORT))
  return -1;
 return contain_vec_add2(a, CONTAIN_DNS_OPT_FORWARD, CONTAIN_DNS_ADDR) ||
        contain_vec_add2(a, CONTAIN_DNS_OPT_HOST, v->dns.host);
}
$FLAGS_OK")

RESOLVER_ELSEWHERE=$(cat_file c1.c 'static int contain_other(void)
{
 return fopen(CONTAIN_RESOLV_FILE, "r") != NULL;
}')
MACRO_ELSEWHERE=$(cat_file c2.c 'static int contain_argv_other(ContainVec *a)
{
 return contain_vec_add2(a, CONTAIN_DNS_OPT_FORWARD, "x");
}')
SPELLED_OUT=$(cat_file c3.c ' contain_vec_add2(a, "--dns-forward", "192.0.2.3");')
NONE_LAST=$(cat_file c4.c 'static int contain_argv_dns_options(ContainVec *a, const WpeContainView *v)
{
 contain_vec_add2(a, CONTAIN_DNS_OPT_FORWARD, CONTAIN_DNS_ADDR);
 contain_vec_add2(a, CONTAIN_DNS_OPT_HOST, v->dns.host);
 return contain_vec_add2(a, CONTAIN_DNS_OPT_NONE, CONTAIN_PASTA_NO_PORT);
}')
TOP_AUTO=$(cat_file c5.c "$(printf '%s\n' "$FLAGS_OK" | swap '#define CONTAIN_PASTA_NO_PORT   "none"' '#define CONTAIN_PASTA_NO_PORT   "auto"')")
GATEWAY_OPEN=$(cat_file c6.c "$(printf '%s\n' "$FLAGS_OK" | swap '"--no-map-gw",' '')")
LOOPBACK_MAPPED=$(cat_file c7.c "$(printf '%s\n' "$FLAGS_OK" | swap '"--map-host-loopback", "none"' '"--map-host-loopback", "auto"')")
IN_LAN=$(cat_file c8.c "$(printf '%s\n' "$FLAGS_OK" | swap '"192.0.2.3"' '"192.168.1.9"')")
OUT_OF_LINK=$(cat_file c9.c "$(printf '%s\n' "$FLAGS_OK" | swap '"192.0.2.3"' '"198.51.100.3"')")
expect_named 'the resolver file read outside the one function' "$RESOLVER_ELSEWHERE" resolver_file
expect_named 'an option macro used outside the options function' "$MACRO_ELSEWHERE" option_macros
expect_named 'an option word spelled out' "$SPELLED_OUT" option_spelled
expect_named '--dns none after the forward' "$NONE_LAST" dns_order
expect_named '-T auto' "$TOP_AUTO" flags_missing
expect_named 'the gateway mapped in' "$GATEWAY_OPEN" flags_missing
expect_named 'the host loopback mapped in' "$LOOPBACK_MAPPED" flags_missing
REPEATED_FLAG=$(cat_file c13.c "$(printf '%s\n' "$FLAGS_OK" | swap '"-t", "none", "-u", "none", "-U", "none", NULL' '"-t", "none", "-u", "none", "-U", "none", "--map-host-loopback", "192.0.2.9", NULL')")
SECOND_DEFINE=$(cat_file c14.c '#define CONTAIN_DNS_OPT_FORWARD "--dns-forward"
#define OTHER "--dns-forward"')
expect_named 'a flag repeated at the end of the table (the last one wins)' "$REPEATED_FLAG" flags_exact
expect_named 'a second definition of an option word' "$SECOND_DEFINE" option_counts
expect_quiet 'the table as expected' "$WELL_FORMED" flags_exact
expect_named 'a forward address inside a refused range' "$IN_LAN" addr_scope
expect_named 'a forward address outside pasta'"'"'s network' "$OUT_OF_LINK" addr_scope
IDENTITY_TRACED=$(cat_file c10.c ' wpe_ai_trace("who %s", f->user_email);')
IDENTITY_PANED=$(cat_file c11.c ' ai_pane(f, contain_identity_name, AI_ROLE_ERROR, 1);')
IDENTITY_TEXT=$(cat_file c12.c 'void wpe_ai_git_identity_hand(FENSTER *f)
{
 wpe_ai_trace("handed %s", who);
}')
IDENTITY_OK=$(cat_file ok2.c '/* user_name in a comment */
void wpe_ai_git_identity_hand(FENSTER *f)
{
 wpe_ai_trace("handed: %d of 2 values", count);
}
 f->user_name = strdup(value);')
expect_named 'a trace that names the identity field' "$IDENTITY_TRACED" identity_said
expect_named 'a pane line that names the identity field' "$IDENTITY_PANED" identity_said
expect_named 'a trace with text in the identity function' "$IDENTITY_TEXT" identity_said
expect_quiet 'a count in the identity function' "$IDENTITY_OK" identity_said
for quiet in resolver_file option_macros option_spelled dns_order flags_missing addr_scope; do
  expect_quiet "$quiet" "$WELL_FORMED" "$quiet"
done

CONTAIN="$SRCDIR/we_contain.c"
if [ ! -f "$CONTAIN" ]; then
  echo "check-contain-names: $CONTAIN is missing" >&2
  exit 1
fi
BAD=$(resolver_file "$CONTAIN"; option_macros "$CONTAIN"; option_spelled "$CONTAIN"; dns_order "$CONTAIN")
if [ -n "$BAD" ]; then
  echo "check-contain-names: the names options or the resolver file are used outside their owner:" >&2
  echo "$BAD" >&2
  exit 1
fi
BAD=$(for f in we_contain.c we_ai_ws.c we_gitfacts.c we_ai.c we_ai_ui.c; do [ -f "$SRCDIR/$f" ] && identity_said "$SRCDIR/$f"; done)
if [ -n "$BAD" ]; then
  echo "check-contain-names: the identity handed to git work is named by a trace, pane or format call:" >&2
  echo "$BAD" >&2
  exit 1
fi
BAD=$(flags_exact "$CONTAIN"; option_counts "$CONTAIN"; option_elsewhere "$SRCDIR")
if [ -n "$BAD" ]; then
  echo "check-contain-names: a pasta option is repeated, spelled twice or given in another file:" >&2
  echo "$BAD" >&2
  exit 1
fi
BAD=$(flags_missing "$CONTAIN"; addr_scope "$CONTAIN")
if [ -n "$BAD" ]; then
  echo "check-contain-names: the open network's one exception is no longer the only one (see the names design):" >&2
  echo "$BAD" >&2
  exit 1
fi
echo "check-contain-names: ok"
exit 0
