/* we_gitdoor.c -- the talk between the front over a session's git and the editor.  See we_gitdoor.h.
 *
 * On the wire: the length in four bytes, the lowest first, then each text with its closing zero byte.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include "we_gitdoor.h"

#define GD_HEAD     sizeof ((WpeGitdoorMsg *)0)->head
#define GD_WAITING  8

/** gd_address - @path as a socket address.  Return: 0, or -1 when it is too long. */
static int gd_address(struct sockaddr_un *a, const char *path)
{
 const size_t n = strlen(path);

 memset(a, 0, sizeof *a);
 a->sun_family = AF_UNIX;
 if (n >= sizeof a->sun_path) {
  errno = ENAMETOOLONG;
  return -1;
 }
 memcpy(a->sun_path, path, n);
 return 0;
}

/** gd_own - Keep @fd from the programs started here, and with @quick from ever waiting.  Return: @fd or -1. */
static int gd_own(int fd, int quick)
{
 if (fd < 0)
  return -1;
 if (fcntl(fd, F_SETFD, FD_CLOEXEC) == 0 && (!quick || fcntl(fd, F_SETFL, O_NONBLOCK) == 0))
  return fd;
 close(fd);
 return -1;
}

int wpe_gitdoor_connect(const char *path)
{
 struct sockaddr_un a;
 int fd;

 if (gd_address(&a, path) != 0 || (fd = gd_own(socket(AF_UNIX, SOCK_STREAM, 0), 0)) < 0)
  return -1;
 if (connect(fd, (struct sockaddr *)&a, sizeof a) == 0)
  return fd;
 close(fd);
 return -1;
}

int wpe_gitdoor_listen(const char *path)
{
 struct sockaddr_un a;
 int fd;

 if (gd_address(&a, path) != 0 || (fd = gd_own(socket(AF_UNIX, SOCK_STREAM, 0), 1)) < 0)
  return -1;
 if (bind(fd, (struct sockaddr *)&a, sizeof a) == 0 && listen(fd, GD_WAITING) == 0)
  return fd;
 close(fd);
 return -1;
}

int wpe_gitdoor_accept(int listener)
{
 return gd_own(accept(listener, NULL, NULL), 1);
}

/** gd_send - All @n bytes, without a signal when the other end has gone.  The editor's answers are short and
 *  its descriptor never waits: one that has no room for them belongs to a caller that takes none, and the
 *  editor does not stand still for it.  Return: 0 or -1. */
static int gd_send(int fd, const void *bytes, size_t n)
{
 const char *p = bytes;

 while (n) {
  ssize_t done = send(fd, p, n, MSG_NOSIGNAL);

  if (done > 0) {
   p += done;
   n -= (size_t)done;
  } else if (done == 0 || errno != EINTR) {
   return -1;
  }
 }
 return 0;
}

/** gd_size - The bytes @count texts take in a message. */
static size_t gd_size(int count, const char *const *texts)
{
 size_t total = 0;
 int i;

 for (i = 0; i < count; i++)
  total += strlen(texts[i]) + 1;
 return total;
}

int wpe_gitdoor_takes(int count, const char *const *texts)
{
 return count <= WPE_GITDOOR_TEXTS && gd_size(count, texts) <= WPE_GITDOOR_MAX;
}

int wpe_gitdoor_say(int fd, int count, const char *const *texts)
{
 unsigned char head[GD_HEAD];
 size_t total;
 int i;

 if (!wpe_gitdoor_takes(count, texts))
  return -1;
 total = gd_size(count, texts);
 for (i = 0; i < (int)sizeof head; i++)
  head[i] = (unsigned char)(total >> (8 * i));
 if (gd_send(fd, head, sizeof head) != 0)
  return -1;
 for (i = 0; i < count; i++)
  if (gd_send(fd, texts[i], strlen(texts[i]) + 1) != 0)
   return -1;
 return 0;
}

/** gd_total - The length the head of @m says. */
static size_t gd_total(const WpeGitdoorMsg *m)
{
 size_t n = 0;
 int i;

 for (i = 0; i < (int)sizeof m->head; i++)
  n |= (size_t)m->head[i] << (8 * i);
 return n;
}

/** gd_split - The bytes of a whole message as its texts.  Return: 1, or -1 when they are none. */
static int gd_split(WpeGitdoorMsg *m, size_t total)
{
 char *p, *end = m->bytes + total;

 if (end[-1] != '\0')
  return -1;
 for (p = m->bytes; p < end; p += strlen(p) + 1) {
  if (m->count >= WPE_GITDOOR_TEXTS)
   return -1;
  m->text[m->count++] = p;
 }
 m->text[m->count] = NULL;
 return 1;
}

int wpe_gitdoor_hear(int fd, WpeGitdoorMsg *m)
{
 for (;;) {
  const int in_head = m->got < sizeof m->head;
  const size_t total = in_head ? 0 : gd_total(m), at = in_head ? m->got : m->got - sizeof m->head;
  ssize_t got;

  if (!in_head && (!total || total > WPE_GITDOOR_MAX || (!m->bytes && !(m->bytes = malloc(total)))))
   return -1;
  if (!in_head && at == total)
   return gd_split(m, total);
  got = recv(fd, in_head ? (char *)m->head + at : m->bytes + at, (in_head ? sizeof m->head : total) - at, 0);
  if (got > 0)
   m->got += (size_t)got;
  else if (got == 0 || (errno != EINTR && errno != EAGAIN))
   return -1;
  else if (errno == EAGAIN)
   return 0;
 }
}

void wpe_gitdoor_forget(WpeGitdoorMsg *m)
{
 free(m->bytes);
 memset(m, 0, sizeof *m);
}
