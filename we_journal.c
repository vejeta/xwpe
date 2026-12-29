/* we_journal.c -- the records of an editor that ends without its end.  See we_journal.h. */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/types.h>

#include "we_child.h"
#include "we_fmt.h"
#include "we_journal.h"
#include "we_path.h"
#include "we_procid.h"
#include "we_read.h"
#include "we_write.h"

#define JOURNAL_READ_WHAT     "journal"
#define JOURNAL_WHY_NOT_YOURS "it is not a file of yours that only you can write"
#define JOURNAL_WHY_NOT_OPENED "it could not be opened"
#define JOURNAL_WHY_NO_SIGN   "it holds no sign of an editor's record"
#define JOURNAL_KEPT_FMT      "a record left by an editor that ended could not be read (%s) and was kept."
#define JOURNAL_HEAD_LINES    2
#define JOURNAL_LEGACY_LINES  4                /* the older head: its name, then pid, start and boot */
#define JOURNAL_LEGACY_BOOT_TAG "boot"
#define JOURNAL_WORDS_MAX     8
#define JOURNAL_OWNER_WORDS   4                /* "owner", the pid, the start word and the boot word */
#define JOURNAL_LEFTOVER_NOTE "A temporary journal left by an editor that ended was removed."
#define JOURNAL_UNUSABLE_FMT  "[AI] a record left by an editor that ended could not be used (%s) and was removed."
#define JOURNAL_SIDE_LEFT_FMT "[AI] a folder of a record left by an editor that ended holds more than the record's files: %s"

typedef struct {
 char kind[WPE_JOURNAL_KIND_MAX];
 WpeJournalReplay replay;
} JournalKind;

static JournalKind journal_kinds[WPE_JOURNAL_KINDS_MAX];
static size_t journal_nkinds;

/** wpe_journal_write_whole - See we_journal.h. */
int wpe_journal_write_whole(const char *path, const char *text, size_t len)
{
 WpeWriteOutcome o;

 return wpe_write_record(path, text, len, &o);
}

/** wpe_journal_write_unflushed - See we_journal.h. */
int wpe_journal_write_unflushed(const char *path, const char *text, size_t len)
{
 WpeWriteOutcome o;

 return wpe_write_record_unflushed(path, text, len, &o);
}

/** wpe_journal_add - See we_journal.h. */
int wpe_journal_add(const char *path, const char *text, size_t len, int flush)
{
 WpeWriteOutcome o;
 struct stat now;

 if (len == 0 || text[len - 1] != '\n') return -1;
 if (stat(path, &now) != 0 || (unsigned long long)now.st_size + len > WPE_JOURNAL_MAX) return -1;      /* its reader would refuse it whole */
 return wpe_write_record_add(path, text, len, flush, &o);
}

/** journal_why_not_read - The words for a record the read owner refused. */
static const char *journal_why_not_read(const WpeReadOutcome *o)
{
 switch (o->why) {
 case WPE_READ_TOO_LARGE:
  return "it is larger than the editor reads";
 case WPE_READ_NO_MEMORY:
  return "there was no memory to read it";
 case WPE_READ_NOT_A_FILE:
 case WPE_READ_IS_A_LINK:
  return JOURNAL_WHY_NOT_YOURS;
 default:
  return JOURNAL_WHY_NOT_OPENED;
 }
}

/** wpe_journal_read - See we_journal.h. */
int wpe_journal_read(const char *path, char **text, size_t *len, const char **why)
{
 WpeReadAsk ask = WPE_READ_ASK_FOLDER_BOUNDED(JOURNAL_READ_WHAT, WPE_JOURNAL_MAX);
 WpeReadOutcome o;
 char *buf = wpe_read_text(path, &ask, len, &o);

 *text = NULL;
 if (!buf) {
  *why = journal_why_not_read(&o);
  return -1;
 }
 if (o.uid != getuid() || (o.mode & 022)) {
  free(buf);
  *why = JOURNAL_WHY_NOT_YOURS;
  return -1;
 }
 if (*len == 0) {
  free(buf);
  *why = "it is empty";
  return -1;
 }
 *text = buf;
 return 0;
}

