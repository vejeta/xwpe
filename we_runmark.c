/* we_runmark.c -- which changed files are ones your own tools run.  See we_runmark.h. */
#include <string.h>
#include <strings.h>

#include "we_fmt.h"
#include "we_runmark.h"

/* How an entry's name is matched against a path. */
#define RM_BASENAME 0   /* the last component is exactly the name */
#define RM_SUFFIX   1   /* the last component ends with the name ("*.mk") */
#define RM_PREFIX   2   /* the last component starts with the name ("build.gradle*") */
#define RM_FOLDER   3   /* the path lies below a folder of this name, at any depth ("/<name>/") */

/* An entry the edit tool also asks about: a write to it, at the workspace's
   top, is asked at every dial (the review marks it either way). */
#define RM_ASK 1

typedef struct { const char *name; int how; const char *tool; int ask; } RunmarkEntry;

/* The fixed table.  One place; the manual prints it. */
static const RunmarkEntry rm_table[] = {
 { "Makefile", RM_BASENAME, WPE_RUNMARK_MAKE }, { "GNUmakefile", RM_BASENAME, WPE_RUNMARK_MAKE },
 { "makefile", RM_BASENAME, WPE_RUNMARK_MAKE }, { ".mk", RM_SUFFIX, WPE_RUNMARK_MAKE },
 { "package.json", RM_BASENAME, WPE_RUNMARK_NPM },
 { ".pre-commit-config.yaml", RM_BASENAME, WPE_RUNMARK_GIT, RM_ASK },
 { ".husky", RM_FOLDER, WPE_RUNMARK_GIT, RM_ASK },
 { "lefthook.yml", RM_BASENAME, WPE_RUNMARK_GIT, RM_ASK }, { "lefthook.yaml", RM_BASENAME, WPE_RUNMARK_GIT, RM_ASK },
 { ".lefthook.yml", RM_BASENAME, WPE_RUNMARK_GIT, RM_ASK }, { ".lefthook.yaml", RM_BASENAME, WPE_RUNMARK_GIT, RM_ASK },
 { "lefthook-local.yml", RM_BASENAME, WPE_RUNMARK_GIT, RM_ASK },
 { "lefthook-local.yaml", RM_BASENAME, WPE_RUNMARK_GIT, RM_ASK },
 { ".gitattributes", RM_BASENAME, WPE_RUNMARK_GIT }, { ".gitmodules", RM_BASENAME, WPE_RUNMARK_GIT, RM_ASK },
 { ".envrc", RM_BASENAME, WPE_RUNMARK_SHELL },
 { ".github/workflows", RM_FOLDER, WPE_RUNMARK_CI }, { ".gitlab-ci.yml", RM_BASENAME, WPE_RUNMARK_CI },
 { ".vscode/tasks.json", RM_BASENAME, WPE_RUNMARK_EDITOR }, { ".vscode/launch.json", RM_BASENAME, WPE_RUNMARK_EDITOR },
 { ".vscode/settings.json", RM_BASENAME, WPE_RUNMARK_EDITOR },
 { "Justfile", RM_BASENAME, WPE_RUNMARK_BUILD }, { "Taskfile.yml", RM_BASENAME, WPE_RUNMARK_BUILD },
 { "CMakeLists.txt", RM_BASENAME, WPE_RUNMARK_BUILD }, { ".cmake", RM_SUFFIX, WPE_RUNMARK_BUILD },
 { "configure", RM_BASENAME, WPE_RUNMARK_BUILD }, { "configure.ac", RM_BASENAME, WPE_RUNMARK_BUILD },
 { "meson.build", RM_BASENAME, WPE_RUNMARK_BUILD }, { "build.rs", RM_BASENAME, WPE_RUNMARK_BUILD },
 { "setup.py", RM_BASENAME, WPE_RUNMARK_BUILD }, { "conftest.py", RM_BASENAME, WPE_RUNMARK_BUILD },
 { "tox.ini", RM_BASENAME, WPE_RUNMARK_BUILD }, { "noxfile.py", RM_BASENAME, WPE_RUNMARK_BUILD },
 { "build.gradle", RM_PREFIX, WPE_RUNMARK_BUILD }, { "Dockerfile", RM_BASENAME, WPE_RUNMARK_BUILD },
 { ".gdbinit", RM_BASENAME, WPE_RUNMARK_DEBUG }, { ".lldbinit", RM_BASENAME, WPE_RUNMARK_DEBUG },
 { ".claude", RM_FOLDER, WPE_RUNMARK_ENGINE, RM_ASK }, { ".qwen", RM_FOLDER, WPE_RUNMARK_ENGINE, RM_ASK },
 { ".mcp.json", RM_BASENAME, WPE_RUNMARK_ENGINE, RM_ASK },
 { "AGENTS.md", RM_BASENAME, WPE_RUNMARK_AIREAD, RM_ASK }, { "CLAUDE.md", RM_BASENAME, WPE_RUNMARK_AIREAD, RM_ASK },
 { ".cursorrules", RM_BASENAME, WPE_RUNMARK_AIREAD, RM_ASK },
 { "QWEN.md", RM_BASENAME, WPE_RUNMARK_AIREAD, RM_ASK }, { ".xwpe-ai.md", RM_BASENAME, WPE_RUNMARK_AIREAD, RM_ASK },
 { "xwperc", RM_BASENAME, WPE_RUNMARK_XWPE, RM_ASK }, { ".prj", RM_SUFFIX, WPE_RUNMARK_XWPE },
};

#define RM_TABLE_N ((int)(sizeof rm_table / sizeof rm_table[0]))

