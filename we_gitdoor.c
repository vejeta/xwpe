/* we_gitdoor.c -- the door between the front over git and the editor.  See we_gitdoor.h.
 *
 * The request: its length in four bytes, then the folder and each word, each ended by a zero byte.  The
 * answer: one 'R' when git starts, then 'X', the status in one byte, the length in four and the text.
 */
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include "we_gitdoor.h"

#define GD_BEGUN     'R'
#define GD_DONE      'X'
#define GD_HEAD      6        /* 'X', the status, four bytes of length */
#define GD_READ_MS   2000     /* a request arrives whole at once or not at all */
#define GD_WAITING   8

/** gd_address - @path as a socket address.  Return: 0, or -1 when it is too long. */
static int gd_address(struct sockaddr_un *a, const char *path)
{
 size_t n = strlen(path);

 memset(a, 0, sizeof *a);
 a->sun_family = AF_UNIX;
 if (n >= sizeof a->sun_path) {
  errno = ENAMETOOLONG;
  return -1;
 }
 memcpy(a->sun_path, path, n);
 return 0;
}

/** gd_socket - A socket no started program inherits. */
static int gd_socket(void)
{
 int fd = socket(AF_UNIX, SOCK_STREAM, 0);

 if (fd >= 0 && fcntl(fd, F_SETFD, FD_CLOEXEC) != 0) {
  close(fd);
  return -1;
 }
 return fd;
}

/** gd_send - All @n bytes, without a signal when the other end has gone.  Return: 0 or -1. */
static int gd_send(int fd, const void *bytes, size_t n)
{
 const char *p = bytes;

 while (n) {
  ssize_t done = send(fd, p, n, MSG_NOSIGNAL);

  if (done < 0 && errno == EINTR)
   continue;
  if (done <= 0)
   return -1;
  p += done;
  n -= (size_t)done;
 }
 return 0;
}

/** gd_receive - All @n bytes, waiting at most @ms for each part (-1: as long as it takes).  Return: 0 or -1. */
static int gd_receive(int fd, void *bytes, size_t n, int ms)
{
 char *p = bytes;

 while (n) {
  struct pollfd w;
  ssize_t got;
  int ready;

  w.fd = fd;
  w.events = POLLIN;
  w.revents = 0;
  ready = poll(&w, 1, ms);
  if (ready < 0 && errno == EINTR)
   continue;
  if (ready <= 0)
   return -1;
  got = recv(fd, p, n, 0);
  if (got < 0 && errno == EINTR)
   continue;
  if (got <= 0)
   return -1;
  p += got;
  n -= (size_t)got;
 }
 return 0;
}

static void gd_put_length(unsigned char *to, size_t n)
{
 int i;

 for (i = 0; i < 4; i++)
  to[i] = (unsigned char)(n >> (8 * i));
}

static size_t gd_length(const unsigned char *from)
{
 size_t n = 0;
 int i;

 for (i = 0; i < 4; i++)
  n |= (size_t)from[i] << (8 * i);
 return n;
}

/** gd_send_request - The folder and the words.  Return: 0, or -1 (too long, or the door has gone). */
static int gd_send_request(int fd, const char *cwd, int argc, char *const *argv)
{
 size_t total = strlen(cwd) + 1;
 unsigned char head[4];
 int i;

 for (i = 0; i < argc; i++)
  total += strlen(argv[i]) + 1;
 if (total > WPE_GITDOOR_MAX || argc > WPE_GITACT_WORDS)
  return -1;
 gd_put_length(head, total);
 if (gd_send(fd, head, sizeof head) || gd_send(fd, cwd, strlen(cwd) + 1))
  return -1;
 for (i = 0; i < argc; i++)
  if (gd_send(fd, argv[i], strlen(argv[i]) + 1))
   return -1;
 return 0;
}

/** gd_print - @n bytes on @fd, as far as it takes them. */
static void gd_print(int fd, const char *text, size_t n)
{
 while (n) {
  ssize_t done = write(fd, text, n);

  if (done < 0 && errno == EINTR)
   continue;
  if (done <= 0)
   return;
  text += done;
  n -= (size_t)done;
 }
}

