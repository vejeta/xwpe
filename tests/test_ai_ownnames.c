/* test_ai_ownnames.c -- the owner of the names a review leaves out.
 *
 * Every spelling stays visible at the root and two folders down, with and
 * without a repository at the root.  The exceptions are the repository's own
 * root .git and an exact editor-owned path noted with wpe_own_made.
 */
#include <errno.h>
#include <ftw.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "testdir.h"
#include "dot_name_cases.h"
#include "../we_ai_ownnames.h"

#define OWN_TEST_PATH TEST_DIR_PATH_SIZE
#define OWN_DEEP_PATH "one/two"

static int failures;
static int checks;
static int folder_serial;
static char test_root[TEST_DIR_PATH_SIZE];

/** own_fail - Report the table case and repository state whose answer changed. */
static void own_fail(const char *api, const char *rel, int repository,
                     int deep, int made, int got, int want)
{
 failures++;
 printf("FAIL: %s: %s repository=%d deep=%d made=%d: got %d, want %d\n",
        api, rel, repository, deep, made, got, want);
}

/** own_folder - Make one fresh workspace so one case cannot register another's names. */
static void own_folder(char *out, size_t size)
{
 char name[32];

 snprintf(name, sizeof name, "w%d", ++folder_serial);
 if (test_path_join(out, size, test_root, name) != 0) return;
 if (mkdir(out, 0700) != 0) {
  failures++;
  printf("FAIL: mkdir %s: %s\n", out, strerror(errno));
 }
}

/** own_path - Join a workspace and a relative table path without truncating either. */
static void own_path(char *out, size_t size, const char *workspace, const char *rel)
{
 if (test_path_join(out, size, workspace, rel) != 0) failures++;
}

/** own_make_folder - Make one path component of a case, accepting an existing repository folder. */
static void own_make_folder(const char *workspace, const char *rel)
{
 char path[OWN_TEST_PATH];

 own_path(path, sizeof path, workspace, rel);
 if (mkdir(path, 0700) != 0 && errno != EEXIST) {
  failures++;
  printf("FAIL: mkdir %s: %s\n", path, strerror(errno));
 }
}

/** own_make_parents - Create the folders needed by a nested table path. */
static void own_make_parents(const char *workspace, const char *rel)
{
 char partial[OWN_TEST_PATH];
 char *slash;

 snprintf(partial, sizeof partial, "%s", rel);
 slash = strchr(partial, '/');
 while (slash) {
  *slash = '\0';
  own_make_folder(workspace, partial);
  *slash = '/';
  slash = strchr(slash + 1, '/');
 }
}

/** own_put_file - Give a visible table case a real directory entry for the direct predicate. */
static void own_put_file(const char *workspace, const char *rel)
{
 char path[OWN_TEST_PATH];
 FILE *stream;

 own_make_parents(workspace, rel);
 own_path(path, sizeof path, workspace, rel);
 stream = fopen(path, "w");
 if (!stream) {
  failures++;
  printf("FAIL: fopen %s: %s\n", path, strerror(errno));
  return;
 }
 fputs("user\n", stream);
 fclose(stream);
}

/** own_relative - Place a table name at the workspace root or exactly two folders down. */
static void own_relative(char *out, size_t size, const char *name, int deep)
{
 int length;

 if (deep) length = snprintf(out, size, "%s/%s", OWN_DEEP_PATH, name);
 else length = snprintf(out, size, "%s", name);
 if (length < 0 || (size_t)length >= size) {
  failures++;
  printf("FAIL: table path is too long: %s\n", name);
  out[0] = '\0';
 }
}

/** own_note_made - Register the exact full path, as the editor does for its private files. */
static void own_note_made(const char *workspace, const char *rel)
{
 char path[OWN_TEST_PATH];

 own_path(path, sizeof path, workspace, rel);
 wpe_own_made(path);
}

/** own_direct_answer - Ask the name predicate about the final component in its real parent folder. */
static int own_direct_answer(const char *workspace, const char *rel)
{
 char parent_rel[OWN_TEST_PATH];
 char parent[OWN_TEST_PATH];
 const char *slash = strrchr(rel, '/');
 const char *name = rel;

 if (!slash) {
  snprintf(parent, sizeof parent, "%s", workspace);
 } else {
  size_t length = (size_t)(slash - rel);

  memcpy(parent_rel, rel, length);
  parent_rel[length] = '\0';
  own_path(parent, sizeof parent, workspace, parent_rel);
  name = slash + 1;
 }
 return wpe_own_is_hidden(parent, name);
}

