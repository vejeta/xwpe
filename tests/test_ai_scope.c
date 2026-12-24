/* test_ai_scope.c -- unit test for the assistant's one scope (we_ai_path.c).
 * Links we_ai_path.c alone; no editor -- always runs.
 *
 * A tree is made in a fresh temporary directory: a workspace, folders beside
 * it, and links of every kind between them.  Each case names a path as a
 * model could write it and says where it lands for a read or a write: inside
 * the workspace, inside a folder the user granted for reads, or outside.  The
 * same tree checks that a grant never widens a write, that "/ws2" is not
 * inside "/ws", that ".." out of a grant leaves it, that a grant given
 * through a link covers the place the link leads, that the root "/" is never
 * a grant, and that a search's count
 * of links leading out and the opener of a written file follow links as the
 * scope does.  A write to a file git, the editor or a hosted engine runs or
 * obeys (.git, xwperc, .claude, ...) is told apart as protected.
 */
#include <errno.h>
#include "linebuf.h"
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>

#include "../we_ai_path.h"

#define PATH_ROOM         2048
#define TEST_DIR_TEMPLATE "/tmp/xwpe-test-scope-XXXXXX"
#define MAX_GRANTS        4

static int failures;
static char base[PATH_ROOM];   /* the temporary directory, resolved */
static char ws[PATH_ROOM];     /* the workspace: base/ws */

static void fail(const char *name, const char *why)
{
 printf("FAIL %s: %s\n", name, why);
 failures++;
}

static void under_base(char *dst, size_t sz, const char *rel)
{
 snprintf(dst, sz, "%s/%s", base, rel);
}

static void make_dir(const char *rel)
{
 char p[PATH_ROOM];
 under_base(p, sizeof p, rel);
 if (mkdir(p, 0700) != 0) { perror(p); exit(2); }
}

static void make_file(const char *rel)
{
 char p[PATH_ROOM];
 FILE *fp;
 under_base(p, sizeof p, rel);
 fp = fopen(p, "w");
 if (!fp) { perror(p); exit(2); }
 fputs("x\n", fp);
 fclose(fp);
}

static void make_link(const char *rel, const char *target)
{
 char p[PATH_ROOM];
 under_base(p, sizeof p, rel);
 if (symlink(target, p) != 0) { perror(p); exit(2); }
}

/* A .git file, as a worktree or a submodule has, holding @text. */
static void make_gitdir_file(const char *rel, const char *text)
{
 char p[PATH_ROOM];
 FILE *fp;
 under_base(p, sizeof p, rel);
 fp = fopen(p, "w");
 if (!fp) { perror(p); exit(2); }
 fputs(text, fp);
 fclose(fp);
}

static const char *name_of(int where)
{
 if (where == WPE_SCOPE_INSIDE) return "inside";
 if (where == WPE_SCOPE_GRANTED) return "granted";
 if (where == WPE_SCOPE_PROTECTED) return "protected";
 return "outside";
}

/* One case: the model's path @rel below base, read or written, with the
   granted folders @g0 and @g1 (below base, or NULL), must land at @want. */
static void expect(const char *name, const char *rel, int access, const char *g0,
                   const char *g1, int want)
{
 char path[PATH_ROOM], grant0[PATH_ROOM], grant1[PATH_ROOM], msg[200];
 const char *grants[MAX_GRANTS];
 int n = 0, got;
 under_base(path, sizeof path, rel);
 if (g0) { under_base(grant0, sizeof grant0, g0); grants[n++] = grant0; }
 if (g1) { under_base(grant1, sizeof grant1, g1); grants[n++] = grant1; }
 got = wpe_scope_classify(ws, grants, n, path, access, NULL, 0);
 if (got == want) return;
 snprintf(msg, sizeof msg, "judged %s, wanted %s", name_of(got), name_of(want));
 fail(name, msg);
}

/* One case in another workspace @wsrel below base: the path @rel lands at @want. */
static void expect_in(const char *name, const char *wsrel, const char *rel, int access, int want)
{
 char root[PATH_ROOM], path[PATH_ROOM], msg[200];
 int got;
 under_base(root, sizeof root, wsrel);
 under_base(path, sizeof path, rel);
 got = wpe_scope_classify(root, NULL, 0, path, access, NULL, 0);
 if (got == want) return;
 snprintf(msg, sizeof msg, "judged %s, wanted %s", name_of(got), name_of(want));
 fail(name, msg);
}

