/* test_treedrop.c -- unit test for the walk that removes a folder of the
 * editor's own (we_treedrop.c).
 *
 * Covers what the sandbox's rooms and the run folder rely on: a folder a
 * command left with no permission at all (the kernel's overlay work folder,
 * mode 000) is entered and removed; a link is removed as a link and never
 * followed out of the tree; a read-only file and folder go; a tree of any
 * depth goes, and one whose folder cannot be moved up is named; a name that no
 * longer leads to the folder that was made is left alone; the entry bound
 * stops the walk and names what stayed.
 *
 * Every folder it makes lies in one test folder made by testdir.h, and is
 * removed by its exact path, and the test folder itself must be gone at the
 * end.  Rows that need the kernel (a mount below the tree, a link swapped in
 * while the walk runs) say by name when the system refuses them and are skipped.
 */
#include <errno.h>
#include <fcntl.h>
#include <sched.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include "interpose.h"
#include "linebuf.h"
#include "testdir.h"
#include "../we_path.h"
#include "../we_treedrop.h"

#define ROOT_PREFIX     "test_treedrop"
#define TREE_MODE       0700
#define NO_ACCESS       0000
#define READ_ONLY_DIR   0500
#define READ_ONLY_FILE  0400
#define BOUND_ENTRIES   5
#define BOUND_ALLOWED   3
#define BEYOND_DEPTH    (WPE_TREE_DROP_DEPTH + 20)
#define WITHIN_DEPTH    100
#define WIDE_FOLDERS    300

static int fails;
static char root[TEST_DIR_PATH_SIZE];     /* the test folder every other one is made in */
static char open_fail_at[WPE_PATH_SIZE];  /* the next open of this name fails with open_fail_with and opens
                                             nothing: what another system calls an open that met a link */
static int  open_fail_with;

typedef int (*open_fn)(const char *, int, ...);

/**
 * open_hooked - The one open of this program, with the armed failure.
 * @path, @flags, @mode: as open.
 *
 * Both open and, under _FORTIFY_SOURCE, __open_2 end here, so a row can make the walk's open of the
 * head fail with the word FreeBSD or NetBSD uses for a link, on any system.
 */
static int open_hooked(const char *path, int flags, mode_t mode)
{
	static open_fn real;
	WPE_HOOK_GUARD(open);

	if (real == NULL)
		real = WPE_REAL(open);
	if (open_fail_at[0] != '\0' && strcmp(path, open_fail_at) == 0) {
		open_fail_at[0] = '\0';
		errno = open_fail_with;
		return -1;
	}
	return real(path, flags, mode);
}

int open(const char *path, int flags, ...)
{
	mode_t mode = 0;
	va_list ap;

	if (flags & O_CREAT) {
		va_start(ap, flags);
		mode = (mode_t)va_arg(ap, int);
		va_end(ap);
	}
	return open_hooked(path, flags, mode);
}

WPE_HOOK_TWIN_OPEN

typedef int (*renameat_fn)(int, const char *, int, const char *);

static int move_refused;                  /* every renameat fails, as on a system that will not move the folder */

int renameat(int from, const char *a, int to, const char *b)
{
	static renameat_fn real;
	WPE_HOOK_GUARD(renameat);

	if (real == NULL)
		real = WPE_REAL(renameat);
	if (move_refused) {
		errno = EPERM;
		return -1;
	}
	return real(from, a, to, b);
}

static void chk(const char *what, long got, long want)
{
	if (got != want) {
		printf("FAIL: %s: got %ld want %ld\n", what, got, want);
		fails++;
	}
}

static void chk_true(const char *what, int cond)
{
	if (!cond) {
		printf("FAIL: %s\n", what);
		fails++;
	}
}

/* Is there anything (a link counts) at @path? */
static int exists(const char *path)
{
	struct stat st;

	return lstat(path, &st) == 0;
}

/* The path of @name in @dir, into @out. */
static void join(char *out, size_t n, const char *dir, const char *name)
{
	if (test_path_join(out, n, dir, name) != 0) {
		printf("FAIL: path too long: %s/%s\n", dir, name);
		fails++;
		out[0] = '\0';
	}
}