/** wpe_journal_owner_put - See we_journal.h. */
void wpe_journal_owner_put(char *line, size_t n)
{
 char boot[WPE_JOURNAL_BOOT_MAX], word[WPE_JOURNAL_BOOT_MAX * 3], startword[WPE_PROCID_START_MAX];
 WpeProcidStart start;

 wpe_procid_boot(boot, sizeof boot);
 wpe_procid_own_start(&start);
 if (wpe_journal_word_put(word, sizeof word, boot, strlen(boot)) == 0)
  word[0] = '\0';
 if (wpe_procid_start_put(startword, sizeof startword, &start) != 0) {
  if (n > 0)
   line[0] = '\0';
  return;
 }
 if (wpe_fmt_whole(line, n, WPE_JOURNAL_OWNER_TAG " %llu %s %s", (unsigned long long)getpid(),
                    startword, word) != WPE_FMT_OK && n > 0)
  line[0] = '\0';
}

/**
 * journal_writer_runs - Can the process @pid still write?
 * @pid: a writer's number; @running: what the system says of it, filled when it exists.
 *
 * One that ended and that nobody waited for keeps its number in the table and writes no more.
 */
static int journal_writer_runs(long long pid, WpeProcid *running)
{
 if (!wpe_child_process_exists(pid))
  return 0;
 wpe_procid_read((long)pid, running);
 return running->state != WPE_PROCID_ENDED;
}

/** wpe_journal_owner_alive - See we_journal.h. */
int wpe_journal_owner_alive(unsigned long long pid, const WpeProcidStart *start, const char *boot)
{
 char now[WPE_JOURNAL_BOOT_MAX];
 WpeProcid running;

 wpe_procid_boot(now, sizeof now);
 if (wpe_procid_other_boot(boot, now))
  return 0;
 if (wpe_procid_other_world(boot, now))
  return 1;                    /* its pid is a number of another pid namespace's table: it cannot be judged gone */
 if (pid > 0x7fffffffULL || !journal_writer_runs((long long)pid, &running))
  return 0;
 return wpe_procid_same_start(start, &running.start) != 0;
}

/** wpe_journal_boot - See we_journal.h. */
void wpe_journal_boot(char *out, size_t n)
{
 wpe_procid_boot(out, n);
}

/** wpe_journal_owner_other_boot - See we_journal.h. */
int wpe_journal_owner_other_boot(const char *boot)
{
 char now[WPE_JOURNAL_BOOT_MAX];

 wpe_procid_boot(now, sizeof now);
 return wpe_procid_other_boot(boot, now) != 0;
}

/** What stands between the start and the boot in a program's word; neither holds it. */
#define JOURNAL_PROGRAM_BOOT '@'

/** wpe_journal_program_put - See we_journal.h. */
int wpe_journal_program_put(long pid, char *word, size_t n)
{
 char start[WPE_PROCID_START_MAX], boot[WPE_JOURNAL_BOOT_MAX];
 WpeProcid now;

 wpe_procid_read(pid, &now);
 if (wpe_procid_start_put(start, sizeof start, &now.start) != 0)
  return -1;
 wpe_procid_boot(boot, sizeof boot);
 return wpe_fmt_whole(word, n, "%s%c%s", start, JOURNAL_PROGRAM_BOOT, boot) == WPE_FMT_OK ? 0 : -1;
}

/** wpe_journal_program_alive - See we_journal.h. */
int wpe_journal_program_alive(long pid, const char *word)
{
 const char *boot = strchr(word, JOURNAL_PROGRAM_BOOT);
 char start[WPE_PROCID_START_MAX];
 WpeProcidStart was;

 if (!boot || pid <= 0)
  return 0;
 if (WPE_FMT_WHOLE(start, "%.*s", (int)(boot - word), word) != WPE_FMT_OK ||
     wpe_procid_start_take(start, &was) != 0)
  return 0;
 return wpe_journal_owner_alive((unsigned long long)pid, &was, boot + 1);
}

/** wpe_journal_u - See we_journal.h. */
int wpe_journal_u(const char *s, unsigned long long *out)
{
 return wpe_procid_decimal_take(s, out);
}

