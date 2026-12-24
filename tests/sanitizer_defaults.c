/* sanitizer_defaults.c -- what a sanitizer build of the editor does with a report.
 *
 * Linked into a sanitizer build only, never into the editor a user gets.
 *
 * AddressSanitizer writes its reports to the log_path of ASAN_OPTIONS.  The
 * undefined-behaviour checker of gcc does not: it writes to stderr, which is
 * the terminal the editor paints, so its words are painted over and a row
 * only learns that the editor ended.  __ubsan_on_report writes each one
 * beside the address reports, with the stack, before the editor ends
 * (-fno-sanitize-recover=undefined).
 */
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define REPORT_PATH_MAX 4096
#define REPORT_LINE_MAX 1024
#define OPTION_NAME "log_path="

void __ubsan_get_current_report_data(const char **kind, const char **message,
                                     const char **file, unsigned *line,
                                     unsigned *column, char **address);
void __sanitizer_print_stack_trace(void);
void __sanitizer_set_report_fd(void *fd);
void __ubsan_on_report(void);
const char *__lsan_default_options(void);
const char *__lsan_default_suppressions(void);

/* The value of log_path in ASAN_OPTIONS, without its quotes: 1 when it has one. */
static int report_path(char *path, size_t size)
{
 const char *options = getenv("ASAN_OPTIONS");
 const char *value = options ? strstr(options, OPTION_NAME) : NULL;
 size_t length;

 if (value == NULL)
  return 0;
 value += strlen(OPTION_NAME);
 if (*value == '"')
  length = strcspn(++value, "\"");
 else
  length = strcspn(value, ": ,");
 if (length == 0 || length >= size)
  return 0;
 memcpy(path, value, length);
 path[length] = '\0';
 return 1;
}

/* Called by the checker once for each report, before the program ends. */
void __ubsan_on_report(void)
{
 const char *kind = "", *message = "", *file = "";
 unsigned line = 0, column = 0;
 char *address = NULL;
 char base[REPORT_PATH_MAX], path[REPORT_PATH_MAX + 32], text[REPORT_LINE_MAX];
 int fd, length;

 __ubsan_get_current_report_data(&kind, &message, &file, &line, &column, &address);
 if (!report_path(base, sizeof base))
  return;
 snprintf(path, sizeof path, "%s.undefined.%ld", base, (long)getpid());
 length = snprintf(text, sizeof text, "%s:%u:%u: runtime error: %s (%s)\n",
                   file ? file : "?", line, column, message ? message : "?",
                   kind ? kind : "?");
 if (length >= (int)sizeof text)
  length = (int)sizeof text - 1;
 fd = open(path, O_WRONLY | O_CREAT | O_APPEND, 0600);
 if (fd < 0)
  return;
 if (write(fd, text, (size_t)length) == length) {
  __sanitizer_set_report_fd((void *)(long)fd);      /* the stack goes behind it, not on the screen */
  __sanitizer_print_stack_trace();
  __sanitizer_set_report_fd((void *)(long)STDERR_FILENO);
 }
 close(fd);
}

/* A list of the suppressions used is no report: a file at log_path means a fault. */
const char *__lsan_default_options(void)
{
 return "print_suppressions=0";
}

/* Leaks that are not the editor's, one a line, each with its reason above it.
 * The checker looks when the editor ends by itself.  A line names a library and
 * not a function because the stack of an allocation stops at the first library
 * built without frame pointers.  What a line hides is said too: with
 * ASAN_OPTIONS=fast_unwind_on_malloc=0 the whole stack is there to read. */
const char *__lsan_default_suppressions(void)
{
 return
  /* Pango's default font map reads every font of the machine into patterns
     (1.7 MB) and keeps them until the program ends; the map is Pango's and the
     editor has no call to free it.  Hides: a pattern of Xft or fontconfig the
     editor itself would forget. */
  "leak:libfontconfig.so\n"
  /* Cairo keeps what it knows of a display, and the glyphs it has drawn, until
     the program ends.  Hides: a surface the editor itself would forget. */
  "leak:libcairo.so\n";
}
