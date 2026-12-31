/* test_seen_list.c -- the owner of the table of mounts (we_seen.c) where the table is a list,
 * as on the BSDs and macOS.  The table is the test's own (mount_shim.h).  Every look the
 * system is asked for is counted by the name looked at: a mount point is told with none.
 */
#include <dirent.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "interpose.h"
#include "we_seen.h"

#define PATH_ROOM  512
#define TABLE_ROOM 8192
#define FAR_NAME   "far"

static int fails, asked_far;
static char base[PATH_MAX], table_file[PATH_MAX];

/** note_look - Count a look at a name whose last part is the silent mount's. */
static void note_look(const char *path)
{
 const char *slash = strrchr(path, '/');

 if (strcmp(slash != NULL ? slash + 1 : path, FAR_NAME) == 0)
  asked_far++;
}

int fstatat(int dirfd, const char *path, struct stat *st, int flags)
{
 WPE_HOOK_GUARD(fstatat);

 note_look(path);
 return(WPE_REAL(fstatat)(dirfd, path, st, flags));
}

int stat(const char *path, struct stat *st)
{
 WPE_HOOK_GUARD(stat);

 note_look(path);
 return(WPE_REAL(stat)(path, st));
}

int lstat(const char *path, struct stat *st)
{
 WPE_HOOK_GUARD(lstat);

 note_look(path);
 return(WPE_REAL(lstat)(path, st));
}

#ifdef STATX_BASIC_STATS
int statx(int dirfd, const char *path, int flags, unsigned int mask, struct statx *sx)
{
 WPE_HOOK_GUARD(statx);

 note_look(path);
 return(WPE_REAL(statx)(dirfd, path, flags, mask, sx));
}
#endif

static void chk(const char *what, long got, long want)
{
 if (got == want)
  return;
 printf("FAIL %s: got %ld, want %ld\n", what, got, want);
 fails++;
}

/** at - A name below the test's folder, in one of a few places kept. */
static const char *at(const char *rest)
{
 static char kept[4][PATH_ROOM * 2];
 static int next;

 next = (next + 1) % 4;
 snprintf(kept[next], sizeof kept[next], "%s/%s", base, rest);
 return(kept[next]);
}

/** mounts - Write the table: "/" on a disk, and each "name kind number" of @lines below the folder. */
static void mounts(const char *const *lines, size_t n)
{
 char name[PATH_ROOM], kind[64];
 int number;
 size_t i;
 FILE *fp = fopen(table_file, "w");

 if (fp == NULL)
 {
  printf("FAIL the table cannot be written\n");
  exit(1);
 }
 fprintf(fp, "root / ufs rw 1 0\n");
 for (i = 0; i < n; i++)
  if (sscanf(lines[i], "%511s %63s %d", name, kind, &number) == 3)
   fprintf(fp, "dev %s/%s %s rw %d 0\n", base, name, kind, number);
 fclose(fp);
}

#define MOUNTS(...) do { const char *const l_[] = { __VA_ARGS__ }; mounts(l_, sizeof l_ / sizeof l_[0]); } while (0)

/** The names of a list of folder entries: the silent mount is shown without being asked. */
static void test_a_listed_mount_is_not_asked(void)
{
 WpeSeen s;
 struct stat st;
 int fd = open(base, O_RDONLY | O_DIRECTORY);

 MOUNTS("far nfs 2", "near ufs 3");
 asked_far = 0;
 chk("a silent mount is listed", wpe_seen_look_listed(fd, FAR_NAME, 0, &s), 0);
 chk("as a folder", S_ISDIR(wpe_seen_kind(&s)) != 0, 1);
 chk("with no look at it", asked_far, 0);
 chk("a mount of this machine is listed", wpe_seen_look_listed(fd, "near", 0, &s), 0);
 chk("fstatat of it", (long)fstatat(fd, "near", &st, 0), 0);
 close(fd);
}

static void test_a_mount_point_is_told_without_a_look(void)
{
 int fd = open(base, O_RDONLY | O_DIRECTORY);
 char here[PATH_ROOM];

 MOUNTS("far nfs 2", "near ufs 3");
 asked_far = 0;
 chk("by its whole name", wpe_seen_is_mount_point(AT_FDCWD, at(FAR_NAME)), 1);
 chk("by the open folder it stands in", wpe_seen_is_mount_point(fd, FAR_NAME), 1);
 chk("by a way through a link", wpe_seen_is_mount_point(AT_FDCWD, at("way/far")), 1);
 if (getcwd(here, sizeof here) != NULL && chdir(base) == 0)
 {
  chk("by a name from the working folder", wpe_seen_is_mount_point(AT_FDCWD, FAR_NAME), 1);
  if (chdir(here) != 0)
   fails++;
 }
 chk("with no look at it", asked_far, 0);
 chk("a name beside it is none", wpe_seen_is_mount_point(AT_FDCWD, at("beside")), 0);
 chk("a name that only begins like it is none", wpe_seen_is_mount_point(AT_FDCWD, at("fa")), 0);
 chk("the same name in another folder is none", wpe_seen_is_mount_point(AT_FDCWD, at("other/far")), 0);
 chk("nor by that folder, open", wpe_seen_is_mount_point(fd, "other/far"), 0);
 /* the last name is the one of a mount of this machine, the folder before it is the silent mount */
 asked_far = 0;
 chk("a name on the silent mount is none", wpe_seen_is_mount_point(AT_FDCWD, at("far/near")), 0);
 chk("nor by a way through a link", wpe_seen_is_mount_point(AT_FDCWD, at("way/far/near")), 0);
 if (getcwd(here, sizeof here) != NULL && chdir(base) == 0)
 {
  chk("nor from the working folder", wpe_seen_is_mount_point(AT_FDCWD, "far/near"), 0);
  if (chdir(here) != 0)
   fails++;
 }
 chk("and the silent mount was not looked at", asked_far, 0);
 close(fd);
}