/** gd_read_answer - Wait for the answer and print it.  Return: the status to end with. */
static int gd_read_answer(int fd)
{
 unsigned char head[GD_HEAD];
 const char *gone = WPE_GITDOOR_GONE;
 char *text;
 size_t n;

 if (gd_receive(fd, head, 1, -1) == 0 && head[0] == GD_BEGUN) {
  gone = WPE_GITDOOR_GONE_BEGUN;
  head[0] = 0;
  if (gd_receive(fd, head, 1, -1) != 0)
   head[0] = 0;
 }
 if (head[0] != GD_DONE || gd_receive(fd, head + 1, GD_HEAD - 1, -1) != 0 ||
     (n = gd_length(head + 2)) > WPE_GITDOOR_MAX || (text = malloc(n + 1)) == NULL) {
  gd_print(2, gone, strlen(gone));
  return 1;
 }
 if (gd_receive(fd, text, n, -1) == 0)
  gd_print(head[1] ? 2 : 1, text, n);
 free(text);
 return head[1];
}

int wpe_gitdoor_ask(const char *path, const char *cwd, int argc, char *const *argv)
{
 struct sockaddr_un a;
 int fd, status = -1;

 if (gd_address(&a, path) != 0 || (fd = gd_socket()) < 0)
  return -1;
 if (connect(fd, (struct sockaddr *)&a, sizeof a) == 0 && gd_send_request(fd, cwd, argc, argv) == 0)
  status = gd_read_answer(fd);
 close(fd);
 return status;
}

int wpe_gitdoor_listen(const char *path)
{
 struct sockaddr_un a;
 int fd;

 if (gd_address(&a, path) != 0 || (fd = gd_socket()) < 0)
  return -1;
 if (bind(fd, (struct sockaddr *)&a, sizeof a) != 0 || listen(fd, GD_WAITING) != 0) {
  close(fd);
  return -1;
 }
 return fd;
}

/** gd_split - The request's bytes into the folder and the words.  Return: 0 or -1. */
static int gd_split(WpeGitRequest *r, size_t total)
{
 char *p = r->text, *end = r->text + total;

 if (!total || end[-1] != '\0')
  return -1;
 r->cwd = p;
 r->argc = 0;
 for (p += strlen(p) + 1; p < end; p += strlen(p) + 1) {
  if (r->argc >= WPE_GITACT_WORDS)
   return -1;
  r->argv[r->argc++] = p;
 }
 r->argv[r->argc] = NULL;
 return r->argc ? 0 : -1;
}

int wpe_gitdoor_take(int listener, WpeGitRequest *r)
{
 unsigned char head[4];
 size_t n;

 r->text = NULL;
 do
  r->fd = accept(listener, NULL, NULL);
 while (r->fd < 0 && errno == EINTR);
 if (r->fd < 0)
  return -1;
 if (fcntl(r->fd, F_SETFD, FD_CLOEXEC) == 0 && gd_receive(r->fd, head, sizeof head, GD_READ_MS) == 0 &&
     (n = gd_length(head)) <= WPE_GITDOOR_MAX && (r->text = malloc(n + 1)) != NULL &&
     gd_receive(r->fd, r->text, n, GD_READ_MS) == 0 && gd_split(r, n) == 0)
  return 0;
 wpe_gitdoor_close(r);
 return -1;
}

int wpe_gitdoor_gone(const WpeGitRequest *r)
{
 struct pollfd w;
 char byte;

 w.fd = r->fd;
 w.events = POLLIN;
 w.revents = 0;
 if (poll(&w, 1, 0) <= 0)
  return 0;
 return recv(r->fd, &byte, 1, MSG_PEEK | MSG_DONTWAIT) <= 0;
}

void wpe_gitdoor_begun(const WpeGitRequest *r)
{
 const char begun = GD_BEGUN;

 if (gd_send(r->fd, &begun, 1) != 0)
  return;                                 /* gone: the answer finds that too */
}

void wpe_gitdoor_answer(WpeGitRequest *r, int status, const char *out, size_t n)
{
 unsigned char head[GD_HEAD];

 if (r->fd >= 0) {
  if (n > WPE_GITDOOR_MAX)
   n = WPE_GITDOOR_MAX;
  head[0] = GD_DONE;
  head[1] = (unsigned char)status;
  gd_put_length(head + 2, n);
  if (gd_send(r->fd, head, sizeof head) == 0 && n && gd_send(r->fd, out, n) != 0)
   n = 0;                                 /* gone while it was told */
 }
 wpe_gitdoor_close(r);
}

void wpe_gitdoor_close(WpeGitRequest *r)
{
 if (r->fd >= 0)
  close(r->fd);
 r->fd = -1;
 free(r->text);
 r->text = NULL;
 r->argc = 0;
}
