/* test_ai_path.c -- unit test for where a path really lands (we_ai_path.c).
 * Links we_ai_path.c alone; no editor -- always runs.
 *
 * A tree is made in a fresh temporary directory: a workspace, a sibling
 * directory beside it, and links of every kind between them.  Each case names
 * the path as a model could write it and says whether writing it would put
 * bytes outside the workspace: a link inside that leads out is outside, a link
 * that stays inside is not, a file made under a linked directory or through a
 * dangling link is judged by where the link leads, a loop is outside.
 */
#include <stdio.h>
#include "linebuf.h"
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>

#include "test_watchdog.h"
#include "../we_ai_path.h"

#define PATH_ROOM        2048
#define LOOP_CHAIN       (WPE_PATH_MAX_HOPS + 5)
#define TEST_DIR_TEMPLATE "/tmp/xwpe-test-path-XXXXXX"
#define OUTSIDE 1
#define INSIDE  0

static int failures;
static char base[PATH_ROOM];     /* the temporary directory, resolved */
static char ws[PATH_ROOM];       /* the workspace: base/ws */
static char wsalias[PATH_ROOM];  /* the workspace named through base/wslink */
static char wsslash[PATH_ROOM];  /* the workspace written "base/ws/" */

static void fail(const char *name, const char *why)
{
 printf("FAIL %s: %s\n", name, why);
 failures++;
}

/* The absolute path "<base>/<rel>". */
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

/* A link at "<base>/<rel>" with @target as written (absolute or relative). */
static void make_link(const char *rel, const char *target)
{
 char p[PATH_ROOM];
 under_base(p, sizeof p, rel);
 if (symlink(target, p) != 0) { perror(p); exit(2); }
}

/* @scenario SC-ai-agent-71 */
/* One case: @rel is the model's path below base, @want OUTSIDE or INSIDE,
   @real_rel the place it must resolve to below base, or NULL to not check. */
static void expect(const char *name, const char *rel, int want, const char *real_rel)
{
 char path[PATH_ROOM], real[PATH_ROOM], wantreal[PATH_ROOM];
 int got;
 under_base(path, sizeof path, rel);
 got = wpe_path_lands_outside(ws, path, real, sizeof real);
 if (got != want) { fail(name, want == OUTSIDE ? "judged inside, lands outside" : "judged outside, lands inside"); return; }
 if (!real_rel) return;
 under_base(wantreal, sizeof wantreal, real_rel);
 if (strcmp(real, wantreal) != 0) {
  char msg[2 * PATH_ROOM + 40];
  snprintf(msg, sizeof msg, "real %s, wanted %s", real, wantreal);
  fail(name, msg);
 }
}

static void build_tree(void)
{
 char tmpl[] = TEST_DIR_TEMPLATE, resolved[PATH_ROOM];
 char name[64], next[64];
 int i;
 if (!mkdtemp(tmpl)) { perror("mkdtemp"); exit(2); }
 /* /tmp may itself be reached through a link on some systems; the cases
    compare against the resolved place, like the product does. */
 if (wpe_path_resolve(tmpl, resolved, sizeof resolved) != WPE_PATH_RESOLVED) exit(2);
 snprintf(base, sizeof base, "%s", resolved);
 snprintf(ws, sizeof ws, "%s/ws", base);
 snprintf(wsalias, sizeof wsalias, "%s/wslink", base);
 snprintf(wsslash, sizeof wsslash, "%s/ws/", base);
 make_dir("ws"); make_dir("ws/sub"); make_dir("out"); make_dir("ws2");
 make_file("ws/inside.txt"); make_file("out/f.txt");
 snprintf(name, sizeof name, "%s/ws/sub", base);
 make_link("ws/inabs", name);                 /* absolute, stays inside  */
 make_link("ws/inrel", "sub");                /* relative, stays inside  */
 make_link("ws/vend", "../out");              /* directory leading out   */
 make_link("ws/dang", "../out/new.txt");      /* dangling, leads out     */
 make_link("ws/fileout", "../out/f.txt");     /* existing file outside   */
 make_link("ws/loopa", "loopb");
 make_link("ws/loopb", "loopa");
 make_link("wslink", "ws");                   /* the workspace by another name */
 make_link("ws/viahop", "vend");              /* a link to a link that leads out */
 for (i = 0; i < LOOP_CHAIN; i++) {           /* a chain longer than the bound   */
  snprintf(name, sizeof name, "ws/chain%d", i);
  snprintf(next, sizeof next, "chain%d", i + 1);
  make_link(name, i + 1 < LOOP_CHAIN ? next : "inside.txt");
 }
}

