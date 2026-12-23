#!/bin/sh
# run-settings-rows.sh -- the rows of tests/test_settings_*.py that need a small
# disk, a program that stops a write half way, or other users and groups.
#
#   WPE_BIN=$PWD/wpe tests/run-settings-rows.sh [pytest arguments]
#
# It makes a user namespace in which the owner of the files has no capability
# (a mode must stop it, as it stops a real user), mounts a 768 KiB disk and a
# ramfs, makes homes whose files belong to other users and groups, builds the
# programs of tests/shims/ and runs the rows.  Without it those rows are
# skipped: they need an environment a plain run does not have.

# The tools of the host (unshare, mount, ip, setpriv), whatever PATH a suite hands this script: the tool farm
# of the rows holds back what an engine could be, and none of these is one.
PATH=/usr/local/bin:/usr/bin:/bin:/usr/local/sbin:/usr/sbin:/sbin
export PATH

here=$(dirname "$0")
. "$here/workdir.sh"
work_dir settings-rows

root=$(cd "$here/.." && pwd)
bin=${WPE_BIN:-$root/wpe}
python=${PYTHON:-$root/tests/.venv/bin/python}

n=1
for src in "$here"/shims/stop-write-*.c; do
	cc -shared -fPIC -O1 -o "$WORK/shim$n.so" "$src" -ldl || exit 2
	n=$((n + 1))
done
printf '[General]\nTab : 4\n' > "$WORK/tmpl-xwperc"
printf '#\nCMP=\tgcc\nFILES=\tb.c\n' > "$WORK/tmpl-prj"

# test_the_user_is_told_which_keys_a_folder_may_not_set carries no skip: the plain suite runs it.  Here the editor's
# own TMPDIR is a folder of the namespace's other owner, so the editor's notice about it covers the box the row
# reads; the row is left to the plain run (--deselect below).
#
# VSET_ARGS=<file> is a file of node ids, one a line, run in place of the four files: the rows of the suite
# each ask for a share of them, so the workers of a run share the rows.  Every run makes its own disk.
if [ -n "$VSET_ARGS" ]; then
	targets="@$VSET_ARGS"
else
	targets=
	for f in test_settings_save.py test_settings_files.py test_settings_project.py test_settings_folder.py; do
		targets="$targets $root/tests/$f"
	done
fi

export WORK root bin python targets
exec unshare -n -m --map-root-user --map-auto sh -c '
	ip link set lo up
	small=$WORK/small
	mkdir -p "$small" "$WORK/home" "$WORK/state"
	mount -t tmpfs -o size=768k,mode=0777 tmpfs "$small" || exit 2
	mkdir -p "$WORK/ram" && mount -t ramfs -o mode=0777 ramfs "$WORK/ram" && mkdir "$WORK/ram/ok"
	for h in member stranger other bind; do mkdir -p "$small/$h/.config/xwpe"; done
	install -m 660 -g 100 "$WORK/tmpl-xwperc" "$small/member/.config/xwpe/xwperc"
	install -m 664 -g 55 "$WORK/tmpl-xwperc" "$small/stranger/.config/xwpe/xwperc"
	install -m 666 -o 33 -g 33 "$WORK/tmpl-xwperc" "$small/other/.config/xwpe/xwperc"
	mkdir -p "$small/shared"
	install -m 664 -g 55 "$WORK/tmpl-prj" "$small/shared/p.prj"
	install -m 664 "$WORK/tmpl-prj" "$small/shared/a9.c"
	install -m 644 "$WORK/tmpl-xwperc" "$small/bind-src"
	install -m 644 /dev/null "$small/bind/.config/xwpe/xwperc"
	mount --bind "$small/bind-src" "$small/bind/.config/xwpe/xwperc"
	exec setpriv --groups 0,100 --bounding-set=-all --inh-caps=-all \
		env -u OPENAI_API_KEY -u ANTHROPIC_API_KEY -u DISPLAY -u WAYLAND_DISPLAY -u TMPDIR \
		PATH=/usr/local/bin:/usr/bin:/bin HOME="$WORK/home" XDG_STATE_HOME="$WORK/state" \
		VSET_PLAIN=1 VSET_GRP="$small/stranger" VSET_SMALL="$small" VSET_SHIM="$WORK/shim1.so" VSET_SHIM2="$WORK/shim2.so" VSET_RAM="$WORK/ram" \
		WPE_BIN="$bin" "$python" -m pytest -q -p no:cacheprovider -p no:xdist \
		--basetemp="$WORK/pytest" \
		--deselect tests/test_settings_save.py::test_the_user_is_told_which_keys_a_folder_may_not_set \
		$targets "$@"' sh "$@"
