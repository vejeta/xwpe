/* we_symbols.c                                           */
/* Copyright (C) 2026 Juan Manuel Mendez Rey              */
/* This is free software; you can redistribute it and/or  */
/* modify it under the terms of the                       */
/* GNU General Public License, see the file COPYING.      */

/*
 * The symbols of a text, for any language the editor highlights.
 *
 * The scan reads the text through the highlighter's own walk (we_synrow.c),
 * so a word in a comment or a string is never a name, and it chains the
 * walk's state from row 0 itself, so it needs no window and no colour.  What it knows of a language it reads from the language's
 * syntax rule: the words the rule reserves, matched against one table of
 * words that introduce a named thing in some language.  No language and no
 * file name is spelt in this file.
 */

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

#include "we_symbols.h"
#include "we_synrow.h"

/* ---------------------------------------------------------------------- */
/* The vocabulary                                                         */
/* ---------------------------------------------------------------------- */

/** What a word of the table does in a definition. */
enum {
 FORM_NONE,      /* not in the table */
 FORM_TYPE,      /* introduces a type: class struct enum ... */
 FORM_SCOPE,     /* introduces a scope: namespace module package ... */
 FORM_FUNCTION,  /* introduces a function: def fn function sub ... */
 FORM_MACRO,     /* introduces a macro */
 FORM_ALIAS,     /* introduces an alias: typedef */
 FORM_NOTDEF     /* makes the word after it no definition: end using use ... */
};

typedef struct {
 const char *word;
 int form;
 const char *kind;  /* what the list shows; NULL for a form with no name */
 int members;       /* 1: the block after its name lists constants (D5) */
} SymVocab;

/** The one table of words that introduce a named thing in some language. A
    word counts for a file only when the file's own rule reserves it. */
static const SymVocab VOCAB[] = {
 {"class", FORM_TYPE, "class"},
 {"struct", FORM_TYPE, "struct"},
 {"union", FORM_TYPE, "union"},
 {"enum", FORM_TYPE, "enum", 1},
 {"interface", FORM_TYPE, "interface"},
 {"trait", FORM_TYPE, "trait"},
 {"impl", FORM_TYPE, "impl"},
 {"object", FORM_TYPE, "object"},
 {"record", FORM_TYPE, "record"},
 {"type", FORM_TYPE, "type"},
 {"mode", FORM_TYPE, "mode"},
 {"namespace", FORM_SCOPE, "namespace"},
 {"module", FORM_SCOPE, "module"},
 {"mod", FORM_SCOPE, "module"},
 {"package", FORM_SCOPE, "package"},
 {"program", FORM_SCOPE, "program"},
 {"def", FORM_FUNCTION, "function"},
 {"fn", FORM_FUNCTION, "function"},
 {"func", FORM_FUNCTION, "function"},
 {"fun", FORM_FUNCTION, "function"},
 {"function", FORM_FUNCTION, "function"},
 {"procedure", FORM_FUNCTION, "function"},
 {"proc", FORM_FUNCTION, "function"},
 {"sub", FORM_FUNCTION, "function"},
 {"subroutine", FORM_FUNCTION, "function"},
 {"macro", FORM_MACRO, "macro"},
 {"define", FORM_MACRO, "macro"},
 {"typedef", FORM_ALIAS, "typedef"},
 {"end", FORM_NOTDEF, NULL},
 {"declare", FORM_NOTDEF, NULL},
 {"using", FORM_NOTDEF, NULL},
 {"use", FORM_NOTDEF, NULL},
 {"import", FORM_NOTDEF, NULL},
 {"friend", FORM_NOTDEF, NULL},
 {"extern", FORM_NOTDEF, NULL},
 {NULL, FORM_NONE, NULL}
};

/** The word of the preprocessor that defines a macro, as D2 reads it. */
static const char SYM_DEFINE_WORD[] = "define";

/** A character a word is made of: a letter, a digit, an underscore, or a
    byte of a multibyte character. */
static int sym_is_word_byte(int c)
{
 return isalnum(c) || c == '_' || c >= 0x80;
}

/**
 * sym_same_word - Is the text of @len bytes the word @word.
 * @insensitive: compare without regard to case, as the rule does.
 * The one comparison of the scan, so the vocabulary and the rule's reserved
 * words are compared the way the highlighter compares them.
 */
static int sym_same_word(int insensitive, const unsigned char *text, int len,
                         const char *word)
{
 int i;

 for (i = 0; i < len; i++)
 {
  int a = text[i];
  int b = (unsigned char) word[i];

  if (b == 0)
   return 0;
  if (insensitive)
  {
   a = tolower(a);
   b = tolower(b);
  }
  if (a != b)
   return 0;
 }
 return word[len] == 0;
}

/** The vocabulary entry of a word as written in a file of rule @rule, or
    NULL when the table has no such word. */
static const SymVocab *sym_vocab_of(const WpeSyntaxRule *rule,
                                    const unsigned char *text, int len)
{
 int i;

 for (i = 0; VOCAB[i].word; i++)
  if (sym_same_word(rule->insensitive, text, len, VOCAB[i].word))
   return &VOCAB[i];
 return NULL;
}

/** Does the rule reserve the table word @word. */
static int sym_rule_reserves(const WpeSyntaxRule *rule, const char *word)
{
 int i;

 if (!rule->reserved_word)
  return 0;
 for (i = 0; rule->reserved_word[i]; i++)
  if (sym_same_word(rule->insensitive, rule->reserved_word[i],
                    (int) strlen((const char *) rule->reserved_word[i]), word))
   return 1;
 return 0;
}

/** Does the rule reserve any table word of form @form. */
static int sym_rule_has_form(const WpeSyntaxRule *rule, int form)
{
 int i;

 for (i = 0; VOCAB[i].word; i++)
  if (VOCAB[i].form == form && sym_rule_reserves(rule, VOCAB[i].word))
   return 1;
 return 0;
}

/** Is @c one of the rule's single operator characters. */
static int sym_rule_has_operator(const WpeSyntaxRule *rule, int c)
{
 return rule->single_operator && c != 0 &&
        strchr((const char *) rule->single_operator, c) != NULL;
}

unsigned wpe_symbols_switches(const WpeSyntaxRule *rule)
{
 unsigned sw = 0;
 int brackets;

 if (sym_rule_has_form(rule, FORM_FUNCTION))
  sw |= WPE_SYMBOLS_SW_F;
 brackets = sym_rule_has_operator(rule, '(') && sym_rule_has_operator(rule, ')') &&
            sym_rule_has_operator(rule, '{') && sym_rule_has_operator(rule, '}');
 if (!(sw & WPE_SYMBOLS_SW_F) && sym_rule_has_form(rule, FORM_TYPE) && brackets)
  sw |= WPE_SYMBOLS_SW_T;
 if ((sw & WPE_SYMBOLS_SW_T) && sym_rule_has_form(rule, FORM_ALIAS) &&
     sym_rule_has_operator(rule, ';'))
  sw |= WPE_SYMBOLS_SW_A;
 return sw;
}

int wpe_symbols_kindless(const WpeSyntaxRule *rule)
{
 int form;

 for (form = FORM_TYPE; form <= FORM_ALIAS; form++)
  if (sym_rule_has_form(rule, form))
   return 0;
 if (rule->preproc_cmd)
  return 0;
 return !(wpe_symbols_switches(rule) &
          (WPE_SYMBOLS_SW_F | WPE_SYMBOLS_SW_T));
}

/* ---------------------------------------------------------------------- */
/* Growing arrays                                                         */
/* ---------------------------------------------------------------------- */

/** Elements an array holds the first time it grows. */
#define SYM_INITIAL_CAP 64

/** Make room for @need elements of @size bytes in the array at @p, which
    holds @cap now.  Return 0, or -1 when there is no memory. */
static int sym_reserve(void **p, size_t *cap, size_t size, size_t need)
{
 size_t newcap = *cap ? *cap : SYM_INITIAL_CAP;
 void *q;

 if (need <= *cap)
  return 0;
 while (newcap < need)
  newcap *= 2;
 q = realloc(*p, newcap * size);
 if (!q)
  return -1;
 *p = q;
 *cap = newcap;
 return 0;
}

/* ---------------------------------------------------------------------- */
/* The token stream                                                       */
/* ---------------------------------------------------------------------- */

/** What a token of the stream is. */
enum {
 TK_WORD,      /* a name: a word the rule does not reserve */
 TK_RESERVED,  /* a reserved word of the rule */
 TK_OP,        /* an operator, one character (a long one may go on in words) */
 TK_LIT        /* a string, a character constant or a number, no text kept */
};

typedef struct {
 int row;
 int col;
 int len;
 long text;                /* offset in the arena, -1 for a literal */
 unsigned char kind;       /* TK_* */
 unsigned char form;       /* FORM_* of a reserved word */
 unsigned char members;    /* a reserved word whose block lists constants */
 const char *vkind;        /* the vocabulary's kind of a reserved word */
} SymTok;

/** The symbols found, before they are sorted. */
typedef struct {
 WpeSymbol *item;
 size_t n;
 size_t cap;
} SymFound;

/** Everything the scan holds while it runs. */
typedef struct {
 const WpeSyntaxRule *rule;
 SymTok *tok;
 size_t nt;
 size_t cap_t;
 char *arena;
 size_t na;
 size_t cap_a;
 SymFound found;
 unsigned char *cond;      /* one COND_* per open preprocessor group */
 size_t ncond;
 size_t cap_cond;
 int unread;               /* the row is in a branch the scan does not read */
 unsigned sw;              /* WPE_SYMBOLS_SW_* of the rule */
 int failed;               /* no memory */
} SymScan;