/* A tree folder of the test folder: @name made 0700.  Its path into @path, its identity into @st. */
static int make_tree(const char *name, char *path, size_t n, struct stat *st)
{
	join(path, n, root, name);
	if (test_mkdir_mode(root, name, TREE_MODE) != 0 || lstat(path, st) != 0)
		return -1;
	return 0;
}

/* Drop the tree made by make_tree with the identity it was made with. */
static int drop(const char *path, const struct stat *st, long bound, char *lost, size_t n)
{
	return wpe_tree_drop(path, st->st_dev, st->st_ino, TREE_MODE, bound, lost, n, NULL);
}

/* Whether the system keeps a user out of a 0000 folder and a 0400 file, as the rows below assume. */
static int modes_are_obeyed(const char *row)
{
	int held = test_premise_file_0200_is_unreadable(root) && test_premise_folder_refuses_new_files(root);

	return test_premise(held, row, "this user is not bound by file modes (root or a capability)");
}

/* The kernel's overlay work folder: tree/ov/work (000) holds work/f, which only the user's bits reach. */
static void test_a_mode_000_overlay_work_folder_is_entered_and_removed(void)
{
	char tree[WPE_PATH_SIZE], ov[WPE_PATH_SIZE], work[WPE_PATH_SIZE], inner[WPE_PATH_SIZE], lost[WPE_PATH_SIZE];
	struct stat st;

	if (!modes_are_obeyed("treedrop: mode 000 work folder") || make_tree("overlay", tree, sizeof tree, &st) != 0)
		return;
	join(ov, sizeof ov, tree, "ov");
	join(work, sizeof work, ov, "work");
	join(inner, sizeof inner, work, "work");
	if (test_mkdir_mode(tree, "ov", TREE_MODE) != 0 || test_mkdir_mode(ov, "work", TREE_MODE) != 0 ||
	    test_mkdir_mode(work, "work", TREE_MODE) != 0 || test_put_mode(inner, "f", "x\n", TREE_MODE) != 0 ||
	    test_chmod_mode(work, "work", NO_ACCESS) != 0 || test_chmod_mode(ov, "work", NO_ACCESS) != 0)
		return;
	chk("a mode 000 overlay work folder: the tree is dropped", drop(tree, &st, 0, lost, sizeof lost), WPE_TREE_DROPPED);
	chk_true("a mode 000 overlay work folder: nothing is left", !exists(tree));
	chk_true("a mode 000 overlay work folder: nothing is said lost", lost[0] == '\0');
}

/* A link in the tree is removed as a link; the folder it names, outside, is untouched. */
static void test_a_link_is_never_followed_out_of_the_tree(void)
{
	char tree[WPE_PATH_SIZE], victim[WPE_PATH_SIZE], link[WPE_PATH_SIZE], keep[WPE_PATH_SIZE], lost[WPE_PATH_SIZE];
	struct stat st;

	if (make_tree("linked", tree, sizeof tree, &st) != 0 || test_mkdir_mode(root, "victim", TREE_MODE) != 0)
		return;
	join(victim, sizeof victim, root, "victim");
	join(link, sizeof link, tree, "away");
	join(keep, sizeof keep, victim, "keep");
	if (test_put_mode(victim, "keep", "x\n", TREE_MODE) != 0 || symlink(victim, link) != 0) {
		printf("FAIL: link setup: %s\n", strerror(errno));
		fails++;
		return;
	}
	chk("a link in the tree: the tree is dropped", drop(tree, &st, 0, lost, sizeof lost), WPE_TREE_DROPPED);
	chk_true("a link in the tree: the tree is gone", !exists(tree));
	chk_true("a link in the tree: the folder it named is untouched", exists(keep));
	unlink(keep);
	rmdir(victim);
}