static void build_tree(void)
{
 char tmpl[] = TEST_DIR_TEMPLATE, resolved[PATH_ROOM], abs[PATH_ROOM];
 if (!mkdtemp(tmpl)) { perror("mkdtemp"); exit(2); }
 if (wpe_path_resolve(tmpl, resolved, sizeof resolved) != WPE_PATH_RESOLVED) exit(2);
 snprintf(base, sizeof base, "%s", resolved);
 snprintf(ws, sizeof ws, "%s/ws", base);
 make_dir("ws"); make_dir("ws/sub"); make_dir("ws2"); make_dir("out"); make_dir("out/deep");
 make_dir("inc"); make_dir("inc2"); make_dir("elsewhere");
 make_file("ws/inside.txt"); make_file("ws2/x.txt"); make_file("out/f.txt");
 make_file("inc/h.h"); make_file("inc2/h.h"); make_file("elsewhere/e.txt");
 make_file("out/deep/d.txt");
 make_link("ws/vendor", "../out");              /* a directory leading out   */
 make_link("ws/inlink", "sub");                 /* a directory staying inside */
 make_link("ws/fileout", "../out/f.txt");       /* an existing file outside  */
 make_link("ws/dang", "../out/new.txt");        /* dangling, leads out       */
 make_link("ws/sub/deepout", "../../out");      /* a link one level down     */
 make_link("ws/loopa", "loopb");
 make_link("ws/loopb", "loopa");
 make_link("grantlink", "out");                 /* a way to name out         */
 snprintf(abs, sizeof abs, "%s/inc", base);
 make_link("out/inner", abs);                   /* in out, leading elsewhere */
 /* Files that git, the editor or a hosted engine run or obey. */
 make_dir("ws/.git"); make_dir("ws/.git/hooks"); make_dir("ws/.claude");
 make_dir("ws/sub/.git"); make_dir("ws/.github");
 make_file("ws/.git/config"); make_file("ws/xwperc"); make_file("ws/sub/.git/config");
 make_link("ws/hooklink", ".git/hooks");        /* a link into git's folder  */
 /* A worktree: its .git is a file naming the real git folder. */
 make_dir("wt"); make_dir("wt/inner"); make_dir("wt/inner/gd"); make_dir("wt/inner/gd/hooks");
 make_gitdir_file("wt/.git", "gitdir: inner/gd\n");
}

static void remove_tree(void)
{
 char p[PATH_ROOM];
 int i;
 static const char *links[] = { "ws/vendor", "ws/inlink", "ws/fileout", "ws/dang",
   "ws/sub/deepout", "ws/loopa", "ws/loopb", "grantlink", "out/inner", "ws/hooklink", NULL };
 static const char *files[] = { "ws/inside.txt", "ws2/x.txt", "out/f.txt", "inc/h.h",
   "inc2/h.h", "elsewhere/e.txt", "out/deep/d.txt", "out/new.txt", "ws/written.txt",
   "ws/made.txt", "ws/twice", "ws/pipe", "ws/.git/config", "ws/xwperc", "ws/sub/.git/config", "wt/.git", NULL };
 static const char *dirs[] = { "ws/.git/hooks", "ws/.git", "ws/.claude", "ws/sub/.git",
   "ws/.github", "ws/sub", "ws", "ws2", "out/deep", "out", "inc", "inc2",
   "elsewhere", "wt/inner/gd/hooks", "wt/inner/gd", "wt/inner", "wt", NULL };
 for (i = 0; links[i]; i++) { under_base(p, sizeof p, links[i]); unlink(p); }
 for (i = 0; files[i]; i++) { under_base(p, sizeof p, files[i]); unlink(p); }
 for (i = 0; dirs[i]; i++) { under_base(p, sizeof p, dirs[i]); rmdir(p); }
 rmdir(base);
}

/* A grant of the root, or of a folder whose name leads to it, would hold every
   file: it must grant nothing, while a relative or empty grant is ignored. */