/** The text of token @i, not NUL ended. */
static const char *sym_text(const SymScan *sc, size_t i)
{
 return sc->arena + sc->tok[i].text;
}

/** Is token @i the single operator character @ch. */
static int sym_is_op(const SymScan *sc, size_t i, int ch)
{
 return i < sc->nt && sc->tok[i].kind == TK_OP && sc->tok[i].len == 1 &&
        sc->arena[sc->tok[i].text] == ch;
}

/** Is token @i an operator whose whole text is @s. */
static int sym_is_op_text(const SymScan *sc, size_t i, const char *s)
{
 int n = (int) strlen(s);

 return i < sc->nt && sc->tok[i].kind == TK_OP && sc->tok[i].len == n &&
        memcmp(sc->arena + sc->tok[i].text, s, (size_t) n) == 0;
}

/** Add a token of @kind from row text @s (@len bytes) at column @col of
    row @row.  Return the token, or NULL when there is no memory. */
static SymTok *sym_add_tok(SymScan *sc, int kind, int row, int col,
                           const unsigned char *s, int len)
{
 SymTok *t;

 if (sym_reserve((void **) &sc->tok, &sc->cap_t, sizeof *sc->tok, sc->nt + 1) ||
     sym_reserve((void **) &sc->arena, &sc->cap_a, 1, sc->na + (size_t) len + 1))
 {
  sc->failed = 1;
  return NULL;
 }
 t = &sc->tok[sc->nt++];
 t->row = row;
 t->col = col;
 t->len = len;
 t->kind = (unsigned char) kind;
 t->form = FORM_NONE;
 t->members = 0;
 t->vkind = NULL;
 t->text = -1;
 if (kind != TK_LIT)
 {
  t->text = (long) sc->na;
  memcpy(sc->arena + sc->na, s, (size_t) len);
  sc->na += (size_t) len;
 }
 return t;
}

/** Add a name found by a rule to the list: it is copied, @len bytes. */
static void sym_found_add(SymScan *sc, int row, int col, int tail,
                          const char *kind, const char *name, int len)
{
 WpeSymbol *s;

 if (sym_reserve((void **) &sc->found.item, &sc->found.cap,
                 sizeof *sc->found.item, sc->found.n + 1))
 {
  sc->failed = 1;
  return;
 }
 s = &sc->found.item[sc->found.n];
 s->name = malloc((size_t) len + 1);
 if (!s->name)
 {
  sc->failed = 1;
  return;
 }
 memcpy(s->name, name, (size_t) len);
 s->name[len] = '\0';
 s->line = row;
 s->col = col;
 s->tail = tail;
 s->kind = kind;
 sc->found.n++;
}

/* ---------------------------------------------------------------------- */
/* Reading a row into tokens                                              */
/* ---------------------------------------------------------------------- */

/** Where the run of bytes of class @cls that starts at @n ends. */
static int sym_run_end(const unsigned char *cls, int len, int n, int want)
{
 while (n < len && cls[n] == want)
  n++;
 return n;
}

/** Where the word that starts at @n ends, never past @limit. */
static int sym_word_end(const unsigned char *s, int limit, int n)
{
 while (n < limit && sym_is_word_byte(s[n]))
  n++;
 return n;
}

/** The first column at or after @n, before @limit, where a word starts, or
    @limit when there is none. */
static int sym_skip_to_word(const unsigned char *s, int limit, int n)
{
 while (n < limit && !sym_is_word_byte(s[n]))
  n++;
 return n;
}

/**
 * sym_lex_define - Read a preprocessor line for the macro it defines (D2).
 * @s/@len: the row; @from/@to: the run of the row the highlighter calls a
 * preprocessor line; it must begin with the rule's preprocessor character.
 *
 * What the user gets: `#define NAME` and `#define NAME(x)` are listed as
 * macros in any language whose rule has such lines.  Nothing else on a
 * preprocessor line is read.
 */
static void sym_lex_define(SymScan *sc, int row, const unsigned char *s,
                           int from, int to)
{
 int a = sym_skip_to_word(s, to, from + 1);
 int b = sym_word_end(s, to, a);
 int c;
 int d;

 if (a >= to || !sym_same_word(sc->rule->insensitive, s + a, b - a,
                               SYM_DEFINE_WORD))
  return;
 c = sym_skip_to_word(s, to, b);
 d = sym_word_end(s, to, c);
 if (c < to)
  sym_found_add(sc, row, c, 0, "macro", (const char *) s + c, d - c);
}

/** Where a preprocessor group the scan is in stands. */
enum {
 COND_FIRST,   /* reading the first branch */
 COND_LATER,   /* in a later branch of the group, skipped */
 COND_INSIDE   /* the group sits in a skipped branch, all of it skipped */
};

/** The directive words that open a group, that start a later branch of it
    and that close it. */
static const char *const COND_OPEN[] = {"if", "ifdef", "ifndef", NULL};
static const char *const COND_BRANCH[] = {"elif", "else", "elifdef", "elifndef",
                                          NULL};
static const char COND_CLOSE[] = "endif";

/** Is the word at @s (@len bytes) one of the NULL ended list @words. */
static int sym_word_in(const WpeSyntaxRule *rule, const unsigned char *s, int len,
                       const char *const *words)
{
 int k;

 for (k = 0; words[k]; k++)
  if (sym_same_word(rule->insensitive, s, len, words[k]))
   return 1;
 return 0;
}

/** Enter a preprocessor group; it is skipped whole inside a skipped branch. */
static void sym_cond_open(SymScan *sc)
{
 if (sym_reserve((void **) &sc->cond, &sc->cap_cond, 1, sc->ncond + 1))
 {
  sc->failed = 1;
  return;
 }
 sc->cond[sc->ncond++] = (unsigned char) (sc->unread ? COND_INSIDE : COND_FIRST);
 sc->unread = sc->cond[sc->ncond - 1] != COND_FIRST;
}

/** A later branch of the group the scan is in: skip it. */
static void sym_cond_branch(SymScan *sc)
{
 if (sc->ncond && sc->cond[sc->ncond - 1] == COND_FIRST)
 {
  sc->cond[sc->ncond - 1] = COND_LATER;
  sc->unread = 1;
 }
}

/** The end of a group: read again from the branch the group sat in. */
static void sym_cond_close(SymScan *sc)
{
 if (sc->ncond)
  sc->ncond--;
 sc->unread = sc->ncond &&sc->cond[sc->ncond - 1] != COND_FIRST;
}

/**
 * sym_lex_cond - Follow a conditional directive on the preprocessor run
 * @from..@to of row @s.
 *
 * What the user gets: of `#if`/`#elif`/`#else` branches only the first is
 * listed, so a block opened in both branches does not hide the definitions
 * after the group.
 */
static void sym_lex_cond(SymScan *sc, const unsigned char *s, int from, int to)
{
 int a = sym_skip_to_word(s, to, from + 1);
 int b = sym_word_end(s, to, a);

 if (a >= to)
  return;
 if (sym_word_in(sc->rule, s + a, b - a, COND_OPEN))
  sym_cond_open(sc);
 else if (sym_word_in(sc->rule, s + a, b - a, COND_BRANCH))
  sym_cond_branch(sc);
 else if (sym_same_word(sc->rule->insensitive, s + a, b - a, COND_CLOSE))
  sym_cond_close(sc);
}

/** One run of the row the highlighter calls a preprocessor line, from @n.
    Return where it ends. */
static int sym_lex_preproc(SymScan *sc, int row, const unsigned char *s,
                           const unsigned char *cls, int len, int n)
{
 int end = sym_run_end(cls, len, n, WPE_SYN_DIRECTIVE);

 if (sc->rule->preproc_cmd && s[n] == sc->rule->preproc_cmd)
 {
  sym_lex_cond(sc, s, n, end);
  if (!sc->unread)
   sym_lex_define(sc, row, s, n, end);
 }
 return end;
}

/** A reserved word at @n..@end: a token that carries its vocabulary entry. */
static void sym_lex_reserved(SymScan *sc, int row, const unsigned char *s,
                             int n, int end)
{
 SymTok *t = sym_add_tok(sc, TK_RESERVED, row, n, s + n, end - n);
 const SymVocab *v;

 if (!t)
  return;
 v = sym_vocab_of(sc->rule, s + n, end - n);
 if (v)
 {
  t->form = (unsigned char) v->form;
  t->members = (unsigned char) v->members;
  t->vkind = v->kind;
 }
}

/** An operator character at @n. A character of a word that goes on a long
    operator (the letters after the first dot of a Fortran .AND.) joins the
    operator before it. */
static void sym_lex_operator(SymScan *sc, int row, const unsigned char *s, int n)
{
 SymTok *last = sc->nt ? &sc->tok[sc->nt - 1] : NULL;

 if (last && last->kind == TK_OP && last->row == row &&
     last->col + last->len == n && sym_is_word_byte(s[n]))
 {
  if (sym_reserve((void **) &sc->arena, &sc->cap_a, 1, sc->na + 2))
  {
   sc->failed = 1;
   return;
  }
  if (last->text + last->len == (long) sc->na)
  {
   sc->arena[sc->na++] = (char) s[n];
   last->len++;
  }
  return;
 }
 sym_add_tok(sc, TK_OP, row, n, s + n, 1);
}

/** Does one of the rule's long operators (the logical operators between dots
    in Fortran) start at column @n of the row @s of @len bytes. */
