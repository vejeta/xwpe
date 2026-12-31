/* we_ai_ckfolder.c -- how long a checkpoint's folder lives (see we_ai_ckfolder.h). */
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include "we_ai_ckfolder.h"
#include "we_fmt.h"
#include "we_journal.h"
#include "we_path.h"
#include "we_places.h"
#include "we_platform.h"   /* flock, where the C library has none */
#include "we_procid.h"
#include "we_read.h"
#include "we_treedrop.h"
#include "we_write.h"

/** What the read owner is told the checkpoints' folder is read for. */
#define CKF_READ_WHAT        "the checkpoints' folder"

/** The words of the record's lines after the owner line, and its room. */
#define CKF_TAG_MACHINE      "machine"
#define CKF_TAG_PIDNS        "pidns"
#define CKF_TAG_FOLDER       "folder"
#define CKF_TAG_STATE        "state"
#define CKF_STATE_UNREVIEWED "unreviewed"
#define CKF_STATE_SETTLED    "settled"
#define CKF_WORD_ROOM        (WPE_PATH_SIZE * 3)
#define CKF_RECORD_ROOM      (WPE_JOURNAL_OWNER_MAX + 4 * CKF_WORD_ROOM)
#define CKF_NS_ROOM          128
#define CKF_NO_MACHINE       "-"     /* the machine word of a record made where the system gives no id */
#define CKF_NO_PIDNS         "-"     /* the pid-namespace word where the system has none */
#define CKF_SUFFIX_MODES     "-modes"
#define CKF_SIZE_DEPTH       8
#define CKF_INDEX_MAX        (1024 * 1024)

/** The entries one start removes at most, so a start never waits long before its first paint. */
#define CKF_DROP_BOUND       20000L
#define CKF_FOLDER_MODE      0700    /* the bits a checkpoint's folder is made with */

static WpeCkfSummary ckf_found;
static int           ckf_told;

/** ckf_base - The last component of a path. */
static const char *ckf_base(const char *path)
{
 const char *slash = strrchr(path, '/');

 return slash ? slash + 1 : path;
}

/**
 * ckf_name_is_ours - Is this the name the editor gives a checkpoint's folder?
 * @name: "<time>-<pid>" with "-modes" after it for a git checkpoint's.
 */
static int ckf_name_is_ours(const char *name)
{
 const char *p = name;
 size_t digits = 0;

 while (isdigit((unsigned char)*p)) { p++; digits++; }
 if (digits == 0 || *p != '-') return 0;
 p++;
 digits = 0;
 while (isdigit((unsigned char)*p)) { p++; digits++; }
 if (digits == 0) return 0;
 return *p == '\0' || strcmp(p, CKF_SUFFIX_MODES) == 0;
}

/** ckf_word - A string as a record's word; "" when it is empty or does not fit. */
static void ckf_word(const char *s, char *word, size_t n)
{
 if (wpe_path_copy(word, n, "") != 0 || s[0] == '\0') return;
 if (wpe_journal_word_put(word, n, s, strlen(s)) == 0 && wpe_path_copy(word, n, "") != 0) return;
}

/** ckf_machine_word - This machine's id as a record's word; "" when it cannot be told. */
static void ckf_machine_word(char *word, size_t n)
{
 char id[WPE_PROCID_MACHINE_MAX];

 wpe_procid_machine(id, sizeof id);
 ckf_word(id, word, n);
}

/** ckf_pidns_word - This process's pid namespace as a record's word; "-" where the system has none. */
static void ckf_pidns_word(char *word, size_t n)
{
 char ns[CKF_NS_ROOM];

 wpe_procid_namespace(ns, sizeof ns);
 if (ns[0] == '\0') {
  if (wpe_path_copy(word, n, CKF_NO_PIDNS) != 0) return;
  return;
 }
 ckf_word(ns, word, n);
}

/** ckf_unlink_record - Take a folder's record away (a removal needs no room on a full disk). */
static void ckf_unlink_record(const char *leaf)
{
 wpe_write_own_remove(WPE_OWN_STATE, leaf, WPE_CKF_RECORD);
}

