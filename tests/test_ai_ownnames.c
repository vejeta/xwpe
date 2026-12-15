/* test_ai_ownnames.c -- the owner of the names a review leaves out.
 *
 * Every spelling stays visible at the root and two folders down, with and
 * without a repository at the root.  The exceptions are the repository's own
 * root .git and an exact editor-owned path noted with wpe_own_made.
 */
#include <errno.h>
#include <ftw.h>
#include <stdio.h>
#include <stdlib.h>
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

/**
 * own_unmade_battery - A name noted for the length of a write is a row again once it is withdrawn.
 *
 * @scenario SC-bak-owner-C20: wpe_own_unmade drops exactly the path that was noted; a path that was
 * never noted, and the other names that were, are left alone.
 */
static void own_unmade_battery(void)
{
 char workspace[OWN_TEST_PATH];
 const char *copy = ".xwpe-old.7-t.c";
 const char *hook = ".ai-hook-7-t.c";
 char path[OWN_TEST_PATH];

 own_folder(workspace, sizeof workspace);
 wpe_own_begin(workspace);
 own_put_file(workspace, copy);
 own_put_file(workspace, hook);
 own_note_made(workspace, copy);
 own_note_made(workspace, hook);
 own_expect_answers(workspace, copy, 0, 0, 1, 1);
 own_path(path, sizeof path, workspace, copy);
 wpe_own_unmade(path);
 own_expect_answers(workspace, copy, 0, 0, 1, 0);
 own_expect_answers(workspace, hook, 0, 0, 1, 1);
 own_path(path, sizeof path, workspace, ".xwpe-old.8-t.c");
 wpe_own_unmade(path);
 own_expect_answers(workspace, hook, 0, 0, 1, 1);
 wpe_own_unmade(NULL);
 wpe_own_unmade("no-slash");
 own_expect_answers(workspace, hook, 0, 0, 1, 1);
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

/** own_expect_trace - One path must be hidden (@want 1) or a row (@want 0) through both predicates. */
static void own_expect_trace(const char *workspace, const char *rel, int want, const char *what)
{
 checks++;
 if (wpe_own_path_passes(workspace, rel) != want) {
  failures++;
  printf("FAIL: trace %s: wpe_own_path_passes(%s) is not %d\n", what, rel, want);
 }
}

/** own_trace_battery - The editor's own trace files, set by environment, are never a row of the review. */
static void own_trace_battery(void)
{
 static const char *const vars[] = { "XWPE_AI_TRACE", "XWPE_UI_TRACE", "XWPE_LSP_TRACE", "XWPE_WL_FRAME_TRACE" };
 char workspace[OWN_TEST_PATH], absolute[OWN_TEST_PATH], old_cwd[OWN_TEST_PATH];
 size_t i;

 own_folder(workspace, sizeof workspace);
 wpe_own_begin(workspace);
 own_put_file(workspace, "ai.trace");
 own_put_file(workspace, "other.trace");
 own_put_file(workspace, "one/ui.trace");
 own_path(absolute, sizeof absolute, workspace, "one/ui.trace");
 own_expect_trace(workspace, "ai.trace", 0, "unset");
 for (i = 0; i < sizeof vars / sizeof vars[0]; i++) {
  setenv(vars[i], absolute, 1);
  wpe_own_begin(workspace);
  own_expect_trace(workspace, "one/ui.trace", 1, vars[i]);
  own_expect_trace(workspace, "ai.trace", 0, vars[i]);
  unsetenv(vars[i]);
 }
 if (!getcwd(old_cwd, sizeof old_cwd) || chdir(workspace) != 0) {
  failures++;
  printf("FAIL: cannot enter %s\n", workspace);
  return;
 }
 setenv("XWPE_AI_TRACE", "ai.trace", 1);
 wpe_own_begin(workspace);
 own_expect_trace(workspace, "ai.trace", 1, "relative");
 own_expect_trace(workspace, "other.trace", 0, "relative look-alike");
 unsetenv("XWPE_AI_TRACE");
 if (chdir(old_cwd) != 0) failures++;
 wpe_own_begin(workspace);
 own_expect_trace(workspace, "ai.trace", 0, "unset again");
}

/** own_trace_begin - A run begins in @workspace with XWPE_AI_TRACE naming @rel inside it. */
static void own_trace_begin(const char *workspace, const char *rel)
{
 char absolute[OWN_TEST_PATH];

 own_path(absolute, sizeof absolute, workspace, rel);
 setenv("XWPE_AI_TRACE", absolute, 1);
 wpe_own_begin(workspace);
}

/** own_link_path - Make a symbolic (@hard 0) or hard (@hard 1) link at @rel pointing at @from_rel. */
static void own_link_path(const char *workspace, const char *from_rel, const char *rel, int hard)
{
 char from[OWN_TEST_PATH], at[OWN_TEST_PATH];
 int rc;

 own_path(from, sizeof from, workspace, from_rel);
 own_path(at, sizeof at, workspace, rel);
 rc = hard ? link(from, at) : symlink(from, at);
 if (rc != 0) {
  failures++;
  printf("FAIL: link %s: %s\n", at, strerror(errno));
 }
}

/** own_trace_unlink - Remove one path of the test workspace. */
static void own_trace_unlink(const char *workspace, const char *rel)
{
 char path[OWN_TEST_PATH];

 own_path(path, sizeof path, workspace, rel);
 if (unlink(path) != 0 && rmdir(path) != 0) {
  failures++;
  printf("FAIL: remove %s: %s\n", path, strerror(errno));
 }
}

/** own_trace_hostile_battery - A trace name that the run turned into something else, or a folder, is a row. */
static void own_trace_hostile_battery(void)
{
 char workspace[OWN_TEST_PATH];

 own_folder(workspace, sizeof workspace);
 own_put_file(workspace, "src/main.c");
 own_put_file(workspace, "logs/ai.trace");
 own_trace_begin(workspace, "logs/ai.trace");
 own_expect_trace(workspace, "logs/ai.trace", 1, "plain file");
 /* the run replaces the file by a folder holding a file of its own */
 own_trace_unlink(workspace, "logs/ai.trace");
 own_make_folder(workspace, "logs/ai.trace");
 own_put_file(workspace, "logs/ai.trace/evil.sh");
 own_expect_trace(workspace, "logs/ai.trace", 0, "folder at the name");
 own_expect_trace(workspace, "logs/ai.trace/evil.sh", 0, "file under the folder");
 own_trace_unlink(workspace, "logs/ai.trace/evil.sh");
 own_trace_unlink(workspace, "logs/ai.trace");
 /* a symbolic link, then a hard link, at the name */
 own_link_path(workspace, "src/main.c", "logs/ai.trace", 0);
 own_expect_trace(workspace, "logs/ai.trace", 0, "symbolic link");
 own_trace_unlink(workspace, "logs/ai.trace");
 own_link_path(workspace, "src/main.c", "logs/ai.trace", 1);
 own_expect_trace(workspace, "logs/ai.trace", 0, "hard link");
 own_trace_unlink(workspace, "logs/ai.trace");
 /* a variable that names a folder hides nothing under it */
 own_trace_begin(workspace, "src");
 own_expect_trace(workspace, "src", 0, "variable names a folder");
 own_expect_trace(workspace, "src/main.c", 0, "file under that folder");
 unsetenv("XWPE_AI_TRACE");
}

/** own_trace_swap_battery - The run swapping a parent folder for a link does not move the hidden name. */
static void own_trace_swap_battery(void)
{
 char workspace[OWN_TEST_PATH];

 own_folder(workspace, sizeof workspace);
 own_put_file(workspace, "src/main.c");
 own_put_file(workspace, "logs/ai.trace");
 own_trace_begin(workspace, "logs/ai.trace");
 own_trace_unlink(workspace, "logs/ai.trace");
 own_trace_unlink(workspace, "logs");
 own_link_path(workspace, "src", "logs", 0);
 own_put_file(workspace, "src/ai.trace");
 own_expect_trace(workspace, "src/ai.trace", 0, "parent swapped for a link");
 unsetenv("XWPE_AI_TRACE");
}

/** own_put_folder - Make a folder and the folders above it. */
static void own_put_folder(const char *workspace, const char *rel)
{
 own_make_parents(workspace, rel);
 own_make_folder(workspace, rel);
}

/** own_place_at - A run begins in @workspace and the editor names the folder at @rel its own place. */
static void own_place_at(const char *workspace, const char *rel)
{
 char path[OWN_TEST_PATH];

 own_path(path, sizeof path, workspace, rel);
 wpe_own_place(path);
}

/** own_expect_hidden - A path below the workspace passes through a hidden name (@want 1) or not (@want 0). */
static void own_expect_hidden(const char *workspace, const char *rel, int want, const char *what)
{
 checks++;
 if (wpe_own_path_passes(workspace, rel) != want) {
  failures++;
  printf("FAIL: place %s: wpe_own_path_passes(%s) is not %d\n", what, rel, want);
 }
}

/** own_expect_direct - The name at the end of @rel, asked in its own folder, is hidden (@want 1) or not. */
static void own_expect_direct(const char *workspace, const char *rel, int want, const char *what)
{
 checks++;
 if (own_direct_answer(workspace, rel) != want) {
  failures++;
  printf("FAIL: place %s: wpe_own_is_hidden(%s) is not %d\n", what, rel, want);
 }
}

/** own_place_batt_hides - A place below the root, and everything below it, is hidden; look-alikes are rows. */
static void own_place_batt_hides(void)
{
 char workspace[OWN_TEST_PATH];

 own_folder(workspace, sizeof workspace);
 own_put_file(workspace, ".local/state/xwpe/a/b/c.txt");
 own_put_file(workspace, ".local/state/other/y");
 own_put_file(workspace, ".local/share/x");
 own_put_file(workspace, "xwpe/x.c");
 own_put_file(workspace, "sub/.local/state/xwpe/notes.txt");
 wpe_own_begin(workspace);
 own_place_at(workspace, ".local/state/xwpe");
 own_expect_hidden(workspace, ".local/state/xwpe", 1, "folder");
 own_expect_direct(workspace, ".local/state/xwpe", 1, "folder, asked in its own folder");
 own_expect_direct(workspace, "xwpe/x.c", 0, "look-alike file, asked in its own folder");
 own_expect_direct(workspace, "sub/.local/state/xwpe", 0, "look-alike folder, asked in its own folder");
 own_expect_hidden(workspace, ".local/state/xwpe/a", 1, "folder below it");
 own_expect_hidden(workspace, ".local/state/xwpe/a/b/c.txt", 1, "file three levels below");
 own_expect_hidden(workspace, ".local/state/other/y", 0, "a sibling folder");
 own_expect_hidden(workspace, ".local/share/x", 0, "the dot is no reason");
 own_expect_hidden(workspace, "xwpe/x.c", 0, "same last name at the root");
 own_expect_hidden(workspace, "sub/.local/state/xwpe/notes.txt", 0, "same last name two levels down");
}

/** own_place_batt_root - A workspace inside the place, or equal to it, hides nothing. */
static void own_place_batt_root(void)
{
 char workspace[OWN_TEST_PATH], place[OWN_TEST_PATH];

 own_folder(workspace, sizeof workspace);
 own_put_file(workspace, "state/a/b.txt");
 own_path(place, sizeof place, workspace, "state");
 wpe_own_begin(workspace);
 wpe_own_place(place);
 own_expect_trace(place, "a/b.txt", 0, "root below the place");
 own_expect_trace(place, "", 0, "root equal to the place");
}

/** own_place_batt_names - A spelling with "//" or "./", and a link on the way, name the one folder. */
static void own_place_batt_names(void)
{
 char workspace[OWN_TEST_PATH], spelled[OWN_TEST_PATH];

 own_folder(workspace, sizeof workspace);
 own_put_file(workspace, "real/f.txt");
 own_put_file(workspace, "state/g.txt");
 own_link_path(workspace, "real", "lnk", 0);
 wpe_own_begin(workspace);
 snprintf(spelled, sizeof spelled, "%s//./state/", workspace);
 wpe_own_place(spelled);
 own_expect_hidden(workspace, "state/g.txt", 1, "spelled with // and ./");
 own_place_at(workspace, "lnk");
 own_expect_hidden(workspace, "real", 1, "the folder a link leads to");
 own_expect_hidden(workspace, "real/f.txt", 1, "a file below the folder a link leads to");
 own_expect_hidden(workspace, "lnk", 0, "the link itself");
}

/** own_place_batt_run - What the run puts at the place's name is a row, and the place is not resolved again. */
static void own_place_batt_run(void)
{
 char workspace[OWN_TEST_PATH];

 own_folder(workspace, sizeof workspace);
 own_put_file(workspace, "src/main.c");
 own_put_file(workspace, "pl/inner.txt");
 wpe_own_begin(workspace);
 own_place_at(workspace, "pl");
 own_trace_unlink(workspace, "pl/inner.txt");
 own_trace_unlink(workspace, "pl");
 own_put_file(workspace, "pl");
 own_expect_hidden(workspace, "pl", 0, "a file at the place's name");
 own_trace_unlink(workspace, "pl");
 own_link_path(workspace, "src", "pl", 0);
 own_expect_hidden(workspace, "pl", 0, "a link at the place's name");
 own_expect_hidden(workspace, "src", 0, "the folder the name was pointed at");
 own_expect_hidden(workspace, "src/main.c", 0, "a file in the folder the name was pointed at");
}

/** own_place_batt_moved - A place the run moves and replaces: the new folder is the place's name, the moved one is a row. */
static void own_place_batt_moved(void)
{
 char workspace[OWN_TEST_PATH], from[OWN_TEST_PATH], to[OWN_TEST_PATH];

 own_folder(workspace, sizeof workspace);
 own_put_file(workspace, "pl/inner.txt");
 wpe_own_begin(workspace);
 own_place_at(workspace, "pl");
 own_path(from, sizeof from, workspace, "pl");
 own_path(to, sizeof to, workspace, "moved");
 if (rename(from, to) != 0) {
  failures++;
  printf("FAIL: rename %s: %s\n", from, strerror(errno));
 }
 own_expect_hidden(workspace, "moved/inner.txt", 0, "the moved folder");
 own_make_folder(workspace, "pl");
 own_expect_hidden(workspace, "pl", 1, "a new folder at the place's name");
}

/** own_place_batt_kept - A folder that is not there is not kept; a new run forgets; five are too many. */
static void own_place_batt_kept(void)
{
 char workspace[OWN_TEST_PATH], name[16];
 int i;

 own_folder(workspace, sizeof workspace);
 wpe_own_begin(workspace);
 own_place_at(workspace, "later");
 own_make_folder(workspace, "later");
 own_expect_hidden(workspace, "later", 0, "a folder that was not there at the begin");
 own_put_folder(workspace, "kept");
 own_place_at(workspace, "kept");
 own_expect_hidden(workspace, "kept", 1, "before the next begin");
 wpe_own_begin(workspace);
 own_expect_hidden(workspace, "kept", 0, "after the next begin");
 for (i = 1; i <= WPE_OWN_PLACES_MAX + 1; i++) {
  snprintf(name, sizeof name, "p%d", i);
  own_put_folder(workspace, name);
  own_place_at(workspace, name);
 }
 for (i = 1; i <= WPE_OWN_PLACES_MAX + 1; i++) {
  snprintf(name, sizeof name, "p%d", i);
  own_expect_hidden(workspace, name, i <= WPE_OWN_PLACES_MAX, "the bound");
 }
}

/** own_expect_holds - wpe_own_place_holds must answer @want for a resolved path. */
static void own_expect_holds(const char *workspace, const char *rel, int want)
{
 char path[OWN_TEST_PATH];

 own_path(path, sizeof path, workspace, rel);
 checks++;
 if (wpe_own_place_holds(path) != want) {
  failures++;
  printf("FAIL: wpe_own_place_holds(%s) is not %d\n", rel, want);
 }
}

/** own_place_batt_holds - A write below a place is judged, a name that only starts like it is not. */
static void own_place_batt_holds(void)
{
 char workspace[OWN_TEST_PATH];

 own_folder(workspace, sizeof workspace);
 own_put_folder(workspace, "state");
 own_put_folder(workspace, "state2");
 wpe_own_begin(workspace);
 own_expect_holds(workspace, "state/start-commands", 0);
 own_place_at(workspace, "state");
 own_expect_holds(workspace, "state", 1);
 own_expect_holds(workspace, "state/start-commands", 1);
 own_expect_holds(workspace, "state/a/b/c", 1);
 own_expect_holds(workspace, "state2/start-commands", 0);
 own_expect_holds(workspace, "other", 0);
 checks++;
 if (wpe_own_place_holds(NULL) || wpe_own_place_holds("")) {
  failures++;
  printf("FAIL: wpe_own_place_holds answers for no path\n");
 }
}

/** own_place_battery - The places the editor keeps its own files in. */
static void own_place_battery(void)
{
 own_place_batt_hides();
 own_place_batt_root();
 own_place_batt_names();
 own_place_batt_run();
 own_place_batt_moved();
 own_place_batt_kept();
 own_place_batt_holds();
}

int main(void)
{
 if (test_dir_make(test_root, sizeof test_root, "ownnames") != 0) {
  printf("test_ai_ownnames: no test folder\n");
  return 1;
 }
 own_name_battery();
 own_made_battery();
 own_unmade_battery();
 own_entry_predicates();
 own_trace_battery();
 own_trace_hostile_battery();
 own_trace_swap_battery();
 own_place_battery();
 (void)nftw(test_root, own_remove_entry, 16, FTW_DEPTH | FTW_PHYS);
 failures += test_dir_failures;
 printf("test_ai_ownnames: %d checks, %d failed\n", checks, failures);
 return failures != 0;
}