static int sym_long_operator_at(const WpeSyntaxRule *rule,
                                const unsigned char *s, int len, int n)
{
 int k;

 if (!rule->long_operator)
  return 0;
 for (k = 0; rule->long_operator[k]; k++)
 {
  int want = (int) strlen((const char *) rule->long_operator[k]);

  if (want > 1 && n + want <= len &&
      sym_same_word(rule->insensitive, s + n, want, rule->long_operator[k]))
   return 1;
 }
 return 0;
}

/**
 * sym_keyword_is_word - Whether the keyword byte at @n starts a reserved word
 * rather than an operator.
 *
 * The walk of we_synrow.c gives a reserved word and an operator the one class
 * the editor paints alike.  A word byte starts a word, except the letters of a
 * long operator (the letters between the dots of a Fortran logical operator),
 * which follow the operator's first character and belong to it.
 */
static int sym_keyword_is_word(const WpeSyntaxRule *rule,
                               const unsigned char *cls, const unsigned char *s,
                               int len, int n)
{
 if (!sym_is_word_byte(s[n]))
  return 0;
 if (n == 0 || cls[n - 1] != WPE_SYN_KEYWORD)
  return 1;
 if (sym_is_word_byte(s[n - 1]))
  return 0;
 return !sym_long_operator_at(rule, s, len, n - 1);
}

/**
 * sym_lex_row - Turn one classified row into tokens.
 * @cls: the class the highlighter gives each byte of the row (WpeSynClass).
 * Comments and plain punctuation give no token; a quoted constant or a
 * number is one token with no text; a preprocessor line gives only the macro
 * it defines.
 */
static void sym_lex_row(SymScan *sc, int row, const unsigned char *s,
                        const unsigned char *cls, int len)
{
 int n = 0;
 int end;

 while (n < len && !sc->failed)
 {
  if (sc->unread && cls[n] != WPE_SYN_DIRECTIVE)
  {
   n++;
   continue;
  }
  switch (cls[n])
  {
  case WPE_SYN_DIRECTIVE:
   n = sym_lex_preproc(sc, row, s, cls, len, n);
   break;
  case WPE_SYN_CONSTANT:
   end = sym_run_end(cls, len, n, cls[n]);
   sym_add_tok(sc, TK_LIT, row, n, s + n, end - n);
   n = end;
   break;
  case WPE_SYN_KEYWORD:
   if (sym_keyword_is_word(sc->rule, cls, s, len, n))
   {
    end = sym_word_end(s, len, n);
    sym_lex_reserved(sc, row, s, n, end);
    n = end;
   }
   else
   {
    sym_lex_operator(sc, row, s, n);
    n++;
   }
   break;
  case WPE_SYN_TEXT:
   if (sym_is_word_byte(s[n]))
   {
    end = sym_run_end(cls, len, n, WPE_SYN_TEXT);
    end = sym_word_end(s, end, n);
    sym_add_tok(sc, TK_WORD, row, n, s + n, end - n);
    n = end;
    break;
   }
   n++;
   break;
  default:
   n++;
   break;
  }
 }
}

/* ---------------------------------------------------------------------- */
/* Chaining the classifier from row to row                                */
/* ---------------------------------------------------------------------- */

/**
 * sym_classify_row - The class of every byte of row @s, and the state the
 * next row starts in.
 * @rule: the language; @s/@len: the row; @start: the state the row starts in;
 * @cls: room for @len classes.
 *
 * The walk of we_synrow.c, the one the painter uses, so a name the list shows
 * is never one the colours call part of a comment or a string.
 * Return: the state the row hands on, before wpe_syn_row_continues.
 */
static WpeSynState sym_classify_row(const WpeSyntaxRule *rule,
                                    const unsigned char *s, int len,
                                    WpeSynState start, unsigned char *cls)
{
 WpeSynWalk walk;
 int n;

 wpe_syn_walk_begin(&walk, rule, s, len, start);
 for (n = 0; n < len; n++)
  cls[n] = (unsigned char) wpe_syn_walk_step(&walk);
 return wpe_syn_walk_end(&walk);
}

/* ---------------------------------------------------------------------- */
/* Reading the tokens for names                                           */
/* ---------------------------------------------------------------------- */

/** Where the bracket group that opens at token @i closes, or -1.  A group is
    "(" to ")" or "[" to "]", balanced, over any number of rows. */
static long sym_group_end(const SymScan *sc, size_t i)
{
 int depth = 0;
 size_t k;

 for (k = i; k < sc->nt; k++)
 {
  if (sym_is_op(sc, k, '(') || sym_is_op(sc, k, '['))
   depth++;
  else if (sym_is_op(sc, k, ')') || sym_is_op(sc, k, ']'))
  {
   depth--;
   if (depth == 0)
    return (long) k;
  }
 }
 return -1;
}

/** Where the angle group that opens at token @i closes on the same row, or
    -1: a receiver or the parameters of an implementation. */
static long sym_angle_end(const SymScan *sc, size_t i)
{
 int depth = 0;
 size_t k;

 for (k = i; k < sc->nt && sc->tok[k].row == sc->tok[i].row; k++)
 {
  if (sym_is_op(sc, k, '<'))
   depth++;
  else if (sym_is_op(sc, k, '>'))
  {
   depth--;
   if (depth == 0)
    return (long) k;
  }
 }
 return -1;
}

/** The token that starts the statement token @i is in: the first of its row,
    or the one after a ";", "{" or "}". */
static size_t sym_statement_start(const SymScan *sc, size_t i)
{
 size_t s = i;

 while (s > 0 && sc->tok[s].row == sc->tok[s - 1].row &&
        !sym_is_op(sc, s - 1, ';') && !sym_is_op(sc, s - 1, '{') &&
        !sym_is_op(sc, s - 1, '}'))
  s--;
 return s;
}

/** Does token @j stand right where the group or literal that follows a
    reserved word may start. Return where the walk goes on, or -1. */
static long sym_after_word_extra(const SymScan *sc, size_t j, size_t limit)
{
 long e;

 if (j >= limit)
  return (long) j;
 if (sym_is_op(sc, j, '(') || sym_is_op(sc, j, '['))
 {
  e = sym_group_end(sc, j);
  return e < 0 ? -1 : e + 1;
 }
 if (sc->tok[j].kind == TK_LIT)
  return (long) j + 1;
 return (long) j;
}

/**
 * sym_starts_statement - Is the introducer at token @i the head of its statement.
 *
 * Between the start of the statement and the introducer there may be only
 * reserved words, each followed by at most one bracket group or one literal
 * (`pub(crate) fn`, `extern "C" fn`, `public static`).  Anything else means
 * the word sits inside an expression or a parameter list (`n mod 2`,
 * `template <class T>`, `f(struct stat *s)`) and is no definition.
 */
static int sym_starts_statement(const SymScan *sc, size_t i)
{
 size_t j = sym_statement_start(sc, i);
 long next;

 while (j < i)
 {
  if (sc->tok[j].kind != TK_RESERVED)
   return 0;
  j++;
  next = sym_after_word_extra(sc, j, i);
  if (next < 0)
   return 0;
  j = (size_t) next;
 }
 return j == i;
}

/** Is the word right before token @i, on its row, one that says what follows
    is no definition (`END SUBROUTINE FOO`, `using namespace std`). */
static int sym_follows_notdef(const SymScan *sc, size_t i)
{
 return i > 0 && sc->tok[i - 1].row == sc->tok[i].row &&
        sc->tok[i - 1].kind == TK_RESERVED &&
        sc->tok[i - 1].form == FORM_NOTDEF;
}

/** Where, after the group that may sit between introducer and name, the
    scan looks for the name, starting at token @j; the group is skipped when
    it closes on the row.  Return the new @j or -1. */
static long sym_skip_name_group(const SymScan *sc, size_t i, size_t j)
{
 const SymTok *t = &sc->tok[j];
 long e;

 if (sym_is_op(sc, j, '(') || sym_is_op(sc, j, '['))
 {
  e = sym_group_end(sc, j);
  return (e < 0 || sc->tok[e].row != t->row) ? -1 : e + 1;
 }
 if (sym_is_op(sc, j, '<') && j == i + 1 &&
     t->col == sc->tok[i].col + sc->tok[i].len)
 {
  e = sym_angle_end(sc, j);
  return e < 0 ? -1 : e + 1;
 }
 return (long) j;
}

/**
 * sym_name_after - Find the name an introducer gives, on its own row.
 *
 * After the introducer only reserved words (`enum class Color`) and at most
 * one group closed on the row (a receiver, `impl<T>`) may come before a word
 * the rule does not reserve.  `type` alone on its row, `struct {` and
 * `function (` give no name.
 * Return: the index of the first token of the name, or -1.
 */
static long sym_name_after(const SymScan *sc, size_t i)
{
 size_t j = i + 1;
 int row = sc->tok[i].row;
 int grouped = 0;
 long next;

 for (;;)
 {
  if (j >= sc->nt || sc->tok[j].row != row)
   return -1;
  if (sc->tok[j].kind == TK_RESERVED)
  {
   j++;
   continue;
  }
  if (grouped)
   break;
  next = sym_skip_name_group(sc, i, j);
  if (next < 0)
   return -1;
  if ((size_t) next == j)
   break;
  grouped = 1;
  j = (size_t) next;
 }
 if (sc->tok[j].kind != TK_WORD || isdigit((unsigned char) sc->arena[sc->tok[j].text]))
  return -1;
 return (long) j;
}

/** Does a qualifier separator start at token @k, touching the word before
    it.  Return how many tokens it takes (1 for a dot, 1 or 2 for a double
    colon), or 0. */