/** journal_hexval - The value of one hex digit, or -1. */
static int journal_hexval(char c)
{
 if (c >= '0' && c <= '9')
  return c - '0';
 if (c >= 'A' && c <= 'F')
  return c - 'A' + 10;
 return -1;
}

/** wpe_journal_byte_plain - May this byte stand as it is in a word? */
int wpe_journal_byte_plain(unsigned char c)
{
 return c > 0x20 && c < 0x7f && c != '%' && c != '!' && c != '~';
}

/** wpe_journal_word_put - See we_journal.h. */
size_t wpe_journal_word_put(char *out, size_t n, const char *s, size_t len)
{
 static const char hex[] = "0123456789ABCDEF";
 size_t i, used = 0;

 if (len == 0) {
  if (n < 2)
   return 0;
  out[0] = '%';
  out[1] = '\0';
  return 1;
 }
 for (i = 0; i < len; i++) {
  unsigned char c = (unsigned char)s[i];
  size_t take = wpe_journal_byte_plain(c) ? 1 : 3;

  if (used + take + 1 > n)
   return 0;
  if (take == 1) {
   out[used++] = (char)c;
  } else {
   out[used++] = '%';
   out[used++] = hex[c >> 4];
   out[used++] = hex[c & 15];
  }
 }
 out[used] = '\0';
 return used;
}

/** wpe_journal_word_decode - See we_journal.h. */
size_t wpe_journal_word_decode(char *s)
{
 size_t in = 0, out = 0;

 if (strcmp(s, "%") == 0) {
  s[0] = '\0';
  return 0;
 }
 while (s[in]) {
  if (s[in] == '%') {
   int hi = journal_hexval(s[in + 1]), lo = hi < 0 ? -1 : journal_hexval(s[in + 2]);

   if (hi < 0 || lo < 0)
    return (size_t)-1;
   s[out++] = (char)(hi * 16 + lo);
   in += 3;
  } else {
   s[out++] = s[in++];
  }
 }
 s[out] = '\0';
 return out;
}

/** wpe_journal_split - See we_journal.h. */
size_t wpe_journal_split(char *line, char **word, size_t max)
{
 size_t n = 0;

 for (;;) {
  if (n == max || *line == ' ' || *line == '\0')
   return 0;
  word[n++] = line;
  line = strchr(line, ' ');
  if (!line)
   return n;
  *line++ = '\0';
 }
}

/**
 * journal_head_lines - Copy the first @count lines of a record, each cut at its newline.
 * @text: the record; @line: receives the lines (each WPE_JOURNAL_OWNER_MAX bytes); @count: how many.
 * Return: 1 when all of them are there and fit, else 0.
 */
static int journal_head_lines(const char *text, char (*line)[WPE_JOURNAL_OWNER_MAX], size_t count)
{
 size_t i, l;
 const char *nl;

 for (i = 0; i < count; i++) {
  nl = strchr(text, '\n');
  if (!nl)
   return 0;
  l = (size_t)(nl - text);
  if (l >= WPE_JOURNAL_OWNER_MAX)
   return 0;
  memcpy(line[i], text, l);
  line[i][l] = '\0';
  text = nl + 1;
 }
 return 1;
}

/** journal_kind_word - Is @w a kind's name: lower-case letters and digits only? */
static int journal_kind_word(const char *w)
{
 size_t i, l = strlen(w);

 if (l == 0 || l >= WPE_JOURNAL_KIND_MAX)
  return 0;
 for (i = 0; i < l; i++)
  if (!((w[i] >= 'a' && w[i] <= 'z') || (w[i] >= '0' && w[i] <= '9')))
   return 0;
 return 1;
}

/** journal_parse_first - Take the kind and version from "XWPE-JOURNAL <kind> <version>". */
static int journal_parse_first(char *line, char *kind, size_t kn, unsigned long *version)
{
 char *w[JOURNAL_WORDS_MAX];
 unsigned long long v;

 if (wpe_journal_split(line, w, JOURNAL_WORDS_MAX) != 3 || strcmp(w[0], WPE_JOURNAL_MAGIC) != 0 ||
     !journal_kind_word(w[1]) || wpe_journal_u(w[2], &v) != 0 || strlen(w[1]) >= kn)
  return 0;
 memcpy(kind, w[1], strlen(w[1]) + 1);
 *version = (unsigned long)v;
 return 1;
}

