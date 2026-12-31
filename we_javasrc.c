/* we_javasrc.c -- what a Java source says of the classes javac makes of it.
 *
 * One pass over the file's words and marks, past comments, strings and text
 * blocks.  Every brace is kept with the class it opens, if it opens one, and
 * a class is named as javac names its .class file (JLS 13.1): a member is
 * Outer$Name, a class inside a method Outer$1Name, one without a name Outer$1.
 */
#include <ctype.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "we_fmt.h"
#include "we_javasrc.h"
#include "we_path.h"
#include "we_read.h"
#include "we_utf8.h"

#define JAVA_NAME_MAX   WPE_PATH_SIZE   /* a class file's name with its folders */
#define JAVA_WORD_MAX   256
#define JAVA_SIZE_MAX   (32 << 20)  /* no source is larger */
#define JAVA_READ_WHAT  "Java source"
#define JAVA_OPEN_MAX   4096        /* no program nests deeper, */
#define JAVA_CLASS_MAX  32768       /* or has more classes in a file */
#define JAVA_FIRST_ROOM 16
#define JAVA_TEXT_MARK  "\"\"\""    /* opens and closes a text block */
#define JAVA_NO_CLASS   (-1)
#define JAVA_PACKAGE_SEP '.'
#define JAVA_DIR_SEP     '/'
#define JAVA_BUILT_WHAT  "Java class"
#define JAVA_KIND_TEXT   1          /* the kind of a class file's constant */
#define JAVA_SIZE_TWICE  8          /* a constant of 8 bytes counts for two */
#define JAVA_NO_NAME     (-1)

/* One class of the file. */
typedef struct {
	char *name;                 /* "Main$Inner" */
	char *simple;               /* "Inner", "" for one without a name */
	int in;                     /* the class it is written in, or JAVA_NO_CLASS */
	int member;                 /* 1: declared right in it, not in a method */
	int number;                 /* the 1 of "Main$1" as the file counts, 0 for
	                               a member */
	int built;                  /* the same as javac gave it */
	int settled;                /* 1: the class files were asked for it */
	int first, last;            /* its lines */
} JavaClass;

/* An open brace or parenthesis. */
typedef struct {
	char mark;                  /* '{' or '(' */
	int cls;                    /* the class whose body it opens, or JAVA_NO_CLASS */
	int constants;              /* 1: the constants of an enum are being read */
	int made;                   /* 1: the parenthesis of a "new X(" */
	int making;                 /* 1: an annotation's, inside "new @N(1) X" */
} JavaOpen;

struct WpeJavaSource {
	char package[JAVA_NAME_MAX];
	JavaClass *cls;
	int n, room;
	int loose;                  /* 1: methods stand in the file with no class
	                               around them */
	char around[JAVA_NAME_MAX]; /* the class javac puts those in, or "" */
	time_t written;             /* when the file was, 0 for a text */
};

typedef struct {
	WpeJavaSource *s;
	const char *at, *end;
	int line;
	JavaOpen *braces;
	int nopen, room;
	/* what the words before say of the next brace */
	char name[JAVA_WORD_MAX];   /* the class just declared, "" for none */
	int name_line, name_depth, name_enum;
	int declares;               /* 1: the next word is a class's name */
	int declares_enum;
	int making;                 /* 1: after "new", before its parenthesis */
	int angles;                 /* the open "<" of what is made */
	int made;                   /* 1: right after the parenthesis of a "new" */
	int dot;                    /* 1: right after a dot, or the "@" of what is made */
	int annotates;              /* 1: an annotation stands before what is made */
	int taken;                  /* the line of the word or mark before */
	int failed;                 /* out of memory, or no program: the rest is not read */
} JavaScan;

/**
 * java_room - Make room for one more element in a list that grows.
 * @list: the list; @n: its elements; @room: what it has room for; @size: one's.
 * Return: 1, or 0 out of memory (the list stays as it is).
 */
