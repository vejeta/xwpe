/* we_symbols.c                                           */
/* Copyright (C) 2026 Juan Manuel Mendez Rey              */
/* This is free software; you can redistribute it and/or  */
/* modify it under the terms of the                       */
/* GNU General Public License, see the file COPYING.      */

/*
 * The symbols of a text, for any language the editor highlights.
 *
 * The scan reads the text through the highlighter's own classifier
 * (e_syntax_step), so a word in a comment or a string is never a name, and it
 * chains the classifier's state from row 0 itself, so it needs no window and
 * no colour.  What it knows of a language it reads from the language's
 * syntax rule: the words the rule reserves, matched against one table of
 * words that introduce a named thing in some language.  No language and no
 * file name is spelt in this file.
 */

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

#include "we_symbols.h"
#include "we_synstep.h"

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
} SymVocab;

/** The one table of words that introduce a named thing in some language. A
    word counts for a file only when the file's own rule reserves it. */
static const SymVocab VOCAB[] = {
 {"class", FORM_TYPE, "class"},
 {"struct", FORM_TYPE, "struct"},
 {"union", FORM_TYPE, "union"},
 {"enum", FORM_TYPE, "enum"},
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

/** Make room for @need elements of @size bytes in the array at @p, which
    holds @cap now.  Return 0, or -1 when there is no memory. */
static int sym_reserve(void **p, size_t *cap, size_t size, size_t need)
{
 size_t newcap = *cap ? *cap : 64;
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

/** One run of the row the highlighter calls a preprocessor line, from @n.
    Return where it ends. */
static int sym_lex_preproc(SymScan *sc, int row, const unsigned char *s,
                           const unsigned char *cls, int len, int n)
{
 int end = sym_run_end(cls, len, n, WPE_SYN_PREPROC);

 if (sc->rule->preproc_cmd && s[n] == sc->rule->preproc_cmd)
  sym_lex_define(sc, row, s, n, end);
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
  switch (cls[n])
  {
  case WPE_SYN_PREPROC:
   n = sym_lex_preproc(sc, row, s, cls, len, n);
   break;
  case WPE_SYN_STRING:
  case WPE_SYN_CHAR:
  case WPE_SYN_NUMBER:
   end = sym_run_end(cls, len, n, cls[n]);
   sym_add_tok(sc, TK_LIT, row, n, s + n, end - n);
   n = end;
   break;
  case WPE_SYN_OPERATOR:
   sym_lex_operator(sc, row, s, n);
   n++;
   break;
  case WPE_SYN_RESERVED:
   end = sym_word_end(s, len, n);
   sym_lex_reserved(sc, row, s, n, end);
   n = end;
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

/** Does row @s of @len bytes continue the row above, as the rule's
    continuation column says (a character there that is not a blank). */
static int sym_row_continues(const WpeSyntaxRule *rule, const unsigned char *s,
                             int len)
{
 int column = rule->continue_column;

 if (column < 0)
  return 1;
 if (column >= len)
  return 1;
 return !isspace(s[column]);
}

/** Is @mode one a row hands on to the next (a quoted constant, a block
    comment, a directive), as against a word or a number, which end with it. */
static int sym_mode_carries(int mode)
{
 return mode == WPE_SYN_MODE_BLOCK || mode == WPE_SYN_MODE_STRING ||
        mode == WPE_SYN_MODE_CHAR || mode == WPE_SYN_MODE_PREPROC;
}

/**
 * sym_mode_after_row - The mode the next row starts in.
 * @st: the state after the last character of the row; @s/@len: the row.
 *
 * A block comment goes on to the next row; a string or a directive only when
 * the row ends with the rule's continuation character, or when the rule
 * continues rows by a column.  Anything else ends with its row, which is how
 * the highlighter hands its state from row to row.
 */
static int sym_mode_after_row(const WpeSyntaxRule *rule, const WpeSynState *st,
                              const unsigned char *s, int len)
{
 int continued;

 if (!sym_mode_carries(st->mcsw))
  return WPE_SYN_MODE_TEXT;
 if (st->mcsw == WPE_SYN_MODE_BLOCK)
  return st->mcsw;
 continued = st->bssw && len > 0 && s[len - 1] == rule->continue_char;
 if (continued || rule->continue_column >= 0)
  return st->mcsw;
 return WPE_SYN_MODE_TEXT;
}

/** The class of every byte of row @s (@len bytes, NUL after them), from the
    state @st the row starts in; @st ends as the row leaves it. */
static void sym_classify_row(const WpeSyntaxRule *rule, const unsigned char *s,
                             int len, WpeSynState *st, unsigned char *cls)
{
 int n_nd = rule->end_comment ? (int) strlen((const char *) rule->end_comment) - 1
                              : -1;
 int n;

 for (n = 0; n < len; n++)
  cls[n] = (unsigned char) e_syntax_step(rule, s, len, n, n_nd, st);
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
 int form = sc->tok[i].form;
 long j;
 size_t last;

 if (sym_follows_notdef(sc, i))
  return;
 if ((form == FORM_TYPE || form == FORM_FUNCTION) && sym_name_before(sc, i))
  return;
 if (!sym_starts_statement(sc, i))
  return;
 j = sym_name_after(sc, i);
 if (j < 0)
  return;
 last = sym_name_last(sc, (size_t) j);
 if (form == FORM_TYPE && !sym_follower_lists(sc, last))
  return;
 sym_emit_name(sc, (size_t) j, last, sc->tok[i].vkind);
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

/** Sort the found names, drop repeats, keep the first @max in @out.  Every
    name not handed to @out is freed.  Return how many are in @out. */
static size_t sym_finish(SymScan *sc, WpeSymbol *out, size_t max, int *cut)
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

  if (sym_is_repeat(out, n, s))
   free(s->name);
  else if (n >= max)
  {
   free(s->name);
   over = 1;
  }
  else
   out[n++] = *s;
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
 WpeSynState st;
 int mode = WPE_SYN_MODE_TEXT;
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
  if (!sym_row_continues(sc->rule, rb.bytes, len))
   mode = WPE_SYN_MODE_TEXT;
  e_syntax_state_start(&st, mode);
  sym_classify_row(sc->rule, rb.bytes, len, &st, rb.cls);
  sym_lex_row(sc, y, rb.bytes, rb.cls, len);
  mode = sym_mode_after_row(sc->rule, &st, rb.bytes, len);
 }
 free(rb.bytes);
 free(rb.cls);
 return sc->failed ? -1 : 0;
}

size_t wpe_symbols_scan(const WpeSyntaxRule *rule, WpeSymRow row, void *ud,
                        int rows, WpeSymbol *out, size_t max, int *cut)
{
 SymScan sc;
 size_t i;
 size_t n;

 if (cut)
  *cut = 0;
 if (!rule || !row || rows <= 0)
  return 0;
 memset(&sc, 0, sizeof sc);
 sc.rule = rule;
 sym_lex_text(&sc, row, ud, rows);
 for (i = 0; i < sc.nt && !sc.failed; i++)
  if (sym_is_introducer(&sc, i))
   sym_read_introducer(&sc, i);
 n = sym_finish(&sc, out, max, cut);
 free(sc.found.item);
 free(sc.tok);
 free(sc.arena);
 return n;
}