static int sym_separator_len(const SymScan *sc, size_t k)
{
 const SymTok *w;

 if (k == 0 || k >= sc->nt)
  return 0;
 w = &sc->tok[k - 1];
 if (sc->tok[k].row != w->row || sc->tok[k].col != w->col + w->len)
  return 0;
 if (sym_is_op(sc, k, '.') || sym_is_op_text(sc, k, "::"))
  return 1;
 if (sym_is_op(sc, k, ':') && sym_is_op(sc, k + 1, ':') &&
     sc->tok[k + 1].col == sc->tok[k].col + 1)
  return 2;
 return 0;
}

/**
 * sym_name_last - Where a qualified name that starts at token @j ends.
 *
 * What the user gets: `Foo::Bar`, `TObj.Hello` and `a.b` are one name, not
 * the first part alone.  The name goes on while a separator the rule treats
 * as an operator touches the end of a word and a word touches it in turn.
 * Return: the index of the name's last token.
 */
static size_t sym_name_last(const SymScan *sc, size_t j)
{
 size_t k = j;
 size_t w;
 int sep;
 const SymTok *end;

 for (;;)
 {
  sep = sym_separator_len(sc, k + 1);
  if (!sep)
   return k;
  w = k + 1 + (size_t) sep;
  end = &sc->tok[w - 1];
  if (w >= sc->nt || sc->tok[w].row != end->row ||
      sc->tok[w].col != end->col + end->len ||
      (sc->tok[w].kind != TK_WORD && sc->tok[w].kind != TK_RESERVED))
   return k;
  k = w;
 }
}

/** Add the name that runs from token @j to token @last, touching, to the
    list with the kind word @kind.  Its column is the last part's. */
static void sym_emit_name(SymScan *sc, size_t j, size_t last, const char *kind)
{
 const SymTok *a = &sc->tok[j];
 const SymTok *b = &sc->tok[last];

 sym_found_add(sc, a->row, b->col, b->col - a->col, kind, sym_text(sc, j),
               b->col + b->len - a->col);
}

/** Does token @i, on the row of the name, close a name the way a type's name
    is closed: the follower of a type name decides whether it is a definition. */
static int sym_follower_on_row(const SymScan *sc, size_t i)
{
 static const char LISTS[] = "{(<[:=";

 if (sc->tok[i].kind == TK_RESERVED)
  return 1;
 return sc->tok[i].kind == TK_OP && sc->tok[i].len == 1 &&
        strchr(LISTS, sc->arena[sc->tok[i].text]) != NULL;
}

/** The row of a type's name ended; token @i is the first of the next code
    row.  A return type or a variable's type on its own row is no definition:
    the row starts with "*" or with a name followed by "(", ";", ",", "=" or
    "[". */
static int sym_follower_on_next_row(const SymScan *sc, size_t i)
{
 static const char DECLARATOR[] = "(;,=[";

 if (sym_is_op(sc, i, '*'))
  return 0;
 if (sc->tok[i].kind != TK_WORD || i + 1 >= sc->nt)
  return 1;
 return !(sc->tok[i + 1].kind == TK_OP && sc->tok[i + 1].len == 1 &&
          strchr(DECLARATOR, sc->arena[sc->tok[i + 1].text]) != NULL);
}

/**
 * sym_follower_lists - Is the type name ending at token @last a definition.
 *
 * What the user gets: `class K:`, `class W(Base):`, `class Inner` at a row's
 * end and `case class P(x: Int)` are listed, while `struct stat st;`, a
 * forward declaration, `friend class X;` and a cast are not.  The name is
 * listed when what follows it is "{", "(", "<", "[", ":", "=", a reserved
 * word or the end of the row (and the next code row does not turn it into a
 * return type).  A word, ";", ",", ")", ">", "*" or "&" after it is a use.
 */
static int sym_follower_lists(const SymScan *sc, size_t last)
{
 size_t next = last + 1;

 if (next >= sc->nt)
  return 1;
 if (sc->tok[next].row == sc->tok[last].row)
  return sym_follower_on_row(sc, next);
 return sym_follower_on_next_row(sc, next);
}

/**
 * sym_name_before - A type or function named before its word (D1b).
 *
 * What the user gets: `Rec = record`, `TObj = class(TBase)` and
 * `MODE POINT = STRUCT (..)` list the name that stands before the "=".  It
 * applies when the introducer has "=" right before it and, before the "=", a
 * name that starts the statement (reserved words may come first).  The
 * introducer does not look forward, so `record` never lists its first field.
 * Return: 1 when the name was listed.
 */
static int sym_name_before(SymScan *sc, size_t i)
{
 size_t s;
 size_t k;

 if (i < 2 || !sym_is_op(sc, i - 1, '=') || sc->tok[i - 2].kind != TK_WORD)
  return 0;
 s = sym_statement_start(sc, i);
 if (s > i - 2)
  return 0;
 for (k = s; k < i - 2; k++)
  if (sc->tok[k].kind != TK_RESERVED)
   return 0;
 sym_emit_name(sc, i - 2, i - 2, sc->tok[i].vkind);
 return 1;
}

/** Is the reserved word at token @i one that introduces a named thing. */
static int sym_is_introducer(const SymScan *sc, size_t i)
{
 int f = sc->tok[i].form;

 return sc->tok[i].kind == TK_RESERVED &&
        (f == FORM_TYPE || f == FORM_SCOPE || f == FORM_FUNCTION ||
         f == FORM_MACRO);
}

/**
 * sym_introducer_names - Does the introducer at token @i give a listed name.
 * @first/@last: the name's first and last token when it does.
 *
 * What the user gets: one answer to "is this a definition" for the list and
 * for the block reader, so a class the list shows is a class whose body the
 * scan reads as the class's members.  The word must head its statement, the
 * name must be on its row, and a type name must be followed as a definition
 * is (`struct stat st;` and `template <class T>` are not).
 */
static int sym_introducer_names(const SymScan *sc, size_t i, size_t *first,
                                size_t *last)
{
 long j;

 if (sym_follows_notdef(sc, i) || !sym_starts_statement(sc, i))
  return 0;
 j = sym_name_after(sc, i);
 if (j < 0)
  return 0;
 *first = (size_t) j;
 *last = sym_name_last(sc, *first);
 if (sc->tok[i].form == FORM_TYPE && !sym_follower_lists(sc, *last))
  return 0;
 return 1;
}

/**
 * sym_read_introducer - List the name an introducer at token @i gives (D1').
 *
 * What the user gets: a class, struct, function, module, macro and the like
 * are listed by the word the language introduces them with, in any language
 * whose rule reserves that word.  The word must head its statement, the word
 * before it must not be `end`, `using` and the like, the name must be on the
 * introducer's row, and a type name must be followed as a definition is.
 */
static void sym_read_introducer(SymScan *sc, size_t i)
{
 size_t first;
 size_t last;

 if (sym_follows_notdef(sc, i))
  return;
 if ((sc->tok[i].form == FORM_TYPE || sc->tok[i].form == FORM_FUNCTION) &&
     sym_name_before(sc, i))
  return;
 if (!sym_introducer_names(sc, i, &first, &last))
  return;
 sym_emit_name(sc, first, last, sc->tok[i].vkind);
}

/* ---------------------------------------------------------------------- */
/* A function with no word (D3')                                          */
/* ---------------------------------------------------------------------- */

/** The kind word the list shows for a function found without a word. */
static const char SYM_FUNCTION_KIND[] = "function";

/** Is token @i a word or a reserved word: a token with text of a name. */
static int sym_is_wordlike(const SymScan *sc, size_t i)
{
 return i < sc->nt &&
        (sc->tok[i].kind == TK_WORD || sc->tok[i].kind == TK_RESERVED);
}

/** Is token @i an operator character that is one of the characters of @set. */
static int sym_is_op_in(const SymScan *sc, size_t i, const char *set)
{
 return i < sc->nt && sc->tok[i].kind == TK_OP && sc->tok[i].len == 1 &&
        strchr(set, sc->arena[sc->tok[i].text]) != NULL;
}

/** Do tokens @a and @b, in that order, touch on one row. */
static int sym_touching(const SymScan *sc, size_t a, size_t b)
{
 return b < sc->nt && sc->tok[a].row == sc->tok[b].row &&
        sc->tok[a].col + sc->tok[a].len == sc->tok[b].col;
}

/** Is the colon at token @k one half of a "::". */
static int sym_colon_in_scope(const SymScan *sc, size_t k)
{
 if (sym_is_op(sc, k + 1, ':') && sym_touching(sc, k, k + 1))
  return 1;
 return k > 0 && sym_is_op(sc, k - 1, ':') && sym_touching(sc, k - 1, k);
}

/** Where the brace group that opens at token @i closes, or -1. */
static long sym_brace_end(const SymScan *sc, size_t i)
{
 int depth = 0;
 size_t k;

 for (k = i; k < sc->nt; k++)
 {
  if (sym_is_op(sc, k, '{'))
   depth++;
  else if (sym_is_op(sc, k, '}') && --depth == 0)
   return (long) k;
 }
 return -1;
}

/** Is there an "=" between the start of the statement and token @i. */
static int sym_assign_before(const SymScan *sc, size_t i)
{
 size_t k;

 for (k = sym_statement_start(sc, i); k < i; k++)
  if (sym_is_op(sc, k, '='))
   return 1;
 return 0;
}

/** Does the word at token @w also stand between the brackets of the group
    @lparen..@close: a name of the parameter list. */
static int sym_in_group(const SymScan *sc, size_t lparen, size_t close, size_t w)
{
 size_t k;

 for (k = lparen + 1; k < close; k++)
  if (sym_is_wordlike(sc, k) && sc->tok[k].len == sc->tok[w].len &&
      memcmp(sym_text(sc, k), sym_text(sc, w), (size_t) sc->tok[w].len) == 0)
   return 1;
 return 0;
}

