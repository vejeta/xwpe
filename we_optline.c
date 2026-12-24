/* we_optline.c -- the one owner of a text value written as a line of a
   settings file.  See we_optline.h for what the user gets. */

#include <ctype.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "we_optline.h"
#include "we_fmt.h"   /* WPE_FMT_CUT_MARK: the one mark of a cut list */

#define OPTLINE_DEL           0x7f
#define OPTLINE_FIRST_PRINT   0x20
#define OPTLINE_TAB           '\t'
#define OPTLINE_KEY_MAX       64
#define OPTLINE_SIG_PRIME     16777619UL
#define OPTLINE_SIG_SEP       0x1f
#define OPTLINE_HEADER_WORD   "a section name"
#define OPTLINE_REFUSED_MORE  WPE_FMT_CUT_MARK
#define OPTLINE_REFUSED_JOIN  ", "

static int optline_continues(const char *text);

/**
 * optline_byte_ok - May this byte stand inside a settings line?
 * @c: the byte; @tab_ok: whether a tab may.
 * Return: 1 when it may.
 */
static int optline_byte_ok(unsigned char c, int tab_ok)
{
 if (c == OPTLINE_TAB) return tab_ok;
 return c >= OPTLINE_FIRST_PRINT && c != OPTLINE_DEL;
}

/** wpe_optline_text_ok - See we_optline.h. */
int wpe_optline_text_ok(const char *v, int tab_ok)
{
 if (!v) return 1;
 for (; *v; v++)
  if (!optline_byte_ok((unsigned char)*v, tab_ok)) return 0;
 return 1;
}

/** wpe_optline_name_ok - See we_optline.h. */
int wpe_optline_name_ok(const char *v)
{
 return v && *v && wpe_optline_text_ok(v, 0);
}

/** wpe_optline_field_ok - See we_optline.h. */
int wpe_optline_field_ok(const char *v)
{
 if (!wpe_optline_text_ok(v, 0)) return 0;
 return !v || strchr(v, WPE_OPTLINE_JOIN_CHAR) == NULL;
}

/** wpe_optline_begin - See we_optline.h. */
void wpe_optline_begin(WpeOptLineW *w, const char *const *old, int nold)
{
 memset(w, 0, sizeof *w);
 w->old = old;
 w->nold = old ? nold : 0;
}

/** wpe_optline_section - See we_optline.h. */
void wpe_optline_section(WpeOptLineW *w, const char *name)
{
 size_t n = name ? strlen(name) : 0;

 if (n >= sizeof w->section) n = sizeof w->section - 1;
 if (n) memcpy(w->section, name, n);
 w->section[n] = '\0';
}

/**
 * optline_sign - Mix a refused key and value into the signature of the save.
 * @w: the save; @key, @value: what was refused (@value may be NULL).
 *
 * The sentence is said once for the same keys with the same values: another
 * value that is lost under the same key is news again.
 */
static void optline_sign(WpeOptLineW *w, const char *key, const char *value)
{
 const char *p;

 for (p = key; *p; p++) w->sig = (w->sig ^ (unsigned char)*p) * OPTLINE_SIG_PRIME;
 w->sig = (w->sig ^ OPTLINE_SIG_SEP) * OPTLINE_SIG_PRIME;
 for (p = value ? value : ""; *p; p++) w->sig = (w->sig ^ (unsigned char)*p) * OPTLINE_SIG_PRIME;
}

/**
 * optline_refuse - Remember that a setting could not be saved.
 * @w: the save; @key: the setting's key.
 *
 * Each key is kept once.  A list too long for its room ends in "...", so the
 * sentence never names a setting that is not in it by a cut name.
 */
static void optline_refuse(WpeOptLineW *w, const char *key)
{
 size_t used = strlen(w->refused), len = strlen(key), join = used ? strlen(OPTLINE_REFUSED_JOIN) : 0;
 size_t more = strlen(OPTLINE_REFUSED_MORE);
 const char *p;

 w->nrefused++;
 for (p = w->refused; (p = strstr(p, key)) != NULL; p += len)
  if ((p == w->refused || p[-1] == ' ') && (p[len] == '\0' || p[len] == ','))
   return;
 if (used + join + len + 1 > sizeof w->refused)
 {
  if (used + more + 1 <= sizeof w->refused && strstr(w->refused, OPTLINE_REFUSED_MORE) == NULL)
   memcpy(w->refused + used, OPTLINE_REFUSED_MORE, more + 1);
  return;
 }
 if (join) memcpy(w->refused + used, OPTLINE_REFUSED_JOIN, join);
 memcpy(w->refused + used + join, key, len + 1);
}