/** own_expect_answers - Both public owner predicates must agree on one table case. */
static void own_expect_answers(const char *workspace, const char *rel,
                               int repository, int deep, int made, int want)
{
 int got;

 got = wpe_own_path_passes(workspace, rel);
 checks++;
 if (got != want) own_fail("wpe_own_path_passes", rel, repository, deep, made, got, want);
 got = own_direct_answer(workspace, rel);
 checks++;
 if (got != want) own_fail("wpe_own_is_hidden", rel, repository, deep, made, got, want);
}

/** own_run_case - Run one name in one repository, depth and registration state. */
static void own_run_case(const WpeDotNameCase *item, int repository, int deep, int made)
{
 char workspace[OWN_TEST_PATH];
 char rel[OWN_TEST_PATH];
 int root_git;
 int want;

 own_folder(workspace, sizeof workspace);
 if (repository) own_make_folder(workspace, ".git");
 wpe_own_begin(workspace);
 own_relative(rel, sizeof rel, item->relative, deep);
 root_git = repository && !deep && strcmp(item->relative, ".git") == 0;
 if (!root_git) own_put_file(workspace, rel);
 if (made) own_note_made(workspace, rel);
 want = root_git || (made && item->hidden_when_made);
 own_expect_answers(workspace, rel, repository, deep, made, want);
}

/** own_name_battery - Check every shared name at both depths, with and without a root repository. */
static void own_name_battery(void)
{
 size_t i;
 int repository;
 int deep;

 for (repository = 0; repository <= 1; repository++) {
  for (deep = 0; deep <= 1; deep++) {
   for (i = 0; i < WPE_DOT_NAME_COUNT; i++) own_run_case(&wpe_dot_name_cases[i], repository, deep, 0);
  }
 }
}

/** own_made_battery - Only editor-owned spellings disappear after exact registration. */
static void own_made_battery(void)
{
 size_t i;
 int deep;

 for (deep = 0; deep <= 1; deep++) {
  for (i = 0; i < WPE_DOT_NAME_COUNT; i++) own_run_case(&wpe_dot_name_cases[i], 0, deep, 1);
 }
}

/** own_entry_predicates - Dot entries and leading-dot scope are separate decisions from review hiding. */
static void own_entry_predicates(void)
{
 size_t i;

 checks++;
 if (!wpe_own_is_dot_entry(".") || !wpe_own_is_dot_entry("..") ||
     wpe_own_is_dot_entry(".x") || wpe_own_is_dot_entry("..x") ||
     wpe_own_is_dot_entry("") || wpe_own_is_dot_entry(NULL)) {
  failures++;
  printf("FAIL: wpe_own_is_dot_entry accepts only the two folder entries\n");
 }
 for (i = 0; i < WPE_DOT_NAME_COUNT; i++) {
  const char *slash = strrchr(wpe_dot_name_cases[i].relative, '/');
  const char *name = wpe_dot_name_cases[i].relative;

  if (slash) name = slash + 1;
  checks++;
  if (!wpe_own_scope_skips(name)) {
   failures++;
   printf("FAIL: wpe_own_scope_skips leaves out %s\n", name);
  }
 }
 checks++;
 if (wpe_own_scope_skips("git") || wpe_own_scope_skips("x.git") ||
     wpe_own_scope_skips("") || wpe_own_scope_skips(NULL)) {
  failures++;
  printf("FAIL: wpe_own_scope_skips hides a name without a leading dot\n");
 }
}

/** own_remove_entry - Remove one test tree entry after its children have been visited. */
static int own_remove_entry(const char *path, const struct stat *st, int flag, struct FTW *ftw)
{
 (void)st;
 (void)flag;
 (void)ftw;
 return remove(path);
}

int main(void)
{
 if (test_dir_make(test_root, sizeof test_root, "ownnames") != 0) {
  printf("test_ai_ownnames: no test folder\n");
  return 1;
 }
 own_name_battery();
 own_made_battery();
 own_entry_predicates();
 (void)nftw(test_root, own_remove_entry, 16, FTW_DEPTH | FTW_PHYS);
 failures += test_dir_failures;
 printf("test_ai_ownnames: %d checks, %d failed\n", checks, failures);
 return failures != 0;
}