/**
 * sym_knr_decl - Read one old-style parameter declaration from token @k.
 * It is two or more words with "*", "," and "[..]", closed by ";", with no
 * "(" in it, and the last word of each declarator is a name of the group
 * @lparen..@close.  Return the index of its ";", or -1.
 */
static long sym_knr_decl(const SymScan *sc, size_t lparen, size_t close, size_t k)
{
 int words = 0;
 long last = -1;
 long e;

 for (; k < sc->nt; k++)
 {
  if (sym_is_wordlike(sc, k))
  {
   words++;
   last = (long) k;
  }
  else if (sym_is_op(sc, k, '['))
  {
   e = sym_group_end(sc, k);
   if (e < 0)
    return -1;
   k = (size_t) e;
  }
  else if (sym_is_op_in(sc, k, ",;"))
  {
   if (last < 0 || !sym_in_group(sc, lparen, close, (size_t) last))
    return -1;
   last = -1;
   if (sym_is_op(sc, k, ';'))
    return words >= 2 ? (long) k : -1;
  }
  else if (!sym_is_op(sc, k, '*'))
   return -1;
 }
 return -1;
}

/** An old-style definition: the declarations after the parameter group
    @lparen..@close, then the body's "{" right after the last ";". Return the
    index of that "{", or -1. */
static long sym_knr_body(const SymScan *sc, size_t lparen, size_t close)
{
 size_t k = close + 1;
 long semi;

 for (;;)
 {
  semi = sym_knr_decl(sc, lparen, close, k);
  if (semi < 0)
   return -1;
  k = (size_t) semi + 1;
  if (sym_is_op(sc, k, '{'))
   return (long) k;
 }
}

/** Is token @k a name or a ">" that a braced initialiser may follow. */
static int sym_brace_may_init(const SymScan *sc, size_t k)
{
 return sym_is_wordlike(sc, k) || sym_is_op(sc, k, '>');
}

/** Is the "," at token @k one between two names of a list that a reserved
    word opened after the parameters (`throws A, B {`).  @names is set while
    such a list may be going on: after a reserved word, until a group. */
static int sym_comma_in_names(const SymScan *sc, size_t k, int names)
{
 size_t next = k + 1;

 if (!names || !sym_is_op(sc, k, ',') || !sym_is_wordlike(sc, k - 1))
  return 0;
 while (sym_is_op(sc, next, '*'))
  next++;
 return sym_is_wordlike(sc, next);
}

/** Is token @i the first token of its row. */
static int sym_starts_row(const SymScan *sc, size_t i)
{
 return i == 0 || sc->tok[i - 1].row != sc->tok[i].row;
}

/** Does the row that starts at token @k hold, before its first "{" or ";", a
    listed introducer or a name followed by "(": a header of its own. */
static int sym_row_is_header(const SymScan *sc, size_t k)
{
 int row = sc->tok[k].row;
 size_t first;
 size_t last;

 if (sc->tok[k].kind == TK_OP || sc->tok[k].kind == TK_LIT)
  return 0;
 for (; k < sc->nt && sc->tok[k].row == row; k++)
 {
  if (sym_is_op_in(sc, k, "{;"))
   return 0;
  if (sym_is_introducer(sc, k) && sym_introducer_names(sc, k, &first, &last))
   return 1;
  if (sc->tok[k].kind == TK_WORD && sym_is_op(sc, k + 1, '('))
   return 1;
 }
 return 0;
}

/** Does the try for a body end at token @k because a later row starts a header
    of its own (what came before it was an annotation or an attribute, not a
    function).  @close is the parameter group's ")"; a row that continues the
    try (a K&R declaration, `throws X`, an initialiser) does not end it. */
static int sym_row_restarts(const SymScan *sc, size_t close, size_t k, int init)
{
 return !init && sym_starts_row(sc, k) && sc->tok[k].row > sc->tok[close].row &&
        sym_row_is_header(sc, k);
}

/**
 * sym_find_body - From the token after the parameter group, find the "{".
 * @lparen/@close: the parameter group.
 *
 * What the user gets: `const`, `noexcept`, `override`, `final`, `throw()`,
 * `throws X`, `-> T`, an attribute, and a constructor's initialiser list
 * (`: v(a), w{0}`) do not hide a definition.  A ";" or "=" right after the
 * group is a prototype, `= 0` or `= delete`, and ends the try, as does a
 * "," outside an initialiser list and outside a list of names a reserved
 * word opened (`throws A, B {`, `char *a, *b;`).  An old-style parameter list
 * is read by sym_knr_body.  A later row that starts a header of its own (an
 * annotation or an attribute came before it) ends the try, so the definition
 * under `@Table(name = "x")` or `__attribute__((noreturn))` is still listed.
 * Return: the index of the body's "{", or -1.
 */
static long sym_find_body(const SymScan *sc, size_t lparen, size_t close)
{
 size_t k = close + 1;
 int init = 0;
 int names = 0;
 long e;

 while (k < sc->nt)
 {
  if (sym_row_restarts(sc, close, k, init))
   return -1;
  if (sym_is_op(sc, k, '{') && init && sym_brace_may_init(sc, k - 1))
   e = sym_brace_end(sc, k);
  else if (sym_is_op(sc, k, '{'))
   return (long) k;
  else if (sym_is_op(sc, k, '(') || sym_is_op(sc, k, '['))
  {
   names = 0;
   e = sym_group_end(sc, k);
  }
  else if (sym_is_op(sc, k, ';'))
   return sym_knr_body(sc, lparen, close);
  else if (sym_is_op(sc, k, ':') && !sym_colon_in_scope(sc, k))
  {
   init = 1;
   k++;
   continue;
  }
  else if (sym_is_wordlike(sc, k) || sym_is_op_in(sc, k, ":-<>*&.") ||
           (init && sym_is_op(sc, k, ',')) || sym_comma_in_names(sc, k, names))
  {
   if (sc->tok[k].kind == TK_RESERVED)
    names = 1;
   k++;
   continue;
  }
  else
   return -1;
  if (e < 0)
   return -1;
  k = (size_t) e + 1;
 }
 return -1;
}

/** Does the header @from..@k hold an introducer of a type or a scope that
    gives a listed name: a block that follows it holds members. */
static int sym_header_has_type(const SymScan *sc, size_t from, size_t k)
{
 size_t i;
 size_t first;
 size_t last;

 for (i = from; i < k; i++)
  if (sc->tok[i].kind == TK_RESERVED &&
      (sc->tok[i].form == FORM_TYPE || sc->tok[i].form == FORM_SCOPE) &&
      sym_introducer_names(sc, i, &first, &last))
   return 1;
 return 0;
}

/** Where the header of the block that opens at token @b starts: just after
    the last ";", "{" or "}" outside a bracket group before it. */
static size_t sym_header_start(const SymScan *sc, size_t b)
{
 size_t k = b;
 int nest = 0;

 while (k > 0)
 {
  if (sym_is_op_in(sc, k - 1, ")]"))
   nest++;
  else if (sym_is_op_in(sc, k - 1, "([") && nest > 0)
   nest--;
  else if (nest == 0 && sym_is_op_in(sc, k - 1, ";{}"))
   break;
  k--;
 }
 return k;
}

/** Does the header @from..@b hold a "(" or an "=". */
static int sym_header_has_call(const SymScan *sc, size_t from, size_t b)
{
 size_t k;

 for (k = from; k < b; k++)
  if (sym_is_op_in(sc, k, "(="))
   return 1;
 return 0;
}

/**
 * sym_block_is_transparent - Does the "{" at token @b open a block whose
 * contents are still definitions: a class, a namespace, an "extern" block.
 *
 * What the user gets: the methods of a class in a namespace are listed, and
 * the statements inside a function body or an initialiser are not.  A block
 * is transparent after a listed type or scope name, and otherwise when its
 * header holds no "(" and no "=".
 */
static int sym_block_is_transparent(const SymScan *sc, size_t b)
{
 size_t from = sym_header_start(sc, b);

 if (sym_header_has_type(sc, from, b))
  return 1;
 return !sym_header_has_call(sc, from, b);
}

/** Where the walk of the tokens stands: the blocks it is inside, as a stack
    with one flag each (1 = opaque), and the bracket depth. */
typedef struct {
 unsigned char *opaque;
 size_t depth;
 size_t cap;
 int paren;
} SymWalk;

/** Is every block the walk is inside transparent: the open depth. */
static int sym_walk_is_open(const SymWalk *w)
{
 return w->depth == 0 || !w->opaque[w->depth - 1];
}

/** Enter a block; it is opaque when asked, and inside an opaque one. */
static void sym_walk_push(SymScan *sc, SymWalk *w, int opaque)
{
 int inherited = !sym_walk_is_open(w);
 size_t cap = w->cap;

 if (sym_reserve((void **) &w->opaque, &cap, 1, w->depth + 1))
 {
  sc->failed = 1;
  return;
 }
 w->cap = cap;
 w->opaque[w->depth++] = (unsigned char) (opaque || inherited);
}

/** Leave a block; a "}" at depth 0 is ignored. */
static void sym_walk_pop(SymWalk *w)
{
 if (w->depth > 0)
  w->depth--;
}

/**
 * sym_name_first - Where the qualified name that ends at token @w starts.
 *
 * What the user gets: `void Box::put(int a)` is listed as `Box::put`, not
 * `put`.  The name goes back while a separator the rule treats as an operator
 * touches the word before it.
 */