/** wpe_journal_owner_take - See we_journal.h. */
int wpe_journal_owner_take(char **w, size_t n, unsigned long long *pid, WpeProcidStart *start, char *boot, size_t bn)
{
 if (n != JOURNAL_OWNER_WORDS || strcmp(w[0], WPE_JOURNAL_OWNER_TAG) != 0 ||
     wpe_journal_u(w[1], pid) != 0 || wpe_procid_start_take(w[2], start) != 0 ||
     wpe_journal_word_decode(w[3]) == (size_t)-1 || strlen(w[3]) >= bn)
  return 0;
 memcpy(boot, w[3], strlen(w[3]) + 1);
 return 1;
}

/** journal_parse_owner - Take pid, start and boot from "owner <pid> <start> <boot>". */
static int journal_parse_owner(char *line, unsigned long long *pid, WpeProcidStart *start, char *boot, size_t bn)
{
 char *w[JOURNAL_WORDS_MAX];
 size_t n = wpe_journal_split(line, w, JOURNAL_WORDS_MAX);

 return wpe_journal_owner_take(w, n, pid, start, boot, bn);
}

/** journal_legacy_number - Take @value from a line "<tag> <decimal>" of the older head. */
static int journal_legacy_number(char *line, const char *tag, unsigned long long *value)
{
 char *w[JOURNAL_WORDS_MAX];

 return wpe_journal_split(line, w, JOURNAL_WORDS_MAX) == 2 && strcmp(w[0], tag) == 0 &&
        wpe_journal_u(w[1], value) == 0;
}

/** journal_legacy_boot - Take the boot word from the older head's line "boot <word>". */
static int journal_legacy_boot(char *line, char *boot, size_t bn)
{
 char *w[JOURNAL_WORDS_MAX];

 if (wpe_journal_split(line, w, JOURNAL_WORDS_MAX) != 2 || strcmp(w[0], JOURNAL_LEGACY_BOOT_TAG) != 0 ||
     wpe_journal_word_decode(w[1]) == (size_t)-1 || strlen(w[1]) >= bn)
  return 0;
 memcpy(boot, w[1], strlen(w[1]) + 1);
 return 1;
}

/**
 * journal_legacy_head - Read the head the watch wrote before the records shared one.
 * @text: the record; the other arguments as wpe_journal_head.
 * Return: 1 when it is that head (kind `watch`, version 0), else 0.
 *
 * What the user gets: after an upgrade, the journal of an older editor that still runs is
 * left alone, and the one of an older editor that was killed is replayed, as the editor that
 * wrote it would have had it replayed.
 */
static int journal_legacy_head(const char *text, char *kind, size_t kn, unsigned long *version,
                               unsigned long long *pid, WpeProcidStart *start, char *boot, size_t bn)
{
 char line[JOURNAL_LEGACY_LINES][WPE_JOURNAL_OWNER_MAX];

 if (!journal_head_lines(text, line, JOURNAL_LEGACY_LINES) || strcmp(line[0], WPE_JOURNAL_LEGACY_MAGIC) != 0 ||
     sizeof WPE_JOURNAL_LEGACY_KIND > kn || !journal_legacy_number(line[1], "pid", pid) ||
     !journal_legacy_number(line[2], "start", &start->value) || !journal_legacy_boot(line[3], boot, bn))
  return 0;
 start->shape = 0;                              /* the older head always wrote a bare number */
 memcpy(kind, WPE_JOURNAL_LEGACY_KIND, sizeof WPE_JOURNAL_LEGACY_KIND);
 *version = 0;
 return 1;
}

/** wpe_journal_head - See we_journal.h. */
int wpe_journal_head(const char *text, char *kind, size_t kn, unsigned long *version,
                     unsigned long long *pid, WpeProcidStart *start, char *boot, size_t bn)
{
 char line[JOURNAL_HEAD_LINES][WPE_JOURNAL_OWNER_MAX];

 if (journal_head_lines(text, line, JOURNAL_HEAD_LINES) && journal_parse_first(line[0], kind, kn, version) &&
     journal_parse_owner(line[1], pid, start, boot, bn))
  return 1;
 return journal_legacy_head(text, kind, kn, version, pid, start, boot, bn);
}

