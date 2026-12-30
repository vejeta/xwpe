/* we_runhash.c -- what a run did to files git does not show.  See we_runhash.h. */
#include <errno.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "we_read.h"
#include "we_seen.h"
#include "we_runhash.h"

/* The noun the read owner's refusals name. */
#define RH_READ_WHAT "hash record"

/* ---- SHA-256 -------------------------------------------------------------- */

#define SHA_BLOCK WPE_RUNHASH_BLOCK
#define SHA_DIGEST 32

typedef WpeRunHashStream Sha256;

static const uint32_t sha_k[64] = {
 0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
 0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
 0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
 0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2
};

/** sha_rotr - Rotate a 32-bit word right. */
static uint32_t sha_rotr(uint32_t x, unsigned n)
{
 return (x >> n) | (x << (32 - n));
}

/** sha_schedule - Expand one 64-byte block into the 64 words the rounds use. */
static void sha_schedule(const unsigned char *b, uint32_t *w)
{
 int i;

 for (i = 0; i < 16; i++)
  w[i] = ((uint32_t)b[i * 4] << 24) | ((uint32_t)b[i * 4 + 1] << 16) |
         ((uint32_t)b[i * 4 + 2] << 8) | (uint32_t)b[i * 4 + 3];
 for (i = 16; i < 64; i++) {
  uint32_t s0 = sha_rotr(w[i - 15], 7) ^ sha_rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
  uint32_t s1 = sha_rotr(w[i - 2], 17) ^ sha_rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);

  w[i] = w[i - 16] + s0 + w[i - 7] + s1;
 }
}

/** sha_rounds - The 64 rounds over one scheduled block, folded into the state. */
static void sha_rounds(Sha256 *c, const uint32_t *w)
{
 uint32_t v[8];
 int i;

 memcpy(v, c->h, sizeof v);
 for (i = 0; i < 64; i++) {
  uint32_t s1 = sha_rotr(v[4], 6) ^ sha_rotr(v[4], 11) ^ sha_rotr(v[4], 25);
  uint32_t ch = (v[4] & v[5]) ^ (~v[4] & v[6]);
  uint32_t t1 = v[7] + s1 + ch + sha_k[i] + w[i];
  uint32_t s0 = sha_rotr(v[0], 2) ^ sha_rotr(v[0], 13) ^ sha_rotr(v[0], 22);
  uint32_t maj = (v[0] & v[1]) ^ (v[0] & v[2]) ^ (v[1] & v[2]);
  uint32_t t2 = s0 + maj;

  v[7] = v[6]; v[6] = v[5]; v[5] = v[4]; v[4] = v[3] + t1;
  v[3] = v[2]; v[2] = v[1]; v[1] = v[0]; v[0] = t1 + t2;
 }
 for (i = 0; i < 8; i++)
  c->h[i] += v[i];
}

/** sha_block - Fold one full block into the state. */
static void sha_block(Sha256 *c, const unsigned char *b)
{
 uint32_t w[64];

 sha_schedule(b, w);
 sha_rounds(c, w);
}

/** sha_init - Start a digest. */
static void sha_init(Sha256 *c)
{
 static const uint32_t start[8] = {
  0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19
 };

 memcpy(c->h, start, sizeof start);
 c->bits = 0;
 c->used = 0;
}

/** sha_update - Feed @len bytes. */
static void sha_update(Sha256 *c, const void *data, size_t len)
{
 const unsigned char *p = data;

 c->bits += (uint64_t)len * 8;
 while (len > 0) {
  size_t room = SHA_BLOCK - c->used, take = len < room ? len : room;

  memcpy(c->block + c->used, p, take);
  c->used += take;
  p += take;
  len -= take;
  if (c->used == SHA_BLOCK) {
   sha_block(c, c->block);
   c->used = 0;
  }
 }
}

/** sha_final - End the digest into @out (SHA_DIGEST bytes). */
static void sha_final(Sha256 *c, unsigned char *out)
{
 uint64_t bits = c->bits;
 unsigned char pad = 0x80, zero = 0, len[8];
 int i;

 sha_update(c, &pad, 1);
 while (c->used != SHA_BLOCK - 8)
  sha_update(c, &zero, 1);
 for (i = 0; i < 8; i++)
  len[i] = (unsigned char)(bits >> (56 - 8 * i));
 sha_update(c, len, 8);
 for (i = 0; i < 8; i++) {
  out[i * 4] = (unsigned char)(c->h[i] >> 24);
  out[i * 4 + 1] = (unsigned char)(c->h[i] >> 16);
  out[i * 4 + 2] = (unsigned char)(c->h[i] >> 8);
  out[i * 4 + 3] = (unsigned char)c->h[i];
 }
}

