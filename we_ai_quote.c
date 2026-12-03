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
