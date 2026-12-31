/* we_traceline.c -- the one writer of the editor's trace files
   (see we_traceline.h).
   Copyright (C) 2026 Juan Manuel Mendez Rey
   This file is part of xwpe and is distributed under the GNU General Public
   License, version 2 or later. */

#include "we_traceline.h"

#include <errno.h>
#include <stdlib.h>
#include <unistd.h>

#include "we_fmt.h"        /* a trace record is built whole, of any length */
#include "we_write.h"      /* the one size guard every write of the editor wears */

/* The end of a trace line, which wpe_trace_vline adds to what it is given. */
#define TRACE_LINE_END "\n"

/**
 * wpe_trace_open - Open the trace file a variable names, for appending.
 * @path: the name the variable holds, or NULL or "" for no trace at all.
 *
 * What the user gets: the trace he asked for, made when it is not there yet,
 * and never a descriptor of it in a program the editor starts.  A writer that
 * keeps its file open for every message (a language server's wire) opens it
 * here once.
 * Return: the descriptor, or -1 when there is no trace to write.
 */
int wpe_trace_open(const char *path)
{
 if (!path || !*path)
  return(-1);
 return(open(path, O_WRONLY | WPE_TRACE_OPEN_AT_END, WPE_TRACE_FILE_MODE));
}

/**
 * trace_put_all - Put every byte of one record on the file.
 * @fd: the open trace file; @bytes: the record; @len: how many bytes.
 *
 * A write that stopped half way goes on from where it stopped and a signal
 * that interrupted it is no failure, so the record reaches the file whole.  A
 * file that cannot take it costs the record and nothing else.
 */
static void trace_put_all(int fd, const char *bytes, size_t len)
{
 size_t done = 0;
 ssize_t put;

 while (done < len)
 {
  put = write(fd, bytes + done, len - done);
  if (put < 0 && errno == EINTR)
   continue;
  if (put <= 0)
   return;
  done += (size_t)put;
 }
}

/**
 * wpe_trace_put - Write one record, as it is, to an open trace file.
 * @fd: the trace file, or -1 for no trace; @bytes: the record; @len: its size.
 *
 * What the user gets: a trace file that reached the session's size limit, or
 * a disk that is full, costs the record and never the editor or the text in
 * it.  The write wears the write owner's size guard, which puts the signal
 * back as it found it once the record is out, so a program the editor starts
 * later still has the user's size limit.  The end is looked for first: macOS
 * holds a write against the limit at the descriptor's own position, which in
 * a file just opened to append is its start, and let the trace grow past the
 * limit a line at a time.  A trace that is no file (a pipe, a terminal) has
 * no end to look for and is written as it is.
 */
void wpe_trace_put(int fd, const char *bytes, size_t len)
{
 if (fd < 0 || !bytes)
  return;
 (void)lseek(fd, 0, SEEK_END);
 wpe_write_guard_enter();
 trace_put_all(fd, bytes, len);
 wpe_write_guard_leave();
}

/**
 * wpe_trace_vput - Format one record and write it whole to an open trace file.
 * @fd: the trace file, or -1 for no trace; @fmt: the record, with whatever
 * line end the trace uses; @ap: its arguments.
 *
 * The record is built in one piece before it is written, so it goes out in
 * one write: a line is never interleaved with another writer's, and a record
 * the file cannot take is lost whole, as wpe_trace_put says.
 */
void wpe_trace_vput(int fd, const char *fmt, va_list ap)
{
 WpeFmtText text;
 char *record;
 size_t len = 0;

 if (fd < 0)
  return;
 wpe_fmt_begin_heap(&text);
 wpe_fmt_vadd(&text, fmt, ap);
 record = wpe_fmt_end_heap(&text, &len);
 if (!record)
  return;
 wpe_trace_put(fd, record, len);
 free(record);
}

/**
 * wpe_trace_vline - Write one line to the trace file @path names.
 * @path: the trace file, or NULL or "" for no trace at all; @fmt: the line,
 * without its newline; @ap: its arguments.
 *
 * What the user gets: the line he asked a trace for, and nothing else
 * changed.  The file is opened, written and closed for each line, so a
 * program the editor starts never holds a descriptor of it; a line past the
 * session's size limit is lost and the editor goes on (wpe_trace_put).
 */
void wpe_trace_vline(const char *path, const char *fmt, va_list ap)
{
 WpeFmtText text;
 char *line;
 size_t len = 0;
 int fd;

 if (!path || !*path)
  return;
 wpe_fmt_begin_heap(&text);
 wpe_fmt_vadd(&text, fmt, ap);
 wpe_fmt_add_bytes(&text, TRACE_LINE_END, sizeof TRACE_LINE_END - 1);
 line = wpe_fmt_end_heap(&text, &len);
 if (!line)
  return;
 fd = wpe_trace_open(path);
 if (fd >= 0)
 {
  wpe_trace_put(fd, line, len);
  close(fd);
 }
 free(line);
}