static void root_grant_cases(void)
{
 char path[PATH_ROOM], uplink[PATH_ROOM];
 const char *root_only[] = { "/" };
 const char *odd[] = { "", "out", NULL };
 under_base(path, sizeof path, "out/f.txt");
 if (wpe_scope_classify(ws, root_only, 1, path, WPE_SCOPE_READ, NULL, 0) != WPE_SCOPE_OUTSIDE)
  fail("a grant of /", "the root opened every file for reading");
 snprintf(uplink, sizeof uplink, "%s/../../../../../../../../../../..", base);
 root_only[0] = uplink;
 if (wpe_scope_classify(ws, root_only, 1, path, WPE_SCOPE_READ, NULL, 0) != WPE_SCOPE_OUTSIDE)
  fail("a grant climbing to /", "a grant that folds to the root opened every file");
 if (wpe_scope_classify(ws, odd, 3, path, WPE_SCOPE_READ, NULL, 0) != WPE_SCOPE_OUTSIDE)
  fail("empty, relative and missing grants", "a grant that is not an absolute folder opened a file");
}

static void classify_cases(void)
{
 char path[PATH_ROOM], real[PATH_ROOM], want[PATH_ROOM];
 expect("a file in the workspace, read", "ws/inside.txt", WPE_SCOPE_READ, NULL, NULL, WPE_SCOPE_INSIDE);
 expect("a file in the workspace, written", "ws/inside.txt", WPE_SCOPE_WRITE, NULL, NULL, WPE_SCOPE_INSIDE);
 expect("a link that stays inside", "ws/inlink/x.txt", WPE_SCOPE_READ, NULL, NULL, WPE_SCOPE_INSIDE);
 expect("a file outside, no grant, read", "out/f.txt", WPE_SCOPE_READ, NULL, NULL, WPE_SCOPE_OUTSIDE);
 expect("a file outside, no grant, written", "out/f.txt", WPE_SCOPE_WRITE, NULL, NULL, WPE_SCOPE_OUTSIDE);
 expect("a file below a granted folder, read", "out/f.txt", WPE_SCOPE_READ, "out", NULL, WPE_SCOPE_GRANTED);
 expect("the granted folder itself, read", "out", WPE_SCOPE_READ, "out", NULL, WPE_SCOPE_GRANTED);
 expect("a file below a folder deeper in a grant", "out/deep/d.txt", WPE_SCOPE_READ, "out", NULL, WPE_SCOPE_GRANTED);
 expect("a grant does not allow a write", "out/f.txt", WPE_SCOPE_WRITE, "out", NULL, WPE_SCOPE_OUTSIDE);
 expect("a grant does not allow a new file", "out/new.txt", WPE_SCOPE_WRITE, "out", NULL, WPE_SCOPE_OUTSIDE);
 expect("another folder is not granted", "elsewhere/e.txt", WPE_SCOPE_READ, "out", NULL, WPE_SCOPE_OUTSIDE);
 expect("the second of two grants", "elsewhere/e.txt", WPE_SCOPE_READ, "out", "elsewhere", WPE_SCOPE_GRANTED);
 expect("a link inside leading out, read, no grant", "ws/vendor/f.txt", WPE_SCOPE_READ, NULL, NULL, WPE_SCOPE_OUTSIDE);
 expect("a link inside leading out, read, granted", "ws/vendor/f.txt", WPE_SCOPE_READ, "out", NULL, WPE_SCOPE_GRANTED);
 expect("a link inside leading out, written, granted", "ws/vendor/f.txt", WPE_SCOPE_WRITE, "out", NULL, WPE_SCOPE_OUTSIDE);
 expect("a file link leading out, read", "ws/fileout", WPE_SCOPE_READ, NULL, NULL, WPE_SCOPE_OUTSIDE);
 expect("a dangling link leading out, read", "ws/dang", WPE_SCOPE_READ, NULL, NULL, WPE_SCOPE_OUTSIDE);
 expect("dots out of a grant leave it", "inc/../elsewhere/e.txt", WPE_SCOPE_READ, "inc", NULL, WPE_SCOPE_OUTSIDE);
 expect("a sibling sharing the workspace's name as a prefix", "ws2/x.txt", WPE_SCOPE_READ, NULL, NULL, WPE_SCOPE_OUTSIDE);
 expect("a sibling sharing a grant's name as a prefix", "inc2/h.h", WPE_SCOPE_READ, "inc", NULL, WPE_SCOPE_OUTSIDE);
 expect("a link loop", "ws/loopa", WPE_SCOPE_READ, NULL, NULL, WPE_SCOPE_OUTSIDE);
 expect("a grant given through a link covers where it leads", "out/f.txt", WPE_SCOPE_READ, "grantlink", NULL, WPE_SCOPE_GRANTED);
 expect("a link in a grant leading out of it is judged by where it leads", "out/inner/h.h", WPE_SCOPE_READ, "out", NULL, WPE_SCOPE_OUTSIDE);
 expect("a link in a grant leading to another grant", "out/inner/h.h", WPE_SCOPE_READ, "out", "inc", WPE_SCOPE_GRANTED);
 expect("a grant that cannot be followed grants nothing", "out/f.txt", WPE_SCOPE_READ, "ws/loopa", NULL, WPE_SCOPE_OUTSIDE);

 under_base(path, sizeof path, "ws/vendor/f.txt");
 wpe_scope_classify(ws, NULL, 0, path, WPE_SCOPE_READ, real, sizeof real);
 under_base(want, sizeof want, "out/f.txt");
 if (strcmp(real, want) != 0) fail("the real place", "a path through a link did not name where it lands");
 under_base(path, sizeof path, "ws/inside.txt");
 if (wpe_scope_classify("/", NULL, 0, path, WPE_SCOPE_READ, NULL, 0) != WPE_SCOPE_INSIDE)
  fail("root /", "nothing is outside /");
 if (wpe_scope_classify("/", NULL, 0, path, WPE_SCOPE_WRITE, real, sizeof real) != WPE_SCOPE_INSIDE || strcmp(real, path) != 0)
  fail("root /, written", "an ordinary file is inside, and the place it lands at is told");
 under_base(path, sizeof path, "ws/hooklink/pre-commit");
 if (wpe_scope_classify("/", NULL, 0, path, WPE_SCOPE_WRITE, NULL, 0) != WPE_SCOPE_PROTECTED)
  fail("root /, a git hook through a link", "a workspace of / does not take the question away");
 under_base(path, sizeof path, "ws/loopa");
 if (wpe_scope_classify("/", NULL, 0, path, WPE_SCOPE_WRITE, NULL, 0) != WPE_SCOPE_OUTSIDE)
  fail("root /, a link loop", "not followable, so outside");
 under_base(path, sizeof path, "ws/inside.txt");
 if (wpe_scope_classify(NULL, NULL, 0, path, WPE_SCOPE_READ, NULL, 0) != WPE_SCOPE_OUTSIDE)
  fail("no root", "no root means nothing is inside");
 if (wpe_scope_classify(NULL, NULL, 0, path, WPE_SCOPE_WRITE, NULL, 0) != WPE_SCOPE_OUTSIDE)
  fail("no root, written", "no root means nothing is inside");
 if (wpe_scope_classify("ws", NULL, 0, path, WPE_SCOPE_WRITE, NULL, 0) != WPE_SCOPE_OUTSIDE)
  fail("root that cannot be followed", "no usable root means nothing is inside");
 if (wpe_scope_classify(ws, NULL, 0, "ws/inside.txt", WPE_SCOPE_READ, NULL, 0) != WPE_SCOPE_OUTSIDE)
  fail("relative path", "not followable, so outside");
 root_grant_cases();
}