/** ckf_record_write - Write a folder's record as this editor's; the one before it stands when that fails.  Return: 0, or -1. */
static int ckf_record_write(const char *leaf, WpeCkfState state)
{
 char owner[WPE_JOURNAL_OWNER_MAX], machine[CKF_WORD_ROOM], pidns[CKF_WORD_ROOM], text[CKF_RECORD_ROOM];
 char record[WPE_PATH_SIZE];
 WpeOwnDir d;
 WpeWriteOutcome o;

 wpe_journal_owner_put(owner, sizeof owner);
 ckf_machine_word(machine, sizeof machine);
 if (!machine[0] && WPE_FMT_WHOLE(machine, "%s", CKF_NO_MACHINE) != WPE_FMT_OK) return -1;
 ckf_pidns_word(pidns, sizeof pidns);
 if (!owner[0] || !pidns[0]) return -1;
 if (WPE_FMT_WHOLE(text, "%s %s %s\n%s\n%s %s\n%s %s\n%s %s\n%s %s\n", WPE_JOURNAL_MAGIC, WPE_CKF_KIND,
                   WPE_CKF_VERSION, owner, CKF_TAG_MACHINE, machine, CKF_TAG_PIDNS, pidns, CKF_TAG_FOLDER,
                   ckf_base(leaf), CKF_TAG_STATE,
                   state == WPE_CKF_SETTLED ? CKF_STATE_SETTLED : CKF_STATE_UNREVIEWED) != WPE_FMT_OK)
  return -1;
 if (wpe_own_dir(WPE_OWN_STATE, leaf, WPE_OWN_MAKE, &d, &o) != 0 ||
     wpe_path_join(record, sizeof record, d.path, WPE_CKF_RECORD) != 0) return -1;
 if (state == WPE_CKF_SETTLED) return wpe_journal_write_unflushed(record, text, strlen(text));
 return wpe_journal_write_whole(record, text, strlen(text));      /* what waits in the folder is offered by this record */
}

/** wpe_ckf_mark - See we_ai_ckfolder.h. */
int wpe_ckf_mark(const char *leaf, WpeCkfState state)
{
 if (ckf_record_write(leaf, state) == 0) return 0;
 if (state == WPE_CKF_UNREVIEWED) ckf_unlink_record(leaf);   /* never leave "settled" over copies the record does not know */
 return -1;
}

static int ckf_in_use(const char *folder);