static int java_room(void **list, int n, int *room, size_t size)
{
	int more = *room ? *room * 2 : JAVA_FIRST_ROOM;
	void *grown;

	if (n < *room)
		return 1;
	if (*room > INT_MAX / 2)
		return 0;
	grown = realloc(*list, (size_t)more * size);
	if (!grown)
		return 0;
	*list = grown;
	*room = more;
	return 1;
}

/** java_starts - Do the bytes to be read start with @mark? */
static int java_starts(const JavaScan *j, const char *mark)
{
	size_t len = strlen(mark);

	return (size_t)(j->end - j->at) >= len && !memcmp(j->at, mark, len);
}

/** java_skip_to - Pass everything up to and with @mark; @escapes: a backslash
 * takes the byte after it along. */
static void java_skip_to(JavaScan *j, const char *mark, int escapes)
{
	while (j->at < j->end && !java_starts(j, mark)) {
		if (escapes && *j->at == '\\' && j->at + 1 < j->end)
			j->at++;
		if (*j->at == '\n')
			j->line++;
		j->at++;
	}
	if (j->at < j->end)
		j->at += strlen(mark);
}

/** java_skip_quoted - Pass a string or a character, up to and with the @quote
 * that ends it.  One the user has not closed yet ends with its line, so the
 * classes below it are still read. */
static void java_skip_quoted(JavaScan *j, char quote)
{
	while (j->at < j->end && *j->at != '\n' && *j->at != quote) {
		if (*j->at == '\\' && j->at + 1 < j->end && j->at[1] != '\n')
			j->at++;
		j->at++;
	}
	if (j->at < j->end && *j->at == quote)
		j->at++;
}

/**
 * java_skip_dead - Pass what holds no word and no mark: a blank, a comment, a
 * string, a text block, a character.
 * Return: 1 when something was passed.
 */
static int java_skip_dead(JavaScan *j)
{
	if (isspace((unsigned char)*j->at)) {
		if (*j->at++ == '\n')
			j->line++;
		return 1;
	}
	if (java_starts(j, "//")) {
		while (j->at < j->end && *j->at != '\n')
			j->at++;
		return 1;
	}
	if (java_starts(j, "/*")) {
		j->at += strlen("/*");
		java_skip_to(j, "*/", 0);
		return 1;
	}
	if (java_starts(j, JAVA_TEXT_MARK)) {
		j->at += strlen(JAVA_TEXT_MARK);
		java_skip_to(j, JAVA_TEXT_MARK, 1);
		return 1;
	}
	if (*j->at == '"' || *j->at == '\'') {
		char quote = *j->at++;

		java_skip_quoted(j, quote);
		return 1;
	}
	return 0;
}

/** java_word_byte - May @c be part of a name? */
static int java_word_byte(char c)
{
	return e_utf8_is_name_byte((unsigned char)c) || c == '$';
}

/** java_word - Read the name that starts here, cut to what fits @out. */
static void java_word(JavaScan *j, char *out, size_t n)
{
	size_t len = 0;

	for (; j->at < j->end && java_word_byte(*j->at); j->at++)
		if (len + 1 < n)
			out[len++] = *j->at;
	out[len] = '\0';
}

/** java_class_open - The class whose body the reader is in, or JAVA_NO_CLASS;
 * @right_in: receives 1 when no method's brace lies between. */
static int java_class_open(const JavaScan *j, int *right_in)
{
	int i;

	for (i = j->nopen - 1; i >= 0 && j->braces[i].cls == JAVA_NO_CLASS; i--)
		;
	*right_in = (i == j->nopen - 1);
	if (i < 0)
		return JAVA_NO_CLASS;
	return j->braces[i].cls;
}

/** java_next_number - The number of the next class of the simple name @simple
 * in the methods of the class @in.  Read from the last class back, so a file
 * with very many classes without a name is read at once. */
static int java_next_number(const WpeJavaSource *s, int in, const char *simple)
{
	int i;

	for (i = s->n - 1; i >= 0; i--)
		if (s->cls[i].in == in && !s->cls[i].member &&
		    !strcmp(s->cls[i].simple, simple))
			return s->cls[i].number + 1;
	return 1;
}