/* One case of wpe_path_lies_in: is the resolved @rel inside the folder @dirrel? */
static void expect_lies_in(const char *name, const char *dirrel, const char *rel, int want)
{
 char dir[PATH_ROOM], path[PATH_ROOM], rpath[PATH_ROOM];
 under_base(dir, sizeof dir, dirrel);
 under_base(path, sizeof path, rel);
 if (wpe_path_resolve(path, rpath, sizeof rpath) != WPE_PATH_RESOLVED) { fail(name, "unresolved"); return; }
 if (wpe_path_lies_in(dir, rpath) == want) return;
 fail(name, want ? "not found in the folder" : "found in the folder");
}

/* The user's own config folder is protected by name, through the same
   link-following comparison as the workspace. */
static void lies_in_cases(void)
{
 expect_lies_in("a file in the folder", "ws/.git", "ws/.git/config", 1);
 expect_lies_in("a file reached through a link to the folder", "ws/.git", "ws/hooklink/x", 1);
 expect_lies_in("a file beside the folder", "ws/.git", "ws/inside.txt", 0);
 expect_lies_in("a folder that only starts the same", "ws/.git", "ws/.github/x", 0);
}

/* Writes to the files git, the editor or a hosted engine run or obey ask at
   every dial, so they are told apart from ordinary files inside; a read of
   the same files stays an ordinary read. */