/** wpe_ckf_claim - See we_ai_ckfolder.h. */
WpeCkfClaim wpe_ckf_claim(const char *leaf)
{
 WpeCkfClaim got = WPE_CKF_HELD;
 WpeOwnDir d;
 WpeWriteOutcome o;
 int fd;

 if (wpe_own_dir(WPE_OWN_STATE, leaf, WPE_OWN_LOOK, &d, &o) != 0) return WPE_CKF_HELD;      /* somebody answered it and it is gone */
 fd = open(d.path, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
 if (fd < 0) return WPE_CKF_HELD;
 if (flock(fd, LOCK_EX | LOCK_NB) == 0 && !ckf_in_use(d.path))
  got = ckf_record_write(leaf, WPE_CKF_UNREVIEWED) == 0 ? WPE_CKF_CLAIMED : WPE_CKF_NOT_WRITTEN;
 close(fd);                    /* and the lock with it */
 return got;
}

/** wpe_ckf_drop - See we_ai_ckfolder.h. */
int wpe_ckf_drop(const char *leaf)
{
 char path[WPE_PATH_SIZE], lost[WPE_PATH_SIZE];
 WpeOwnDir d;
 WpeWriteOutcome o;
 struct stat st;
 dev_t dev;
 ino_t ino;
 long used = 0;

 if (wpe_own_dir(WPE_OWN_STATE, leaf, WPE_OWN_LOOK, &d, &o) != 0) return o.err == ENOENT ? 0 : -1;
 if (wpe_path_copy(path, sizeof path, d.path) != 0) return -1;
 if (lstat(path, &st) != 0) return errno == ENOENT ? 0 : -1;
 if (!S_ISDIR(st.st_mode) || wpe_tree_identity(path, &dev, &ino) != 0) return -1;
 return wpe_tree_drop(path, dev, ino, CKF_FOLDER_MODE, CKF_DROP_BOUND, lost, sizeof lost, &used) == WPE_TREE_DROPPED ? 0 : -1;
}

/**
 * ckf_in_use - Does the record of a folder name an editor that runs here now?
 * @folder: the folder's full path.
 * Return: 1 when its owner is alive (pid, start time and boot), 0 otherwise or when the record cannot be read.
 */
static int ckf_in_use(const char *folder)
{
 char record[WPE_PATH_SIZE], kind[WPE_JOURNAL_KIND_MAX], boot[WPE_JOURNAL_BOOT_MAX], *text;
 unsigned long version = 0;
 unsigned long long pid;
 WpeProcidStart start;
 const char *why;
 size_t len;
 int alive;

 if (WPE_FMT_WHOLE(record, "%s/%s", folder, WPE_CKF_RECORD) != WPE_FMT_OK) return 0;
 if (wpe_journal_read(record, &text, &len, &why) != 0) return 0;
 alive = wpe_journal_head(text, kind, sizeof kind, &version, &pid, &start, boot, sizeof boot) &&
         wpe_journal_owner_alive(pid, &start, boot);
 free(text);
 return alive;
}

/** wpe_ckf_drop_asked - See we_ai_ckfolder.h. */
int wpe_ckf_drop_asked(const char *leaf, int *in_use)
{
 WpeOwnDir d;
 WpeWriteOutcome o;

 *in_use = 0;
 if (wpe_own_dir(WPE_OWN_STATE, leaf, WPE_OWN_LOOK, &d, &o) != 0) return o.err == ENOENT ? 0 : -1;
 if (ckf_in_use(d.path)) {
  *in_use = 1;
  return -1;
 }
 return wpe_ckf_drop(leaf);
}

/** What a folder is: its editor still runs, is certainly gone with a state, or this machine cannot judge. */
typedef enum { CKF_GONE_SETTLED, CKF_GONE_UNREVIEWED, CKF_RUNNING, CKF_UNJUDGED, CKF_ASKABLE } CkfJudge;

/**
 * ckf_line - The value of the record's line that starts with @tag, in @out.
 * @text: the record; @tag: the first word.
 * Return: 1 when the line is there and fits, else 0.
 */
static int ckf_line(const char *text, const char *tag, char *out, size_t n)
{
 size_t tl = strlen(tag);
 const char *p = text, *end;

 while (p && *p) {
  end = strchr(p, '\n');
  if (strncmp(p, tag, tl) == 0 && p[tl] == ' ') {
   size_t len = end ? (size_t)(end - p) - tl - 1 : strlen(p + tl + 1);

   return wpe_fmt_whole(out, n, "%.*s", (int)len, p + tl + 1) == WPE_FMT_OK;
  }
  p = end ? end + 1 : NULL;
 }
 return 0;
}

/** ckf_machine_known - Has this machine an id? */
static int ckf_machine_known(void)
{
 char mine[CKF_WORD_ROOM];

 ckf_machine_word(mine, sizeof mine);
 return mine[0] != '\0';
}

/**
 * ckf_same_machine - Does the record name this machine, by its id?
 * @text: the record.
 * Return: 1 when both ids are known and equal; 0 when either cannot be told or they differ.
 */
static int ckf_same_machine(const char *text)
{
 char theirs[CKF_WORD_ROOM], mine[CKF_WORD_ROOM];

 ckf_machine_word(mine, sizeof mine);
 return mine[0] && ckf_line(text, CKF_TAG_MACHINE, theirs, sizeof theirs) && strcmp(theirs, mine) == 0;
}

/** ckf_same_namespace - Does the record name this pid namespace? */
static int ckf_same_namespace(const char *text)
{
 char theirs[CKF_WORD_ROOM], mine[CKF_WORD_ROOM];

 ckf_pidns_word(mine, sizeof mine);
 return mine[0] && ckf_line(text, CKF_TAG_PIDNS, theirs, sizeof theirs) && strcmp(theirs, mine) == 0;
}

/**
 * ckf_owner_is_gone - Can this machine tell that the editor of a record is gone?
 * @text: the record; @pid/@start/@boot: its owner line.
 * Return: 1 when it is gone for sure, 0 when it runs, or cannot be told.
 *
 * Another boot of the same machine is gone for sure, whatever the pid namespace names (its number repeats
 * across boots).  The same boot is judged by the process itself, and only in the pid namespace it was made in.
 */
static int ckf_owner_is_gone(const char *text, unsigned long long pid, const WpeProcidStart *start, const char *boot)
{
 if (wpe_journal_owner_other_boot(boot)) return 1;
 if (!ckf_same_namespace(text)) return 0;
 return !wpe_journal_owner_alive(pid, start, boot);
}

/**
 * ckf_judge - Read a folder's record and say what the folder is.
 * @folder: the folder's full path; @name: its name; @made: receives the time the record was last written.
 * Return: the state of the folder when its editor is certainly gone, CKF_RUNNING when it runs, CKF_ASKABLE
 * for a whole record when this machine has no id (the user is asked, with no default of removal), and
 * CKF_UNJUDGED for anything else: no record, not the user's own, another version, another folder named in it,
 * another machine, a pid namespace that is not this one, a name that is not the editor's.
 */
static CkfJudge ckf_judge(const char *folder, const char *name, time_t *made)
{
 char record[WPE_PATH_SIZE], kind[WPE_JOURNAL_KIND_MAX], boot[WPE_JOURNAL_BOOT_MAX], word[CKF_WORD_ROOM], *text;
 unsigned long version = 0;
 unsigned long long pid;
 WpeProcidStart start;
 const char *why;
 struct stat st;
 size_t len;
 CkfJudge verdict = CKF_UNJUDGED;
 int gone;

 if (!ckf_name_is_ours(name)) return CKF_UNJUDGED;
 if (WPE_FMT_WHOLE(record, "%s/%s", folder, WPE_CKF_RECORD) != WPE_FMT_OK) return CKF_UNJUDGED;
 if (lstat(record, &st) != 0 || !S_ISREG(st.st_mode)) return CKF_UNJUDGED;
 if (wpe_journal_read(record, &text, &len, &why) != 0) return CKF_UNJUDGED;
 *made = st.st_mtime;
 if (!wpe_journal_head(text, kind, sizeof kind, &version, &pid, &start, boot, sizeof boot) ||
     strcmp(kind, WPE_CKF_KIND) != 0 || version != 3UL ||
     !ckf_line(text, CKF_TAG_FOLDER, word, sizeof word) || strcmp(word, name) != 0 ||
     !ckf_line(text, CKF_TAG_STATE, word, sizeof word) ||
     (strcmp(word, CKF_STATE_SETTLED) != 0 && strcmp(word, CKF_STATE_UNREVIEWED) != 0)) {
  free(text);
  return CKF_UNJUDGED;
 }
 if (wpe_journal_owner_alive(pid, &start, boot)) {   /* in use here, with an id or without: never asked about */
  free(text);
  return CKF_RUNNING;
 }
 if (!ckf_machine_known()) {                   /* a whole record of a machine with no id: the user is asked */
  free(text);
  return CKF_ASKABLE;
 }
 if (ckf_same_machine(text)) {
  gone = ckf_owner_is_gone(text, pid, &start, boot);
  if (gone) verdict = strcmp(word, CKF_STATE_SETTLED) == 0 ? CKF_GONE_SETTLED : CKF_GONE_UNREVIEWED;
  else if (ckf_same_namespace(text)) verdict = CKF_RUNNING;
 }
 free(text);
 return verdict;
}

/**
 * ckf_bytes - What a folder and everything in it takes, never following a link.
 * @path: the folder; @depth: how many levels more it goes into.
 */
static long long ckf_bytes(const char *path, int depth)
{
 WpeReadAsk ask = WPE_READ_ASK_FOLDER_ENTRY(CKF_READ_WHAT);
 WpeReadOutcome ro;
 DIR *d = wpe_read_folder(path, &ask, &ro);
 struct dirent *e;
 long long total = 0;

 if (!d) return 0;
 while ((e = readdir(d)) != NULL) {
  char sub[WPE_PATH_SIZE];
  struct stat st;

  if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) continue;
  if (WPE_FMT_WHOLE(sub, "%s/%s", path, e->d_name) != WPE_FMT_OK || lstat(sub, &st) != 0) continue;
  if (S_ISREG(st.st_mode)) total += st.st_size;
  else if (S_ISDIR(st.st_mode) && depth > 0) total += ckf_bytes(sub, depth - 1);
 }
 closedir(d);
 return total;
}

