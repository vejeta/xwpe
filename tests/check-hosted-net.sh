#!/bin/sh
# check-hosted-net.sh -- what network a hosted program gets is decided in one place.
#
# A hosted program (an engine the editor starts inside the sandbox, or the
# user's own command) gets the internet, the user's list, or the host's own
# network.  One function in we_contain.c decides which, and the route table
# that refuses this machine and the local network is built in one place with
# every line failing closed.  A profile that names its own network, a caller
# that picks a twin by the web switch, a second reader of a profile's net, or a
# route line that cannot fail the start is a way around it.
#
#   check-hosted-net.sh [--srcdir DIR] [--red FILE] [--no-red] [--selftest]
#
# Clauses, read from we_contain.c, we_contain.h, we_ai.c, we_ai_host.c and
# we_ai_egress.c with comments blanked:
#
#  C1  every profile initialiser that holds WPE_CONTAIN_VIEW_HOST holds
#      WPE_CONTAIN_NET_HOSTED and no other WPE_CONTAIN_NET_ word.
#  C2  WPE_CONTAIN_NET_HOSTED is used only in contain_net_in_force and
#      contain_in_namespaces; contain_hosted_net is called only from those,
#      the report and the hosted note.
#  C2b no function but contain_net_in_force and contain_hosted_net reads `p->net`.
#  C3  no profile named *_web with a host view exists (wpe_contain_cli_text_web,
#      wpe_contain_host_claude_web), and no function of we_ai.c or we_ai_host.c
#      tests the web switch on the way to a host-view profile.
#  C4  every route line the script runs ends `|| exit 1`; a route type word
#      (blackhole, prohibit, unreachable) is a string only in the script builders.
#  C5  computed: no CIDR of we_contain.c holds the sandbox's own link 192.0.2.0/24
#      or the lookup forward address 192.0.2.3; once an IPv6 table exists
#      (fc00::/7) the NAT64 prefix 64:ff9b:: is in it too.
#  C6  the refusal sink is called only from the proxy's refusal functions, and
#      the sink does not name the pane.
#  C8  CONTAIN_PASTA_OUT_PORTS (the forwarded ports) is written only by
#      contain_argv_pasta_port.
#  C9  contain_argv_flags holds --unshare-user and --cap-drop ALL, and every
#      function that starts the pasta script also calls contain_argv_flags after
#      it: the program has no capability over the network namespace whose
#      routes refuse it.
#  C10 the proxy variable names (HTTPS_PROXY) are spelled in one list.
#
# The offenders of the head are in tests/hosted-net.red, one `key<TAB>finding`
# line each: the check is green with them, red for a new one, and red when one
# is gone (the owner landed: remove the line).  --no-red prints every offender.
# --selftest runs only the canaries: a clean fixture that must pass and one
# fixture per clause that must be named, so a scan gone blind fails.
# Exit: 0 clean, 1 offenders or a blind scanner.

SRCDIR=${srcdir:-.}
BAD=1
SELFTEST_ONLY=
NO_RED=
HERE=$(cd "$(dirname "$0")" && pwd)
RED=$HERE/hosted-net.red

while [ $# -gt 0 ]; do
  case $1 in
    --srcdir) shift; SRCDIR=$1 ;;
    --red) shift; RED=$1 ;;
    --no-red) NO_RED=1 ;;
    --selftest) SELFTEST_ONLY=1 ;;
    -*) echo "check-hosted-net: unknown argument $1" >&2; exit $BAD ;;
  esac
  shift
done

. "$HERE/workdir.sh"
work_dir hosted-net $BAD
PROBLEMS=$WORK/problems
: > "$PROBLEMS"
problem() { echo "$*" >> "$PROBLEMS"; }

BLANK_C=$(cat "$HERE/blank-c.awk")