static void remove_tree(void)
{
 char p[PATH_ROOM];
 int i;
 static const char *links[] = { "ws/inabs", "ws/inrel", "ws/vend", "ws/dang",
   "ws/fileout", "ws/loopa", "ws/loopb", "wslink", "ws/viahop", NULL };
 static const char *files[] = { "ws/inside.txt", "out/f.txt", NULL };
 static const char *dirs[] = { "ws/sub", "ws", "out", "ws2", NULL };
 for (i = 0; links[i]; i++) { under_base(p, sizeof p, links[i]); unlink(p); }
 for (i = 0; i < LOOP_CHAIN; i++) {
  char rel[64];
  snprintf(rel, sizeof rel, "ws/chain%d", i);
  under_base(p, sizeof p, rel); unlink(p);
 }
 for (i = 0; files[i]; i++) { under_base(p, sizeof p, files[i]); unlink(p); }
 for (i = 0; dirs[i]; i++) { under_base(p, sizeof p, dirs[i]); rmdir(p); }
 rmdir(base);
}

static void run_cases(void)
{
 char path[PATH_ROOM];
 expect("plain file inside", "ws/inside.txt", INSIDE, "ws/inside.txt");
 expect("new file inside", "ws/new.txt", INSIDE, "ws/new.txt");
 expect("new file under a new directory inside", "ws/a/b/c.txt", INSIDE, "ws/a/b/c.txt");
 expect("link inside, absolute target", "ws/inabs/x.txt", INSIDE, "ws/sub/x.txt");
 expect("link inside, relative target", "ws/inrel/x.txt", INSIDE, "ws/sub/x.txt");
 expect("dots that stay inside", "ws/sub/../inside.txt", INSIDE, "ws/inside.txt");
 expect("the workspace by another name", "wslink/sub/x.txt", INSIDE, "ws/sub/x.txt");
 expect("file under a directory link leading out", "ws/vend/f.txt", OUTSIDE, "out/f.txt");
 expect("new file under a directory link leading out", "ws/vend/new.txt", OUTSIDE, "out/new.txt");
 expect("new directory and file under a link leading out", "ws/vend/d/new.txt", OUTSIDE, "out/d/new.txt");
 expect("dangling link as the last component", "ws/dang", OUTSIDE, "out/new.txt");
 expect("link to an existing file outside", "ws/fileout", OUTSIDE, "out/f.txt");
 expect("link to a link that leads out", "ws/viahop/f.txt", OUTSIDE, "out/f.txt");
 expect("dots after a link are folded after it", "ws/vend/../x.txt", OUTSIDE, "x.txt");
 expect("link loop", "ws/loopa", OUTSIDE, NULL);
 expect("more links than the bound", "ws/chain0", OUTSIDE, NULL);
 expect("plain path outside", "out/f.txt", OUTSIDE, "out/f.txt");
 expect("sibling that shares the root's name as a prefix", "ws2/x.txt", OUTSIDE, "ws2/x.txt");
 expect("climbing out with dots", "ws/../out/x.txt", OUTSIDE, "out/x.txt");

 under_base(path, sizeof path, "ws/sub/x.txt");
 if (wpe_path_lands_outside(wsalias, path, NULL, 0) != INSIDE)
  fail("root reached through a link", "a file in the tree judged outside");
 if (wpe_path_lands_outside(wsslash, path, NULL, 0) != INSIDE)
  fail("root with a trailing slash", "a file in the tree judged outside");
 under_base(path, sizeof path, "ws2/x.txt");
 if (wpe_path_lands_outside(wsslash, path, NULL, 0) != OUTSIDE)
  fail("root with a trailing slash, sibling", "a sibling judged inside");
 under_base(path, sizeof path, "ws/sub/x.txt");
 if (wpe_path_lands_outside("/", path, NULL, 0) != INSIDE) fail("root /", "nothing is outside /");
 if (wpe_path_lands_outside(NULL, path, NULL, 0) != OUTSIDE) fail("no root", "no root means nothing is inside");
 if (wpe_path_lands_outside(ws, NULL, NULL, 0) != INSIDE) fail("no path", "cannot be told, so inside");
 if (wpe_path_lands_outside("ws", path, NULL, 0) != OUTSIDE) fail("relative root", "no usable root means nothing is inside");
 if (wpe_path_lands_outside(ws, "ws/sub/x.txt", NULL, 0) != OUTSIDE) fail("relative path", "not followable, so outside");
}