/** sha_hex - The digest as lower case hexadecimal. */
static void sha_hex(Sha256 *c, char *hex)
{
 static const char digits[] = "0123456789abcdef";
 unsigned char d[SHA_DIGEST];
 int i;

 sha_final(c, d);
 for (i = 0; i < SHA_DIGEST; i++) {
  hex[i * 2] = digits[d[i] >> 4];
  hex[i * 2 + 1] = digits[d[i] & 15];
 }
 hex[SHA_DIGEST * 2] = '\0';
}

/** wpe_runhash_stream_begin - See we_runhash.h. */
void wpe_runhash_stream_begin(WpeRunHashStream *s)
{
 sha_init(s);
}

/** wpe_runhash_stream_add - See we_runhash.h. */
void wpe_runhash_stream_add(WpeRunHashStream *s, const void *data, size_t len)
{
 sha_update(s, data, len);
}

/** wpe_runhash_stream_hex - See we_runhash.h. */
void wpe_runhash_stream_hex(WpeRunHashStream *s, char *hex)
{
 sha_hex(s, hex);
}

/** wpe_runhash_sha256_hex - See we_runhash.h. */
void wpe_runhash_sha256_hex(const void *data, size_t len, char *hex)
{
 WpeRunHashStream s;

 wpe_runhash_stream_begin(&s);
 wpe_runhash_stream_add(&s, data, len);
 wpe_runhash_stream_hex(&s, hex);
}

/* ---- noting a path -------------------------------------------------------- */

/** The bytes read in one step of a file's content. */
#define RH_CHUNK 65536

/**
 * rh_hash_file - Size and digest of the content of a regular file.
 * @path: the file; @named: the look taken of its name a moment ago, which the
 * open is judged against; @size/@hex: receive them.
 *
 * Opened through the read owner (no link followed, no waiting, a pipe refused
 * by its kind, a file that is not the one looked at refused), so a pipe put at the name after it was looked at cannot make
 * the editor wait.  Only the first WPE_RUNHASH_CONTENT_MAX bytes are hashed.
 * Return: 1 when read, 0 when it could not be (it is then noted as something else).
 */
static int rh_hash_file(const char *path, const WpeSeen *named, unsigned long long *size, char *hex)
{
 unsigned char buf[RH_CHUNK];
 size_t cap = wpe_runhash_content_max();
 WpeReadAsk ask = WPE_READ_ASK_JUDGED(RH_READ_WHAT, cap, WPE_READ_CUT, named);
 WpeReadOutcome o;
 Sha256 c;
 size_t total = 0;
 int fd = wpe_read_open(path, &ask, &o);

 if (fd < 0)
  return 0;
 sha_init(&c);
 while (total < cap) {
  size_t want = cap - total;
  ssize_t got = read(fd, buf, want < sizeof buf ? want : sizeof buf);

  if (got < 0 && errno == EINTR)
   continue;
  if (got <= 0)
   break;
  sha_update(&c, buf, (size_t)got);
  total += (size_t)got;
 }
 close(fd);
 *size = (unsigned long long)wpe_seen_size(named);
 sha_hex(&c, hex);
 return 1;
}

/** wpe_runhash_content_max - See we_runhash.h. */
size_t wpe_runhash_content_max(void)
{
 const char *text = getenv(WPE_RUNHASH_CAP_VARIABLE);
 char *end = NULL;
 unsigned long long v;

 if (!text || !*text)
  return WPE_RUNHASH_CONTENT_MAX;
 v = strtoull(text, &end, 10);
 return (*end == '\0' && v > 0 && v < WPE_RUNHASH_CONTENT_MAX) ? (size_t)v : WPE_RUNHASH_CONTENT_MAX;
}

/** rh_hash_link - The digest of a link's target text, as the seen owner read it. */
static int rh_hash_link(const char *path, unsigned long long *size, char *hex)
{
 WpeSeenName n;

 wpe_seen_name_look(path, &n);
 if (!n.has_text)
  return 0;
 *size = (unsigned long long)n.len;
 wpe_runhash_sha256_hex(n.text, n.len, hex);
 return 1;
}