# scan0 DIR: the structural clauses, one `key -- what` line per offender.
# Strings are dropped, so a word in a string never counts as code.
scan0() {
  dir=$1
  files=
  for f in we_contain.c we_ai.c we_ai_host.c we_ai_egress.c; do
    [ -f "$dir/$f" ] && files="$files $dir/$f"
  done
  [ -f "$dir/we_contain.c" ] || { echo "C0|we_contain.c -- not in $dir"; return; }
  awk "$BLANK_C"'
  function base(path,   b) { b = path; sub(/.*\//, "", b); return b }
  function word_set(text, prefix,   w, n, i, out) {
    # the distinct words of text that start with prefix, space separated
    out = ""
    n = split(text, w, /[^A-Za-z0-9_]+/)
    for (i = 1; i <= n; i++)
      if (index(w[i], prefix) == 1 && index(out " ", " " w[i] " ") == 0) out = out " " w[i]
    return out
  }
  function end_block(   words, n, w, i, bad, hosted) {
    if (blk ~ /WPE_CONTAIN_VIEW_HOST/) {
      words = word_set(blk, "WPE_CONTAIN_NET_")
      n = split(words, w, " "); bad = ""; hosted = 0
      for (i = 1; i <= n; i++) {
        if (w[i] == "WPE_CONTAIN_NET_HOSTED") hosted = 1; else bad = bad " " w[i]
      }
      if (!hosted || bad != "")
        print "C1|" blkname " -- a host-view profile must say WPE_CONTAIN_NET_HOSTED alone (has:" (bad == "" ? " none" : bad) ")"
    }
    inblock = 0
  }
  FNR == 1 { blank_incom = 0; fn = ""; inblock = 0; file = base(FILENAME) }
  {
    code = blank_c($0, 0)
    if (inblock) { blk = blk " " code; if (code ~ /\};[ \t]*$/) end_block(); next }
    if (code ~ /^(static )?(const )?WpeContainProfile[ \t]+[A-Za-z_0-9]+[ \t]*=[ \t]*\{/ ) {
      inblock = 1; blk = code
      blkname = code; sub(/^(static )?(const )?WpeContainProfile[ \t]+/, "", blkname); sub(/[^A-Za-z_0-9].*/, "", blkname)
      if (code ~ /\};[ \t]*$/) end_block()
      next
    }
    if (code ~ /^}/) { fn = ""; next }
    if (code ~ /^[A-Za-z_]/ && code ~ /\(/ && code !~ /;[ \t]*$/) {
      head = code; sub(/\(.*/, "", head); n = split(head, p, /[^A-Za-z0-9_]+/); fn = p[n]
    }
    if (code ~ /^[ \t]*#/) next
    top = (fn == "")
    if (file == "we_contain.c") {
      if (code ~ /WPE_CONTAIN_NET_HOSTED/ && !top && fn != "contain_net_in_force" && fn != "contain_in_namespaces")
        print "C2|" fn " -- WPE_CONTAIN_NET_HOSTED used outside the owner'"'"'s callers"
      if (code ~ /contain_hosted_net[ \t]*\(/ && fn != "contain_hosted_net" && fn != "contain_net_in_force" &&
          fn != "contain_in_namespaces" && fn !~ /report/ && fn !~ /hosted_note/)
        print "C2|" fn " -- contain_hosted_net called outside the owner'"'"'s callers"
      if (code ~ /(^|[^A-Za-z0-9_])p->net([^A-Za-z0-9_]|$)/ && fn != "contain_net_in_force" && fn != "contain_hosted_net")
        print "C2b|" fn " -- reads the profile'"'"'s own net"
      if (code ~ /CONTAIN_PASTA_OUT_PORTS/ && fn != "contain_argv_pasta_port")
        print "C8|" fn " -- writes the forwarded ports"
      if (code ~ /contain_argv_pasta[ \t]*\(/ && fn != "contain_argv_pasta") { pasta_line[fn] = FNR; pasta_fn[fn] = 1 }
      if (code ~ /contain_argv_flags[ \t]*\(/ && fn != "contain_argv_flags") { flags_line[fn] = FNR }
      if (fn == "contain_argv_flags") {
        if (code ~ /CONTAIN_BW_USER/) f_user = 1
        if (code ~ /CONTAIN_BW_CAPS/) f_caps = 1
        f_seen = 1
      }
      if (code ~ /(^|[^A-Za-z0-9_])ai_pane([^A-Za-z0-9_]|$)/)
        print "C6|we_contain.c -- the refusal sink names the pane"
    }
    if (code ~ /wpe_contain_(cli_text|host_claude)_web/) {
      name = code; sub(/.*wpe_contain_/, "wpe_contain_", name); sub(/_web.*/, "_web", name)
      print "C3|" file ":" name " -- a host-view profile picked by the web switch"
    }
    if (file == "we_ai.c" || file == "we_ai_host.c") {
      if (code ~ /wpe_ai_web_state[ \t]*\(/) web_fn[file ":" fn] = 1
      if (code ~ /wpe_contain_(cli_text|host_claude|host_command|local_model)/) prof_fn[file ":" fn] = 1
    }
    if (code ~ /wpe_contain_refusal_report[ \t]*\(/ && file != "we_contain.c") {
      if (file != "we_ai_egress.c" || (fn != "egress_refuse" && fn !~ /^ollama_.*refus/))
        print "C6|" file ":" fn " -- calls the refusal sink"
    }
  }
  END {
    for (k in web_fn) if (k in prof_fn) print "C3|" k " -- tests the web switch on the way to a host-view profile"
    for (k in pasta_fn)
      if (!(k in flags_line) || flags_line[k] < pasta_line[k])
        print "C9|" k " -- starts the pasta script without bubblewrap'"'"'s capability drop after it"
    if (f_seen && (!f_user || !f_caps)) print "C9|contain_argv_flags -- lacks --unshare-user or --cap-drop ALL"
  }' $files
}

# scan1 DIR: the clauses that read strings (comments blanked, strings kept).
scan1() {
  dir=$1
  [ -f "$dir/we_contain.c" ] || return
  awk "$BLANK_C"'
  function ip2n(s,   o) { split(s, o, "."); return ((o[1] * 256 + o[2]) * 256 + o[3]) * 256 + o[4] }
  function overlaps(cidr, lo2, hi2,   p, lo, hi, size) {
    split(cidr, p, "/"); size = 2 ^ (32 - p[2]); lo = ip2n(p[1]); lo = lo - (lo % size); hi = lo + size - 1
    return !(hi < lo2 || lo > hi2)
  }
  FNR == 1 { blank_incom = 0; fn = "" }
  {
    code = blank_c($0, 1)
    if (code ~ /^}/) { fn = ""; next }
    if (code ~ /^[A-Za-z_]/ && code ~ /\(/ && code !~ /;[ \t]*$/ && code !~ /^[A-Za-z_ \t]*\[\]/) {
      head = code; sub(/\(.*/, "", head); n = split(head, p, /[^A-Za-z0-9_]+/); fn = p[n]
    }
    if (code ~ /^[ \t]*#/) next
    if (code ~ /route replace/ && code ~ /"/ && code !~ /\|\| exit 1/)
      print "C4|" fn " -- a route line that does not end || exit 1"
    if (code ~ /"[^"]*(blackhole|prohibit|unreachable)[^"]*"/ && fn !~ /script/ && fn !~ /refused_table/)
      print "C4b|" fn " -- a route type word outside the script builders"
    rest = code
    while (match(rest, /"[0-9]+\.[0-9]+\.[0-9]+\.[0-9]+\/[0-9]+"/)) {
      cidr = substr(rest, RSTART + 1, RLENGTH - 2); rest = substr(rest, RSTART + RLENGTH)
      if (overlaps(cidr, 3221225984, 3221226239) || overlaps(cidr, 3221225987, 3221225987))
        print "C5|" cidr " -- holds the sandbox'"'"'s own link or the lookup forward address"
    }
    if (code ~ /"fc00::\/7"/) ipv6_table = 1
    if (code ~ /"64:ff9b::/) nat64 = 1
    if (code ~ /"HTTPS_PROXY"/) proxy_lists++
  }
  END {
    if (ipv6_table && !nat64) print "C5|64:ff9b::/96 -- an IPv6 table with no NAT64 prefix"
    if (proxy_lists > 1) print "C10|HTTPS_PROXY -- spelled in " proxy_lists " lists, not one"
  }' "$dir/we_contain.c"
}

scan() {
  scan0 "$1"
  scan1 "$1"
}

# One fixture tree: files of the right shape, and what to plant in them.
fixture() {
  dir=$1
  mkdir -p "$dir"
  cat > "$dir/we_contain.c" <<'EOF'
const WpeContainProfile wpe_contain_cli_text = {
 .name = "cli-text", .view = WPE_CONTAIN_VIEW_HOST, .net = WPE_CONTAIN_NET_HOSTED,
 .signing = 0 };
const WpeContainProfile wpe_contain_tool = {
 .name = "tool", .view = WPE_CONTAIN_VIEW_NS, .net = WPE_CONTAIN_NET_OFF };
static const char *const contain_proxy_names[] = { "HTTPS_PROXY", "NO_PROXY", NULL };
static const char *const contain_ranges[] = { "10.0.0.0/8", "192.0.0.0/24", NULL };
static void contain_hosted_net(const WpeContainProfile *p, ContainHostedNet *out)
{
 out->net = WPE_CONTAIN_NET_OPEN;
}
static int contain_net_in_force(const WpeContainProfile *p, const WpeContainSystem *sys)
{
 if (p->net == WPE_CONTAIN_NET_HOSTED) {
  contain_hosted_net(p, &h);
  return h.net;
 }
 return WPE_CONTAIN_NET_OFF;
}
static int contain_in_namespaces(const WpeContainProfile *p, const WpeContainSystem *sys)
{
 return contain_hosted_net(p, &h);
}
static int contain_script_add(WpeFmtText *t)
{
 return wpe_fmt_add(t, " \"$IP\" route replace blackhole %s || exit 1;", x);
}
static int contain_argv_pasta_port(ContainVec *a)
{
 return contain_vec_add2(a, CONTAIN_PASTA_OUT_PORTS, "none");
}
static int contain_argv_flags(ContainVec *a)
{
 contain_vec_add(a, CONTAIN_BW_USER);
 contain_vec_add2(a, CONTAIN_BW_CAPS, "ALL");
 return 0;
}
char **wpe_contain_ns_argv(const WpeContainView *v)
{
 contain_argv_pasta(&a, v);
 contain_argv_flags(&a, v);
 return 0;
}
EOF
  cat > "$dir/we_ai.c" <<'EOF'
static int ai_claudecli_spawn(void)
{
 return wpe_contain_start(&wpe_contain_cli_text);
}
static int ai_capture(void)
{
 return wpe_ai_web_state() == 1 ? wpe_contain_start(&wpe_contain_tool_web) : 0;
}
EOF
  cat > "$dir/we_ai_host.c" <<'EOF'
static const WpeContainProfile *host_profile(const char *c)
{
 return &wpe_contain_host_command;
}
EOF
  cat > "$dir/we_ai_egress.c" <<'EOF'
static void egress_refuse(void)
{
 wpe_contain_refusal_report(0);
}
EOF
}

expect() {   # expect NAME CLAUSE: the scan of the current fixture must name CLAUSE
  out=$(scan "$FIX")
  case $out in
    *"$2|"*) ;;
    *) problem "selftest: the fixture '$1' was not named by $2 (got: $out)" ;;
  esac
}

plant() {    # plant FILE: append stdin to a file of the fixture
  cat >> "$FIX/$1"
}

selftest() {
  FIX=$WORK/fix
  fixture "$FIX"
  out=$(scan "$FIX")
  [ -z "$out" ] || problem "selftest: the clean fixture was named: $out"
  fixture "$FIX"; plant we_contain.c <<'EOF'
const WpeContainProfile wpe_contain_x = {
 .name = "x", .view = WPE_CONTAIN_VIEW_HOST, .net = WPE_CONTAIN_NET_ENDPOINT };
EOF
  expect "a host-view profile that names its own network" C1
  fixture "$FIX"; plant we_contain.c <<'EOF'
const WpeContainProfile wpe_contain_y = {
 .name = "y", .view = WPE_CONTAIN_VIEW_HOST };
EOF
  expect "a host-view profile that names none" C1
  fixture "$FIX"; plant we_contain.c <<'EOF'
static void contain_other(int n)
{
 if (n == WPE_CONTAIN_NET_HOSTED)
  return;
}
EOF
  expect "the hosted word compared elsewhere" C2
  fixture "$FIX"; plant we_contain.c <<'EOF'
static void contain_other2(const WpeContainProfile *p)
{
 contain_hosted_net(p, &h);
}
EOF
  expect "the owner called from elsewhere" C2
  fixture "$FIX"; plant we_contain.c <<'EOF'
static int contain_endpoint_of(const WpeContainProfile *p)
{
 return p->net != 1;
}
EOF
  expect "a second reader of the profile's net" C2b
  fixture "$FIX"; plant we_ai.c <<'EOF'
static int ai_other(void)
{
 if (wpe_ai_web_state() == 1)
  return wpe_contain_start(&wpe_contain_cli_text);
 return 0;
}
EOF
  expect "a caller that tests the web switch" C3
  fixture "$FIX"; plant we_ai_host.c <<'EOF'
static const WpeContainProfile *host_twin(void)
{
 return &wpe_contain_host_claude_web;
}
EOF
  expect "a host-view twin" C3
  fixture "$FIX"; plant we_contain.c <<'EOF'
static int contain_script_more(WpeFmtText *t)
{
 return wpe_fmt_add(t, " \"$IP\" route replace blackhole %s/32;", x);
}
EOF
  expect "a route line that cannot fail the start" C4
  fixture "$FIX"; plant we_contain.c <<'EOF'
static const char *contain_say(void)
{
 return "the route is a blackhole";
}
EOF
  expect "a route type word outside the builders" C4b
  fixture "$FIX"; plant we_contain.c <<'EOF'
static const char *const contain_more[] = { "192.0.0.0/22", NULL };
EOF
  expect "a range that holds the sandbox's link" C5
  fixture "$FIX"; plant we_contain.c <<'EOF'
static const char *const contain_v6[] = { "fc00::/7", NULL };
EOF
  expect "an IPv6 table with no NAT64 prefix" C5
  fixture "$FIX"; plant we_ai_egress.c <<'EOF'
static void egress_other(void)
{
 wpe_contain_refusal_report(0);
}
EOF
  expect "the sink called from elsewhere" C6
  fixture "$FIX"; plant we_contain.c <<'EOF'
static void contain_sink(void)
{
 ai_pane(0);
}
EOF
  expect "the sink naming the pane" C6
  fixture "$FIX"; plant we_contain.c <<'EOF'
static int contain_second_ports(ContainVec *a)
{
 return contain_vec_add2(a, CONTAIN_PASTA_OUT_PORTS, "80");
}
EOF
  expect "a second writer of the forwarded ports" C8
  fixture "$FIX"
  awk '!/CONTAIN_BW_CAPS/' "$FIX/we_contain.c" > "$FIX/t.c" && mv "$FIX/t.c" "$FIX/we_contain.c"
  expect "no capability drop" C9
  fixture "$FIX"
  awk '!/contain_argv_flags\(&a, v\)/' "$FIX/we_contain.c" > "$FIX/t.c" && mv "$FIX/t.c" "$FIX/we_contain.c"
  expect "a pasta script with no drop after it" C9
  fixture "$FIX"; plant we_contain.c <<'EOF'
static const char *const contain_route_names[] = { "HTTPS_PROXY", "SSL_CERT_FILE", NULL };
EOF
  expect "a second list of the proxy variables" C10
}

# red_keys FILE: the keys of the red file, one per line.
red_keys() {
  [ -f "$1" ] || return 0
  awk -F'\t' '!/^#/ && NF >= 1 && $1 != "" { print $1 }' "$1" | sort -u
}

selftest
if [ -z "$SELFTEST_ONLY" ]; then
  scan "$SRCDIR" | sort -u > "$WORK/found"
  sed 's/ -- .*//' "$WORK/found" | sort -u > "$WORK/found.keys"
  if [ -n "$NO_RED" ]; then
    cat "$WORK/found" >> "$PROBLEMS"
  else
    red_keys "$RED" > "$WORK/red.keys"
    while IFS= read -r key; do
      grep -qxF "$key" "$WORK/red.keys" || problem "$(grep -F "$key -- " "$WORK/found" | head -1)"
    done < "$WORK/found.keys"
    while IFS= read -r key; do
      grep -qxF "$key" "$WORK/found.keys" || problem "$key -- stale: no longer an offender, remove the line from $(basename "$RED")"
    done < "$WORK/red.keys"
  fi
fi

if [ -s "$PROBLEMS" ]; then
  sed 's/^/check-hosted-net: /' "$PROBLEMS" >&2
  exit $BAD
fi
exit 0
