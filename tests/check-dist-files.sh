#!/bin/sh
# check-dist-files.sh -- the release tarball carries every tracked file.
#
# A file that is in git but not in the tarball cannot be built or run from
# the tarball: a header makes `make distcheck` and a packager's build fail
# with "No such file", a test makes `make check` or autopkgtest run a smaller
# suite than the one that was released, and a document is simply missing.
# Automake ships only the files Makefile.am names (sources, headers,
# EXTRA_DIST), so a file added to the tree and never named there is left out
# without a message.
#
#   check-dist-files.sh [--srcdir DIR] [--makefile FILE] [--allow FILE]
#                       [--files LIST]
#   check-dist-files.sh --selftest
#
# The rule: every file `git ls-files` lists (and that exists in the working
# tree) is named as a whole word on a line of Makefile.am that is not a
# comment, or lies under a folder so named (EXTRA_DIST may list a folder, as
# it does tests/menus), or is named in the allow file.  A name in a comment
# does not count.  A file named nowhere is printed, one per line, and the
# exit status is 1.
#
# The allow file (tests/dist-files.allow, one entry per line: a path, or a
# folder ending in "/", then the reason) holds what is tracked on purpose and
# not shipped: the project's CI recipes, downstream packaging recipes, demo
# recordings and screenshots.  A reason is required: an entry without one is
# refused.  Files that automake ships by itself (configure.ac, Makefile.am)
# are named in the allow file too, with that reason.
#
# --files LIST reads the file names from LIST (one per line) instead of from
# git; the selftest uses it.  Without git, or when Makefile.am is not a
# tracked file of the tree (a tree unpacked from the tarball, even one that
# sits inside some other git tree), there is nothing to compare against: the
# script prints one SKIP line and exits 0.
#
# --selftest plants a Makefile.am, an allow file and a file list in a scratch
# folder and checks that a header named only in a comment, a header named
# nowhere, a file whose name only starts like a listed one, a file under a
# folder with a similar name and an allow entry with no reason are each
# reported, and that a listed file, a header in a list, a file in a _SOURCES
# line, a file under a listed folder and an allowed file are not.
#
# Exit: 0 clean (or skipped), 1 a tracked file the tarball would lack,
# 2 usage or a blind check.

SRCDIR=${srcdir:-.}
MAKEFILE=
ALLOW=
LIST=
SELFTEST=0

while [ $# -gt 0 ]; do
    case $1 in
    --srcdir) shift; SRCDIR=$1 ;;
    --makefile) shift; MAKEFILE=$1 ;;
    --allow) shift; ALLOW=$1 ;;
    --files) shift; LIST=$1 ;;
    --selftest) SELFTEST=1 ;;
    *) echo "check-dist-files: unknown argument $1" >&2; exit 2 ;;
    esac
    shift
done

[ -n "$MAKEFILE" ] || MAKEFILE=$SRCDIR/Makefile.am
[ -n "$ALLOW" ] || ALLOW=$SRCDIR/tests/dist-files.allow

. "$(dirname "$0")/workdir.sh"
work_dir check-dist-files 2
SCRATCH=$WORK

# named_words MAKEFILE ALLOW -- every whole word of the non-comment lines of
# MAKEFILE, and the path (first word) of every entry of ALLOW, one per line
# (a trailing backslash is a separator, not part of a name).  An ALLOW entry
# with no reason is printed as "NOREASON path" on stderr and counted bad.
named_words() {
    grep -v '^[[:space:]]*#' "$1" | tr -s ' \t\\' '\n\n\n' | grep -v '^$'
    if [ -f "$2" ]; then
        grep -v '^[[:space:]]*#' "$2" | awk '
            NF == 0 { next }
            NF == 1 { print "NOREASON " $1 > "/dev/stderr"; next }
            { print $1 }'
    fi
}

# missing_from MAKEFILE ALLOW LIST -- the names in LIST that neither MAKEFILE
# nor ALLOW names, directly or through a folder.
missing_from() {
    named_words "$1" "$2" > "$SCRATCH/named" 2> "$SCRATCH/noreason"
    awk '
        NR == FNR { w = $0; sub(/\/+$/, "", w); named[w] = 1; next }
        {
            path = $0
            while (path != "") {
                if (path in named) next
                if (!sub(/\/[^\/]*$/, "", path)) break
            }
            print $0
        }' "$SCRATCH/named" "$3"
}

# broken_joins MAKEFILE -- the lines of a list where a backslash stands before a
# blank, with their numbers: two lines run into one, or a blank typed behind the
# backslash.  make then reads a file of the name " " or ends the list there, and
# `make dist` stops.  The lines of a recipe (they start with a tab) are the
# shell's.
broken_joins() {
    grep -n '\\[[:blank:]]' "$1" | grep -v -e '^[0-9]*:	' -e '^[0-9]*:[[:blank:]]*#'
}