static size_t sym_name_first(const SymScan *sc, size_t w)
{
 for (;;)
 {
  if (w >= 2 && sym_is_op(sc, w - 1, '.') && sym_touching(sc, w - 1, w) &&
      sym_touching(sc, w - 2, w - 1) && sym_is_wordlike(sc, w - 2))
   w -= 2;
  else if (w >= 3 && sym_is_op(sc, w - 1, ':') && sym_is_op(sc, w - 2, ':') &&
           sym_touching(sc, w - 1, w) && sym_touching(sc, w - 2, w - 1) &&
           sym_touching(sc, w - 3, w - 2) && sym_is_wordlike(sc, w - 3))
   w -= 3;
  else
   return w;
 }
}

/**
 * sym_read_full_function - D3', the full form, for a name at token @i.
 *
 * What the user gets: in a language that writes the type first, a definition
 * is listed by its name before the "(", as the C family and Java write it,
 * and a prototype, a call and a statement inside a body are not.
 * Return: the index of the body's "{" when the function was listed, else -1.
 */
static long sym_read_full_function(SymScan *sc, size_t i)
{
 long close = sym_group_end(sc, i + 1);
 long body;

 if (close < 0 || sym_assign_before(sc, i))
  return -1;
 body = sym_find_body(sc, i + 1, (size_t) close);
 if (body < 0)
  return -1;
 sym_emit_name(sc, sym_name_first(sc, i), i, SYM_FUNCTION_KIND);
 return body;
}

/**
 * sym_read_short_function - D3', the short form, for a name at token @i.
 *
 * What the user gets: in a language that has a function word, `cleanup() {`
 * at the start of a row is listed as a function, and `if f(x) in {1, 2}:` is
 * not.
 */
static void sym_read_short_function(SymScan *sc, size_t i)
{
 long close;

 if (!sym_starts_row(sc, i) || !sym_is_op(sc, i + 1, '('))
  return;
 close = sym_group_end(sc, i + 1);
 if (close < 0 || !sym_is_op(sc, (size_t) close + 1, '{'))
  return;
 sym_emit_name(sc, i, i, SYM_FUNCTION_KIND);
}

/* ---------------------------------------------------------------------- */
/* Constants, aliases and variables (D5, D6, D4)                          */
/* ---------------------------------------------------------------------- */

/** The kind words of the names these rules list. */
static const char SYM_CONSTANT_KIND[] = "constant";
static const char SYM_VARIABLE_KIND[] = "variable";

/** Where the group or block that opens at token @k closes; @k itself when it
    opens nothing.  Return -1 when it never closes. */
static long sym_nested_end(const SymScan *sc, size_t k)
{
 if (sym_is_op(sc, k, '(') || sym_is_op(sc, k, '['))
  return sym_group_end(sc, k);
 if (sym_is_op(sc, k, '{'))
  return sym_brace_end(sc, k);
 return (long) k;
}

/** Is token @k the first of a statement: the first of its row, or the one
    after a ";", "{" or "}". */
static int sym_is_statement_start(const SymScan *sc, size_t k)
{
 return k == 0 || sc->tok[k - 1].row != sc->tok[k].row ||
        sym_is_op_in(sc, k - 1, ";{}");
}

/** The first name of the rule (a word it does not reserve) from token @from
    up to, not including, @to; -1 when there is none. */
static long sym_first_word(const SymScan *sc, size_t from, size_t to)
{
 size_t k;

 for (k = from; k < to; k++)
  if (sc->tok[k].kind == TK_WORD)
   return (long) k;
 return -1;
}

/* --- D5: the members of an enum --------------------------------------- */

/** Where the block of the enum header that begins at its word, token @i,
    opens; -1 when a ";", a "(" or an "=" comes first (a use, not a body). */
static long sym_enum_block(const SymScan *sc, size_t i)
{
 size_t k;

 for (k = i + 1; k < sc->nt; k++)
 {
  if (sym_is_op(sc, k, '{'))
   return (long) k;
  if (sym_is_op_in(sc, k, ";()="))
   return -1;
 }
 return -1;
}

/** Does what follows the name at token @k make it a member: "," "=" "}" "("
    "{" or the end of the text. */
static int sym_enum_member_follows(const SymScan *sc, size_t k)
{
 return k + 1 >= sc->nt || sym_is_op_in(sc, k + 1, ",=}({");
}

/** Where the item that starts at token @k ends: its "," or @end, past the
    groups and blocks inside it. */
static size_t sym_enum_item_end(const SymScan *sc, size_t k, size_t end)
{
 long e;

 while (k < end && !sym_is_op(sc, k, ','))
 {
  e = sym_nested_end(sc, k);
  if (e < 0)
   return end;
  k = (size_t) e + 1;
 }
 return k;
}

/**
 * sym_enum_members - List the constants of the enum block that opens at @b.
 *
 * What the user gets: `enum color { RED, GREEN };` lists RED and GREEN as
 * constants, with or without a name for the enum.  The first name of each
 * item counts when "," "=" "}" "(" or "{" follows it.
 */
static void sym_enum_members(SymScan *sc, size_t b)
{
 long e = sym_brace_end(sc, b);
 size_t end = e < 0 ? sc->nt : (size_t) e;
 size_t k = b + 1;

 while (k < end)
 {
  if (sc->tok[k].kind == TK_WORD && sym_enum_member_follows(sc, k))
   sym_emit_name(sc, k, k, SYM_CONSTANT_KIND);
  k = sym_enum_item_end(sc, k, end);
  if (k < end)
   k++;
 }
}

/** D5 for the word at token @i: when it is a word whose block lists constants
    and it heads a statement, list the members of its block. */
static void sym_read_members(SymScan *sc, size_t i)
{
 long b;

 if (!sc->tok[i].members || sym_follows_notdef(sc, i) ||
     !sym_starts_statement(sc, i))
  return;
 b = sym_enum_block(sc, i);
 if (b >= 0)
  sym_enum_members(sc, (size_t) b);
}

/* --- D6: the alias form ------------------------------------------------ */

/** The ";" that ends the alias statement that begins at token @i, past the
    groups and blocks inside it; -1 when there is none. */
static long sym_alias_end(const SymScan *sc, size_t i)
{
 size_t k;
 long e;

 for (k = i; k < sc->nt; k++)
 {
  if (sym_is_op(sc, k, ';'))
   return (long) k;
  e = sym_nested_end(sc, k);
  if (e < 0)
   return -1;
  k = (size_t) e;
 }
 return -1;
}

/** The name in the first "(" group of the statement @i..@end that starts with
    "*", "&" or "^" (`typedef int (*cb_t)(int);`); -1 when there is none. */
static long sym_alias_pointer_name(const SymScan *sc, size_t i, size_t end)
{
 size_t k;
 long e;
 long w;

 for (k = i + 1; k < end; k++)
 {
  e = sym_nested_end(sc, k);
  if (e < 0)
   return -1;
  if (sym_is_op(sc, k, '(') && sym_is_op_in(sc, k + 1, "*&^"))
  {
   w = sym_first_word(sc, k + 1, (size_t) e);
   if (w >= 0)
    return w;
  }
  k = (size_t) e;
 }
 return -1;
}

/** The name right before the first "(" group of the statement @i..@end
    (`typedef int fn_t(int);`); -1 when there is none. */
static long sym_alias_function_name(const SymScan *sc, size_t i, size_t end)
{
 size_t k;
 long e;

 for (k = i + 1; k < end; k++)
 {
  if (sym_is_op(sc, k, '(') && sc->tok[k - 1].kind == TK_WORD)
   return (long) k - 1;
  e = sym_nested_end(sc, k);
  if (e < 0)
   return -1;
  k = (size_t) e;
 }
 return -1;
}

/** List each name of the statement @i..@end that stands right before a ","
    or the ";" outside any group (`typedef T a_t, *a_p;`), a "[..]" between
    allowed. */
static void sym_alias_list_names(SymScan *sc, size_t i, size_t end, const char *kind)
{
 long last = -1;
 size_t k;
 long e;

 for (k = i + 1; k <= end; k++)
 {
  if (sc->tok[k].kind == TK_WORD)
   last = (long) k;
  else if (sym_is_op_in(sc, k, ",;"))
  {
   if (last >= 0)
    sym_emit_name(sc, (size_t) last, (size_t) last, kind);
   last = -1;
  }
  else if (!sym_is_op(sc, k, '['))
  {
   e = sym_nested_end(sc, k);
   if (e < 0)
    return;
   k = (size_t) e;
  }
  else
  {
   e = sym_group_end(sc, k);
   if (e < 0)
    return;
   k = (size_t) e;
  }
 }
}

/**
 * sym_read_alias - D6, for the alias word at token @i.
 *
 * What the user gets: `typedef int (*cb_t)(int);`, `typedef int fn_t(int);`,
 * `typedef struct { int a; } td_anon;` and `typedef T a_t, *a_p;` list the
 * names they define, and the statement stops at its own ";", so the
 * declaration after it is read on its own.
 */
static void sym_read_alias(SymScan *sc, size_t i)
{
 long end;
 long w;

 if (sc->tok[i].form != FORM_ALIAS || sym_follows_notdef(sc, i) ||
     !sym_starts_statement(sc, i))
  return;
 end = sym_alias_end(sc, i);
 if (end < 0)
  return;
 w = sym_alias_pointer_name(sc, i, (size_t) end);
 if (w < 0)
  w = sym_alias_function_name(sc, i, (size_t) end);
 if (w >= 0)
  sym_emit_name(sc, (size_t) w, (size_t) w, sc->tok[i].vkind);
 else
  sym_alias_list_names(sc, i, (size_t) end, sc->tok[i].vkind);
}

/* --- D4: variables at depth 0 ------------------------------------------ */