/**
 * optline_section_of - The section a "[name]" line opens.
 * @text: the line; @out: receives the name.
 * Return: 1 when the line is a header.
 */
static int optline_section_of(const char *text, char *out, size_t sz)
{
 const char *end;
 size_t n;

 while (isspace((unsigned char)*text)) text++;
 if (*text != '[') return 0;
 end = strchr(text, ']');
 if (!end) return 0;
 n = (size_t)(end - text - 1);
 if (n >= sz) n = sz - 1;
 memcpy(out, text + 1, n);
 out[n] = '\0';
 return 1;
}

/**
 * optline_key_matches - Does an old line carry @key, the way the reader sees it?
 * @text: the line; @key: the key; @value: receives the start of its value.
 * Return: 1 when the key before the first colon, blanks off, is @key.
 */
static int optline_key_matches(const char *text, const char *key, const char **value)
{
 const char *colon, *end;
 size_t klen = strlen(key);

 while (isspace((unsigned char)*text)) text++;
 colon = strchr(text, ':');
 if (!colon || colon == text) return 0;
 for (end = colon; end > text && isspace((unsigned char)end[-1]); end--)
  ;
 if ((size_t)(end - text) != klen || strncasecmp(text, key, klen) != 0) return 0;
 for (colon++; isspace((unsigned char)*colon); colon++)
  ;
 *value = colon;
 return 1;
}

/**
 * optline_first_field_is - Does a joined value start with @first and a '|'?
 * @value: the old value; @first: the field.
 */
static int optline_first_field_is(const char *value, const char *first)
{
 size_t n = strlen(first);

 return strncmp(value, first, n) == 0 && value[n] == WPE_OPTLINE_JOIN_CHAR;
}

/**
 * optline_old_line - The line the file had for a key, in the open section.
 * @w: the save; @key: the key; @first: the first field a joined value must
 * start with, or NULL.
 * Return: the line (the last one the reader would have kept), or NULL.
 */
static const char *optline_old_line(const WpeOptLineW *w, const char *key, const char *first)
{
 char current[WPE_OPTLINE_SECTION_MAX] = "";
 const char *found = NULL, *value;
 int i;

 for (i = 0; i < w->nold; i++)
 {
  const char *text = w->old[i];

  if (optline_section_of(text, current, sizeof current)) continue;
  if (strcmp(current, w->section) != 0) continue;
  if (!optline_key_matches(text, key, &value)) continue;
  if (first && !optline_first_field_is(value, first)) continue;
  found = text;
 }
 return found;
}

/**
 * optline_old_value - The value part of an old line.
 * @text: the line; @key: its key.
 */
static const char *optline_old_value(const char *text, const char *key)
{
 const char *value = "";

 (void)optline_key_matches(text, key, &value);
 return value;
}

/**
 * optline_keep_old - Write the line a refused setting had, if it had one.
 * @w: the save; @fp: the file; @key, @first: as optline_old_line; @value:
 * the refused value, or NULL for a joined one.
 *
 * An old line was read as one line, so it is safe to write back as it was.
 * When it already holds the very value that was refused, nothing is lost and
 * nothing is said: a file written by an older editor with such a byte keeps
 * it as it had it.
 */
static void optline_keep_old(WpeOptLineW *w, FILE *fp, const char *key, const char *first,
                             const char *value)
{
 const char *old = optline_old_line(w, key, first);

 if (old) fprintf(fp, "%s\n", old);
 if (old && value && strcmp(optline_old_value(old, key), value) == 0) return;
 optline_sign(w, key, value);
 optline_refuse(w, key);
}

/** wpe_optline_put - See we_optline.h. */
int wpe_optline_put(WpeOptLineW *w, FILE *fp, const char *key, const char *value, int tab_ok)
{
 if (!value) value = "";
 if (!wpe_optline_text_ok(value, tab_ok))
 {
  optline_keep_old(w, fp, key, NULL, value);
  return -1;
 }
 fprintf(fp, "%s : %s\n", key, value);
 return 0;
}

