#!/bin/sh
# check-egress-owner.sh -- the egress proxy reaches out in one place, after the judge.
#
# The proxy (we_ai_egress.c) is the one way out of a sandbox whose network is
# "endpoint".  What it tunnels to is decided before any connection is made:
# the credential, the port, the host list, and the address judge on every
# address the name resolved to.  A second connect, a lookup somewhere else, or
# a connect that does not come after the judge is a way around those.
#
#   check-egress-owner.sh [--srcdir DIR] [--selftest]
#
# Clauses, all read from we_ai_egress.c with comments and strings blanked:
#
#  E1 one connect.  connect( is called once, in egress_connect_next.
#  E2 lookups.  getaddrinfo( is called only in egress_resolve_thread (a name,
#     off the loop) and egress_begin_tunnel (a numeric address, which waits for
#     nothing).
#  E3 after the judge.  egress_connect_next is called only from
#     egress_have_addresses and egress_on_upstream (the next address of a list
#     the first already judged), and egress_have_addresses calls
#     egress_addrs_public, which calls wpe_egress_address_public, before it
#     calls egress_connect_next.
#  E4 no waits.  sleep(, usleep( and nanosleep( are called nowhere: the proxy
#     waits on the loop and on its timers.
#  E5 one owner of the credential.  The text Proxy-Authorization occurs in no
#     product source but we_ai_egress.c.
#  E6 exemptions are guarded.  `exempt = 1` (the connection skips the public-address
#     judge) is set only in a function that has already called egress_host_is_seam
#     (the test seam's host) or wpe_ollama_endpoint_local (the user's local model
#     server): no other path may choose an address for the proxy.
#
# --selftest runs only the canaries: a clean fixture that must pass and one
# fixture per clause that must be named, so a scan gone blind fails.
# Exit: 0 clean, 1 offenders or a blind scanner.

SRCDIR=${srcdir:-.}
BAD=1
SELFTEST_ONLY=
HERE=$(cd "$(dirname "$0")" && pwd)

while [ $# -gt 0 ]; do
  case $1 in
    --srcdir) shift; SRCDIR=$1 ;;
    --selftest) SELFTEST_ONLY=1 ;;
    -*) echo "check-egress-owner: unknown argument $1" >&2; exit $BAD ;;
  esac
  shift
done

. "$HERE/workdir.sh"
work_dir egress-owner $BAD
PROBLEMS=$WORK/problems
: > "$PROBLEMS"
problem() { echo "$*" >> "$PROBLEMS"; }

BLANK_C=$(cat "$HERE/blank-c.awk")