/* @scenario SC-ai-agent-105 */
static void protected_cases(void)
{
 expect("a git hook, written", "ws/.git/hooks/pre-commit", WPE_SCOPE_WRITE, NULL, NULL, WPE_SCOPE_PROTECTED);
 expect("git's config, written", "ws/.git/config", WPE_SCOPE_WRITE, NULL, NULL, WPE_SCOPE_PROTECTED);
 expect("git's folder itself, written", "ws/.git", WPE_SCOPE_WRITE, NULL, NULL, WPE_SCOPE_PROTECTED);
 expect("git's config, read", "ws/.git/config", WPE_SCOPE_READ, NULL, NULL, WPE_SCOPE_INSIDE);
 expect("the folder's xwperc, written", "ws/xwperc", WPE_SCOPE_WRITE, NULL, NULL, WPE_SCOPE_PROTECTED);
 expect("the project instructions, written", "ws/.xwpe-ai.md", WPE_SCOPE_WRITE, NULL, NULL, WPE_SCOPE_PROTECTED);
 expect("AGENTS.md, written", "ws/AGENTS.md", WPE_SCOPE_WRITE, NULL, NULL, WPE_SCOPE_PROTECTED);
 expect("CLAUDE.md, written", "ws/CLAUDE.md", WPE_SCOPE_WRITE, NULL, NULL, WPE_SCOPE_PROTECTED);
 expect("QWEN.md, written", "ws/QWEN.md", WPE_SCOPE_WRITE, NULL, NULL, WPE_SCOPE_PROTECTED);
 expect("a CLAUDE.md below the top", "ws/.github/CLAUDE.md", WPE_SCOPE_WRITE, NULL, NULL, WPE_SCOPE_INSIDE);
 expect("a CLAUDE.md of a repository below the top", "ws/sub/CLAUDE.md", WPE_SCOPE_WRITE, NULL, NULL, WPE_SCOPE_PROTECTED);
 expect("the engine's settings, written", "ws/.claude/settings.json", WPE_SCOPE_WRITE, NULL, NULL, WPE_SCOPE_PROTECTED);
 expect("the MCP servers, written", "ws/.mcp.json", WPE_SCOPE_WRITE, NULL, NULL, WPE_SCOPE_PROTECTED);
 expect("a Qwen setting, written", "ws/.qwen/settings.json", WPE_SCOPE_WRITE, NULL, NULL, WPE_SCOPE_PROTECTED);
 expect("git's folder in another case", "ws/.GIT/hooks/x", WPE_SCOPE_WRITE, NULL, NULL, WPE_SCOPE_PROTECTED);
 expect("a nested repository's config", "ws/sub/.git/config", WPE_SCOPE_WRITE, NULL, NULL, WPE_SCOPE_PROTECTED);
 expect("a link into git's folder", "ws/hooklink/post-checkout", WPE_SCOPE_WRITE, NULL, NULL, WPE_SCOPE_PROTECTED);
 expect("a folder only named like git's", "ws/.github/workflow.yml", WPE_SCOPE_WRITE, NULL, NULL, WPE_SCOPE_INSIDE);
 expect("an xwperc below the top", "ws/.github/xwperc", WPE_SCOPE_WRITE, NULL, NULL, WPE_SCOPE_INSIDE);
 expect("an xwperc of a repository below the top", "ws/sub/xwperc", WPE_SCOPE_WRITE, NULL, NULL, WPE_SCOPE_PROTECTED);
 expect("an ordinary file, written", "ws/inside.txt", WPE_SCOPE_WRITE, NULL, NULL, WPE_SCOPE_INSIDE);
 expect_in("a worktree's git folder named by its .git file", "wt", "wt/inner/gd/hooks/pre-commit",
           WPE_SCOPE_WRITE, WPE_SCOPE_PROTECTED);
 expect_in("a worktree's .git file itself", "wt", "wt/.git", WPE_SCOPE_WRITE, WPE_SCOPE_PROTECTED);
 expect_in("a worktree's ordinary file", "wt", "wt/inner/x.c", WPE_SCOPE_WRITE, WPE_SCOPE_INSIDE);
 expect("pre-commit's config", "ws/.pre-commit-config.yaml", WPE_SCOPE_WRITE, NULL, NULL, WPE_SCOPE_PROTECTED);
 expect("lefthook's config", "ws/lefthook.yml", WPE_SCOPE_WRITE, NULL, NULL, WPE_SCOPE_PROTECTED);
 expect("husky's hook folder", "ws/.husky/pre-commit", WPE_SCOPE_WRITE, NULL, NULL, WPE_SCOPE_PROTECTED);
 expect("the submodules git fetches", "ws/.gitmodules", WPE_SCOPE_WRITE, NULL, NULL, WPE_SCOPE_PROTECTED);
 expect("an attributes file below the top", "ws/sub/.gitattributes", WPE_SCOPE_WRITE, NULL, NULL, WPE_SCOPE_PROTECTED);
 expect("a pre-commit config below the top", "ws/.github/.pre-commit-config.yaml", WPE_SCOPE_WRITE, NULL, NULL,
        WPE_SCOPE_INSIDE);
 expect("a pre-commit config of a repository below the top", "ws/sub/.pre-commit-config.yaml", WPE_SCOPE_WRITE, NULL, NULL,
        WPE_SCOPE_PROTECTED);
 lies_in_cases();
}