/** One folder the walk found: its name and path, its judgement and when its record was written. */
typedef void (*CkfVisit)(const char *name, const char *folder, CkfJudge verdict, time_t made, void *data);

/**
 * ckf_each - Judge every folder below the checkpoints' folder and hand each to @visit.
 * @visit/@data: the caller's.  A name that is not a folder of the user's own is not visited.
 */
static void ckf_each(CkfVisit visit, void *data)
{
 WpeOwnDir d;
 WpeWriteOutcome o;
 WpeReadAsk ask = WPE_READ_ASK_FOLDER_ENTRY(CKF_READ_WHAT);
 WpeReadOutcome ro;
 struct dirent *e;
 DIR *dir;

 if (wpe_own_dir(WPE_OWN_STATE, WPE_CKF_SUB, WPE_OWN_LOOK, &d, &o) != 0) return;
 dir = wpe_read_folder(d.path, &ask, &ro);
 if (!dir) return;
 while ((e = readdir(dir)) != NULL) {
  char folder[WPE_PATH_SIZE];
  struct stat st;
  time_t made = 0;
  CkfJudge verdict;

  if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) continue;
  if (WPE_FMT_WHOLE(folder, "%s/%s", d.path, e->d_name) != WPE_FMT_OK) continue;
  if (lstat(folder, &st) != 0 || !S_ISDIR(st.st_mode) || st.st_uid != geteuid()) continue;
  verdict = ckf_judge(folder, e->d_name, &made);
  visit(e->d_name, folder, verdict, made, data);
 }
 closedir(dir);
}