/** java_class_name - The name javac gives the class @simple, that is @c. */
static WPE_FMT_MUST_READ int java_class_name(const WpeJavaSource *s, const JavaClass *c,
                                             const char *simple, char *out, size_t n)
{
	const char *in = c->in == JAVA_NO_CLASS ? s->around : s->cls[c->in].name;
	const char *sep = in[0] ? "$" : "";

	if (c->member)
		return wpe_fmt_whole(out, n, "%s%s%s", in, sep, simple);
	return wpe_fmt_whole(out, n, "%s%s%d%s", in, sep, c->built, simple);
}

/** java_rename - Name the class @c anew, after what is known of it now. */
static void java_rename(const WpeJavaSource *s, JavaClass *c)
{
	char name[JAVA_NAME_MAX];
	char *now;

	if (java_class_name(s, c, c->simple, name, sizeof name) != WPE_FMT_OK ||
	    !(now = strdup(name)))
		return;
	free(c->name);
	c->name = now;
}

/**
 * java_class_add - Note the class whose body opens here.
 * @simple: its name, "" for none; @first: its first line.
 * Return: its index, or JAVA_NO_CLASS out of memory.
 */
static int java_class_add(JavaScan *j, const char *simple, int first)
{
	WpeJavaSource *s = j->s;
	char name[JAVA_NAME_MAX];
	int right_in, in = java_class_open(j, &right_in);
	JavaClass c = { NULL, NULL, in, right_in && simple[0], 0, 0, 0, first, INT_MAX };

	if (!c.member)
		c.built = c.number = java_next_number(s, in, simple);
	if (java_class_name(s, &c, simple, name, sizeof name) != WPE_FMT_OK ||
	    !java_room((void **)&s->cls, s->n, &s->room, sizeof *s->cls))
		return JAVA_NO_CLASS;
	c.name = strdup(name);
	c.simple = strdup(simple);
	if (!c.name || !c.simple) {
		free(c.name);
		free(c.simple);
		j->failed = 1;
		return JAVA_NO_CLASS;
	}
	s->cls[s->n] = c;
	return s->n++;
}

/** java_in_constants - Is the reader among the constants of an enum, where a
 * brace opens the body of one? */
static int java_in_constants(const JavaScan *j)
{
	return j->nopen > 0 && j->braces[j->nopen - 1].constants;
}

/** java_open - A brace or a parenthesis opens. */
static void java_open(JavaScan *j, char mark)
{
	JavaOpen o = { mark, JAVA_NO_CLASS, 0, 0, 0 };

	if (mark == '(') {
		o.made = j->making && !j->annotates;
		o.making = j->making && j->annotates;
	}
	else if (j->name[0] && j->nopen == j->name_depth) {
		o.cls = java_class_add(j, j->name, j->name_line);
		o.constants = j->name_enum;
		j->name[0] = '\0';
	}
	else if (j->made || java_in_constants(j))
		/* the line that opens it is the statement's that makes it */
		o.cls = java_class_add(j, "", j->line + 1);
	else if (j->nopen == 0)
		j->s->loose = 1;
	if (j->nopen == JAVA_OPEN_MAX || j->s->n == JAVA_CLASS_MAX ||
	    !java_room((void **)&j->braces, j->nopen, &j->room, sizeof *j->braces)) {
		j->failed = 1;
		return;
	}
	j->braces[j->nopen++] = o;
}

/** java_last_line - The last line of the class @c, whose brace closes here.
 * When that brace starts its line, the rest of the line is the statement's
 * that made a class without a name ("}.start();"). */
static int java_last_line(const JavaScan *j, const JavaClass *c)
{
	if (!c->simple[0] && j->taken < j->line)
		return j->line - 1;
	return j->line;
}

/** java_close - A brace or a parenthesis closes. */
static void java_close(JavaScan *j)
{
	JavaClass *c;
	JavaOpen *o;

	if (j->nopen == 0)
		return;
	o = &j->braces[--j->nopen];
	if (o->cls != JAVA_NO_CLASS) {
		c = &j->s->cls[o->cls];
		c->last = java_last_line(j, c);
	}
	j->made = o->made;
	j->making |= o->making;
}