/** wpe_journal_text_alive - See we_journal.h. */
int wpe_journal_text_alive(const char *text)
{
 char kind[WPE_JOURNAL_KIND_MAX], boot[WPE_JOURNAL_BOOT_MAX];
 unsigned long version;
 unsigned long long pid;
 WpeProcidStart start;

 if (!wpe_journal_head(text, kind, sizeof kind, &version, &pid, &start, boot, sizeof boot))
  return 0;
 return wpe_journal_owner_alive(pid, &start, boot);
}

/** wpe_journal_kind - See we_journal.h. */
int wpe_journal_kind(const char *kind, WpeJournalReplay replay)
{
 size_t i;

 if (!journal_kind_word(kind))
  return -1;
 for (i = 0; i < journal_nkinds; i++)
  if (strcmp(journal_kinds[i].kind, kind) == 0) {
   journal_kinds[i].replay = replay;
   return 0;
  }
 if (journal_nkinds == WPE_JOURNAL_KINDS_MAX)
  return -1;
 memcpy(journal_kinds[journal_nkinds].kind, kind, strlen(kind) + 1);
 journal_kinds[journal_nkinds].replay = replay;
 journal_nkinds++;
 return 0;
}

/** journal_kind_find - The replay registered for @kind, or NULL. */
static WpeJournalReplay journal_kind_find(const char *kind)
{
 size_t i;

 for (i = 0; i < journal_nkinds; i++)
  if (strcmp(journal_kinds[i].kind, kind) == 0)
   return journal_kinds[i].replay;
 return NULL;
}

/** wpe_journal_name_put - See we_journal.h. */
int wpe_journal_name_put(const char *prefix, long pid, const char *tag, unsigned seq, char *out, size_t n)
{
 if (tag && tag[0])
  return wpe_fmt_whole(out, n, "%s%ld.%s-%u", prefix, pid, tag, seq) == WPE_FMT_OK ? 0 : -1;
 return wpe_fmt_whole(out, n, "%s%ld-%u", prefix, pid, seq) == WPE_FMT_OK ? 0 : -1;
}