/** wpe_optline_put_extra - See we_optline.h. */
int wpe_optline_put_extra(WpeOptLineW *w, FILE *fp, const char *key, const char *value, int tab_ok)
{
 if (!value) value = "";
 if (!wpe_optline_text_ok(value, tab_ok))
 {
  optline_sign(w, key, value);
  optline_refuse(w, key);
  return -1;
 }
 fprintf(fp, "%s : %s\n", key, value);
 return 0;
}

/** wpe_optline_put_old - See we_optline.h. */
int wpe_optline_put_old(WpeOptLineW *w, FILE *fp, const char *key)
{
 const char *old = optline_old_line(w, key, NULL);

 if (old == NULL)
  return -1;
 fprintf(fp, "%s\n", old);
 return 0;
}

/** wpe_optline_put_encoded - See we_optline.h. */
int wpe_optline_put_encoded(WpeOptLineW *w, FILE *fp, const char *key, const char *stored)
{
 if (!stored) stored = "";
 if (strchr(stored, '\n') != NULL)
 {
  optline_keep_old(w, fp, key, NULL, stored);
  return -1;
 }
 fprintf(fp, "%s : %s\n", key, stored);
 return 0;
}

/**
 * optline_joined_ok - Can these fields be read back as these fields?
 * @f/@n: the fields.
 * Return: 1 when none holds a control byte or a '|' and the line fits.
 */
static int optline_joined_ok(const char *const *f, int n)
{
 size_t total = 0;
 int i;

 for (i = 0; i < n; i++)
 {
  if (!wpe_optline_field_ok(f[i])) return 0;
  total += (f[i] ? strlen(f[i]) : 0) + 1;
 }
 return total <= WPE_OPTLINE_JOIN_MAX;
}

/**
 * optline_join - The fields joined by "|" as a line would hold them.
 * @f/@n: the fields.
 * Return: the malloc'd text, or NULL out of memory (the caller then compares nothing).
 */
static char *optline_join(const char *const *f, int n)
{
 size_t total = 1, used = 0, len;
 char *text;
 int i;

 for (i = 0; i < n; i++) total += (f[i] ? strlen(f[i]) : 0) + 1;
 text = malloc(total);
 if (!text) return NULL;
 for (i = 0; i < n; i++)
 {
  if (i) text[used++] = WPE_OPTLINE_JOIN_CHAR;
  len = f[i] ? strlen(f[i]) : 0;
  if (len) memcpy(text + used, f[i], len);
  used += len;
 }
 text[used] = '\0';
 return text;
}

/** wpe_optline_put_joined - See we_optline.h. */
int wpe_optline_put_joined(WpeOptLineW *w, FILE *fp, const char *key, const char *const *f, int n)
{
 int i, first_ok = n > 0 && f[0] && wpe_optline_field_ok(f[0]);

 if (!optline_joined_ok(f, n) && first_ok)
 {
  char *joined = optline_join(f, n);

  optline_keep_old(w, fp, key, f[0], joined);
  free(joined);
  return -1;
 }
 if (!optline_joined_ok(f, n))
 {
  optline_sign(w, key, f[0]);
  optline_refuse(w, key);
  return -1;
 }
 fprintf(fp, "%s : ", key);
 for (i = 0; i < n; i++)
  fprintf(fp, "%s%s", i ? "|" : "", f[i] ? f[i] : "");
 fputc('\n', fp);
 return 0;
}

/** wpe_optline_put_value - See we_optline.h. */
int wpe_optline_put_value(WpeOptLineW *w, FILE *fp, const char *key, const char *sep,
                          const char *text, int tab_ok)
{
 if (!text) text = "";
 if (!wpe_optline_text_ok(text, tab_ok) || optline_continues(text))
 {
  optline_sign(w, key, text);
  optline_refuse(w, key);
  return -1;
 }
 if (sep) fputs(sep, fp);
 fputs(text, fp);
 return 0;
}

/**
 * optline_continues - Would a project line made of this text go on in the next?
 * @text: the value.
 * Return: 1 when it ends in a backslash: the reader joins the next line to it.
 */