/** ckf_sweep_one - A start's look at one folder: settled goes, unreviewed and unjudged are counted. */
static void ckf_sweep_one(const char *name, const char *folder, CkfJudge verdict, time_t made, void *data)
{
 char leaf[WPE_PATH_SIZE];

 (void)data;
 if (verdict == CKF_UNJUDGED || verdict == CKF_ASKABLE) {
  if (ckf_found.unjudged == 0 &&wpe_path_copy(ckf_found.unjudged_first, sizeof ckf_found.unjudged_first, folder) != 0)
   ckf_found.unjudged_first[0] = '\0';
  ckf_found.unjudged++;
  return;
 }
 if (verdict == CKF_GONE_UNREVIEWED) {
  ckf_found.count++;
  ckf_found.bytes += ckf_bytes(folder, CKF_SIZE_DEPTH);
  if (ckf_found.oldest == 0 || made < ckf_found.oldest) ckf_found.oldest = made;
  return;
 }
 if (verdict != CKF_GONE_SETTLED) return;
 if (WPE_FMT_WHOLE(leaf, "%s/%s", WPE_CKF_SUB, name) == WPE_FMT_OK) (void)wpe_ckf_drop(leaf);
}

/** wpe_ckf_sweep - See we_ai_ckfolder.h. */
void wpe_ckf_sweep(time_t now)
{
 (void)now;
 memset(&ckf_found, 0, sizeof ckf_found);
 ckf_found.no_id = !ckf_machine_known();
 ckf_told = 0;
 ckf_each(ckf_sweep_one, NULL);
}

/** wpe_ckf_summary_take - See we_ai_ckfolder.h. */
int wpe_ckf_summary_take(WpeCkfSummary *s)
{
 if (ckf_told || (ckf_found.count == 0 && ckf_found.unjudged == 0)) return 0;
 ckf_told = 1;
 *s = ckf_found;
 return 1;
}

/** The list wpe_ckf_runs builds. */
typedef struct { WpeCkfRun *run; int n, cap; } CkfList;

