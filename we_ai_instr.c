/* we_ai_instr.c -- see we_ai_instr.h. */
#include <errno.h>
#include <stdlib.h>
#include <string.h>

#include "we_ai_instr.h"
#include "we_fmt.h"
#include "we_journal.h"
#include "we_path.h"
#include "we_read.h"

#define INSTR_FNV_BASIS     14695981039346656037ULL
#define INSTR_FNV_PRIME     1099511628211ULL
#define INSTR_ABSENT        "-"
#define INSTR_HASH_CHARS    17           /* 16 hex digits and the NUL */
#define INSTR_RECORD_MAX    4096
#define INSTR_LINE_MAX      512
#define INSTR_LEAF_MAX      64
#define INSTR_NAME_SEP      ", "
#define INSTR_REMOVED_LEAD  "removed: "
#define INSTR_GROUP_SEP     "; "

/** instr_fnv - The FNV-1a hash of @len bytes of @text, continuing from @h. */
static unsigned long long instr_fnv(unsigned long long h, const char *text, size_t len)
{
 size_t i;

 for (i = 0; i < len; i++) {
  h ^= (unsigned char)text[i];
  h *= INSTR_FNV_PRIME;
 }
 return h;
}

/** instr_file_word - What a file holds, as a word of hex digits, or "-" when it is not a readable file there.
    Return: 0, or -1 when the read was given up: nothing is known of the file then. */
static int instr_file_word(const char *folder, const char *name, char *word, size_t n)
{
 char path[WPE_PATH_SIZE];
 WpeReadAsk ask = WPE_READ_ASK_NAMED_CUT("instructions", WPE_AI_INSTR_READ_MAX);
 WpeReadOutcome o;
 size_t len = 0;
 char *text;

 (void)wpe_fmt_shown(word, n, "%s", INSTR_ABSENT);
 if (wpe_path_join(path, sizeof path, folder, name) != 0)
  return 0;
 text = wpe_read_text(path, &ask, &len, &o);
 if (!text)
  return (o.why == WPE_READ_REFUSED_BY_SYSTEM && o.err == ECANCELED) ? -1 : 0;
 (void)wpe_fmt_shown(word, n, "%016llx", instr_fnv(INSTR_FNV_BASIS, text, len));
 free(text);
 return 0;
}

/** instr_record_path - The record of @folder in @state_dir: "instr-<hash of the folder's name>". */
static int instr_record_path(const char *state_dir, const char *folder, char *path, size_t n)
{
 char leaf[INSTR_LEAF_MAX];

 (void)WPE_FMT_SHOWN(leaf, "instr-%016llx", instr_fnv(INSTR_FNV_BASIS, folder, strlen(folder)));
 return wpe_path_join(path, n, state_dir, leaf);
}

/** instr_old_word - The word the record holds for @name, or "" when it names none. */
static void instr_old_word(const char *record, const char *name, char *word, size_t n)
{
 char want[INSTR_LINE_MAX];
 const char *at, *end;
 size_t k;

 word[0] = '\0';
 (void)WPE_FMT_SHOWN(want, "%s ", name);
 for (at = record; at && *at; at = *end ? end + 1 : end) {
  end = strchr(at, '\n');
  if (!end)
   end = at + strlen(at);
  if (strncmp(at, want, strlen(want)) != 0 || (size_t)(end - at) <= strlen(want))
   continue;
  k = (size_t)(end - at) - strlen(want);
  if (k < n) {
   memcpy(word, at + strlen(want), k);
   word[k] = '\0';
  }
  return;
 }
}

/** instr_list_add - Add @name to a list builder, after ", " when it already holds one. */
static void instr_list_add(WpeFmtText *list, const char *name)
{
 if (wpe_fmt_len(list) > 0)
  wpe_fmt_add(list, INSTR_NAME_SEP);
 wpe_fmt_add(list, "%s", name);
}

/** instr_list_end - Close a list builder; a list that could not be made is empty. */
static void instr_list_end(WpeFmtText *list, char *text)
{
 if (wpe_fmt_end(list, NULL) == WPE_FMT_FAILED)
  text[0] = '\0';
}

/** instr_record_add -Add the line "<name> <word>" of the new record to @now. */
static void instr_record_add(WpeFmtText *now, const char *name, const char *word)
{
 wpe_fmt_add(now, "%s %s\n", name, word);
}

int wpe_ai_instr_changed(const char *state_dir, const char *folder, const char *const *names, size_t n,
                         char *told, size_t toldn)
{
 char path[WPE_PATH_SIZE], now[INSTR_RECORD_MAX], word[INSTR_HASH_CHARS], old[INSTR_HASH_CHARS + 1];
 char changed_names[WPE_AI_INSTR_NAMES_MAX], gone_names[WPE_AI_INSTR_NAMES_MAX];
 char *before = NULL;
 const char *why = NULL;
 WpeFmtText record, changed, gone, said;
 size_t i, blen = 0, rlen = 0, ndiff = 0;
 int known;

 if (toldn)
  told[0] = '\0';
 if (!state_dir || !state_dir[0] || instr_record_path(state_dir, folder, path, sizeof path) != 0)
  return -1;
 known = wpe_journal_read(path, &before, &blen, &why) == 0;
 wpe_fmt_begin_shown(&record, now, sizeof now);
 wpe_fmt_begin_shown(&changed, changed_names, sizeof changed_names);
 wpe_fmt_begin_shown(&gone, gone_names, sizeof gone_names);
 for (i = 0; i < n; i++) {
  if (instr_file_word(folder, names[i], word, sizeof word) != 0) {
   free(before);                      /* a file that was not read is not gone: judge nothing, keep the record */
   return -1;
  }
  instr_record_add(&record, names[i], word);
  if (!known)
   continue;
  instr_old_word(before, names[i], old, sizeof old);
  if (strcmp(old, word) == 0)
   continue;
  ndiff++;
  if (strcmp(word, INSTR_ABSENT) == 0)
   instr_list_add(&gone, names[i]);
  else
   instr_list_add(&changed, names[i]);
 }
 free(before);
 instr_list_end(&changed, changed_names);
 instr_list_end(&gone, gone_names);
 wpe_fmt_begin_shown(&said, told, toldn);
 wpe_fmt_add(&said, "%s", changed_names);
 if (gone_names[0] && changed_names[0])
  wpe_fmt_add(&said, INSTR_GROUP_SEP);
 if (gone_names[0])
  wpe_fmt_add(&said, INSTR_REMOVED_LEAD "%s", gone_names);
 if (toldn)
  instr_list_end(&said, told);
 if (wpe_fmt_end(&record, &rlen) == WPE_FMT_FAILED || wpe_journal_write_whole(path, now, rlen) != 0)
  return -1;
 return ndiff ? 1 : 0;
}
