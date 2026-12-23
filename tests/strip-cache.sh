# strip-cache.sh -- the comments of a C source blanked once, whoever asks.
#
# Sourced, never run:   . "$(dirname "$0")/strip-cache.sh"
#
# The check scripts read the whole tree through tests/blank-c.awk, one character at
# a time, and the same file in the same way many times: by every script that reads
# it, and again for each of the canaries a script plants in a copy of the tree.  On
# a system whose awk costs more for every character (the one-true-awk of OpenBSD)
# that took more than the 300 s a check is given.  What blank_c makes of a file
# depends on the file's bytes and the mode alone, so it is made once for each:
#
#   strip_cached_path MODE FILE
#       STRIP_PATH is a file that holds FILE with comments blanked and literals
#       handled as MODE says (0 dropped, 1 kept, 2 one blank each; see
#       blank-c.awk), one line out for each line in; STRIP_KEY names what it was
#       made from (mode, checksum, size).  Made on the first ask, kept in the
#       folder $XWPE_STRIP_CACHE (make check gives one to every script of the
#       run, so a source is read once by all of them), else in a folder of this
#       script's own work folder.  A file is named by what it holds, so an entry
#       is never wrong for another file or another version, a script run alone
#       and scripts run side by side (make -j) agree, and an entry made twice at
#       once is the same bytes: it is written under a name of its own and
#       renamed, which is one step on every system.
#   strip_cached MODE FILE
#       The same text, on the standard output.
#
# The caller has work_dir (tests/workdir.sh) done, or XWPE_STRIP_CACHE set.

strip_cached_path() {
	sc_mode=$1
	sc_file=$2
	sc_dir=${XWPE_STRIP_CACHE:-${WORK:-/tmp}/strip-cache}
	[ -n "${BLANK_C:-}" ] || BLANK_C=$(cat "$(dirname "$0")/blank-c.awk")
	sc_sum=$(cksum < "$sc_file") || return 1
	set -- $sc_sum
	STRIP_KEY=$sc_mode-$1-$2
	STRIP_PATH=$sc_dir/$STRIP_KEY
	if [ ! -f "$STRIP_PATH" ]; then
		mkdir -p "$sc_dir" || return 1
		# A name of its own for each ask (the pid of a subshell is its parent's, so $$ is not one).
		sc_tmp=$(mktemp "$sc_dir/entry.XXXXXX") || return 1   # workdir: a file of the cache, renamed to its entry at once, not a folder of the script
		awk "$BLANK_C"' BEGIN { blank_incom = 0 } { print blank_c($0, mode) }' mode="$sc_mode" "$sc_file" > "$sc_tmp" &&
			mv "$sc_tmp" "$STRIP_PATH" || return 1
	fi
}

strip_cached() {
	strip_cached_path "$1" "$2" || return 1
	cat "$STRIP_PATH"
}
