/* we_optline.h -- the one owner of a text value written as a line of a
   settings file.

   A settings file is read line by line: "Key : value", the value running to
   the end of the line.  A value that holds a line break therefore does not
   stay a value: what follows the break is read as a setting of its own.  A
   model name a server lists, a folder's name, a hand typed command all end
   up in such a line, and a name such as "good<LF>AIContain : off" once
   saved turned the assistant's sandbox off for the next session.

   Every text value of every settings file the editor writes goes through the
   functions below.  A value with a control byte (any byte under 0x20, except
   a tab where the key allows one, and 0x7f) is never written as a line.
   What the user gets instead:

     - the setting keeps the value it had in the file before this save, if
       the file had one, and is left out otherwise;
     - every other setting is saved as usual;
     - the names of the settings that could not be saved are kept, so one
       sentence can say which and why.

   Values joined by '|' on one line (a provider's name, endpoint, model and
   certificate file) are refused when a field holds a '|' or when the whole
   line is longer than WPE_OPTLINE_JOIN_MAX, because the reader would split
   them into other values.

   Plain C: libc only, so a unit test links it alone. */
#ifndef WE_OPTLINE_H
#define WE_OPTLINE_H

#include <stddef.h>
#include <stdio.h>

/** The separator of values joined on one line. */
#define WPE_OPTLINE_JOIN_CHAR '|'
/** The room the writer keeps for the name of the open section. */
#define WPE_OPTLINE_SECTION_MAX 128
/** The room the writer keeps for the names of the settings it refused. */
#define WPE_OPTLINE_REFUSED_MAX 512
/** The most bytes of a joined value the editor writes: far below the 1 MiB
    an option file may hold, so one profile never crowds out the others. */
#define WPE_OPTLINE_JOIN_MAX 8191

/** One save of a settings file: the file as it was, and what was refused. */
typedef struct {
 const char *const *old;                  /* the lines of the file before this save */
 int nold;
 char section[WPE_OPTLINE_SECTION_MAX];   /* the section being written */
 char refused[WPE_OPTLINE_REFUSED_MAX];   /* the keys refused, comma separated */
 int nrefused;
 unsigned long sig;                       /* the refused keys and values, mixed */
} WpeOptLineW;

/** Is @v a text a settings line can carry whole?  The user gains that a
    value is saved only when it comes back as one value.
    @tab_ok: 1 when a tab is allowed in this key's value.
    Return: 1 when @v holds no control byte (a NULL is ""). */
int wpe_optline_text_ok(const char *v, int tab_ok);

/** Is @v a name that may stand alone, as a model, provider, tool or engine
    name taken from a server?  A name with a control byte is not a name.
    Return: 1 when it is not empty and holds no control byte, tab included. */
int wpe_optline_name_ok(const char *v);

/** Is @v one field of a '|' joined value?  Return: 1 when it holds neither a
    control byte nor a '|'. */
int wpe_optline_field_ok(const char *v);

/** Can the @n fields @f, joined by '|', be read back as these fields?
    Return: 1 when each is a field and the line fits. */
int wpe_optline_joined_ok(const char *const *f, int n);

/** Start the save of a file whose earlier lines are @old[@nold] (they stay
    owned by the caller until the save ends).  Forgets earlier refusals. */
void wpe_optline_begin(WpeOptLineW *w, const char *const *old, int nold);

/** Say which section the next lines belong to.  An old value is looked for
    only in that section. */
void wpe_optline_section(WpeOptLineW *w, const char *name);

/** Write "@key : @value" when the value can be a line.  Otherwise write the
    line the file had for @key in this section, if any, and note the refusal.
    @tab_ok: as in wpe_optline_text_ok.
    Return: 0 when the value was written, -1 when it was refused. */
int wpe_optline_put(WpeOptLineW *w, FILE *fp, const char *key, const char *value,
                    int tab_ok);

