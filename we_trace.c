/* we_trace.c -- implementation of the WPE_TRACE facility (see we_trace.h).
 *
 * The whole translation unit compiles to nothing unless WPE_TRACE is defined,
 * so it is safe to keep in the build at all times. */
#include "we_trace.h"

#ifdef WPE_TRACE

#include <stdlib.h>
#include <stdarg.h>

#include "we_fmt.h"        /* a record is built whole before it is written */
#include "we_traceline.h"  /* the one writer of a trace file */

/* wpe_trace_file -- the lazily-opened append descriptor of the trace file.
 * Opened once, on the first trace, and only when $WPE_TRACE_FILE names a file
 * the user chose: with no name the trace is off, so a name fixed in a shared
 * folder is never written by a trace build.  Opened by the one trace writer,
 * so a program the editor starts never inherits the descriptor.  Returns -1
 * (tracing silently off) if there is no name or the file cannot be opened,
 * and does not retry. */
static int wpe_trace_file(void)
{
    static int fd = -1;
    static int tried = 0;

    if (!tried) {
        tried = 1;
        fd = wpe_trace_open(getenv("WPE_TRACE_FILE"));
    }
    return fd;
}

/* One record, built whole and written by the one trace writer: a trace file
 * that reached the session's limit costs the record, never the editor and the
 * text in it. */
void wpe_trace_write(const char *category, const char *fmt, ...)
{
    int fd = wpe_trace_file();
    WpeFmtText text;
    char *record;
    size_t len = 0;
    va_list ap;

    if (fd < 0)
        return;
    wpe_fmt_begin_heap(&text);
    wpe_fmt_add(&text, "[%s] ", category ? category : "?");
    va_start(ap, fmt);
    wpe_fmt_vadd(&text, fmt, ap);
    va_end(ap);
    record = wpe_fmt_end_heap(&text, &len);
    if (!record)
        return;
    wpe_trace_put(fd, record, len);
    free(record);
}

#endif /* WPE_TRACE */