/* Repositories whose config moves the hooks out of .git (core.hooksPath). */
static void build_hooks_trees(void)
{
 make_dir("hk"); make_dir("hk/.git"); make_dir("hk/tools"); make_dir("hk/tools/hooks");
 make_gitdir_file("hk/.git/config",
                  "[core]\n\tbare = false\n[core \"x\"]\n[Core]\n\thooksPath = \"tools/hooks\" ; moved\n");
 make_dir("hw"); make_dir("hw/gd"); make_dir("hw/common"); make_dir("hw/common/hk");
 make_gitdir_file("hw/.git", "gitdir: gd\n");
 make_gitdir_file("hw/gd/commondir", "../common\n");
 make_gitdir_file("hw/common/config", "[core]\nhookspath=common/hk\n");
}

static void remove_hooks_trees(void)
{
 char p[PATH_ROOM];
 int i;
 static const char *files[] = { "hk/.git/config", "hw/.git", "hw/gd/commondir", "hw/common/config", NULL };
 static const char *dirs[] = { "hk/tools/hooks", "hk/tools", "hk/.git", "hk", "hw/common/hk",
   "hw/common", "hw/gd", "hw", NULL };
 for (i = 0; files[i]; i++) { under_base(p, sizeof p, files[i]); unlink(p); }
 for (i = 0; dirs[i]; i++) { under_base(p, sizeof p, dirs[i]); rmdir(p); }
}

static void rmdir_under_base(const char *rel)
{
 char p[PATH_ROOM];
 under_base(p, sizeof p, rel);
 rmdir(p);
}

/* A stand-in for git: the answer it gives for a repository's work tree, by the
   name of the folder.  "hk" runs its hooks from hk/tools/hooks, "hw" from
   hw/common/hk, "ws" and the others run nothing outside .git, and "bad" is a
   repository git could not be asked about.  The scope reads no config file of
   its own: whatever this says is the answer. */
static int stand_in_for_git(const char *rroot, const char *rpath)
{
 const char *name = strrchr(rroot, '/');
 name = name ? name + 1 : rroot;
 if (strcmp(name, "bad") == 0) return -1;
 if (strcmp(name, "hk") == 0) return strstr(rpath, "/hk/tools/hooks") != NULL;
 if (strcmp(name, "hw") == 0) return strstr(rpath, "/hw/common/hk") != NULL;
 return 0;
}