/**
 * ckf_read_index - Fill a run's first files from its index.
 * @r: the run, its path set.
 *
 * What the user gets: the first of the files whose copies the folder holds, and how many there are, so a
 * question can say what dropping removes.  A folder with no index says none.
 */
static void ckf_read_index(WpeCkfRun *r)
{
 WpeReadAsk ask = WPE_READ_ASK_FOLDER_BOUNDED(CKF_READ_WHAT, CKF_INDEX_MAX);
 WpeReadOutcome ro;
 char path[WPE_PATH_SIZE], *text, *line, *end;
 size_t len = 0;

 if (WPE_FMT_WHOLE(path, "%s/%s", r->path, WPE_CKF_INDEX) != WPE_FMT_OK) return;
 text = wpe_read_text(path, &ask, &len, &ro);
 if (!text) return;
 for (line = text; *line; line = end ? end + 1 : line + strlen(line)) {
  end = strchr(line, '\n');
  if (end) *end = '\0';
  if (line[0] == '\0') continue;
  if (r->nfiles < WPE_CKF_FILES_SHOWN) (void)wpe_fmt_shown(r->files[r->nfiles], sizeof r->files[0], "%s", line);
  r->nfiles++;
  if (!end) break;
 }
 free(text);
}

/** ckf_list_one - Add an unreviewed folder to the list. */
static void ckf_list_one(const char *name, const char *folder, CkfJudge verdict, time_t made, void *data)
{
 CkfList *l = data;
 WpeCkfRun *r;

 if (verdict != CKF_GONE_UNREVIEWED && verdict != CKF_ASKABLE) return;
 if (l->n == l->cap) {
  int cap = l->cap ? l->cap * 2 : 16;
  WpeCkfRun *grown = realloc(l->run, (size_t)cap * sizeof *grown);

  if (!grown) return;
  l->run = grown;
  l->cap = cap;
 }
 r = &l->run[l->n];
 memset(r, 0, sizeof *r);
 if (WPE_FMT_WHOLE(r->leaf, "%s/%s", WPE_CKF_SUB, name) != WPE_FMT_OK) return;
 if (wpe_path_copy(r->path, sizeof r->path, folder) != 0) return;
 r->made = made;
 r->unsure = verdict == CKF_ASKABLE;
 r->bytes = ckf_bytes(folder, CKF_SIZE_DEPTH);
 ckf_read_index(r);
 l->n++;
}

/** ckf_older - qsort order: the oldest first. */
static int ckf_older(const void *a, const void *b)
{
 time_t x = ((const WpeCkfRun *)a)->made, y = ((const WpeCkfRun *)b)->made;

 return x < y ? -1 : x > y;
}

/** wpe_ckf_runs - See we_ai_ckfolder.h. */
int wpe_ckf_runs(WpeCkfRun *out, int max)
{
 CkfList l = { NULL, 0, 0 };
 int n, i;

 ckf_each(ckf_list_one, &l);
 if (l.n > 1) qsort(l.run, (size_t)l.n, sizeof *l.run, ckf_older);
 for (i = 0; i < l.n && i < max; i++) out[i] = l.run[i];
 n = l.n;
 free(l.run);
 return n;
}

/** The list wpe_ckf_unjudged builds. */
typedef struct { char (*out)[WPE_PATH_SIZE]; int max, n; } CkfPaths;

/** ckf_unjudged_one - Add a folder nobody can judge to the list. */
static void ckf_unjudged_one(const char *name, const char *folder, CkfJudge verdict, time_t made, void *data)
{
 CkfPaths *p = data;

 (void)name;
 (void)made;
 if (verdict != CKF_UNJUDGED) return;
 if (p->n < p->max && wpe_path_copy(p->out[p->n], WPE_PATH_SIZE, folder) != 0) p->out[p->n][0] = '\0';
 p->n++;
}

/** wpe_ckf_unjudged - See we_ai_ckfolder.h. */
int wpe_ckf_unjudged(char (*out)[WPE_PATH_SIZE], int max)
{
 CkfPaths p = { out, max, 0 };

 ckf_each(ckf_unjudged_one, &p);
 return p.n;
}