# run_selftest -- plant the canaries and check each is named, or not.
run_selftest() {
    printf '%s\n' \
        'noinst_HEADERS = \' \
        '  we_listed.h \' \
        '  we_other.h' \
        'EXTRA_DIST = \' \
        '  tests/listed.py \' \
        '  tests/dir' \
        '# we_comment.h is mentioned here only' \
        'test_x_SOURCES = tests/test_x.c we_x.c' > "$SCRATCH/mk"
    printf '%s\n' \
        '# a comment' \
        '.github/ the CI recipes are not shipped' \
        'we_noreason.h' \
        'Makefile.am shipped by automake' > "$SCRATCH/al"
    printf '%s\n' \
        we_listed.h we_other.h tests/listed.py tests/test_x.c \
        tests/dir/a/b.txt tests/dirx/c.txt .github/workflows/ci.yml \
        Makefile.am we_comment.h we_unnamed.h we_noreason.h \
        tests/listed.pyc > "$SCRATCH/list"
    missing_from "$SCRATCH/mk" "$SCRATCH/al" "$SCRATCH/list" > "$SCRATCH/missing"
    bad=0
    for want in we_comment.h we_unnamed.h tests/dirx/c.txt tests/listed.pyc \
                we_noreason.h; do
        if ! grep -Fxq "$want" "$SCRATCH/missing"; then
            echo "SELFTEST FAIL: $want not reported"; bad=1
        else
            echo "selftest: reported $want"
        fi
    done
    for not in we_listed.h we_other.h tests/listed.py tests/test_x.c \
               tests/dir/a/b.txt .github/workflows/ci.yml Makefile.am; do
        if grep -Fxq "$not" "$SCRATCH/missing"; then
            echo "SELFTEST FAIL: $not reported but named"; bad=1
        fi
    done
    if ! grep -q 'NOREASON we_noreason.h' "$SCRATCH/noreason"; then
        echo "SELFTEST FAIL: allow entry without a reason not refused"; bad=1
    fi
    printf '%s\n' \
        'EXTRA_DIST = \' \
        '  tests/one.py \  tests/two.py \' \
        '  tests/three.py \ ' \
        '  tests/four.py' \
        '# a \ in a comment' \
        'rule:' \
        '	sed "s/a\ b/c/" x' > "$SCRATCH/joins"
    if [ "$(broken_joins "$SCRATCH/joins" | cut -d: -f1 | tr '\n' ' ')" != "2 3 " ]; then
        echo "SELFTEST FAIL: broken joins of lines not told from good ones"; bad=1
    fi
    [ $bad -eq 0 ] && echo "check-dist-files selftest: ok"
    return $bad
}

# The canaries run first on every call, so a blind scanner fails the build
# even when the tree is clean; --selftest runs only them.
run_selftest || exit 1
[ $SELFTEST -eq 1 ] && exit 0

if [ ! -f "$MAKEFILE" ]; then
    echo "check-dist-files: no $MAKEFILE" >&2
    exit 2
fi

if [ -n "$LIST" ]; then
    cp "$LIST" "$SCRATCH/list"
elif command -v git >/dev/null 2>&1 &&
     git -C "$SRCDIR" ls-files --error-unmatch Makefile.am >/dev/null 2>&1; then
    # a new file not yet added is asked about too: it becomes tracked at the
    # commit, and a check run before that must not pass it unlisted
    git -C "$SRCDIR" ls-files --cached --others --exclude-standard > "$SCRATCH/files"
    # a tracked file removed from the working tree is not a file to ship
    : > "$SCRATCH/list"
    while IFS= read -r f; do
        [ -e "$SRCDIR/$f" ] && printf '%s\n' "$f" >> "$SCRATCH/list"
    done < "$SCRATCH/files"
else
    echo "SKIP: check-dist-files: not a git tree, no tracked list to compare"
    exit 0
fi

if [ ! -s "$SCRATCH/list" ]; then
    echo "check-dist-files: empty file list, the check is blind" >&2
    exit 2
fi

missing_from "$MAKEFILE" "$ALLOW" "$SCRATCH/list" > "$SCRATCH/missing"
status=0
broken_joins "$MAKEFILE" > "$SCRATCH/joins"
if [ -s "$SCRATCH/joins" ]; then
    echo "check-dist-files: lines of $MAKEFILE with a backslash before a blank (make dist stops there):"
    sed 's/^/  /' "$SCRATCH/joins"
    status=1
fi
if [ -s "$SCRATCH/noreason" ]; then
    echo "check-dist-files: allow entries with no reason:"
    sed 's/^NOREASON /  /' "$SCRATCH/noreason"
    status=1
fi
if [ -s "$SCRATCH/missing" ]; then
    echo "check-dist-files: tracked files the tarball would lack ($(wc -l < "$SCRATCH/missing")):"
    sed 's/^/  /' "$SCRATCH/missing"
    status=1
fi
[ $status -eq 0 ] &&
    echo "check-dist-files: every tracked file is named in Makefile.am or allowed"
exit $status