/** java_package - Read the name after "package", to its semicolon. */
static void java_package(JavaScan *j)
{
	char word[JAVA_WORD_MAX];
	WpeFmtText t;
	int part = 1;               /* 1: a name comes next, 0: a dot or the end */

	wpe_fmt_begin_whole(&t, j->s->package, sizeof j->s->package);
	while (j->at < j->end && *j->at != ';') {
		if (java_skip_dead(j))
			continue;
		if (!part && *j->at == JAVA_PACKAGE_SEP) {
			wpe_fmt_add(&t, "%c", *j->at++);
			part = 1;
			continue;
		}
		if (!part || !java_word_byte(*j->at))
			break;
		part = 0;
		java_word(j, word, sizeof word);
		wpe_fmt_add(&t, "%s", word);
	}
	if (wpe_fmt_end(&t, NULL) != WPE_FMT_OK || j->at == j->end || *j->at != ';')
		j->s->package[0] = '\0';
}

/** java_declares - Does @word declare a class whose name comes next? */
static int java_declares(const char *word)
{
	return !strcmp(word, "class") || !strcmp(word, "interface") ||
	       !strcmp(word, "enum") || !strcmp(word, "record");
}

/** java_take_word - One word of the source. */
static void java_take_word(JavaScan *j)
{
	char word[JAVA_WORD_MAX];
	int after_dot = j->dot;

	java_word(j, word, sizeof word);
	j->dot = 0;
	j->made = 0;
	if (!after_dot)
		j->annotates = 0;
	if (j->declares && !strcmp(word, "instanceof")) {
		j->declares = 0;    /* a variable called record */
		return;
	}
	if (j->declares) {
		memcpy(j->name, word, sizeof j->name);
		j->name_line = j->line;
		j->name_depth = j->nopen;
		j->name_enum = j->declares_enum;
		j->declares = 0;
		return;
	}
	if (after_dot && strcmp(word, "new"))
		return;
	if (!strcmp(word, "package") && j->nopen == 0 && j->s->n == 0)
		java_package(j);
	else if (!strcmp(word, "new")) {
		j->making = 1;
		j->angles = 0;
	}
	else if (java_declares(word)) {
		j->declares = 1;
		j->declares_enum = !strcmp(word, "enum");
	}
}

/** java_making - Follow what is made after "new" over the mark @c: its type's
 * "<...>" is passed whole, an array or the end of a statement makes no class. */
static void java_making(JavaScan *j, char c)
{
	if (c == '<')
		j->angles++;
	if (c == '>')
		j->angles--;
	if (c == '(' || c == '{' || c == ';' || c == ')' || (c == '[' && j->angles == 0))
		j->making = j->annotates = 0;
}

/** java_take_mark - One mark of the source. */
static void java_take_mark(JavaScan *j)
{
	char c = *j->at++;

	j->annotates |= (c == '@' && j->making);
	j->dot = (c == '.' || (c == '@' && j->making));
	j->declares = 0;            /* "record(" and "record =" declare nothing */
	if ((c == ';' || c == '=') && j->nopen <= j->name_depth)
		j->name[0] = '\0';  /* nor does "record r = " */
	if (c == '{' || c == '(')
		java_open(j, c);
	if (c == ';' && java_in_constants(j))
		j->braces[j->nopen - 1].constants = 0;
	java_making(j, c);
	j->made = 0;
	if (c == '}' || c == ')')
		java_close(j);
}

/** java_name_loose - Put the classes of a file whose main has no class around
 * it into the class javac names by the file, @file. */
static void java_name_loose(JavaScan *j, const char *file)
{
	WpeJavaSource *s = j->s;
	int i;

	if (WPE_FMT_WHOLE(s->around, "%s", file) != WPE_FMT_OK)
		return;
	for (i = 0; i < s->n; i++)
		java_rename(s, &s->cls[i]);
}