# scan DIR: print one line per offender of E1 to E5 in DIR's top folder.
scan() {
  dir=$1
  file=$dir/we_ai_egress.c
  if [ ! -f "$file" ]; then
    echo "E0 we_ai_egress.c is not in $dir"
    return
  fi
  awk "$BLANK_C"'
  FNR == 1 { blank_incom = 0 }
  { code[++total] = blank_c($0, 0) }
  END {
    for (i = 1; i <= total; i++) {
      line = code[i]
      if (line ~ /^[A-Za-z_]/ && line ~ /\(/ && line !~ /;[ \t]*$/) {
        head = line; sub(/\(.*/, "", head); n = split(head, p, /[^A-Za-z0-9_]+/); fn = p[n]
      }
      if (line ~ /[^A-Za-z0-9_]connect[ \t]*\(/) { nconnect++; if (fn != "egress_connect_next") print "E1 connect( in " fn " (line " i ")" }
      if (line ~ /getaddrinfo[ \t]*\(/ && fn != "egress_resolve_thread" && fn != "egress_begin_tunnel")
        print "E2 getaddrinfo( in " fn " (line " i ")"
      if (line ~ /egress_connect_next[ \t]*\(/ && fn != "egress_connect_next" &&
          fn != "egress_have_addresses" && fn != "egress_on_upstream")
        print "E3 egress_connect_next called from " fn " (line " i ")"
      if (fn == "egress_have_addresses") {
        if (line ~ /egress_addrs_public[ \t]*\(/ && !judged) judged = i
        if (line ~ /egress_connect_next[ \t]*\(/ && !called) called = i
      }
      if (line ~ /(egress_host_is_seam|wpe_ollama_endpoint_local)[ \t]*\(/) guarded[fn] = 1
      if (line ~ /exempt[ \t]*=[ \t]*1/ && !guarded[fn]) print "E6 exempt = 1 in " fn " (line " i ") without egress_host_is_seam or wpe_ollama_endpoint_local before it"
      if (fn == "egress_addrs_public" && line ~ /wpe_egress_address_public[ \t]*\(/) judge_used = 1
      if (line ~ /(^|[^A-Za-z0-9_])(sleep|usleep|nanosleep)[ \t]*\(/) print "E4 a sleep in " fn " (line " i ")"
    }
    if (nconnect != 1) print "E1 connect( is called " nconnect+0 " times, not once"
    if (!judged || !called || judged > called) print "E3 egress_have_addresses does not judge before it connects"
    if (!judge_used) print "E3 egress_addrs_public does not call the judge"
  }' "$file"
  for f in "$dir"/we_*.c; do
    [ "$f" = "$file" ] && continue
    grep -q 'Proxy-Authorization' "$f" 2>/dev/null && echo "E5 Proxy-Authorization in $(basename "$f")"
  done
}

# One fixture tree: a we_ai_egress.c of the right shape, and what to plant in it.
fixture() {
  dir=$1
  mkdir -p "$dir"
  cat > "$dir/we_ai_egress.c" <<'EOF'
static int egress_addrs_public(const struct addrinfo *l)
{
 return wpe_egress_address_public(l->ai_addr);
}
static int egress_connect_next(EgressConn *c)
{
 return connect(c->fd, c->a, c->n);
}
static void egress_have_addresses(EgressConn *c)
{
 if (!egress_addrs_public(c->list))
  return;
 egress_connect_next(c);
}
static void egress_on_upstream(int fd, void *d)
{
 egress_connect_next(d);
}
static void egress_begin_tunnel(EgressConn *c)
{
 if (egress_host_is_seam(c->srv, c->host))
  c->exempt = 1;
 getaddrinfo(c->host, 0, 0, 0);
}
static void *egress_resolve_thread(void *a)
{
 getaddrinfo(a, 0, 0, 0);
 return 0;
}
EOF
}

expect() {   # expect NAME CLAUSE: the scan of the current fixture must name CLAUSE
  out=$(scan "$FIX")
  case $out in
    *"$2"*) ;;
    *) problem "selftest: the fixture '$1' was not named by $2 (got: $out)" ;;
  esac
}

selftest() {
  FIX=$WORK/fix
  fixture "$FIX"
  out=$(scan "$FIX")
  [ -z "$out" ] || problem "selftest: the clean fixture was named: $out"
  fixture "$FIX"; printf 'static void x(void) { connect(1, 0, 0); }\n' >> "$FIX/we_ai_egress.c"; expect "a second connect" E1
  fixture "$FIX"; printf 'static void y(void) { getaddrinfo(0, 0, 0, 0); }\n' >> "$FIX/we_ai_egress.c"; expect "a lookup elsewhere" E2
  fixture "$FIX"; printf 'static void z(void) { egress_connect_next(0); }\n' >> "$FIX/we_ai_egress.c"; expect "a connect from elsewhere" E3
  fixture "$FIX"; printf 'static void w(void) { usleep(5); }\n' >> "$FIX/we_ai_egress.c"; expect "a sleep" E4
  fixture "$FIX"; printf 'static void v(EgressConn *c) { c->exempt = 1; }\n' >> "$FIX/we_ai_egress.c"; expect "an exemption with no guard" E6
  fixture "$FIX"; printf 'const char *h = "Proxy-Authorization";\n' > "$FIX/we_other.c"; expect "a second reader of the credential" E5
  fixture "$FIX"
  awk '/^ if \(!egress_addrs_public/ { skip = 2 } skip > 0 { skip--; next } { print }' "$FIX/we_ai_egress.c" > "$FIX/t.c" && mv "$FIX/t.c" "$FIX/we_ai_egress.c"
  expect "a connect that skips the judge" "does not judge before"
}

selftest
if [ -z "$SELFTEST_ONLY" ]; then
  found=$(scan "$SRCDIR")
  [ -z "$found" ] || echo "$found" >> "$PROBLEMS"
fi

if [ -s "$PROBLEMS" ]; then
  sed 's/^/check-egress-owner: /' "$PROBLEMS" >&2
  exit $BAD
fi
exit 0
