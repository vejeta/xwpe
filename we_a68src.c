/* The source files of an Algol 68 program, and which of them a line is in:
 * see we_a68src.h.  Nothing here draws or talks to a68g.
 */
#include <ctype.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "we_a68src.h"
#include "we_path.h"
#include "we_read.h"
#include "we_utf8.h"

/* A source larger than this is not one a person wrote. */
#define A68_TEXT_MAX (4 * 1024 * 1024)
/* What the reader calls the file when it cannot read it. */
#define A68_WHAT "source"
/* a68g writes a letter outside ASCII as a backslash and two hex digits. */
#define A68_ESCAPE_LEN 3

char *wpe_a68_text(const char *path)
{
	WpeReadAsk ask = WPE_READ_ASK_NAMED_BOUNDED(A68_WHAT, (size_t)A68_TEXT_MAX);
	WpeReadOutcome o;
	size_t len;

	return (wpe_read_text(path, &ask, &len, &o));
}

/**
 * a68_fold_path - Take "." and "name/.." out of @path, in place, so a file
 * reached over another folder has the path its window has.
 */
static void a68_fold_path(char *path)
{
	char *in = path, *out = path;
	size_t len;

	while (*in) {
		len = strcspn(in + 1, "/") + 1;
		if (len == 3 && !strncmp(in, "/..", len)) {
			while (out > path && *--out != '/')
				;
		} else if (!(len == 2 && !strncmp(in, "/.", len)) && len > 1) {
			memmove(out, in, len);
			out += len;
		}
		in += len;
	}
	*out = '\0';
}

/**
 * a68_has_file - Is @path among the files already?
 */
static int a68_has_file(const WpeA68Files *s, const char *path)
{
	int i;

	for (i = 0; i < s->n; i++)
		if (!strcmp(s->file[i].path, path))
			return (1);
	return (0);
}

/**
 * a68_add_file - Read the file at @path into @s, once.
 * Return: 1 when it is there afterwards.
 */
static int a68_add_file(WpeA68Files *s, const char *path)
{
	WpeA68File f;

	if (a68_has_file(s, path))
		return (1);
	if (s->n >= WPE_A68_FILES_MAX)
		return (0);
	f.text = wpe_a68_text(path);
	if (f.text == NULL)
		return (0);
	f.path = wpe_path_dup(path);
	if (f.path == NULL) {
		free(f.text);
		return (0);
	}
	s->file[s->n++] = f;
	return (1);
}

/**
 * a68_add_named - Read the file a pragmat in file @from names.
 * @name, @len: the name as it is written.
 *
 * A relative name is looked for beside the file that names it, then beside
 * the program.
 */
static void a68_add_named(WpeA68Files *s, int from, const char *name, size_t len)
{
	char leaf[WPE_PATH_SIZE], dir[WPE_PATH_SIZE], path[WPE_PATH_SIZE];
	int k, beside[2];

	if (len == 0 || len >= sizeof leaf)
		return;
	memcpy(leaf, name, len);
	leaf[len] = '\0';
	if (leaf[0] == '/') {
		a68_fold_path(leaf);
		(void)a68_add_file(s, leaf);
		return;
	}
	beside[0] = from;
	beside[1] = 0;
	for (k = 0; k < 2; k++) {
		if (wpe_path_folder(dir, sizeof dir, s->file[beside[k]].path) ||
		    wpe_path_join(path, sizeof path, dir, leaf))
			continue;
		if (path[0] == '/')
			a68_fold_path(path);
		if (a68_add_file(s, path))
			return;
	}
}

/**
 * a68_word_at - Is the word @word at @p, in capitals or not, a word of its
 * own in @text?
 */
static int a68_word_at(const char *text, const char *p, const char *word)
{
	size_t len = strlen(word);

	if (strncasecmp(p, word, len) || e_utf8_is_name_byte((unsigned char)p[len]))
		return (0);
	return (p == text || !e_utf8_is_name_byte((unsigned char)p[-1]));
}

/**
 * a68_named_after - The quoted name that follows @p after blanks.
 * @len: receives its length.
 * Return: where it starts, or NULL when no name follows.
 */
static const char *a68_named_after(const char *p, size_t *len)
{
	const char *end;
	char quote;

	while (isspace((unsigned char)*p))
		p++;
	quote = *p;
	if (quote != '"' && quote != '\'')
		return (NULL);
	p++;
	end = strchr(p, quote);
	if (end == NULL)
		return (NULL);
	*len = (size_t)(end - p);
	return (p);
}

/**
 * a68_add_read_by - Read the files that file @from names after "read" or
 * "include".
 *
 * The words are looked for anywhere: one in a comment adds a file no stop
 * is in, which does no harm, as a stop's text must be in the file.
 */
static void a68_add_read_by(WpeA68Files *s, int from)
{
	static const char *const words[] = { "read", "include" };
	const char *text = s->file[from].text, *p, *name;
	size_t k, len;

	for (p = text; *p; p++)
		for (k = 0; k < sizeof words / sizeof words[0]; k++) {
			if (!a68_word_at(text, p, words[k]))
				continue;
			name = a68_named_after(p + strlen(words[k]), &len);
			if (name != NULL)
				a68_add_named(s, from, name, len);
		}
}

void wpe_a68_files_free(WpeA68Files *s)
{
	while (s->n > 0) {
		s->n--;
		free(s->file[s->n].path);
		free(s->file[s->n].text);
	}
}

void wpe_a68_files_read(WpeA68Files *s, const char *path)
{
	int i;

	wpe_a68_files_free(s);
	if (!a68_add_file(s, path))
		return;
	for (i = 0; i < s->n; i++)
		a68_add_read_by(s, i);
}

/**
 * a68_next_letter - The next character of a line that a68g shows as it is.
 * @p: where to look, moved past it.
 * Return: the character, or 0 at the line's end.
 */
static int a68_next_letter(const char **p)
{
	unsigned char c;

	while ((c = (unsigned char)**p) != '\0' && c != '\n') {
		if (c == '\\' && isxdigit((unsigned char)(*p)[1]) &&
		    isxdigit((unsigned char)(*p)[2])) {
			*p += A68_ESCAPE_LEN;
			continue;
		}
		(*p)++;
		if (c < 0x80 && isgraph(c))
			return (c);
	}
	return (0);
}

int wpe_a68_line_is(const char *text, int line, const char *row, int cut)
{
	int want, have;

	while (--line > 0) {
		text = strchr(text, '\n');
		if (text == NULL)
			return (0);
		text++;
	}
	do {
		want = a68_next_letter(&row);
		have = a68_next_letter(&text);
	} while (want && want == have);
	return (want == have || (cut && !want));
}