/* A link standing where the tree was made is not the tree: nothing is touched. */
static void test_a_link_at_the_name_is_left_alone(void)
{
	char tree[WPE_PATH_SIZE], victim[WPE_PATH_SIZE], keep[WPE_PATH_SIZE], lost[WPE_PATH_SIZE];
	struct stat st;

	if (make_tree("swapped", tree, sizeof tree, &st) != 0 || test_mkdir_mode(root, "victim2", TREE_MODE) != 0)
		return;
	join(victim, sizeof victim, root, "victim2");
	join(keep, sizeof keep, victim, "keep");
	if (test_put_mode(victim, "keep", "x\n", TREE_MODE) != 0 || rmdir(tree) != 0 || symlink(victim, tree) != 0) {
		printf("FAIL: swap setup: %s\n", strerror(errno));
		fails++;
		return;
	}
	chk("a link at the name: not there", drop(tree, &st, 0, lost, sizeof lost), WPE_TREE_NOT_THERE);
	chk_true("a link at the name: the target is untouched", exists(keep));
	unlink(tree);
	unlink(keep);
	rmdir(victim);
}

/* What the system calls an open that met a link is no matter: the walk looks at the name.  The head's
   open fails with the word FreeBSD (EMLINK) or NetBSD (EFTYPE) uses while a link stands at the name: not
   there, nothing touched.  The same word with the made folder still at the name is a removal that
   stopped, named, and the folder stays.  Red on a walk that decides from the errno alone. */
static void test_a_link_at_the_name_is_left_alone_whatever_the_system_says(void)
{
	static const int words[] = {
		EMLINK,
#ifdef EFTYPE
		EFTYPE,
#endif
	};
	char tree[WPE_PATH_SIZE], victim[WPE_PATH_SIZE], keep[WPE_PATH_SIZE], lost[WPE_PATH_SIZE];
	struct stat st;
	size_t i;

	if (test_mkdir_mode(root, "victim3", TREE_MODE) != 0)
		return;
	join(victim, sizeof victim, root, "victim3");
	join(keep, sizeof keep, victim, "keep");
	if (test_put_mode(victim, "keep", "x\n", TREE_MODE) != 0)
		return;
	for (i = 0; i < sizeof words / sizeof words[0]; i++) {
		if (make_tree("said", tree, sizeof tree, &st) != 0 || rmdir(tree) != 0 || symlink(victim, tree) != 0) {
			printf("FAIL: link setup: %s\n", strerror(errno));
			fails++;
			break;
		}
		snprintf(open_fail_at, sizeof open_fail_at, "%s", tree);
		open_fail_with = words[i];
		chk("a link at the name, by the system's word: not there", drop(tree, &st, 0, lost, sizeof lost),
		    WPE_TREE_NOT_THERE);
		open_fail_at[0] = '\0';
		chk_true("a link at the name, by the system's word: the target is untouched", exists(keep));
		unlink(tree);
		if (make_tree("said", tree, sizeof tree, &st) != 0)
			break;
		snprintf(open_fail_at, sizeof open_fail_at, "%s", tree);
		chk("the made folder at the name, the same word: the removal stopped",
		    drop(tree, &st, 0, lost, sizeof lost), -1);
		open_fail_at[0] = '\0';
		chk_true("and the stop is named", strcmp(lost, tree) == 0);
		chk_true("and the folder stays", exists(tree));
		rmdir(tree);
	}
	unlink(keep);
	rmdir(victim);
}

/* A read-only folder holding a file the user may not write (a module cache) goes. */
static void test_a_file_the_user_cannot_write_goes(void)
{
	char tree[WPE_PATH_SIZE], cache[WPE_PATH_SIZE], lost[WPE_PATH_SIZE];
	struct stat st;

	if (!modes_are_obeyed("treedrop: read-only cache") || make_tree("cache", tree, sizeof tree, &st) != 0)
		return;
	join(cache, sizeof cache, tree, "mod");
	if (test_mkdir_mode(tree, "mod", TREE_MODE) != 0 || test_put_mode(cache, "f.go", "x\n", READ_ONLY_FILE) != 0 ||
	    test_put_mode(tree, "top", "x\n", READ_ONLY_FILE) != 0 || test_chmod_mode(tree, "mod", READ_ONLY_DIR) != 0)
		return;
	chk("a read-only cache: the tree is dropped", drop(tree, &st, 0, lost, sizeof lost), WPE_TREE_DROPPED);
	chk_true("a read-only cache: nothing is left", !exists(tree));
}