static void test_the_kinds(void)
{
 static const char *const local[] = {
  "apfs", "hfs", "ufs", "ffs", "lfs", "zfs", "ext2fs", "msdos", "msdosfs", "exfat", "ntfs", "cd9660", "udf",
  "tmpfs", "mfs", "devfs", "procfs", "fdescfs", "kernfs", "ptyfs"
 };
 static const char *const asked[] = { "nfs", "smbfs", "nullfs", "autofs", "fusefs", "fuse.sshfs", "ext4", "newfs" };
 char line[PATH_ROOM];
 const char *one[1];
 size_t i;

 one[0] = line;
 for (i = 0; i < sizeof local / sizeof local[0]; i++)
 {
  snprintf(line, sizeof line, "near %s 2", local[i]);
  mounts(one, 1);
  chk(local[i], wpe_seen_mount_is_local(at("near")), 1);
 }
 for (i = 0; i < sizeof asked / sizeof asked[0]; i++)
 {
  snprintf(line, sizeof line, "near %s 2", asked[i]);
  mounts(one, 1);
  chk(asked[i], wpe_seen_mount_is_local(at("near")), 0);
 }
}

static void test_two_at_one_place_and_one_below_another(void)
{
 MOUNTS("near ufs 2", "near nfs 3");
 chk("a server over a disk is asked", wpe_seen_mount_is_local(at("near")), 0);
 chk("the number of the one on top", wpe_seen_mount_number(at("near/x")), 3);
 MOUNTS("near nfs 2", "near ufs 3");
 chk("a disk over a server is not", wpe_seen_mount_is_local(at("near")), 1);
 MOUNTS("far nfs 2", "far/in ufs 3");
 asked_far = 0;
 chk("a mount below a silent one is told", wpe_seen_is_mount_point(AT_FDCWD, at("far/in")), 1);
 chk("a folder below the silent one lies on it", wpe_seen_path_is_local(at("far/x")), 0);
 chk("one below the disk within lies on that", wpe_seen_mount_number(at("far/in/x")), 3);
 chk("neither asks the silent one", asked_far, 0);
 chk("a folder of this machine", wpe_seen_path_is_local(at("near")), 1);
}

static int handed;

static void count_point(const char *point, void *data)
{
 (void)point; (void)data;
 handed++;
}

static void test_the_table_a_child_takes(void)
{
 unsigned long long far;

 MOUNTS("far nfs 2", "near ufs 3");
 handed = 0;
 wpe_seen_mounts(count_point, NULL);
 chk("every mount point is handed", handed, 3);
 wpe_seen_mounts_take();
 far = wpe_seen_taken_mount(base, FAR_NAME);
 chk("a mount point", far != 0, 1);
 chk("told alike by its whole name", wpe_seen_taken_mount(at(FAR_NAME), "") == far, 1);
 chk("another has another number", wpe_seen_taken_mount(base, "near") != far, 1);
 chk("the root", wpe_seen_taken_mount("", "") != 0, 1);
 chk("a name beside", wpe_seen_taken_mount(base, "fa") != 0, 0);
 chk("a folder below a mount point is none", wpe_seen_taken_mount(base, "far/x") != 0, 0);
}

static void test_a_table_that_cannot_be_read(void)
{
 WpeSeen s;
 int fd = open(base, O_RDONLY | O_DIRECTORY);

 MOUNTS("far nfs 2");
 setenv("WPE_MOUNT_SHIM_TABLE", at("no-table"), 1);
 chk("no mount point is told", wpe_seen_is_mount_point(AT_FDCWD, at(FAR_NAME)), 0);
 chk("nothing is of this machine", wpe_seen_mount_is_local(at(FAR_NAME)), 0);
 chk("no number", wpe_seen_mount_number(at(FAR_NAME)), 0);
 wpe_seen_mounts_take();
 chk("a child has none", wpe_seen_taken_mount(base, FAR_NAME) != 0, 0);
 chk("an entry is looked at as before", wpe_seen_look_at(fd, "beside", 0, &s), 0);
 setenv("WPE_MOUNT_SHIM_TABLE", table_file, 1);
 close(fd);
}

int main(void)
{
 static const char *const folders[] = { "far", "far/in", "near", "beside", "fa", "other", "other/far" };
 const char *tmp = getenv("TMPDIR");
 char made[PATH_ROOM];
 size_t i;

 snprintf(made, sizeof made, "%s/seenlist.XXXXXX", tmp != NULL ? tmp : "/tmp");
 if (mkdtemp(made) == NULL || realpath(made, base) == NULL)
 {
  printf("FAIL no folder to work in\n");
  return 1;
 }
 snprintf(table_file, sizeof table_file, "%s/table", base);
 setenv("WPE_MOUNT_SHIM_TABLE", table_file, 1);
 for (i = 0; i < sizeof folders / sizeof folders[0]; i++)
  if (mkdir(at(folders[i]), 0700) != 0)
   fails++;
 if (symlink(base, at("way")) != 0)
  fails++;
 test_a_listed_mount_is_not_asked();       /* first: a list keeps its table for a second */
 test_a_mount_point_is_told_without_a_look();
 test_the_kinds();
 test_two_at_one_place_and_one_below_another();
 test_the_table_a_child_takes();
 test_a_table_that_cannot_be_read();
 (void)unlink(at("way"));
 (void)unlink(table_file);
 for (i = sizeof folders / sizeof folders[0]; i-- > 0; )
  (void)rmdir(at(folders[i]));
 (void)rmdir(base);
 printf("test_seen_list: %d failure(s)\n", fails);
 return(fails > 0 ? 1 : 0);
}