/* ---- reading a file a folder names, through the read owner ---- */

#define READ_ROW_SECS   5
#define READ_ROOM       64        /* the bytes of a small file the rows read */
#define FILL_CHUNK      65536

/* A regular file of @n bytes, all 'x'. */
static void make_bytes(const char *rel, size_t n)
{
 char p[PATH_ROOM], chunk[FILL_CHUNK];
 FILE *fp;
 size_t put = 0, take;
 under_base(p, sizeof p, rel);
 fp = fopen(p, "w");
 if (!fp) { perror(p); exit(2); }
 memset(chunk, 'x', sizeof chunk);
 while (put < n) {
  take = n - put < sizeof chunk ? n - put : sizeof chunk;
  if (fwrite(chunk, 1, take, fp) != take) { perror(p); exit(2); }
  put += take;
 }
 fclose(fp);
}

static void drop_name(const char *rel)
{
 char p[PATH_ROOM];
 under_base(p, sizeof p, rel);
 unlink(p);
}

/**
 * read_inside_row - One row of wpe_path_read_inside.
 * @name: the row; @rel: the name below base; @want_text: the file is read;
 * @want_outside: it leads outside the workspace; @want_why: what the owner
 * says when nothing is read (WPE_READ_DONE when it is read).
 */
static void read_inside_row(const char *name, const char *rel, int want_text,
                            int want_outside, WpeReadWhy want_why)
{
 char path[PATH_ROOM];
 WpeReadOutcome o;
 size_t len = 0;
 WpePathInside how = WPE_PATH_INSIDE_READ;
 char *text;
 test_watchdog_case(name, READ_ROW_SECS);
 under_base(path, sizeof path, rel);
 text = wpe_path_read_inside(ws, path, READ_ROOM, &len, &o, &how);
 if ((text != NULL) != want_text) fail(name, want_text ? "the file was not read" : "the file was read");
 if ((how == WPE_PATH_INSIDE_OUTSIDE) != want_outside)
  fail(name, want_outside ? "a link out was not named as leading out" : "named as leading out");
 if (how == WPE_PATH_INSIDE_DANGLING) fail(name, "named as a link to a missing file");
 if (!text && want_why != WPE_READ_DONE && !want_outside && o.why != want_why)
  fail(name, "the owner's reason is not the one expected");
 if (text && len != 2) fail(name, "the file was not read whole");
 free(text);
}

/**
 * row_read_inside_names_a_dangling_link - A link to a missing file is named, not taken for a missing name.
 *
 * What the user gets: an AGENTS.md left as a link to a file that is not there
 * is said in the pane; a plain name that is not there is not.
 */
static void row_read_inside_names_a_dangling_link(void)
{
 char path[PATH_ROOM];
 WpeReadOutcome o;
 WpePathInside how = WPE_PATH_INSIDE_READ;
 char *text;
 test_watchdog_case("a link to a missing file", READ_ROW_SECS);
 make_link("ws/rgone", "gone.txt");
 under_base(path, sizeof path, "ws/rgone");
 text = wpe_path_read_inside(ws, path, READ_ROOM, NULL, &o, &how);
 if (text) fail("a link to a missing file", "a file was read");
 if (how != WPE_PATH_INSIDE_DANGLING) fail("a link to a missing file", "not named as dangling");
 free(text);
 under_base(path, sizeof path, "ws/plain_gone");
 how = WPE_PATH_INSIDE_OUTSIDE;
 text = wpe_path_read_inside(ws, path, READ_ROOM, NULL, &o, &how);
 if (text || how != WPE_PATH_INSIDE_READ || !wpe_read_outcome_missing(&o))
  fail("a plain missing name", "not a plain missing name");
 drop_name("ws/rgone");
}