/** What the reader of one declaration holds while it goes over the tokens. */
typedef struct {
 long cand;          /* first token of the last name seen, or -1 */
 size_t cand_last;   /* its last token (a qualified name) */
 int types;          /* type words and type names so far */
 int names;          /* names since the statement or the last "," */
 int intro;          /* the last token was a type introducer */
 int block_ok;       /* a "{" may come now: after a type word or its tag */
 int was_intro;      /* intro and block_ok as they were before this token */
 int was_ok;
 int done;           /* the ";" was read */
 int fail;           /* not a declaration */
} SymDecl;

/** The name seen last was a type, not the declarator: count it as a type. */
static void sym_decl_release(SymDecl *d)
{
 if (d->cand >= 0)
 {
  d->types++;
  d->cand = -1;
 }
}

/** List the declarator the reader holds, when a type stands before it. */
static void sym_decl_emit(SymScan *sc, SymDecl *d)
{
 if (d->cand >= 0 && d->types >= 1)
  sym_emit_name(sc, (size_t) d->cand, d->cand_last, SYM_VARIABLE_KIND);
 d->cand = -1;
}

/** A reserved word of a declaration: a type word, never a definition word. */
static size_t sym_decl_reserved(SymDecl *d, const SymScan *sc, size_t k)
{
 int f = sc->tok[k].form;

 if (f == FORM_NOTDEF || f == FORM_ALIAS || f == FORM_SCOPE ||
     f == FORM_FUNCTION || f == FORM_MACRO)
 {
  d->fail = 1;
  return k + 1;
 }
 sym_decl_release(d);
 d->types++;
 if (f == FORM_TYPE)
 {
  d->intro = 1;
  d->block_ok = 1;
 }
 return k + 1;
}

/** A name of a declaration: the tag of a type introducer, or a type name or
    the declarator.  Return the token after the whole name. */
static size_t sym_decl_name(SymDecl *d, const SymScan *sc, size_t k)
{
 size_t last = sym_name_last(sc, k);

 if (d->was_intro)
 {
  d->types++;
  d->block_ok = 1;
  return last + 1;
 }
 sym_decl_release(d);
 d->cand = (long) k;
 d->cand_last = last;
 d->names++;
 if (d->names > 2)
  d->fail = 1;
 return last + 1;
}

/** Where the initialiser that starts at token @k ends: its "," or ";" outside
    any group; the end of the text, with the reader failed, when none. */
static size_t sym_decl_initialiser(SymDecl *d, const SymScan *sc, size_t k)
{
 long e;

 while (k < sc->nt)
 {
  if (sym_is_op_in(sc, k, ",;"))
   return k;
  e = sym_nested_end(sc, k);
  if (e < 0)
   break;
  k = (size_t) e + 1;
 }
 d->fail = 1;
 return sc->nt;
}

/** A "<..>" right after a name is part of its type. */
static size_t sym_decl_angle(SymDecl *d, const SymScan *sc, size_t k)
{
 long e = sym_angle_end(sc, k);

 if (d->cand < 0 || !sym_touching(sc, d->cand_last, k) || e < 0)
 {
  d->fail = 1;
  return k + 1;
 }
 sym_decl_release(d);
 return (size_t) e + 1;
}

/** A "{" in a declaration is the body of a type just named, or no declaration. */
static size_t sym_decl_block(SymDecl *d, const SymScan *sc, size_t k)
{
 long e = sym_brace_end(sc, k);

 if (!d->was_ok || e < 0)
 {
  d->fail = 1;
  return k + 1;
 }
 d->cand = -1;
 return (size_t) e + 1;
}

/** A "[" ends the declarator; its dimensions are passed over. */
static size_t sym_decl_dimension(SymDecl *d, SymScan *sc, size_t k)
{
 long e = sym_group_end(sc, k);

 sym_decl_emit(sc, d);
 if (e < 0)
 {
  d->fail = 1;
  return k + 1;
 }
 return (size_t) e + 1;
}

/** An operator of a declaration. */
static size_t sym_decl_op(SymDecl *d, SymScan *sc, size_t k)
{
 if (sym_is_op_in(sc, k, "*&"))
 {
  sym_decl_release(d);
  return k + 1;
 }
 if (sym_is_op(sc, k, '<'))
  return sym_decl_angle(d, sc, k);
 if (sym_is_op(sc, k, '{'))
  return sym_decl_block(d, sc, k);
 if (sym_is_op(sc, k, '['))
  return sym_decl_dimension(d, sc, k);
 if (sym_is_op(sc, k, '='))
 {
  sym_decl_emit(sc, d);
  return sym_decl_initialiser(d, sc, k + 1);
 }
 if (sym_is_op(sc, k, ','))
 {
  sym_decl_emit(sc, d);
  d->names = 0;
  return k + 1;
 }
 if (sym_is_op(sc, k, ';'))
 {
  sym_decl_emit(sc, d);
  d->done = 1;
  return k + 1;
 }
 d->fail = 1;
 return k + 1;
}

/** Read token @k of a declaration and return the next to read. */
static size_t sym_decl_step(SymDecl *d, SymScan *sc, size_t k)
{
 d->was_intro = d->intro;
 d->was_ok = d->block_ok;
 d->intro = 0;
 d->block_ok = 0;
 if (sc->tok[k].kind == TK_RESERVED)
  return sym_decl_reserved(d, sc, k);
 if (sc->tok[k].kind == TK_WORD)
  return sym_decl_name(d, sc, k);
 if (sc->tok[k].kind == TK_OP)
  return sym_decl_op(d, sc, k);
 d->fail = 1;
 return k + 1;
}

/**
 * sym_read_variables - D4, the declaration that starts at token @s.
 *
 * What the user gets: the globals of a C file (`int g = 0;`, `static const
 * char *s = "x";`, `int a, *b[3];`, `struct stat st;`, `struct p { int x; }
 * p1;`) are listed as variables, and a prototype, a forward declaration, an
 * `extern` and a function are not.  Type words come first, then the
 * declarator, a name that ends at ";", ",", "=" or "[".
 */
static void sym_read_variables(SymScan *sc, size_t s)
{
 SymDecl d;
 size_t k = s;

 memset(&d, 0, sizeof d);
 d.cand = -1;
 while (k < sc->nt && !d.fail && !d.done)
  k = sym_decl_step(&d, sc, k);
}

/** Does D4 read a declaration at token @i: the language writes declarations
    ending in the name (switch A), and the token starts a statement outside
    every block and bracket group. */
static int sym_variables_head(const SymScan *sc, const SymWalk *w, size_t i)
{
 return (sc->sw & WPE_SYMBOLS_SW_A) && w->depth == 0 && w->paren == 0 &&
        sym_is_statement_start(sc, i);
}

/** D5 and D6 on a reserved word at token @i. */
static void sym_read_typed_forms(SymScan *sc, size_t i)
{
 if (sc->tok[i].kind != TK_RESERVED)
  return;
 sym_read_members(sc, i);
 sym_read_alias(sc, i);
}

/** Does the rule write blocks with braces the scan can follow. */
static int sym_has_blocks(const SymScan *sc)
{
 return (sc->sw & WPE_SYMBOLS_SW_T) != 0;
}

/** Enter the block that opens at token @b of the walk. */
static void sym_walk_open_block(SymScan *sc, SymWalk *w, size_t b)
{
 if (sym_walk_is_open(w) && sym_block_is_transparent(sc, b))
  sym_walk_push(sc, w, 0);
 else
  sym_walk_push(sc, w, 1);
}

/** Does token @i name a function the full form may read: a name, outside any
    bracket group, at open depth, followed by a "(". */
static int sym_full_candidate(const SymScan *sc, const SymWalk *w, size_t i)
{
 return sc->tok[i].kind == TK_WORD && w->paren == 0 && sym_walk_is_open(w) &&
        sym_is_op(sc, i + 1, '(');
}

/**
 * sym_walk_token - Read token @i of the walk and return the next to read.
 * It keeps the bracket depth and the blocks, gives each introducer to D1',
 * each enum and alias word to D5 and D6, each statement at depth 0 to D4 and
 * each candidate name to D3'.  A function found jumps to its body's "{",
 * which opens an opaque block.
 */
static size_t sym_walk_token(SymScan *sc, SymWalk *w, size_t i)
{
 long body;

 if (sym_is_introducer(sc, i))
  sym_read_introducer(sc, i);
 sym_read_typed_forms(sc, i);
 if (sc->sw & WPE_SYMBOLS_SW_F)
 {
  if (sc->tok[i].kind == TK_WORD)
   sym_read_short_function(sc, i);
  return i + 1;
 }
 if (!sym_has_blocks(sc))
  return i + 1;
 if (sym_variables_head(sc, w, i))
  sym_read_variables(sc, i);
 if (sym_is_op_in(sc, i, "(["))
  w->paren++;
 else if (sym_is_op_in(sc, i, ")]") && w->paren > 0)
  w->paren--;
 else if (sym_is_op(sc, i, '{') && w->paren == 0)
  sym_walk_open_block(sc, w, i);
 else if (sym_is_op(sc, i, '}') && w->paren == 0)
  sym_walk_pop(w);
 else if (sym_full_candidate(sc, w, i))
 {
  body = sym_read_full_function(sc, i);
  if (body >= 0)
  {
   sym_walk_push(sc, w, 1);
   return (size_t) body + 1;
  }
 }
 return i + 1;
}

/** Walk every token once: D1' on each introducer, D3' on each function with
    no word. */
static void sym_walk(SymScan *sc)
{
 SymWalk w;
 size_t i = 0;

 memset(&w, 0, sizeof w);
 while (i < sc->nt && !sc->failed)
  i = sym_walk_token(sc, &w, i);
 free(w.opaque);
}

