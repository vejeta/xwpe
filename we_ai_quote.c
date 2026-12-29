/* we_ai_quote.c -- the one quoter of a word the assistant hands to /bin/sh.
 *
 * Every word the assistant puts in a shell command is quoted here, so a name
 * with a space or a quote in it reaches the command as the one word it is.
 */
#include <stdlib.h>
#include <string.h>

#include "we_ai.h"

/**
 * wpe_ai_shell_quote - Single-quote one argument for /bin/sh.
 * @dst/@sz: the quoted result; @src: the argument as the user knows it.
 *
 * Every path the assistant hands to a shell goes through this, so a file
 * called "a b.c" or "it's.c" reaches the command as that one file instead of
 * being split at the space or ending the quote early.  An embedded single
 * quote is written as '\'' , the only way to carry one inside single quotes.
 */
void wpe_ai_shell_quote(char *dst, size_t sz, const char *src)
{
 size_t o = 0;
 if (sz < 3) { if (sz) dst[0] = '\0'; return; }
 dst[o++] = '\'';
 for (; *src && o + 5 < sz; src++) {
  if (*src == '\'') { memcpy(dst + o, "'\\''", 4); o += 4; }
  else dst[o++] = *src;
 }
 dst[o++] = '\'';
 dst[o] = '\0';
}

/**
 * wpe_ai_shell_quote_dup - One shell word of any length, in memory of its own.
 * @src: the argument as the user knows it.
 *
 * A grep pattern of the model's, however long, reaches /bin/sh as exactly one
 * word and is never cut to fit an array, so what runs is what the model wrote.
 * The quote rule is the one wpe_ai_shell_quote writes (an embedded quote as
 * four bytes), so there is still one rule.
 * Return: the word (free it), NULL when memory ran out.
 */
char *wpe_ai_shell_quote_dup(const char *src)
{
 size_t room = WPE_AI_QUOTE_GROWTH * strlen(src) + WPE_AI_QUOTE_SLACK;
 char *dst = malloc(room);
 if (!dst) return NULL;
 wpe_ai_shell_quote(dst, room, src);
 return dst;
}

/* The marks by which the shell reads a line as something else than its words: quotes, escapes, expansions,
   pipes, redirections, groups, patterns and comments.  One of them anywhere and the line is not read here. */
#define SHELL_NOT_PLAIN "'\"\\$`|()<>{}[]*?~#"
#define SHELL_BLANKS " \t"

/** shell_line_is_plain - Does the line hold only words, blanks and the separators &&, ; and newline? */
static int shell_line_is_plain(const char *line)
{
 const char *p;

 for (p = line; *p; p++) {
  if (strchr(SHELL_NOT_PLAIN, *p) || ((unsigned char)*p < ' ' && *p != '\t' && *p != '\n'))
   return 0;
  if (*p == '&' && *++p != '&')
   return 0;                     /* a lone one puts the part before it beside the rest */
 }
 return 1;
}

/** shell_part_says - Are the words of the part from @p to @end exactly @argv? */
static int shell_part_says(const char *p, const char *end, int argc, char *const *argv)
{
 int i;

 for (i = 0; p < end; i++) {
  size_t len;

  p += strspn(p, SHELL_BLANKS);
  if (p >= end)
   break;
  len = strcspn(p, SHELL_BLANKS "&;\n");
  if (i >= argc || strlen(argv[i]) != len || memcmp(argv[i], p, len))
   return 0;
  p += len;
 }
 return i == argc;
}

/**
 * wpe_ai_shell_plain_part - Which part of a command line is exactly these words?
 * @line: the command line; @argc/@argv: the words of one program call.
 *
 * What the user gets: a call is taken for one they allowed only when the line they saw says it in plain words.
 * Every doubt says no, and they are asked.
 * Return: the number of the part, from 0, or -1.
 */
int wpe_ai_shell_plain_part(const char *line, int argc, char *const *argv)
{
 const char *p = line;
 int part, found = -1;

 if (!line || argc < 1 || !shell_line_is_plain(line))
  return -1;
 for (part = 0; *p; part++) {
  const char *end = p + strcspn(p, "&;\n");

  if (part >= WPE_AI_SHELL_PARTS_MAX)
   return -1;
  if (shell_part_says(p, end, argc, argv)) {
   if (found >= 0)
    return -1;
   found = part;
  }
  p = end + (*end == '&' ? 2 : *end != '\0');
 }
 return found;
}