/** rm_basename - The last component of @path. */
static const char *rm_basename(const char *path)
{
 const char *slash = strrchr(path, '/');

 return slash ? slash + 1 : path;
}

/**
 * rm_is_below - Does @path lie below a folder called @folder at any depth?
 * @folder: a name, or a short path such as ".github/workflows": it must be
 * a whole run of components, so "x.github/workflows" does not match.
 */
static int rm_is_below(const char *path, const char *folder)
{
 size_t n = strlen(folder);
 const char *p = path;

 while ((p = strstr(p, folder)) != NULL) {
  int starts = (p == path || p[-1] == '/');
  int whole = (p[n] == '/');

  if (starts && whole)
   return 1;
  p++;
 }
 return 0;
}

/** rm_matches - Does the table entry @e name the file @relpath? */
static int rm_matches(const RunmarkEntry *e, const char *relpath)
{
 const char *base = rm_basename(relpath);
 size_t bl = strlen(base), nl = strlen(e->name);

 switch (e->how) {
 case RM_BASENAME:
  if (strchr(e->name, '/'))               /* a short path: ".vscode/tasks.json" */
   return strlen(relpath) >= nl && strcmp(relpath + strlen(relpath) - nl, e->name) == 0 &&
          (strlen(relpath) == nl || relpath[strlen(relpath) - nl - 1] == '/');
  return strcmp(base, e->name) == 0;
 case RM_SUFFIX:
  return bl >= nl && strcmp(base + bl - nl, e->name) == 0;
 case RM_PREFIX:
  return strncmp(base, e->name, nl) == 0;
 case RM_FOLDER:
  return rm_is_below(relpath, e->name);
 }
 return 0;
}

/** wpe_runmark_by_name - See we_runmark.h. */
const char *wpe_runmark_by_name(const char *relpath)
{
 int i;

 for (i = 0; i < RM_TABLE_N; i++)
  if (rm_matches(&rm_table[i], relpath))
   return rm_table[i].tool;
 return NULL;
}

/** wpe_runmark_edit_asks - See we_runmark.h. */
int wpe_runmark_edit_asks(const char *comp, size_t len)
{
 int i;

 for (i = 0; i < RM_TABLE_N; i++)
  if (rm_table[i].ask && strlen(rm_table[i].name) == len &&
      strncasecmp(comp, rm_table[i].name, len) == 0)
   return 1;
 return 0;
}

/** wpe_runmark_by_content - See we_runmark.h. */
const char *wpe_runmark_by_content(int executable, int shebang)
{
 return (executable || shebang) ? WPE_RUNMARK_PLAIN : NULL;
}

/** wpe_runmark_of - See we_runmark.h. */
const char *wpe_runmark_of(const char *relpath, int executable, int shebang)
{
 const char *named = wpe_runmark_by_name(relpath);

 return named ? named : wpe_runmark_by_content(executable, shebang);
}

/** rm_tool_count - How many of the @n words are @tool. */
static int rm_tool_count(const char *const *words, int n, const char *tool)
{
 int i, k = 0;

 for (i = 0; i < n; i++)
  if (words[i] && strcmp(words[i], tool) == 0)
   k++;
 return k;
}

/** rm_first_seen - Is @words[i] the first row with its tool word? */
static int rm_first_seen(const char *const *words, int i)
{
 int j;

 for (j = 0; j < i; j++)
  if (words[j] && strcmp(words[j], words[i]) == 0)
   return 0;
 return 1;
}

/** rm_short_len - The length of a tool word without its " runs" ending: "git 1, make 1" reads better than "git runs 1". */
static int rm_short_len(const char *word)
{
 size_t n = strlen(word);
 static const char ending[] = " runs";

 if (n > sizeof ending - 1 && strcmp(word + n - (sizeof ending - 1), ending) == 0)
  return (int)(n - (sizeof ending - 1));
 return (int)n;
}

/** rm_separator - What goes before the next tool in the list: nothing for the first. */
static const char *rm_separator(size_t used)
{
 if (used)
  return ", ";
 return "";
}

/** wpe_runmark_summary - See we_runmark.h. */
void wpe_runmark_summary(const char *const *words, int n, char *out, unsigned sz)
{
 char list[256];
 size_t used = 0;
 int i, marked = 0;

 out[0] = '\0';
 list[0] = '\0';
 for (i = 0; i < n; i++)
  if (words[i])
   marked++;
 if (!marked)
  return;
 for (i = 0; i < n; i++) {
  char part[64];
  size_t len;

  if (!words[i] || !rm_first_seen(words, i))
   continue;
  /* the word without its " runs" ending: "git 1, make 1" reads better than "git runs 1" */
  if (WPE_FMT_SHOWN(part, "%s%.*s %d", rm_separator(used), rm_short_len(words[i]), words[i],
                    rm_tool_count(words, n, words[i])) != WPE_FMT_OK)
   break;
  len = strlen(part);
  if (used + len >= sizeof list)
   break;
  memcpy(list + used, part, len + 1);
  used += len;
 }
 wpe_fmt_shown(out, sz, "%d of %d changed files are run by your tools (%s). They are listed first.", marked, n, list);
}

/** wpe_runmark_table_size - See we_runmark.h. */
int wpe_runmark_table_size(void)
{
 return RM_TABLE_N;
}

/** wpe_runmark_table_name - See we_runmark.h. */
const char *wpe_runmark_table_name(int i)
{
 return i >= 0 && i < RM_TABLE_N ? rm_table[i].name : NULL;
}