/* The folder git says it runs hooks from is protected as git's own folder is,
   whatever config said so; a repository git cannot be asked about asks for
   every write, never lets one through. */
static void hooks_path_cases(void)
{
 build_hooks_trees();
 make_dir("bad"); make_dir("bad/.git");
 expect_in("the folder git runs hooks from", "hk", "hk/tools/hooks/pre-commit",
           WPE_SCOPE_WRITE, WPE_SCOPE_PROTECTED);
 expect_in("a file beside that folder", "hk", "hk/tools/build.sh", WPE_SCOPE_WRITE, WPE_SCOPE_INSIDE);
 expect_in("a worktree's shared hooks folder", "hw", "hw/common/hk/pre-push",
           WPE_SCOPE_WRITE, WPE_SCOPE_PROTECTED);
 expect_in("a worktree's ordinary file", "hw", "hw/common/notes.txt", WPE_SCOPE_WRITE, WPE_SCOPE_INSIDE);
 expect_in("a repository git could not be asked about: a write asks", "bad", "bad/notes.txt",
           WPE_SCOPE_WRITE, WPE_SCOPE_PROTECTED);
 expect_in("a repository git could not be asked about: a read does not", "bad", "bad/notes.txt",
           WPE_SCOPE_READ, WPE_SCOPE_INSIDE);
 wpe_path_git_ask_set(NULL);
 expect_in("no one to ask git: a write asks", "hk", "hk/tools/build.sh", WPE_SCOPE_WRITE,
           WPE_SCOPE_PROTECTED);
 expect_in("no one to ask git, but no repository", "ws2", "ws2/x.txt", WPE_SCOPE_WRITE, WPE_SCOPE_INSIDE);
 wpe_path_git_ask_set(stand_in_for_git);
 rmdir_under_base("bad/.git"); rmdir_under_base("bad");
 remove_hooks_trees();
}

/* The links below ws that lead out or cannot be followed: vendor, fileout,
   dang, loopa and loopb among ws's own entries, and one level down
   sub/deepout.  inlink stays inside and is not counted. */
#define LINKS_ONE_LEVEL  5
#define LINKS_ALL_LEVELS 6

static void scan_cases(void)
{
 int truncated = -1;
 if (wpe_path_count_outward_links(ws, WPE_SCAN_ONE_LEVEL, &truncated) != LINKS_ONE_LEVEL)
  fail("links out, one level", "the count of links leading out of the folder's own entries is wrong");
 if (truncated != 0) fail("links out, one level", "a small tree reported a truncated look");
 if (wpe_path_count_outward_links(ws, WPE_SCAN_ALL_LEVELS, &truncated) != LINKS_ALL_LEVELS)
  fail("links out, all levels", "the count of links leading out of the tree is wrong");
 if (wpe_path_count_outward_links(NULL, WPE_SCAN_ALL_LEVELS, NULL) != 0)
  fail("links out, no folder", "no folder has no links");
}

/* Does the resolved @real end in @rel, below the test folder? */
static int real_is_at(const char *real, const char *rel)
{
 char want[PATH_ROOM];
 under_base(want, sizeof want, rel);
 return strcmp(real, want) == 0;
}

/* Does the look say a file is there, which one, and how many names it has? */
static int look_found(const WpeWriteExpect *x, const char *rel, int nlink)
{
 char p[PATH_ROOM];
 WpeSeen now;
 under_base(p, sizeof p, rel);
 if (!x->judged || !x->exists || wpe_seen_look_name(p, 1, &now) != 0) return 0;
 return wpe_seen_judge(&x->seen, &now) == WPE_SEEN_SAME && x->nlink == (nlink_t)nlink;
}

/* @scenario SC-write-owner-A-06: the judge's look resolves the name once and
   keeps what is there (the file, by device and inode, and its names), so the
   write is held to that file. */