/* A link read inside the workspace is followed; a plain name is read as it is. */
static void row_read_inside_follows_a_link_inside(void)
{
 make_link("ws/rin", "inside.txt");
 read_inside_row("a link inside the workspace", "ws/rin", 1, 0, WPE_READ_DONE);
 read_inside_row("a plain file", "ws/inside.txt", 1, 0, WPE_READ_DONE);
 drop_name("ws/rin");
}

/* A link whose target is outside is refused and named as leading out, also
   through a chain of two links. */
static void row_read_inside_refuses_a_link_out(void)
{
 read_inside_row("a link leading outside", "ws/fileout", 0, 1, WPE_READ_REFUSED_BY_SYSTEM);
 make_link("ws/ch_a", "ch_b");
 make_link("ws/ch_b", "../out/f.txt");
 read_inside_row("a chain of two links leading outside", "ws/ch_a", 0, 1, WPE_READ_REFUSED_BY_SYSTEM);
 drop_name("ws/ch_a");
 drop_name("ws/ch_b");
}

/* A link inside the workspace to a pipe is refused by its kind, never waited for. */
static void row_read_inside_refuses_a_link_to_a_pipe(void)
{
 char p[PATH_ROOM];
 under_base(p, sizeof p, "ws/pipe");
 if (mkfifo(p, 0600) != 0) { perror(p); exit(2); }
 make_link("ws/rpipe", "pipe");
 read_inside_row("a link to a pipe", "ws/rpipe", 0, 0, WPE_READ_NOT_A_FILE);
 read_inside_row("a pipe by name", "ws/pipe", 0, 0, WPE_READ_NOT_A_FILE);
 drop_name("ws/rpipe");
 drop_name("ws/pipe");
}

/**
 * bound_row - One read of a file at the before-image bound.
 * @name: the row; @rel: the file; @over: what a longer file gets; @want_text,
 * @want_len, @want_cut, @want_why: what must come back.
 */
static void bound_row(const char *name, const char *rel, WpeReadOver over, int want_text,
                      size_t want_len, int want_cut, WpeReadWhy want_why)
{
 char path[PATH_ROOM];
 WpeReadOutcome o;
 size_t len = 0;
 char *text;
 test_watchdog_case(name, READ_ROW_SECS);
 under_base(path, sizeof path, rel);
 text = wpe_path_read_judged(path, WPE_AI_BEFORE_IMAGE_MAX, over, &len, &o);
 if ((text != NULL) != want_text) fail(name, want_text ? "not read" : "read");
 if (text && len != want_len) fail(name, "the length is not the one expected");
 if (text && o.cut != want_cut) fail(name, "the cut flag is not the one expected");
 if (!text && o.why != want_why) fail(name, "the owner's reason is not the one expected");
 free(text);
}

/* The one bound of a before image and of the old text of a write or a patch. */
static void row_the_before_image_bound(void)
{
 make_bytes("ws/at_bound", WPE_AI_BEFORE_IMAGE_MAX);
 make_bytes("ws/over_bound", (size_t)WPE_AI_BEFORE_IMAGE_MAX + 1);
 bound_row("the bound itself is read whole", "ws/at_bound", WPE_READ_WHOLE_OR_REFUSE, 1,
           WPE_AI_BEFORE_IMAGE_MAX, 0, WPE_READ_DONE);
 bound_row("one byte over is refused", "ws/over_bound", WPE_READ_WHOLE_OR_REFUSE, 0, 0, 0,
           WPE_READ_TOO_LARGE);
 bound_row("one byte over is cut at the bound and marked", "ws/over_bound", WPE_READ_CUT, 1,
           WPE_AI_BEFORE_IMAGE_MAX, 1, WPE_READ_DONE);
 drop_name("ws/at_bound");
 drop_name("ws/over_bound");
}