/* ---------------------------------------------------------------------- */
/* The list                                                               */
/* ---------------------------------------------------------------------- */

/** The order the found names are sorted into: by row, then column, then the
    order they were found in (a name found twice keeps the first kind).  The
    names are sorted through pointers into one array, so the address is the
    order found in. */
static int sym_compare(const void *pa, const void *pb)
{
 const WpeSymbol *x = *(WpeSymbol *const *) pa;
 const WpeSymbol *y = *(WpeSymbol *const *) pb;

 if (x->line != y->line)
  return x->line < y->line ? -1 : 1;
 if (x->col != y->col)
  return x->col < y->col ? -1 : 1;
 return x < y ? -1 : (x > y ? 1 : 0);
}

/** Do two names have the same text. */
static int sym_same_name(const char *a, const char *b)
{
 size_t n = strlen(a);

 return strlen(b) == n && memcmp(a, b, n) == 0;
}

/** Is the symbol @s the same thing as one kept on its row: the same place or
    the same name. */
static int sym_is_repeat(const WpeSymbol *kept, size_t nkept, const WpeSymbol *s)
{
 size_t k;

 for (k = nkept; k > 0 && kept[k - 1].line == s->line; k--)
  if (kept[k - 1].col == s->col || sym_same_name(kept[k - 1].name, s->name))
   return 1;
 return 0;
}

/** Sort the found names, drop repeats, keep the first @max in the array at
    @outp, which holds @cap now and grows as names are kept (a failed growth
    keeps what is there and counts as a cut).  Every name not handed to the
    array is freed.  Return how many are in it. */
static size_t sym_finish(SymScan *sc, WpeSymbol **outp, size_t *cap, size_t max,
                         int *cut)
{
 WpeSymbol **order = NULL;
 size_t i;
 size_t n = 0;
 int over = 0;

 if (sc->found.n)
  order = malloc(sc->found.n * sizeof *order);
 if (order)
 {
  for (i = 0; i < sc->found.n; i++)
   order[i] = &sc->found.item[i];
  qsort(order, sc->found.n, sizeof *order, sym_compare);
 }
 for (i = 0; order && i < sc->found.n; i++)
 {
  WpeSymbol *s = order[i];

  if (sym_is_repeat(*outp, n, s))
   free(s->name);
  else if (n >= max || sym_reserve((void **) outp, cap, sizeof **outp, n + 1))
  {
   free(s->name);
   over = 1;
  }
  else
   (*outp)[n++] = *s;
  s->name = NULL;
 }
 if (!order)
  for (i = 0; i < sc->found.n; i++)
   free(sc->found.item[i].name);
 free(order);
 if (cut)
  *cut = over;
 return n;
}

/* ---------------------------------------------------------------------- */
/* Merging the scan with a language server's list (R9)                    */
/* ---------------------------------------------------------------------- */

/** The part of a server's name that identifies it: cut at the first "(" and
    taken from its last "." or "::" (`Foo::bar(int)` is `bar`). */
static void sym_server_key(const char *name, const char **key, size_t *len)
{
 size_t end = strcspn(name, "(");
 size_t start = 0;
 size_t k;

 for (k = 0; k < end; k++)
 {
  if (name[k] == '.')
   start = k + 1;
  else if (name[k] == ':' && k + 1 < end && name[k + 1] == ':')
  {
   start = k + 2;
   k++;
  }
 }
 *key = name + start;
 *len = end - start;
}

/** Does a row of the scan carry the name some row of the server's list has. */
static int sym_server_has(const WpeSymbol *theirs, size_t m, const WpeSymbol *row)
{
 const char *mine = row->name + row->tail;
 size_t mlen = strlen(mine);
 const char *key;
 size_t klen;
 size_t k;

 for (k = 0; k < m; k++)
 {
  sym_server_key(theirs[k].name, &key, &klen);
  if (klen == mlen && memcmp(key, mine, mlen) == 0)
   return 1;
 }
 return 0;
}

/** Fill @all with copies of the server's rows, then the scan rows the server
    did not name (their names move over, the others are freed).  Return how
    many rows @all holds, or -1 when there is no memory. */
static long sym_merge_collect(WpeSymbol *all, WpeSymbol *mine, size_t n,
                              const WpeSymbol *theirs, size_t m)
{
 size_t used = 0;
 size_t k;

 for (k = 0; k < m; k++)
 {
  all[used] = theirs[k];
  all[used].name = strdup(theirs[k].name);
  if (!all[used].name)
  {
   while (used > 0)
    free(all[--used].name);
   return -1;
  }
  used++;
 }
 for (k = 0; k < n; k++)
 {
  if (sym_server_has(theirs, m, &mine[k]))
   free(mine[k].name);
  else
   all[used++] = mine[k];
  mine[k].name = NULL;
 }
 return (long) used;
}

size_t wpe_symbols_merge(WpeSymbol *mine, size_t n, const WpeSymbol *theirs,
                         size_t m, size_t max, int *cut)
{
 WpeSymbol *all = malloc((n + m + 1) * sizeof *all);
 WpeSymbol **order = malloc((n + m + 1) * sizeof *order);
 long used = -1;
 size_t i;
 size_t kept = 0;

 if (cut)
  *cut = 0;
 if (all && order)
  used = sym_merge_collect(all, mine, n, theirs, m);
 if (used < 0)
 {
  free(all);
  free(order);
  return n;
 }
 for (i = 0; i < (size_t) used; i++)
  order[i] = &all[i];
 qsort(order, (size_t) used, sizeof *order, sym_compare);
 for (i = 0; i < (size_t) used; i++)
 {
  if (sym_is_repeat(mine, kept, order[i]))
   free(order[i]->name);
  else if (kept >= max)
  {
   free(order[i]->name);
   if (cut)
    *cut = 1;
  }
  else
   mine[kept++] = *order[i];
 }
 free(order);
 free(all);
 return kept;
}

void wpe_symbols_free(WpeSymbol *syms, size_t n)
{
 size_t i;

 for (i = 0; i < n; i++)
 {
  free(syms[i].name);
  syms[i].name = NULL;
 }
}

/* ---------------------------------------------------------------------- */
/* The scan                                                               */
/* ---------------------------------------------------------------------- */

/** Scratch for one row: its bytes with a NUL after them, and a class each. */
typedef struct {
 unsigned char *bytes;
 unsigned char *cls;
 size_t cap;
} SymRowBuf;

/** Copy row @y into @rb, NUL ended, and make room for its classes. Return its
    length, or -1 when there is no memory. */
static int sym_row_load(SymRowBuf *rb, WpeSymRow row, void *ud, int y)
{
 int len = 0;
 const unsigned char *s = row(ud, y, &len);
 unsigned char *p;

 if (!s || len < 0)
  len = 0;
 if ((size_t) len + 1 > rb->cap)
 {
  p = realloc(rb->bytes, (size_t) len + 1);
  if (!p)
   return -1;
  rb->bytes = p;
  p = realloc(rb->cls, (size_t) len + 1);
  if (!p)
   return -1;
  rb->cls = p;
  rb->cap = (size_t) len + 1;
 }
 if (len)
  memcpy(rb->bytes, s, (size_t) len);
 rb->bytes[len] = '\0';
 return len;
}

/** Read every row of the text into tokens, chaining the highlighter's state
    from row 0.  Return 0, or -1 when there is no memory. */
static int sym_lex_text(SymScan *sc, WpeSymRow row, void *ud, int rows)
{
 SymRowBuf rb = {NULL, NULL, 0};
 WpeSynState state = WPE_SYN_START;
 int y;
 int len;

 for (y = 0; y < rows && !sc->failed; y++)
 {
  len = sym_row_load(&rb, row, ud, y);
  if (len < 0)
  {
   sc->failed = 1;
   break;
  }
  if (!wpe_syn_row_continues(sc->rule, rb.bytes, len, 1))
   state = WPE_SYN_START;
  state = sym_classify_row(sc->rule, rb.bytes, len, state, rb.cls);
  sym_lex_row(sc, y, rb.bytes, rb.cls, len);
 }
 free(rb.bytes);
 free(rb.cls);
 return sc->failed ? -1 : 0;
}

/** Scan the text and hand the names to the array at @outp (see sym_finish). */
static size_t sym_scan_into(const WpeSyntaxRule *rule, WpeSymRow row, void *ud,
                            int rows, WpeSymbol **outp, size_t *cap, size_t max,
                            int *cut)
{
 SymScan sc;
 size_t n;

 if (cut)
  *cut = 0;
 if (!rule || !row || rows <= 0)
  return 0;
 memset(&sc, 0, sizeof sc);
 sc.rule = rule;
 sc.sw = wpe_symbols_switches(rule);
 sym_lex_text(&sc, row, ud, rows);
 sym_walk(&sc);
 n = sym_finish(&sc, outp, cap, max, cut);
 free(sc.found.item);
 free(sc.cond);
 free(sc.tok);
 free(sc.arena);
 return n;
}

size_t wpe_symbols_scan(const WpeSyntaxRule *rule, WpeSymRow row, void *ud,
                        int rows, WpeSymbol *out, size_t max, int *cut)
{
 size_t cap = max;

 return sym_scan_into(rule, row, ud, rows, &out, &cap, max, cut);
}

size_t wpe_symbols_scan_grow(const WpeSyntaxRule *rule, WpeSymRow row, void *ud,
                             int rows, WpeSymbol **out, size_t max, int *cut)
{
 size_t cap = 0;

 *out = NULL;
 return sym_scan_into(rule, row, ud, rows, out, &cap, max, cut);
}