static void look_cases(void)
{
 char p[PATH_ROOM], real[PATH_ROOM];
 WpeWriteExpect x;
 under_base(p, sizeof p, "ws/made.txt");
 if (wpe_path_look_write(p, real, sizeof real, &x) != 0 || !real_is_at(real, "ws/made.txt") ||
     !x.judged || x.exists)
  fail("look at a free name", "a name that is not there was not looked at as free");
 under_base(p, sizeof p, "ws/dang");
 if (wpe_path_look_write(p, real, sizeof real, &x) != 0 || !real_is_at(real, "out/new.txt") ||
     !x.judged || x.exists)
  fail("look through a dangling link", "the real place the link leads to was not given, free");
 under_base(p, sizeof p, "ws/fileout");
 if (wpe_path_look_write(p, real, sizeof real, &x) != 0 || !real_is_at(real, "out/f.txt") ||
     !look_found(&x, "out/f.txt", 1) || !x.regular)
  fail("look through a file link", "the file the link leads to was not looked at");
 under_base(p, sizeof p, "ws/loopa");
 errno = 0;
 if (wpe_path_look_write(p, real, sizeof real, &x) == 0 || errno != ELOOP)
  fail("look through a loop", "a loop was looked at or gave another error");
 errno = 0;
 if (wpe_path_look_write("", real, sizeof real, &x) == 0 || errno != ENOENT)
  fail("look at no name", "an empty name was looked at");
}

/* A file with two names counts them; a pipe is not a regular file. */
static void look_kinds_cases(void)
{
 char p[PATH_ROOM], other[PATH_ROOM], real[PATH_ROOM];
 WpeWriteExpect x;
 under_base(p, sizeof p, "out/f.txt");
 under_base(other, sizeof other, "ws/twice");
 if (link(p, other) != 0) { perror(other); exit(2); }
 if (wpe_path_look_write(other, real, sizeof real, &x) != 0 || !look_found(&x, "out/f.txt", 2))
  fail("look at a file with two names", "its two names were not counted");
 under_base(p, sizeof p, "ws/pipe");
 if (mkfifo(p, 0600) != 0) { perror(p); exit(2); }
 if (wpe_path_look_write(p, real, sizeof real, &x) != 0 || !x.exists || x.regular)
  fail("look at a pipe", "a pipe was not reported as not regular");
}

/* @scenario SC-write-owner-A-08: the look of a reviewed NAME does not follow a
   link at its end: the link is what is there, not the file it leads to. */
static void look_name_cases(void)
{
 char p[PATH_ROOM], real[PATH_ROOM];
 WpeSeen seen;
 WpeWriteExpect x;
 under_base(p, sizeof p, "ws/fileout");
 if (wpe_path_look_name(p, real, sizeof real, &x) != 0 || !real_is_at(real, "ws/fileout") ||
     !x.exists || x.regular)
  fail("look at a link by name", "a link at the name was followed or taken for a regular file");
 under_base(p, sizeof p, "ws/fileout");
 if (wpe_seen_look_name(p, 0, &seen) != 0 || wpe_seen_judge(&x.seen, &seen) != WPE_SEEN_SAME)
  fail("look at a link by name", "the identity is not the link's own");
 under_base(p, sizeof p, "ws/dang");
 if (wpe_path_look_name(p, real, sizeof real, &x) != 0 || !real_is_at(real, "ws/dang") || !x.exists)
  fail("look at a dangling link by name", "the link itself was not looked at");
 under_base(p, sizeof p, "ws/inlink/x.txt");
 if (wpe_path_look_name(p, real, sizeof real, &x) != 0 || !real_is_at(real, "ws/sub/x.txt") || x.exists)
  fail("look below a linked folder", "the folder was not followed");
 errno = 0;
 if (wpe_path_look_name("", real, sizeof real, &x) == 0 || errno != ENOENT)
  fail("look at no name", "an empty name was looked at");
}

/* @scenario SC-ai-agent-91 */
int main(void)
{
 build_tree();
 wpe_path_git_ask_set(stand_in_for_git);
 classify_cases();
 protected_cases();
 hooks_path_cases();
 scan_cases();
 look_cases();
 look_kinds_cases();
 look_name_cases();
 remove_tree();
 if (failures) { printf("%d failure(s)\n", failures); return 1; }
 printf("test_ai_scope: all cases passed\n");
 return 0;
}