/** wpe_journal_name_take - See we_journal.h. */
int wpe_journal_name_take(const char *name, long long *pid, char *tag, size_t n)
{
 const char *dash = strchr(name, '-'), *p;
 char *end;
 long long v;
 size_t k = 0;

 if (tag && n)
  tag[0] = '\0';
 if (!dash || dash == name)
  return 0;
 for (p = name; p < dash; p++)
  if (!((*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9')))
   return 0;
 v = strtoll(dash + 1, &end, 10);
 if (end == dash + 1)
  return 0;
 if (*end == '.') {                          /* the form with the pid namespace: "<pid>.<digits>-<n>" */
  for (p = end + 1; *p >= '0' && *p <= '9'; p++)
   k++;
  if (k == 0 || *p != '-')
   return 0;
  if (tag && (n == 0 || k >= n))
   return 0;
  if (tag) {
   memcpy(tag, end + 1, k);
   tag[k] = '\0';
  }
  end = (char *)p;
 }
 if (*end != '-' || end[1] < '0' || end[1] > '9')
  return 0;
 *pid = v;
 return 1;
}

/**
 * journal_name_pid - The pid in a record's name "<word>-<pid>[.<ns>]-<n>" (with the leftover suffix or not).
 * @name: a directory entry.  Return: 1 and @pid for a name of that shape, else 0.
 */
static int journal_name_pid(const char *name, long long *pid)
{
 char tag[WPE_JOURNAL_TAG_MAX];

 return wpe_journal_name_take(name, pid, tag, sizeof tag);
}

/**
 * journal_name_judgeable - Does the pid in a record's name belong to this editor's own pid table?
 * A name with the tag of another pid namespace holds a number of another table: nothing here can say that
 * editor is gone, so the walk leaves the record to its own namespace (a record of a container that is gone
 * counts as running until the next boot).
 */
static int journal_name_judgeable(const char *name)
{
 long long pid;
 char tag[WPE_JOURNAL_TAG_MAX], ns[WPE_PROCID_BOOT_MAX], own[WPE_JOURNAL_TAG_MAX];

 if (!wpe_journal_name_take(name, &pid, tag, sizeof tag))
  return 0;
 wpe_procid_namespace(ns, sizeof ns);          /* a name with no tag is of the first namespace: judged only from there */
 wpe_procid_pidns_tag(ns, own, sizeof own);
 return strcmp(tag, own) == 0;
}

/** wpe_journal_side - See we_journal.h. */
int wpe_journal_side(const char *path, char *dir, size_t n)
{
 return wpe_fmt_whole(dir, n, "%s" WPE_JOURNAL_SIDE_SUFFIX, path) == WPE_FMT_OK ? 0 : -1;
}

/** wpe_journal_side_make - See we_journal.h. */
int wpe_journal_side_make(const char *path, char *dir, size_t n)
{
 if (wpe_journal_side(path, dir, n) != 0)
  return -1;
 return wpe_write_record_folder(dir);
}

/** wpe_journal_side_put - See we_journal.h. */
int wpe_journal_side_put(const char *path, unsigned long k, const char *bytes, size_t len)
{
 char dir[WPE_PATH_SIZE], file[WPE_PATH_SIZE];

 if (wpe_journal_side(path, dir, sizeof dir) != 0 || WPE_FMT_WHOLE(file, "%s/%lu", dir, k) != WPE_FMT_OK)
  return -1;
 return wpe_journal_write_whole(file, bytes, len);
}

/** wpe_journal_side_get - See we_journal.h. */
int wpe_journal_side_get(const char *path, unsigned long k, char **bytes, size_t *len)
{
 char dir[WPE_PATH_SIZE], file[WPE_PATH_SIZE];
 const char *why;

 if (wpe_journal_side(path, dir, sizeof dir) != 0 || WPE_FMT_WHOLE(file, "%s/%lu", dir, k) != WPE_FMT_OK)
  return -1;
 return wpe_journal_read(file, bytes, len, &why);
}

/**
 * journal_side_remove - Take away a side folder: its regular files, then the folder.
 * @dir: the side folder; @say/@data: where the one line goes when something else is in it.
 *
 * Each regular file goes by its name beneath the folder's descriptor, so no link is followed.  Anything
 * in it that is not a regular file is left, with the folder, and said.
 */
static void journal_side_remove(const char *dir, WpeJournalSay say, void *data)
{
 struct dirent *e;
 char line[WPE_PATH_SIZE];
 int fd = open(dir, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC), left = 0;
 DIR *d = fd >= 0 ? fdopendir(fd) : NULL;
 struct stat st;

 if (!d) {
  if (fd >= 0)
   close(fd);
  return;
 }
 while ((e = readdir(d)) != NULL) {
  if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0)
   continue;
  if (fstatat(fd, e->d_name, &st, AT_SYMLINK_NOFOLLOW) == 0 && S_ISREG(st.st_mode) && unlinkat(fd, e->d_name, 0) == 0)
   continue;
  left = 1;
 }
 closedir(d);
 if (left && say && WPE_FMT_SHOWN(line, JOURNAL_SIDE_LEFT_FMT, dir) == WPE_FMT_OK)
  say(line, data);
 if (!left)
  (void)rmdir(dir);
}

/** journal_remove_with - Remove a record and its side folder, saying what could not go. */
static void journal_remove_with(const char *path, WpeJournalSay say, void *data)
{
 char dir[WPE_PATH_SIZE];

 wpe_write_record_remove(path);
 if (wpe_journal_side(path, dir, sizeof dir) == 0)
  journal_side_remove(dir, say, data);
}

/** wpe_journal_remove - See we_journal.h. */
void wpe_journal_remove(const char *path)
{
 journal_remove_with(path, NULL, NULL);
}

/**
 * journal_entry_is_side - Is @name the side folder of a record, "<record name>.d"?
 * @name: a directory entry; @record: receives the record's name.
 * Return: 1 and @record when it is, else 0.
 */
static int journal_entry_is_side(const char *name, char *record, size_t n)
{
 size_t nl = strlen(name), sl = strlen(WPE_JOURNAL_SIDE_SUFFIX);
 long long pid;

 if (nl <= sl || strcmp(name + nl - sl, WPE_JOURNAL_SIDE_SUFFIX) != 0 || nl - sl >= n)
  return 0;
 memcpy(record, name, nl - sl);
 record[nl - sl] = '\0';
 return journal_name_pid(record, &pid) && !wpe_write_record_is_leftover(record);
}

/**
 * journal_side_take - Look at a side folder the walk met: the record decides, or, with none, its writer.
 * @folder: the records' folder; @name: the entry; @record: the record's name.
 *
 * A side folder whose record is beside it is the record's: the walk steps over it.  One with no record whose
 * writer's pid is running is being made by a live editor and is left.  Any other is an orphan and goes.
 */
static void journal_side_take(const char *folder, const char *name, const char *record, WpeJournalSay say, void *data)
{
 char path[WPE_PATH_SIZE], beside[WPE_PATH_SIZE];
 struct stat st;
 long long pid = 0;
 WpeProcid writer;

 if (wpe_path_join(path, sizeof path, folder, name) != 0 || wpe_path_join(beside, sizeof beside, folder, record) != 0)
  return;
 if (lstat(beside, &st) == 0)
  return;
 if (journal_name_pid(record, &pid) && (!journal_name_judgeable(record) || journal_writer_runs(pid, &writer)))
  return;                            /* a writer of another pid namespace cannot be judged gone from here */
 journal_side_remove(path, say, data);
}

/** journal_leftover_remove - Take away what a killed write of a record left, by its path. */
static void journal_leftover_remove(const char *path, WpeJournalSay say, void *data)
{
 wpe_write_record_remove(path);
 if (say)
  say(JOURNAL_LEFTOVER_NOTE, data);
}

/** journal_say_unusable - Say that a record could not be used and was removed. */
static void journal_say_unusable(const char *why, WpeJournalSay say, void *data)
{
 char line[WPE_PATH_SIZE];

 if (say && WPE_FMT_SHOWN(line, JOURNAL_UNUSABLE_FMT, why) == WPE_FMT_OK)
  say(line, data);
}

/** journal_say_kept - Say that a record could not be read and was left. */
static void journal_say_kept(const char *why, WpeJournalSay say, void *data)
{
 char line[WPE_PATH_SIZE];

 if (say && WPE_FMT_SHOWN(line, JOURNAL_KEPT_FMT, why) == WPE_FMT_OK)
  say(line, data);
}

/**
 * journal_text_has_sign - Does @text begin with a word an editor writes a record with?
 * @text, @len: the bytes read.
 * Return: 1 for the magic word of a record or of the older head, else 0 (zeros, noise, a file of something else).
 */
static int journal_text_has_sign(const char *text, size_t len)
{
 size_t magic = strlen(WPE_JOURNAL_MAGIC), legacy = strlen(WPE_JOURNAL_LEGACY_NAME);

 return (len >= magic && memcmp(text, WPE_JOURNAL_MAGIC, magic) == 0) ||
        (len >= legacy && memcmp(text, WPE_JOURNAL_LEGACY_NAME, legacy) == 0);
}

/**
 * journal_take_one - Look at one record: leave it, replay it, or take it away.
 * @path: the record.
 *
 * What the user gets: a record this editor cannot open is said and kept (it may be readable again);
 * one that is read and is not a file of its own, or is empty or too large, or holds no magic word at all, is
 * said and removed; one with the magic word that it cannot parse, or of a kind it does not know, is left exactly as it is (a record of a newer or
 * an older editor is not this one's to destroy); one whose editor still runs is left; any other
 * is replayed and removed, unless its replay asks for it to be kept.
 */
static void journal_take_one(const char *path, WpeJournalSay say, void *data)
{
 char kind[WPE_JOURNAL_KIND_MAX], boot[WPE_JOURNAL_BOOT_MAX], *text;
 unsigned long version;
 unsigned long long pid;
 WpeProcidStart start;
 const char *why = "";
 size_t len;
 WpeJournalReplay replay;
 int answer, head;

 if (wpe_journal_read(path, &text, &len, &why) != 0) {
  if (strcmp(why, JOURNAL_WHY_NOT_OPENED) == 0)
   journal_say_kept(why, say, data);         /* not read is not malformed: its folder may still be the only way to it */
  else {
   journal_say_unusable(why, say, data);
   wpe_write_record_remove(path);
  }
  return;
 }
 replay = NULL;
 head = wpe_journal_head(text, kind, sizeof kind, &version, &pid, &start, boot, sizeof boot);
 if (head && !wpe_journal_owner_alive(pid, &start, boot))
  replay = journal_kind_find(kind);          /* a live editor's record is its own; no head, no kind: not ours */
 if (!replay && !head &&!journal_text_has_sign(text, len)) {
  journal_say_unusable(JOURNAL_WHY_NO_SIGN, say, data);   /* zeros or noise (a write the power cut) name no folder: they go */
  wpe_write_record_remove(path);
 }
 if (!replay) {
  free(text);
  return;
 }
 answer = replay(path, text, len, say, data);
 free(text);
 if (answer != WPE_JOURNAL_KEEP)
  journal_remove_with(path, say, data);
}

/** journal_entry_is_dead_leftover - Is @name the temporary file of a write cut by an editor that is gone? */
static int journal_entry_is_dead_leftover(const char *name)
{
 long long pid;
 WpeProcid writer;

 return wpe_write_record_is_leftover(name) && journal_name_pid(name, &pid) && journal_name_judgeable(name)
     && !journal_writer_runs(pid, &writer);
}

/** journal_show_running - Show @see the record at @path when it is of @kind and its editor is running. */
static void journal_show_running(const char *path, const char *want, WpeJournalSee see, void *data)
{
 char kind[WPE_JOURNAL_KIND_MAX], boot[WPE_JOURNAL_BOOT_MAX], *text;
 unsigned long version;
 unsigned long long pid;
 WpeProcidStart start;
 const char *why;
 size_t len;

 if (wpe_journal_read(path, &text, &len, &why) != 0)
  return;
 if (wpe_journal_head(text, kind, sizeof kind, &version, &pid, &start, boot, sizeof boot) &&
     strcmp(kind, want) == 0 && wpe_journal_owner_alive(pid, &start, boot))
  see(path, text, data);
 free(text);
}

/** wpe_journal_running_each - See we_journal.h. */
void wpe_journal_running_each(const char *folder, const char *kind, WpeJournalSee see, void *data)
{
 WpeReadAsk ask = WPE_READ_ASK_FOLDER(JOURNAL_READ_WHAT);
 WpeReadOutcome o;
 struct dirent *e;
 char path[WPE_PATH_SIZE];
 long long pid;
 DIR *d = wpe_read_folder(folder, &ask, &o);

 while (d && (e = readdir(d)) != NULL)
  if (journal_name_pid(e->d_name, &pid) && !wpe_write_record_is_leftover(e->d_name) &&
      wpe_path_join(path, sizeof path, folder, e->d_name) == 0)
   journal_show_running(path, kind, see, data);
 if (d)
  closedir(d);
}

/** wpe_journal_replay_all- See we_journal.h. */
void wpe_journal_replay_all(const char *folder, WpeJournalSay say, void *data)
{
 WpeReadAsk ask = WPE_READ_ASK_FOLDER(JOURNAL_READ_WHAT);
 WpeReadOutcome o;
 struct dirent *e;
 char path[WPE_PATH_SIZE], record[WPE_PATH_SIZE];
 long long pid;
 DIR *d = wpe_read_folder(folder, &ask, &o);

 if (!d)
  return;
 while ((e = readdir(d)) != NULL) {
  if (wpe_path_join(path, sizeof path, folder, e->d_name) != 0 || !journal_name_pid(e->d_name, &pid))
   continue;                                /* what is not named like a record is not ours to touch */
  if (journal_entry_is_side(e->d_name, record, sizeof record)) {
   journal_side_take(folder, e->d_name, record, say, data);       /* the record decides; the walk never reads a folder as one */
   continue;
  }
  if (wpe_write_record_is_leftover(e->d_name)) {
   if (journal_entry_is_dead_leftover(e->d_name))
    journal_leftover_remove(path, say, data);
   continue;
  }
  journal_take_one(path, say, data);
 }
 closedir(d);
}