/* Make @depth nested folders named "d" below @tree, with a file at the bottom.  0, or -1 (counted). */
static int make_deep(const char *tree, int depth)
{
	int fd = open(tree, O_RDONLY | O_DIRECTORY | O_CLOEXEC), next, i;

	for (i = 0; fd >= 0 && i < depth; i++) {
		if (mkdirat(fd, "d", TREE_MODE) != 0 || (next = openat(fd, "d", O_RDONLY | O_DIRECTORY | O_CLOEXEC)) < 0) {
			printf("FAIL: deep setup at %d: %s\n", i, strerror(errno));
			fails++;
			close(fd);
			return -1;
		}
		close(fd);
		fd = next;
	}
	if (fd < 0)
		return -1;
	close(openat(fd, "f", O_WRONLY | O_CREAT, TREE_MODE));
	close(fd);
	return 0;
}

/* Remove what make_deep made and a failed drop left, one level at a time: the second folder is moved
   up beside the first, which is then empty of folders (the path would be too long for one name). */
static void remove_deep(const char *tree)
{
	int top = open(tree, O_RDONLY | O_DIRECTORY | O_CLOEXEC), d;

	if (top < 0)
		return;
	while ((d = openat(top, "d", O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC)) >= 0) {
		int more = renameat(d, "d", top, "e") == 0;

		unlinkat(d, "f", 0);
		unlinkat(d, "out", 0);
		close(d);
		if (unlinkat(top, "d", AT_REMOVEDIR) != 0 || (more && renameat(top, "e", top, "d") != 0))
			break;
	}
	close(top);
	rmdir(tree);
}

/* A link "out" to @target in the deepest folder of what make_deep made below @tree. */
static int link_at_the_bottom(const char *tree, const char *target)
{
	int fd = open(tree, O_RDONLY | O_DIRECTORY | O_CLOEXEC), next, rc;

	while (fd >= 0 && (next = openat(fd, "d", O_RDONLY | O_DIRECTORY | O_CLOEXEC)) >= 0) {
		close(fd);
		fd = next;
	}
	if (fd < 0)
		return -1;
	rc = symlinkat(target, fd, "out");
	close(fd);
	return rc;
}

/* No tree is too deep: a folder at the walk's limit is moved up to the tree's top and removed from there. */
static void test_a_tree_of_any_depth_goes(void)
{
	static const int depths[] = { WITHIN_DEPTH, WPE_TREE_DROP_DEPTH + 20, 1000, 5000 };
	char tree[WPE_PATH_SIZE], lost[WPE_PATH_SIZE], what[96];
	struct stat st;
	size_t i;

	for (i = 0; i < sizeof depths / sizeof depths[0]; i++) {
		if (make_tree("deep", tree, sizeof tree, &st) != 0 || make_deep(tree, depths[i]) != 0)
			return;
		snprintf(what, sizeof what, "%d folders deep: dropped", depths[i]);
		chk(what, drop(tree, &st, 0, lost, sizeof lost), WPE_TREE_DROPPED);
		snprintf(what, sizeof what, "%d folders deep: nothing is left", depths[i]);
		chk_true(what, !exists(tree));
		remove_deep(tree);
	}
}