/* One row of wpe_path_git_safe: @rel is judged @want (1 may be written, 0 may not). */
static void git_safe_row(const char *rel, int want)
{
 const char *why = NULL;
 char name[PATH_ROOM];
 int got = wpe_path_git_safe(rel, &why);

 snprintf(name, sizeof name, "git_safe %s", rel);
 if (got != want) fail(name, want ? "refused" : "allowed");
 if (!got && (!why || !*why)) fail(name, "refused without words");
 if (got && why) fail(name, "allowed with words");
}

/* @scenario SC-ai-contain-d185-apply-git-safe */
/* The spellings of git's own folder a hook's path may not pass through, and names that only look alike. */
static void row_git_safe_spellings(void)
{
 static const char *const refused[] = {
  "", "/abs/x.c", "a/../b", "./x.c", "a/./b", "a\\b", "a/b\x01" "c", "a//b", "a/b/",
  ".git/x", "vend/.git/commondir2", ".GIT/x", "a/.Git/x", ".git./x", ".git /x", ".git . ./x", ".git:$INDEX_ALLOCATION/x",
  "git~1/x", "GIT~1/x", ".gi\xe2\x80\x8ct/x", ".g\xef\xbb\xbfit/x", ".\xe2\x81\xaagit/x", ".git\xe2\x80\xae/x", "a/git~1./x",
  /* a stream of git's folder: NTFS ends the name at the first ':' and git's own rule reads what is left */
  ".git :x/x", ".git.:x/x", ".git . :x/x", "git~1:x/x", "git~1 :x/x", "GIT~1.:x/x",
  ".git                    :x/x", ".git..............................:s/x", "git~1:/x", ".git:/x", "a/.git :x/b",
  ".GIT :$INDEX_ALLOCATION/x",
  /* a name the box can only show as an escape: a C1 control, or bytes that are not UTF-8 */
  "c1\xc2\x9b" "2Jx.c", "a\xc2\x80" "b", "a\xc2\x9f" "b", "inv\xff.c", "a\x80" "b", "a\xc0\xaf" "b", "a\xe2\x80",
  "a\xed\xa0\x80" "b", "a\xf4\x90\x80\x80", "dir/inv\xfe/x.c",
  /* a code point written with more bytes than it needs: no name a person can type */
  "a\xe0\x80\xaf" "b", "a\xf0\x80\x80\xaf" "b"
 };
 static const char *const allowed[] = {
  "t.c", "src/t.c", ".github/x.yml", ".gitignore", ".gitattributes", "a/.gitmodules", "git/x", "git~2/x", "x.git", "my.git.c",
  ".gi/t", "gitt/x", ".gitx/y",
  /* a ':' ends the name for git's rule, so a stream of another name, or one that only starts like it, is no git */
  "x.git:s/y", "git~2:x/y", ".gitx:s/y", "x:.git/y", "a:b/c", " .git:x/y", ".git x:y/z",
  /* names in UTF-8 are names: the first code point past the C1 controls, an accent, a CJK character, an emoji */
  "a\xc2\xa0" "b", "caf\xc3\xa9.c", "\xe4\xb8\xad.c", "d/\xf0\x9f\x98\x80.c"
 };
 size_t i;

 for (i = 0; i < sizeof refused / sizeof *refused; i++) git_safe_row(refused[i], 0);
 for (i = 0; i < sizeof allowed / sizeof *allowed; i++) git_safe_row(allowed[i], 1);
}

/* One row of wpe_path_fold_key: @a and @b share a key (@same 1) or not (0). */
static void fold_row(const char *a, const char *b, int same)
{
 char ka[PATH_ROOM], kb[PATH_ROOM], name[PATH_ROOM];

 wpe_path_fold_key(a, ka, sizeof ka);
 wpe_path_fold_key(b, kb, sizeof kb);
 snprintf(name, sizeof name, "fold %s / %s", a, b);
 if ((strcmp(ka, kb) == 0) != same) fail(name, same ? "the keys differ" : "the keys are equal");
}

