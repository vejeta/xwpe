/* we_runmark.h -- which changed files are ones your own tools run.
 *
 * The sandbox protects your system and your .git.  A file in the workspace
 * that one of your tools runs later (a Makefile, package.json scripts, a CI
 * file, a hook folder husky keeps, an executable script) is a file the
 * assistant may write like any other.  The review of a run is where you see
 * it: this is the one place that says which changed files such a tool runs,
 * and which tool, so the review can mark those rows, list them first and
 * count them.  Nothing here asks or blocks.
 *
 * The answer comes from two sources: a fixed table of names other tools run
 * (printed in the manual, one place), and a default rule for any file that
 * is executable after the run or begins with "#!".  The table is fixed: a
 * project's own runner is not in it until the table gains it, and a script
 * that a marked script calls is not marked.
 *
 * Plain C, no editor header but we_fmt.h: a unit test links it with we_fmt.c. */
#ifndef WE_RUNMARK_H
#define WE_RUNMARK_H

#include <stddef.h>

/* The tool words a mark shows, "[<word>]". */
#define WPE_RUNMARK_GIT    "git runs"
#define WPE_RUNMARK_GITCFG "git reads"  /* a config file git reads: it can name what runs */
#define WPE_RUNMARK_MAKE   "make runs"
#define WPE_RUNMARK_NPM    "npm runs"
#define WPE_RUNMARK_CI     "CI runs"
#define WPE_RUNMARK_BUILD  "build runs"
#define WPE_RUNMARK_SHELL  "shell runs"
#define WPE_RUNMARK_EDITOR "VS Code runs"
#define WPE_RUNMARK_DEBUG  "debugger runs"
#define WPE_RUNMARK_ENGINE "assistant engine runs"
#define WPE_RUNMARK_AIREAD "AI reads"
#define WPE_RUNMARK_XWPE   "xwpe reads"
#define WPE_RUNMARK_PLAIN  "runs"       /* the default rule: no list, the file itself says it is run */

/* The tool a file of this name is run by, from the fixed table, or NULL.
   @relpath: the path from the workspace's root, as written. */
const char *wpe_runmark_by_name(const char *relpath);

/* Does the edit tool ask before it writes a file whose first component, at the
   workspace's top, is @comp (@len bytes, not terminated)?  The names the edit
   tool asks about are the entries of the table marked for it: one list, so
   what the review marks and what the edit tool asks about cannot drift apart.
   The comparison ignores case, as the filesystems that fold it do. */
int wpe_runmark_edit_asks(const char *comp, size_t len);

/* The default rule: "runs" for a file that is executable after the run or
   begins with "#!", else NULL. */
const char *wpe_runmark_by_content(int executable, int shebang);

/* Both, the name first. */
const char *wpe_runmark_of(const char *relpath, int executable, int shebang);

/* The summary line of a review, "3 of 12 changed files are run by your tools
   (git 1, make 1, CI 1). They are listed first.".  @words: the tool word of
   each of the @n rows (NULL for an unmarked one).  Written into @out (@sz
   bytes); empty when no row is marked. */
void wpe_runmark_summary(const char *const *words, int n, char *out, unsigned sz);

/* How many entries the table holds, and the name of entry @i (for the manual
   and for tests that hold another list against it). */
int wpe_runmark_table_size(void);
const char *wpe_runmark_table_name(int i);

#endif /* WE_RUNMARK_H */