/* Many folders at the walk's limit: each is moved up with one rename, not after trying every name taken so far. */
static void test_many_folders_at_the_limit_cost_one_move_each(void)
{
	char tree[WPE_PATH_SIZE], lost[WPE_PATH_SIZE], name[32];
	struct stat st;
	long asked;
	int fd, next, i;

	if (make_tree("wide", tree, sizeof tree, &st) != 0 || make_deep(tree, WPE_TREE_DROP_DEPTH - 1) != 0)
		return;
	fd = open(tree, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	while (fd >= 0 && (next = openat(fd, "d", O_RDONLY | O_DIRECTORY | O_CLOEXEC)) >= 0) {
		close(fd);
		fd = next;
	}
	for (i = 0; i < WIDE_FOLDERS; i++) {
		snprintf(name, sizeof name, "w%d", i);
		mkdirat(fd, name, TREE_MODE);
		snprintf(name, sizeof name, "w%d/x", i);
		mkdirat(fd, name, TREE_MODE);
	}
	close(fd);
	asked = wpe_interpose_entries("renameat");
	chk("many folders at the limit: dropped", drop(tree, &st, 0, lost, sizeof lost), WPE_TREE_DROPPED);
	chk("many folders at the limit: one move each", wpe_interpose_entries("renameat") - asked, WIDE_FOLDERS);
	chk_true("many folders at the limit: nothing is left", !exists(tree));
}

/* A link to a folder outside, 1000 folders down: the link goes, what it names stays. */
static void test_a_link_below_the_limit_is_not_followed(void)
{
	char tree[WPE_PATH_SIZE], victim[WPE_PATH_SIZE], keep[WPE_PATH_SIZE], lost[WPE_PATH_SIZE];
	struct stat st;

	join(victim, sizeof victim, root, "victim-deep");
	join(keep, sizeof keep, victim, "keep");
	if (test_mkdir_mode(root, "victim-deep", TREE_MODE) != 0 || test_put_mode(victim, "keep", "x\n", TREE_MODE) != 0 ||
	    make_tree("deeplink", tree, sizeof tree, &st) != 0 || make_deep(tree, 1000) != 0 ||
	    link_at_the_bottom(tree, victim) != 0)
		return;
	chk("a link deep down: the tree is dropped", drop(tree, &st, 0, lost, sizeof lost), WPE_TREE_DROPPED);
	chk_true("a link deep down: nothing of the tree is left", !exists(tree));
	chk_true("a link deep down: what it names stays", exists(keep));
	remove_deep(tree);
	unlink(keep);
	rmdir(victim);
}

/* A folder whose move the system refuses stays, and the stop is named. */
static void test_a_refused_move_is_named(void)
{
	char tree[WPE_PATH_SIZE], lost[WPE_PATH_SIZE];
	struct stat st;
	long asked;

	if (make_tree("unmoved",tree, sizeof tree, &st) != 0 || make_deep(tree, BEYOND_DEPTH) != 0)
		return;
	asked = wpe_interpose_entries("renameat");
	move_refused = 1;
	chk("a refused move: something stayed", drop(tree, &st, 0, lost, sizeof lost), -1);
	chk_true("a refused move: the walk asked for it", wpe_interpose_entries("renameat") > asked);
	move_refused = 0;
	chk_true("a refused move: the stop is named", strcmp(lost, "d") == 0);
	chk_true("a refused move: the folder is still there", exists(tree));
	remove_deep(tree);
}

/* Another folder at the name, or the right one with another mode, is not ours to remove. */
static void test_another_folder_at_the_name_is_left_alone(void)
{
	char tree[WPE_PATH_SIZE], keep[WPE_PATH_SIZE], lost[WPE_PATH_SIZE];
	struct stat st;

	if (make_tree("other", tree, sizeof tree, &st) != 0)
		return;
	join(keep, sizeof keep, tree, "keep");
	if (test_put_mode(tree, "keep", "x\n", TREE_MODE) != 0)
		return;
	chk("another inode: not there", wpe_tree_drop(tree, st.st_dev, st.st_ino + 1, TREE_MODE, 0, lost, sizeof lost, NULL),
	    WPE_TREE_NOT_THERE);
	chk("another mode: not there", wpe_tree_drop(tree, st.st_dev, st.st_ino, READ_ONLY_DIR, 0, lost, sizeof lost, NULL),
	    WPE_TREE_NOT_THERE);
	chk_true("another folder: nothing was touched", exists(keep));
	unlink(keep);
	rmdir(tree);
}

/* A name that leads to nothing answers not there. */
static void test_a_name_that_leads_to_nothing_is_not_there(void)
{
	char path[WPE_PATH_SIZE], lost[WPE_PATH_SIZE];

	join(path, sizeof path, root, "never-made");
	chk("a missing name: not there", wpe_tree_drop(path, 0, 0, TREE_MODE, 0, lost, sizeof lost, NULL), WPE_TREE_NOT_THERE);
}

/* The entry bound stops the walk, names what stayed and keeps the folder. */
static void test_the_bound_stops_the_walk_and_names_what_stayed(void)
{
	char tree[WPE_PATH_SIZE], name[16], lost[WPE_PATH_SIZE];
	struct stat st;
	long removed = -1;
	int i;

	if (make_tree("bounded", tree, sizeof tree, &st) != 0)
		return;
	for (i = 0; i < BOUND_ENTRIES; i++) {
		snprintf(name, sizeof name, "f%d", i);
		if (test_put_mode(tree, name, "x\n", TREE_MODE) != 0)
			return;
	}
	chk("the bound: something stayed", wpe_tree_drop(tree, st.st_dev, st.st_ino, TREE_MODE, BOUND_ALLOWED, lost, sizeof lost, &removed), -1);
	chk("the bound: the entries it used are told", removed, BOUND_ALLOWED);
	chk_true("the bound: the stop is named", lost[0] != '\0');
	chk_true("the bound: the folder is still there", exists(tree));
	chk("the bound lifted: dropped", wpe_tree_drop(tree, st.st_dev, st.st_ino, TREE_MODE, 0, lost, sizeof lost, &removed), WPE_TREE_DROPPED);
	chk("the rest it used is told", removed, BOUND_ENTRIES - BOUND_ALLOWED);
}

/* The made folder moved away and a link to it put at its name: the identity matches through the
   link, so only the head's refusal to follow a link keeps the moved folder's file. */
static void test_a_link_to_the_made_folder_at_its_name_is_not_followed(void)
{
	char tree[WPE_PATH_SIZE], moved[WPE_PATH_SIZE], keep[WPE_PATH_SIZE], lost[WPE_PATH_SIZE];
	struct stat st;

	if (make_tree("head", tree, sizeof tree, &st) != 0 || test_put_mode(tree, "keep", "x\n", TREE_MODE) != 0)
		return;
	join(moved, sizeof moved, root, "head-moved");
	join(keep, sizeof keep, moved, "keep");
	if (rename(tree, moved) != 0 || symlink(moved, tree) != 0) {
		printf("FAIL: head setup: %s\n", strerror(errno));
		fails++;
		return;
	}
	chk("a link at the name of the made folder: not there", drop(tree, &st, 0, lost, sizeof lost), WPE_TREE_NOT_THERE);
	chk_true("a link at the name of the made folder: the moved folder's file stays", exists(keep));
	unlink(tree);
	unlink(keep);
	rmdir(moved);
}

#ifdef HAVE_USER_MOUNT_NAMESPACES
#define MOUNT_MAP_SIZE   64
#define MOUNT_UNAVAILABLE 77       /* the child's answer when the system refuses the namespace or the mount */
#define MOUNT_BAD_DROP    1
#define MOUNT_BAD_LOST    2
#define MOUNT_BAD_FILE    3
#define MOUNT_ROWS_OK     0

/* Write @text into the file @path of this process (the maps of a new user namespace).  0, or -1. */
static int write_map(const char *path, const char *text)
{
	int fd = open(path, O_WRONLY);
	ssize_t put;

	if (fd < 0)
		return -1;
	put = write(fd, text, strlen(text));
	close(fd);
	return put == (ssize_t)strlen(text) ? 0 : -1;
}

/* A user and mount namespace that maps only this user (as root), then a tmpfs at @mnt.  0, or -1. */
static int enter_namespace_with_mount(const char *mnt)
{
	char map[MOUNT_MAP_SIZE];
	uid_t uid = geteuid();
	gid_t gid = getegid();

	if (unshare(CLONE_NEWUSER | CLONE_NEWNS) != 0 || write_map("/proc/self/setgroups", "deny") != 0)
		return -1;
	snprintf(map, sizeof map, "0 %ld 1\n", (long)uid);
	if (write_map("/proc/self/uid_map", map) != 0)
		return -1;
	snprintf(map, sizeof map, "0 %ld 1\n", (long)gid);
	if (write_map("/proc/self/gid_map", map) != 0)
		return -1;
	return mount("tmpfs", mnt, "tmpfs", 0, "mode=0700");
}

/* What the child of the mount row does: walk a tree with a tmpfs below it and exit with the verdict. */
static void mount_child(const char *tree, const struct stat *st)
{
	char mnt[WPE_PATH_SIZE], file[WPE_PATH_SIZE], lost[WPE_PATH_SIZE];

	join(mnt, sizeof mnt, tree, "mnt");
	if (enter_namespace_with_mount(mnt) != 0)
		_exit(MOUNT_UNAVAILABLE);
	if (test_put_mode(mnt, "f", "x\n", TREE_MODE) != 0)
		_exit(MOUNT_UNAVAILABLE);
	join(file, sizeof file, mnt, "f");
	if (drop(tree, st, 0, lost, sizeof lost) != -1)
		_exit(MOUNT_BAD_DROP);
	if (strcmp(lost, "mnt") != 0)
		_exit(MOUNT_BAD_LOST);
	_exit(exists(file) ? MOUNT_ROWS_OK : MOUNT_BAD_FILE);
}
#endif /* HAVE_USER_MOUNT_NAMESPACES */

/* A second device below the tree is never entered: the walk stops there, names it, and the file in it stays. */
static void test_a_mount_below_the_tree_is_never_entered(void)
{
#ifndef HAVE_USER_MOUNT_NAMESPACES
	test_observation(0, "treedrop: a mount below the tree", "this platform has no user and mount namespaces");
#else
	char tree[WPE_PATH_SIZE], mnt[WPE_PATH_SIZE];
	struct stat st;
	int status = 0;
	pid_t pid;

	if (make_tree("device", tree, sizeof tree, &st) != 0 || test_mkdir_mode(tree, "mnt", TREE_MODE) != 0)
		return;
	join(mnt, sizeof mnt, tree, "mnt");
	fflush(stdout);
	pid = fork();
	if (pid == 0)
		mount_child(tree, &st);
	if (pid < 0 || waitpid(pid, &status, 0) != pid) {
		printf("FAIL: a mount below the tree: fork or wait: %s\n", strerror(errno));
		fails++;
	} else if (!WIFEXITED(status) || WEXITSTATUS(status) == MOUNT_UNAVAILABLE) {
		test_observation(0, "treedrop: a mount below the tree", "the system refuses a user and mount namespace here");
	} else {
		chk("a mount below the tree: the child's verdict (1 drop, 2 name, 3 file)", WEXITSTATUS(status), MOUNT_ROWS_OK);
	}
	rmdir(mnt);
	rmdir(tree);
#endif /* HAVE_USER_MOUNT_NAMESPACES */
}

#define RACE_FOLDERS   20
#define RACE_FILES     30
#define RACE_ROUNDS    2000
#define VICTIM_FILES   5

/* The path of "<prefix><n>" in @dir. */
static void numbered(char *out, size_t size, const char *dir, const char *prefix, int n)
{
	char leaf[32];

	snprintf(leaf, sizeof leaf, "%s%d", prefix, n);
	join(out, size, dir, leaf);
}

/* One tree for the race: folders s0..s19 with files, and links l0..l19 to @victim. */
static int make_race_tree(const char *tree, const char *victim)
{
	char path[WPE_PATH_SIZE], leaf[32];
	int i, j;

	for (i = 0; i < RACE_FOLDERS; i++) {
		numbered(path, sizeof path, tree, "s", i);
		if (mkdir(path, TREE_MODE) != 0)
			return -1;
		for (j = 0; j < RACE_FILES; j++) {
			snprintf(leaf, sizeof leaf, "f%d", j);
			if (test_put_mode(path, leaf, "x\n", TREE_MODE) != 0)
				return -1;
		}
		numbered(path, sizeof path, tree, "l", i);
		if (symlink(victim, path) != 0)
			return -1;
	}
	return 0;
}

#ifdef SYS_renameat2
#define EXCHANGE_FLAG 2            /* RENAME_EXCHANGE */

/* The racer: swap each folder with its link again and again until it is killed, or until the test
   that started it (@parent) is gone: a test that is stopped half way leaves nobody to kill it. */
static void race_child(const char *tree, pid_t parent)
{
	char a[WPE_PATH_SIZE], b[WPE_PATH_SIZE];
	int i;

	while (getppid() == parent)
		for (i = 0; i < RACE_FOLDERS; i++) {
			numbered(a, sizeof a, tree, "s", i);
			numbered(b, sizeof b, tree, "l", i);
			syscall(SYS_renameat2, AT_FDCWD, a, AT_FDCWD, b, EXCHANGE_FLAG);
		}
	_exit(0);
}

/* Are all the victim's files still there? */
static int victim_whole(const char *victim)
{
	char path[WPE_PATH_SIZE];
	int i;

	for (i = 0; i < VICTIM_FILES; i++) {
		numbered(path, sizeof path, victim, "v", i);
		if (!exists(path))
			return 0;
	}
	return 1;
}

/* One round: build the tree, walk it while a racer swaps names, stop the racer, drop what is left.
   0 when the victim is whole and the rest goes, else -1. */
static int race_round(const char *tree, const char *victim, const struct stat *st)
{
	char lost[WPE_PATH_SIZE];
	pid_t pid, self = getpid();
	int rc;

	if (make_race_tree(tree, victim) != 0)
		return -1;
	pid = fork();
	if (pid == 0)
		race_child(tree, self);
	if (pid < 0)
		return -1;
	rc = drop(tree, st, 0, lost, sizeof lost);
	kill(pid, SIGKILL);
	waitpid(pid, NULL, 0);
	if (!victim_whole(victim))
		return -1;
	if (rc == WPE_TREE_DROPPED)
		return 0;                          /* the walk won the race outright */
	rc = drop(tree, st, 0, lost, sizeof lost);   /* it stopped at a swapped name: with the racer gone it finishes */
	return rc == WPE_TREE_DROPPED ? 0 : -1;
}

/* A name swapped for a link while the walk runs is never followed: the folder it points at, outside, stays. */
static void test_a_link_swapped_in_while_the_walk_runs_is_not_followed(void)
{
	char tree[WPE_PATH_SIZE], victim[WPE_PATH_SIZE], path[WPE_PATH_SIZE], leaf[32];
	struct stat st;
	int round, i;

	if (test_mkdir_mode(root, "racevictim", TREE_MODE) != 0)
		return;
	join(victim, sizeof victim, root, "racevictim");
	for (i = 0; i < VICTIM_FILES; i++) {
		snprintf(leaf, sizeof leaf, "v%d", i);
		if (test_put_mode(victim, leaf, "x\n", TREE_MODE) != 0)
			return;
	}
	for (round = 0; round < RACE_ROUNDS; round++) {
		if (make_tree("race", tree, sizeof tree, &st) != 0 || race_round(tree, victim, &st) != 0) {
			printf("FAIL: a link swapped in during the walk: round %d left the victim damaged or the tree standing\n",
			       round);
			fails++;
			return;
		}
	}
	for (i = 0; i < VICTIM_FILES; i++) {
		numbered(path, sizeof path, victim, "v", i);
		unlink(path);
	}
	rmdir(victim);
}
#else
static void test_a_link_swapped_in_while_the_walk_runs_is_not_followed(void)
{
	test_observation(0, "treedrop: a link swapped in during the walk", "no atomic exchange of two names on this system");
}
#endif

int main(void)
{
	if (test_dir_make(root, sizeof root, ROOT_PREFIX) != 0)
		return 2;
	test_a_mode_000_overlay_work_folder_is_entered_and_removed();
	test_a_link_is_never_followed_out_of_the_tree();
	test_a_link_at_the_name_is_left_alone();
	test_a_link_at_the_name_is_left_alone_whatever_the_system_says();
	test_a_file_the_user_cannot_write_goes();
	test_a_tree_of_any_depth_goes();
	test_many_folders_at_the_limit_cost_one_move_each();
	test_a_link_below_the_limit_is_not_followed();
	test_a_refused_move_is_named();
	test_another_folder_at_the_name_is_left_alone();
	test_a_name_that_leads_to_nothing_is_not_there();
	test_the_bound_stops_the_walk_and_names_what_stayed();
	test_a_link_to_the_made_folder_at_its_name_is_not_followed();
	test_a_mount_below_the_tree_is_never_entered();
	test_a_link_swapped_in_while_the_walk_runs_is_not_followed();
	chk("the test folder is removed and nothing is left in the temporary folder", rmdir(root), 0);
	fails += test_dir_failures;
	if (fails)
		printf("%d failure(s)\n", fails);
	else
		printf("all rows passed\n");
	return fails ? 1 : 0;
}