/** As wpe_optline_put for a key that may stand on several lines (one per
    value): a refused value is left out, the earlier lines are not copied. */
int wpe_optline_put_extra(WpeOptLineW *w, FILE *fp, const char *key, const char *value,
                          int tab_ok);

/** Write the line the file had for @key in this section, as it was, and say
    nothing: for a setting that names something another refusal left out (the
    active provider is the one last saved whole).
    Return: 0 when there was a line, -1 when the file had none (nothing is written). */
int wpe_optline_put_old(WpeOptLineW *w, FILE *fp, const char *key);

/** As wpe_optline_put for a value already in its stored form (the codec of
    we_optval.h writes a line break as two bytes, so the form holds none).  A
    line break left in it is refused all the same.
    Return: 0 when written, -1 when refused. */
int wpe_optline_put_encoded(WpeOptLineW *w, FILE *fp, const char *key, const char *stored);

/** Write "@key : f0|f1|..." for @n fields.  Refused when a field holds a
    control byte or a '|', or the line is over WPE_OPTLINE_JOIN_MAX bytes;
    the line the file had for @key whose first field is @f[0] is then kept.
    Return: 0 when written, -1 when refused. */
int wpe_optline_put_joined(WpeOptLineW *w, FILE *fp, const char *key,
                           const char *const *f, int n);

/** Print @text, after @sep when there is one, inside a line the caller
    builds in another format (the project file's "KEY=<tab>value" lines and
    its lists).  A text with a control byte prints nothing at all, @sep
    included, and is noted under @key.
    Return: 0 when printed, -1 when refused. */
int wpe_optline_put_value(WpeOptLineW *w, FILE *fp, const char *key, const char *sep,
                          const char *text, int tab_ok);

/** Write one whole line of the project file made of a list entry: @lead (or
    NULL), @text and the line end.  A text with a control byte, or one that
    ends in a backslash (the reader would join the next line to it), writes
    nothing and is noted under @key.
    Return: 0 when written, -1 when refused. */
int wpe_optline_put_entry(WpeOptLineW *w, FILE *fp, const char *key, const char *lead,
                          const char *text, int tab_ok);

/** As wpe_optline_put_entry, for the entry that is the last line of the file:
    nothing follows it to be joined, so a backslash at its end is written too.
    @ended is 0 to give a line with that backslash no line end, as the file
    had it; any other line always gets one. */
int wpe_optline_put_last_entry(WpeOptLineW *w, FILE *fp, const char *key, const char *lead,
                               const char *text, int tab_ok, int ended);

/** Write one "KEY=<tab>value" line of the project file: @lead is what the
    line starts with, @text the value.  A text with a control byte writes the
    line the file had for @key, when it had one, and notes the refusal.
    Return: 0 when the value was written, -1 when it was refused. */
int wpe_optline_put_assign(WpeOptLineW *w, FILE *fp, const char *key, const char *lead,
                           const char *text, int tab_ok);

/** Write the "[@name]" line that opens a section, and make it the open one.
    A name with a control byte or a ']' cannot be read back as that section,
    so nothing is written and the refusal is noted as "a section name".
    Return: 0 when written, -1 when refused (the caller leaves the section's
    lines out). */
int wpe_optline_put_header(WpeOptLineW *w, FILE *fp, const char *name);

/** Write the quoted text of a project file ("KEY=<tab>'text'"): a line
    break, a carriage return, a backslash and the quotes are escaped, so the
    text comes back as it was and never ends or continues the line. */
void wpe_optline_put_quoted(WpeOptLineW *w, FILE *fp, const char *key, const char *text);

/** The keys refused so far, "AIModel, Project", or "" when none. */
const char *wpe_optline_refused(const WpeOptLineW *w);

/** Print @text into @fp as a comment, each control byte as '?', so a name
    in a comment can never start a line of its own.  Return: bytes printed. */
size_t wpe_optline_put_comment(FILE *fp, const char *text);

#endif