/** rh_look - What is at @path now, into @e (its path and class are set by the caller). */
static void rh_look(WpeRunHash *e, const char *path)
{
 WpeSeen s;
 mode_t kind;

 e->state = WPE_RUNHASH_ABSENT;
 e->size = 0;
 e->hex[0] = '\0';
 /* what steers git may lie in a repository on a dead mount: not looked into, so never "unchanged" */
 if (e->cls == WPE_RUNHASH_STEERS && wpe_read_path_silent(path)) {
  e->state = WPE_RUNHASH_OTHER;
  return;
 }
 if (wpe_seen_look_name(path, 0, &s) != 0)
  return;
 e->state = WPE_RUNHASH_OTHER;
 kind = wpe_seen_kind(&s);
 if (kind == S_IFLNK) {
  if (rh_hash_link(path, &e->size, e->hex))
   e->state = WPE_RUNHASH_LINK;
 } else if (kind == S_IFREG) {
  if (rh_hash_file(path, &s, &e->size, e->hex))
   e->state = e->size > wpe_runhash_content_max() ? WPE_RUNHASH_UNCOMPARED : WPE_RUNHASH_FILE;
 }
}

void wpe_runhash_init(WpeRunHashes *h)
{
 memset(h, 0, sizeof *h);
}

void wpe_runhash_free(WpeRunHashes *h)
{
 size_t i;

 for (i = 0; i < h->n; i++)
  free(h->v[i].path);
 free(h->v);
 memset(h, 0, sizeof *h);
}

/** rh_grow - Room for one more note. */
static int rh_grow(WpeRunHashes *h)
{
 WpeRunHash *v;
 size_t cap;

 if (h->n < h->cap)
  return 0;
 cap = h->cap ? h->cap * 2 : 32;
 v = realloc(h->v, cap * sizeof *v);
 if (!v)
  return -1;
 h->v = v;
 h->cap = cap;
 return 0;
}

/** wpe_runhash_find - See we_runhash.h. */
const WpeRunHash *wpe_runhash_find(const WpeRunHashes *h, const char *path)
{
 size_t i;

 for (i = 0; i < h->n; i++)
  if (strcmp(h->v[i].path, path) == 0)
   return &h->v[i];
 return NULL;
}

/** wpe_runhash_note - See we_runhash.h. */
int wpe_runhash_note(WpeRunHashes *h, const char *path, WpeRunHashClass cls)
{
 WpeRunHash *e = (WpeRunHash *)wpe_runhash_find(h, path);

 if (e) {
  if (cls == WPE_RUNHASH_STEERS)
   e->cls = cls;
  return 0;
 }
 if (rh_grow(h) != 0)
  return -1;
 e = &h->v[h->n];
 e->path = strdup(path);
 if (!e->path)
  return -1;
 e->cls = cls;
 rh_look(e, path);
 h->n++;
 return 0;
}

/** rh_same_object - Do two notes say the same object with the same content? */
static int rh_same_object(const WpeRunHash *a, const WpeRunHash *b)
{
 if (a->state != b->state)
  return 0;
 if (a->state == WPE_RUNHASH_UNCOMPARED)
  return 0;                                 /* never compared: whatever happened to it is a change */
 if (a->state == WPE_RUNHASH_FILE || a->state == WPE_RUNHASH_LINK)
  return a->size == b->size && strcmp(a->hex, b->hex) == 0;
 return 1;
}

/** wpe_runhash_add - See we_runhash.h. */
int wpe_runhash_add(WpeRunHashes *h, const WpeRunHash *e)
{
 char *path = strdup(e->path);

 if (!path || rh_grow(h) != 0) {
  free(path);
  return -1;
 }
 h->v[h->n] = *e;
 h->v[h->n++].path = path;
 return 0;
}

/** wpe_runhash_judge - See we_runhash.h. */
WpeRunHashJudgement wpe_runhash_judge(const WpeRunHashes *then, const WpeRunHash *now)
{
 const WpeRunHash *was = wpe_runhash_find(then, now->path);

 if (!was)
  return now->state == WPE_RUNHASH_ABSENT ? WPE_RUNHASH_SAME : WPE_RUNHASH_UNRECORDED;
 if (rh_same_object(was, now))
  return WPE_RUNHASH_SAME;
 if (was->state == WPE_RUNHASH_ABSENT)
  return WPE_RUNHASH_NEW;
 if (now->state == WPE_RUNHASH_ABSENT)
  return WPE_RUNHASH_GONE;
 return WPE_RUNHASH_CHANGED;
}