WpeJavaSource *wpe_javasrc_of_text(const char *text, size_t len, const char *file)
{
	JavaScan j;

	memset(&j, 0, sizeof j);
	j.s = calloc(1, sizeof *j.s);
	if (!j.s)
		return NULL;
	j.at = text;
	j.end = text + len;
	j.line = 1;
	while (j.at < j.end && !j.failed) {
		if (java_skip_dead(&j))
			continue;
		if (java_word_byte(*j.at))
			java_take_word(&j);
		else
			java_take_mark(&j);
		j.taken = j.line;
	}
	if (j.s->loose)
		java_name_loose(&j, file);
	free(j.braces);
	return j.s;
}

/** java_file_class - The name of the file @path without its folder and its
 * suffix; "" when it does not fit. */
static void java_file_class(const char *path, char *out, size_t n)
{
	const char *slash = strrchr(path, JAVA_DIR_SEP);
	const char *name = slash ? slash + 1 : path;
	const char *dot = strrchr(name, '.');
	size_t len = dot ? (size_t)(dot - name) : strlen(name);

	if (wpe_fmt_whole(out, n, "%.*s", (int)len, name) != WPE_FMT_OK)
		out[0] = '\0';
}

WpeJavaSource *wpe_javasrc_read(const char *path)
{
	WpeReadAsk ask = WPE_READ_ASK_NAMED_BOUNDED(JAVA_READ_WHAT, JAVA_SIZE_MAX);
	WpeReadOutcome o;
	char file[JAVA_NAME_MAX];
	WpeJavaSource *s;
	size_t len;
	char *text = wpe_read_text(path, &ask, &len, &o);

	if (!text)
		return NULL;
	java_file_class(path, file, sizeof file);
	s = wpe_javasrc_of_text(text, len, file);
	if (s)
		s->written = o.mtime;
	free(text);
	return s;
}

void wpe_javasrc_free(WpeJavaSource *s)
{
	int i;

	if (!s)
		return;
	for (i = 0; i < s->n; i++) {
		free(s->cls[i].name);
		free(s->cls[i].simple);
	}
	free(s->cls);
	free(s);
}

const char *wpe_javasrc_package(const WpeJavaSource *s)
{
	return s->package;
}

const char *wpe_javasrc_class_at(const WpeJavaSource *s, int line)
{
	const char *name = NULL;
	int i;

	/* A class stands before those written in it: the last that holds the
	   line is the innermost. */
	for (i = 0; i < s->n; i++)
		if (s->cls[i].first <= line && line <= s->cls[i].last)
			name = s->cls[i].name;
	return name;
}

/* The bytes of a class file (JVMS 4) not read yet. */
typedef struct {
	const unsigned char *at, *end;
} JavaBytes;

/* Where the constants of a class file hold the names of the two attributes
 * its lines are in, JAVA_NO_NAME for a name it does not hold. */
typedef struct {
	int code, lines;
} JavaAttrs;

/** java_pass - Go past @n bytes, or to the end. */
static void java_pass(JavaBytes *b, size_t n)
{
	size_t left = (size_t)(b->end - b->at);

	b->at += n < left ? n : left;
}

/** java_number - The next number of @n bytes; 0 when the file ends in it. */
static unsigned java_number(JavaBytes *b, int n)
{
	unsigned v = 0;

	if (b->end - b->at < n)
		b->at = b->end;
	for (; n > 0 && b->at < b->end; n--)
		v = v << 8 | *b->at++;
	return v;
}

/** java_text_is - Are the next @len bytes the text @name? */
static int java_text_is(const JavaBytes *b, size_t len, const char *name)
{
	return len == strlen(name) && (size_t)(b->end - b->at) >= len &&
	       !memcmp(b->at, name, len);
}