static int optline_continues(const char *text)
{
 size_t n = strlen(text);

 return n > 0 && text[n - 1] == '\\';
}

/** wpe_optline_put_entry - See we_optline.h. */
int wpe_optline_put_entry(WpeOptLineW *w, FILE *fp, const char *key, const char *lead,
                          const char *text, int tab_ok)
{
 if (!text) text = "";
 if (!wpe_optline_text_ok(text, tab_ok) || optline_continues(text))
 {
  optline_sign(w, key, text);
  optline_refuse(w, key);
  return -1;
 }
 if (lead) fputs(lead, fp);
 fputs(text, fp);
 fputc('\n', fp);
 return 0;
}

/** wpe_optline_put_last_entry - See we_optline.h. */
int wpe_optline_put_last_entry(WpeOptLineW *w, FILE *fp, const char *key, const char *lead,
                               const char *text, int tab_ok, int ended)
{
 if (!text || !optline_continues(text) || !wpe_optline_text_ok(text, tab_ok))
  return wpe_optline_put_entry(w, fp, key, lead, text, tab_ok);
 if (lead) fputs(lead, fp);
 fputs(text, fp);
 if (ended) fputc('\n', fp);
 return 0;
}

/**
 * optline_old_assign - The line a project file had for a "KEY=" setting.
 * @w: the save; @key: the setting.
 * Return: the last such line that does not go on to the next one, or NULL.
 */
static const char *optline_old_assign(const WpeOptLineW *w, const char *key)
{
 const char *found = NULL;
 size_t klen = strlen(key), n;
 int i;

 for (i = 0; i < w->nold; i++)
 {
  const char *text = w->old[i];

  while (isspace((unsigned char)*text)) text++;
  if (strncmp(text, key, klen) != 0) continue;
  text += klen;
  while (*text == ' ' || *text == '\t') text++;
  if (*text != '=') continue;
  n = strlen(w->old[i]);
  if (n > 0 && w->old[i][n - 1] == '\\') continue;
  found = w->old[i];
 }
 return found;
}

/** wpe_optline_put_assign - See we_optline.h. */
int wpe_optline_put_assign(WpeOptLineW *w, FILE *fp, const char *key, const char *lead,
                           const char *text, int tab_ok)
{
 const char *old;

 if (!text) text = "";
 if (wpe_optline_text_ok(text, tab_ok) && !optline_continues(text))
 {
  fputs(lead, fp);
  fputs(text, fp);
  fputc('\n', fp);
  return 0;
 }
 old = optline_old_assign(w, key);
 if (old) fprintf(fp, "%s\n", old);
 optline_sign(w, key, text);
 optline_refuse(w, key);
 return -1;
}

/** wpe_optline_put_header - See we_optline.h. */
int wpe_optline_put_header(WpeOptLineW *w, FILE *fp, const char *name)
{
 if (!wpe_optline_name_ok(name) || strchr(name, ']') != NULL)
 {
  optline_refuse(w, OPTLINE_HEADER_WORD);
  return -1;
 }
 fprintf(fp, "[%s]\n", name);
 wpe_optline_section(w, name);
 return 0;
}

/** wpe_optline_refused - See we_optline.h. */
const char *wpe_optline_refused(const WpeOptLineW *w)
{
 return w->refused;
}

/** wpe_optline_put_quoted - See we_optline.h. */
void wpe_optline_put_quoted(WpeOptLineW *w, FILE *fp, const char *key, const char *text)
{
 (void)w;
 fprintf(fp, "%s=\t'", key);
 for (; text && *text; text++)
 {
  if (*text == '\n')
   fputs("\\n", fp);
  else if (*text == '\r')
   fputs("\\r", fp);
  else if (*text == '\\' || *text == '\'' || *text == '"')
  {
   fputc('\\', fp);
   fputc(*text, fp);
  }
  else
   fputc(*text, fp);
 }
 fputs("'\n", fp);
}

/** wpe_optline_put_comment - See we_optline.h. */
size_t wpe_optline_put_comment(FILE *fp, const char *text)
{
 size_t n = 0;

 for (; text && *text; text++, n++)
  fputc(optline_byte_ok((unsigned char)*text, 1) ? *text : '?', fp);
 return n;
}