/* @scenario SC-ai-contain-d185-apply-fold-key */
/* The fold key: case, both spellings of an accent, and the stricter side. */
static void row_fold_keys(void)
{
 fold_row("caf\xc3\xa9", "cafe\xcc\x81", 1);
 fold_row("ma\xc3\xb1" "ana", "man\xcc\x83" "ana", 1);
 fold_row("A.c", "a.c", 1);
 fold_row("cafe", "caf\xc3\xa9", 0);
 fold_row("cafe", "cafe\xcc\x81", 0);
 fold_row("a\xc3\xa9", "a\xc3\xb1", 1);
 fold_row("dir/A.c", "dir/b.c", 0);
 fold_row("a/b", "a.b", 0);
 fold_row("\xff" "x", "\xff" "y", 0);
}

/* @scenario SC-ai-contain-d185-apply-fold-taken-folder */
/* The folder's own names against a key: taken when one folds to it, free otherwise. */
static void row_fold_taken(void)
{
 char dir[PATH_ROOM], key[PATH_ROOM];

 make_dir("fold");
 make_file("fold/A.c");
 under_base(dir, sizeof dir, "fold");
 wpe_path_fold_key("a.c", key, sizeof key);
 if (!wpe_path_fold_taken(dir, key)) fail("fold taken", "a.c is not taken beside A.c");
 wpe_path_fold_key("b.c", key, sizeof key);
 if (wpe_path_fold_taken(dir, key)) fail("fold taken", "b.c is taken");
 under_base(dir, sizeof dir, "no-such-folder");
 if (wpe_path_fold_taken(dir, key)) fail("fold taken", "a folder that is not there holds a name");
}

/* One spelling of a place: @path folded must be @want, or refused when @want is NULL. */
static void lexical_row(const char *path, const char *want)
{
 char out[PATH_ROOM];
 int rc = wpe_ai_path_lexical(path, out, sizeof out);
 if (!want) {
  if (rc == 0) fail("lexical", "a path that cannot be folded was given a spelling");
  return;
 }
 if (rc != 0) fail("lexical", "a foldable path was refused");
 else if (strcmp(out, want) != 0) {
  printf("FAIL lexical: %s gave %s, wanted %s\n", path, out, want);
  failures++;
 }
}

/* @scenario SC-ai-checkpoint-hosted-34 */
/* The spellings of one file all fold to the one the record uses; a link is not followed. */
static void row_lexical_spellings(void)
{
 char want[PATH_ROOM], in[PATH_ROOM], small[8], was[PATH_ROOM];
 under_base(want, sizeof want, "ws/notes");
 lexical_row(want, want);
 snprintf(in, sizeof in, "%s/./notes", ws); lexical_row(in, want);
 snprintf(in, sizeof in, "%s//notes", ws); lexical_row(in, want);
 snprintf(in, sizeof in, "%s/sub/../notes", ws); lexical_row(in, want);
 snprintf(in, sizeof in, "%s/a/b/../../notes", ws); lexical_row(in, want);
 snprintf(in, sizeof in, "%s/notes/", ws); lexical_row(in, want);
 lexical_row("/", "/");
 lexical_row("/..", "/");
 snprintf(in, sizeof in, "%s/../../../../../../../../../../../../notes", ws);
 lexical_row(in, "/notes");
 under_base(want, sizeof want, "wslink/notes");
 lexical_row(want, want);                      /* a link is a name, not folded into its target */
 if (!getcwd(was, sizeof was) || chdir(ws) != 0) { fail("lexical", "cannot enter the workspace"); return; }
 under_base(want, sizeof want, "ws/notes");
 lexical_row("notes", want);
 lexical_row("./sub/../notes", want);
 if (chdir(was) != 0) fail("lexical", "cannot leave the workspace");
 if (wpe_ai_path_lexical(want, small, sizeof small) == 0) fail("lexical", "a path that does not fit was given");
}

int main(void)
{
 build_tree();
 run_cases();
 row_lexical_spellings();
 row_git_safe_spellings();
 row_fold_keys();
 row_fold_taken();
 row_read_inside_follows_a_link_inside();
 row_read_inside_refuses_a_link_out();
 row_read_inside_names_a_dangling_link();
 row_read_inside_refuses_a_link_to_a_pipe();
 row_the_before_image_bound();
 test_watchdog_disarm();
 remove_tree();
 if (failures) { printf("%d failure(s)\n", failures); return 1; }
 printf("test_ai_path: all cases passed\n");
 return 0;
}