/** java_constants - Read the constants and note the names in @a. */
static void java_constants(JavaBytes *b, JavaAttrs *a)
{
	/* the bytes of each kind; a text's are its length */
	static const unsigned char size[] = { 0, 2, 0, 4, 4, 8, 8, 2, 2, 4, 4,
	                                      4, 4, 0, 0, 3, 2, 4, 4, 2, 2 };
	int i, count = (int)java_number(b, 2);
	unsigned kind, len;

	for (i = 1; i < count && b->at < b->end; i++) {
		kind = java_number(b, 1);
		if (kind >= sizeof size || !size[kind]) {
			b->at = b->end; /* a kind of a later Java: nothing is known */
			return;
		}
		len = size[kind];
		if (kind == JAVA_KIND_TEXT) {
			len = java_number(b, 2);
			if (java_text_is(b, len, "Code"))
				a->code = i;
			if (java_text_is(b, len, "LineNumberTable"))
				a->lines = i;
		}
		java_pass(b, len);
		i += (size[kind] == JAVA_SIZE_TWICE);
	}
}

/** java_attributes - Raise @last to the last line these attributes name. */
static void java_attributes(JavaBytes *b, const JavaAttrs *a, int *last)
{
	const JavaAttrs in_code = { JAVA_NO_NAME, a->lines };
	int name, line, count = (int)java_number(b, 2);
	JavaBytes in;
	size_t len;

	for (; count > 0 && b->at < b->end; count--) {
		name = (int)java_number(b, 2);
		len = java_number(b, 4);
		in = *b;
		java_pass(b, len);
		in.end = b->at;
		if (name == a->code) {
			java_pass(&in, 4);      /* the stack and the variables */
			java_pass(&in, java_number(&in, 4));
			java_pass(&in, 8 * (size_t)java_number(&in, 2));
			java_attributes(&in, &in_code, last);
		}
		else if (name == a->lines)
			for (java_pass(&in, 2); in.at < in.end; ) {
				java_pass(&in, 2);      /* the place in the code */
				line = (int)java_number(&in, 2);
				if (line > *last)
					*last = line;
			}
	}
}

/** java_members - The same of the fields, or of the methods, that come next. */
static void java_members(JavaBytes *b, const JavaAttrs *a, int *last)
{
	int count = (int)java_number(b, 2);

	for (; count > 0 && b->at < b->end; count--) {
		java_pass(b, 6);                /* what it is, its name and type */
		java_attributes(b, a, last);
	}
}

/** java_class_last_line - The last line of code the class file @path holds.
 * Return: it, or 0 when the file cannot be read, holds no lines or was made
 * before @since, when its source was another. */
static int java_class_last_line(const char *path, time_t since)
{
	WpeReadAsk ask = WPE_READ_ASK_NAMED_BOUNDED(JAVA_BUILT_WHAT, JAVA_SIZE_MAX);
	JavaAttrs a = { JAVA_NO_NAME, JAVA_NO_NAME };
	WpeReadOutcome o;
	size_t len;
	char *text = wpe_read_text(path, &ask, &len, &o);
	JavaBytes b;
	int last = 0;

	if (text && o.mtime >= since) {
		b.at = (const unsigned char *)text;
		b.end = b.at + len;
		java_pass(&b, 8);               /* the mark and the version */
		java_constants(&b, &a);
		java_pass(&b, 6);               /* what it is, extends */
		java_pass(&b, 2 * (size_t)java_number(&b, 2));  /* implements */
		java_members(&b, &a, &last);    /* the fields, */
		java_members(&b, &a, &last);    /* the methods */
	}
	free(text);
	return last;
}

/** java_built_number - The number javac gave the class @c: that of the class
 * file in the folder @built whose code ends furthest inside the class.
 * Return: it, or the number counted when no file tells. */
static int java_built_number(const WpeJavaSource *s, const JavaClass *c, const char *built)
{
	int before = c->first - 1;      /* where a class without a name is made */
	int upto = c->last > before ? c->last : before;
	int line, best = 0, number = c->number;
	int count = java_next_number(s, c->in, c->simple) - 1;
	char name[JAVA_NAME_MAX], path[JAVA_NAME_MAX];
	JavaClass as = *c;

	for (as.built = 1; as.built <= count; as.built++) {
		if (java_class_name(s, &as, c->simple, name, sizeof name) != WPE_FMT_OK ||
		    WPE_FMT_WHOLE(path, "%s%c%s.class", built, JAVA_DIR_SEP, name) != WPE_FMT_OK)
			continue;
		line = java_class_last_line(path, s->written);
		if (line < before || line > upto || line < best ||
		    (line == best && as.built != c->number))
			continue;
		best = line;
		number = as.built;
	}
	return number;
}

void wpe_javasrc_settle(WpeJavaSource *s, int line, const char *built)
{
	JavaClass *c;

	/* a class stands before those written in it, which are named after it */
	for (c = s->cls; c < s->cls + s->n; c++) {
		if (c->settled || line < c->first || line > c->last)
			continue;
		c->settled = 1;
		if (!c->member)
			c->built = java_built_number(s, c, built);
		java_rename(s, c);
	}
}

int wpe_javasrc_declares(const WpeJavaSource *s, const char *name)
{
	int i;

	for (i = 0; i < s->n; i++)
		if (!strcmp(s->cls[i].name, name))
			return 1;
	return 0;
}

const char *wpe_javasrc_simple_name(const char *qualified)
{
	const char *sep = strrchr(qualified, JAVA_PACKAGE_SEP);

	return sep ? sep + 1 : qualified;
}

int wpe_javasrc_declares_qualified(const WpeJavaSource *s, const char *qualified)
{
	const char *cls = wpe_javasrc_simple_name(qualified);
	size_t len = cls == qualified ? 0 : (size_t)(cls - qualified) - 1;

	return strlen(s->package) == len && !strncmp(s->package, qualified, len) &&
	       wpe_javasrc_declares(s, cls);
}

int wpe_javasrc_qualified(const char *package, const char *cls, char *out, size_t n)
{
	int made;

	if (package[0])
		made = wpe_fmt_whole(out, n, "%s%c%s", package, JAVA_PACKAGE_SEP, cls);
	else
		made = wpe_fmt_whole(out, n, "%s", cls);
	return made == WPE_FMT_OK ? 0 : -1;
}

int wpe_javasrc_root(const char *dir, const char *package, char *out, size_t n)
{
	size_t d = strlen(dir), p = strlen(package);

	while (d > 1 && dir[d - 1] == JAVA_DIR_SEP)
		d--;
	if (p == 0 || p >= d || dir[d - p - 1] != JAVA_DIR_SEP) {
		out[0] = '\0';
		return -1;
	}
	d -= p;
	while (p > 0) {
		p--;
		if (dir[d + p] != (package[p] == JAVA_PACKAGE_SEP ? JAVA_DIR_SEP : package[p])) {
			out[0] = '\0';
			return -1;
		}
	}
	while (d > 1 && dir[d - 1] == JAVA_DIR_SEP)
		d--;
	if (wpe_fmt_whole(out, n, "%.*s", (int)d, dir) == WPE_FMT_OK)
		return 0;
	return -1;
}

/** java_option_is - Is the word of @len bytes at @word one of @names?
 * Return: its bytes up to its value: @len, or fewer for "--name=value"; 0
 * when it is none. */
static size_t java_option_is(const char *word, size_t len, const char *const *names)
{
	size_t own;

	for (; *names; names++) {
		own = strlen(*names);
		if (own > len || memcmp(*names, word, own))
			continue;
		if (own == len)
			return len;
		if (!strncmp(*names, "--", 2) && word[own] == '=')
			return own + 1;
	}
	return 0;
}

int wpe_javasrc_option(const char *options, const char *const *names, char *out,
                       size_t n)
{
	int found = 0, next = 0;
	size_t len, own;

	out[0] = '\0';
	while (options && *options) {
		options += strspn(options, " ");
		len = strcspn(options, " ");
		own = 0;
		if (!next)
			own = java_option_is(options, len, names);
		if (len > 0 && (next || (own && own < len)))
			found = wpe_fmt_whole(out, n, "%.*s", (int)(len - own),
			                      options + own) == WPE_FMT_OK;
		next = (own && own == len);
		options += len;
	}
	return found;
}
