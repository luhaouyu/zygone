/* Copyright (C) 2026 ravindu644 <droidcasts@protonmail.com>
 * SPDX-License-Identifier: GPL-3.0-or-later */
/* The clipboard of an X server, for a desktop on an Xwayland of its own. The
 * dozen messages it takes are written here by hand: a static program cannot use
 * the guest's libxcb, and to build one takes more than they do.
 *
 * Texts only, and up to CLIPBOARD_MOST, as that is what Android gets. So a text
 * is read whole when it is copied, on either side, and handed out from here: it
 * fits into one property and into one pipe.
 *
 * The numbers are those of the X11 protocol, of XFIXES and of the ICCCM, which
 * says how programs copy and paste. */
#include "clipboard.h"

#include "../include/control.h"

#include <errno.h>
#include <fcntl.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

enum {
  CLIPBOARD,
  TARGETS,
  TIMESTAMP,
  UTF8,
  INCR,
  PLAIN,
  PLAIN_UTF8,
  SECRET,
  TAKEN,
  ATOMS = TAKEN + 8
};
static const char *const names[ATOMS] = {"CLIPBOARD",
                                         "TARGETS",
                                         "TIMESTAMP",
                                         "UTF8_STRING",
                                         "INCR",
                                         "text/plain",
                                         "text/plain;charset=utf-8",
                                         "x-kde-passwordManagerHint",
                                         "ZYGONE_CLIPBOARD_0",
                                         "ZYGONE_CLIPBOARD_1",
                                         "ZYGONE_CLIPBOARD_2",
                                         "ZYGONE_CLIPBOARD_3",
                                         "ZYGONE_CLIPBOARD_4",
                                         "ZYGONE_CLIPBOARD_5",
                                         "ZYGONE_CLIPBOARD_6",
                                         "ZYGONE_CLIPBOARD_7"};

/* A text, and how much of it is there */
struct text {
  char bytes[CLIPBOARD_MOST + 1]; /* one more, to see that it is too long */
  size_t size;
};

static struct {
  struct side side; /* first, so the side is this */
  int fd;
  uint16_t sequence; /* of the last request */
  uint32_t window, atoms[ATOMS];
  uint8_t xfixes, first_event;
  /* What a program there copied */
  enum { NOTHING, TYPES, WHOLE, PIECES } waiting; /* for this of it */
  uint32_t copied_at;
  /* Where it goes, another of TAKEN's for each copy: a program whose copy was
   * given up in the middle may still write a piece of it into its own. */
  int taken;
  uint16_t asked; /* the request whose answer has it */
  struct text theirs, coming;
  /* What the other side has */
  struct text ours, reading;
  int from; /* the pipe that the newest comes through, or -1 */
  uint32_t owned_at;
} x = {.fd = -1, .from = -1};

static bool send_all(const void *data, size_t size) {
  for (size_t done = 0; done < size;) {
    const ssize_t n = write(x.fd, (const char *)data + done, size - done);
    if (n < 0 && errno == EINTR)
      continue;
    if (n <= 0)
      return false;
    done += (size_t)n;
  }
  return true;
}

static bool receive_all(void *data, size_t size) {
  for (size_t done = 0; done < size;) {
    const ssize_t n = read(x.fd, (char *)data + done, size - done);
    if (n < 0 && errno == EINTR)
      continue;
    if (n <= 0)
      return false;
    done += (size_t)n;
  }
  return true;
}

/* A request: its number, the byte after that, count words, and then more. A
 * server that is gone shows at the next read. */
static void request(uint8_t opcode, uint8_t detail, const uint32_t *words,
                    size_t count, const void *more, size_t size) {
  static const char zeros[4];
  const size_t length = 1 + count + (size + 3) / 4;
  const struct {
    uint8_t opcode, detail;
    uint16_t length;
  } header = {opcode, detail, (uint16_t)length};
  x.sequence++;
  if (send_all(&header, sizeof(header)) && send_all(words, count * 4) && size &&
      send_all(more, size))
    send_all(zeros, length * 4 - 4 - count * 4 - size);
}
#define REQUEST(opcode, detail, ...)                                           \
  request(opcode, detail, (const uint32_t[]){__VA_ARGS__},                     \
          sizeof((const uint32_t[]){__VA_ARGS__}) / 4, NULL, 0)

/* What comes from the server: 32 bytes, and an answer may have more. */
union message {
  struct {
    uint8_t type, detail;
    uint16_t sequence;
    uint32_t words[7];
  };
  char bytes[32];
};
#define ERROR 0
#define ANSWER 1

/* Only at the start, when nothing else can come. */
static bool answer(union message *m) {
  char rest[256];
  if (!receive_all(m, sizeof(*m)) || m->type != ANSWER)
    return false;
  const size_t more = (size_t)m->words[0] * 4;
  return more <= sizeof(rest) && receive_all(rest, more);
}

static bool connect_to(const char *display) {
  char *end;
  const long number = *display == ':' ? strtol(display + 1, &end, 10) : -1;
  struct sockaddr_un address = {.sun_family = AF_UNIX};
  if (number < 0 || end == display + 1 || (*end && *end != '.')) {
    say("DISPLAY is no X server of this machine: %s", display);
    return false;
  }
  const int size = snprintf(address.sun_path, sizeof(address.sun_path),
                            "/tmp/.X11-unix/X%ld", number);
  x.fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
  if (x.fd >= 0 &&
      connect(x.fd, (const struct sockaddr *)&address, sizeof(address)) == 0)
    return true;
  /* The same name without a file, which Xwayland has too */
  memmove(address.sun_path + 1, address.sun_path, (size_t)size + 1);
  address.sun_path[0] = 0;
  if (x.fd >= 0 && connect(x.fd, (const struct sockaddr *)&address,
                           (socklen_t)(offsetof(struct sockaddr_un, sun_path) +
                                       1 + (size_t)size)) == 0)
    return true;
  say("no X server at %s: %s", display, strerror(errno));
  return false;
}

/* The greeting. Without a password, as Xwayland asks none of its own user. */
static bool greet(uint32_t *root) {
  const uint16_t hello[6] = {'l', 11, 0, 0, 0, 0}; /* little-endian, X11 */
  struct {
    uint8_t accepted, reason;
    uint16_t major, minor, length;
  } header;
  static union {
    uint32_t words[65536];
    uint8_t bytes[4];
  } setup;
  if (!send_all(hello, sizeof(hello)) ||
      !receive_all(&header, sizeof(header)) ||
      !receive_all(&setup, (size_t)header.length * 4))
    return false;
  if (header.accepted != 1) {
    say("the X server refused us. It lets in only the user it runs as");
    return false;
  }
  /* Our first id, then the screens after the maker's name and the formats */
  x.window = setup.words[1];
  const uint32_t vendor = setup.words[4] & 0xffff,
                 formats = setup.words[5] >> 8 & 0xff,
                 screen = 8 + (vendor + 3) / 4 + formats * 2;
  if (header.length <= screen)
    return false;
  *root = setup.words[screen];
  return true;
}

static void x11_own(struct side *side, const struct wl_array *mimes);
static void x11_fetch(struct side *side, const char *mime, int fd);

struct side *x11_open(const char *display) {
  uint32_t root;
  union message m;
  if (!connect_to(display) || !greet(&root)) {
    say("the X server at %s cannot be used", display);
    return NULL;
  }
  for (int i = 0; i < ATOMS; i++) {
    const size_t length = strlen(names[i]);
    request(16, 0, (const uint32_t[]){(uint32_t)length}, 1, names[i], length);
    if (!answer(&m))
      return NULL;
    x.atoms[i] = m.words[1];
  }
  request(98, 0, (const uint32_t[]){6}, 1, "XFIXES", 6);
  if (!answer(&m) || !(m.words[1] & 0xff)) {
    say("the X server has no XFIXES, and tells nobody of a copy");
    return NULL;
  }
  x.xfixes = m.words[1] >> 8 & 0xff;
  x.first_event = m.words[1] >> 16 & 0xff;
  REQUEST(x.xfixes, 0, 5, 0); /* it wants to know our version first */
  if (!answer(&m))
    return NULL;
  /* A window nobody sees, 1x1, which hears of changes of its properties */
  REQUEST(1, 0, x.window, root, 0, 1 | 1 << 16, 2 << 16, 0, 0x800, 0x400000);
  REQUEST(x.xfixes, 2, x.window, x.atoms[CLIPBOARD], 1);
  x.side = (struct side){.own = x11_own, .fetch = x11_fetch};
  return &x.side;
}

/* What the other side has: read whole, and then ours to give. */

static void x11_own(struct side *side, const struct wl_array *mimes) {
  static const int texts[] = {PLAIN_UTF8, UTF8, PLAIN};
  int ends[2];
  if (x.from >= 0)
    close(x.from);
  x.from = -1;
  for (size_t i = 0; i < sizeof(texts) / sizeof(texts[0]); i++) {
    if (!has_mime(mimes, names[texts[i]]))
      continue;
    if (pipe2(ends, O_CLOEXEC) < 0) {
      say("a copy does not reach the desktop: %s", strerror(errno));
      return;
    }
    fcntl(ends[0], F_SETFL, O_NONBLOCK);
    side->other->fetch(side->other, names[texts[i]], ends[1]);
    close(ends[1]);
    x.from = ends[0];
    x.reading.size = 0;
    return;
  }
}

static void other_readable(void) {
  struct text *const text = &x.reading;
  const ssize_t n =
      read(x.from, text->bytes + text->size, sizeof(text->bytes) - text->size);
  if (n < 0 && (errno == EAGAIN || errno == EINTR))
    return;
  if (n > 0) {
    text->size += (size_t)n;
    if (text->size < sizeof(text->bytes))
      return;
    say("a copy does not reach the desktop: it is longer than %d bytes",
        CLIPBOARD_MOST);
  } else if (n == 0 && text->size) {
    x.ours = *text;
    REQUEST(22, 0, x.window, x.atoms[CLIPBOARD], 0);
  }
  close(x.from);
  x.from = -1;
}

/* A program there pastes it. */
static void requested(const union message *m) {
  const uint32_t time = m->words[0], requestor = m->words[2],
                 selection = m->words[3], target = m->words[4],
                 types[] = {x.atoms[TARGETS], x.atoms[TIMESTAMP], x.atoms[UTF8],
                            x.atoms[PLAIN_UTF8], x.atoms[PLAIN]};
  uint32_t property = m->words[5] ? m->words[5] : target;
  if (target == x.atoms[TARGETS])
    request(18, 0,
            (const uint32_t[]){requestor, property, 4 /* ATOM */, 32,
                               sizeof(types) / 4},
            5, types, sizeof(types));
  else if (target == x.atoms[TIMESTAMP])
    request(18, 0,
            (const uint32_t[]){requestor, property, 19 /* INTEGER */, 32, 1}, 5,
            &x.owned_at, 4);
  else if (target == x.atoms[UTF8] || target == x.atoms[PLAIN] ||
           target == x.atoms[PLAIN_UTF8])
    request(18, 0,
            (const uint32_t[]){requestor, property, target, 8,
                               (uint32_t)x.ours.size},
            5, x.ours.bytes, x.ours.size);
  else
    property = 0; /* not in that form */
  const union message told = {
      .type = 31, .words = {time, requestor, selection, target, property}};
  request(25, 0, (const uint32_t[]){requestor, 0}, 2, &told, sizeof(told));
}

/* What a program there copied: which types it has, and then the text. */

static void convert(int target) {
  x.waiting = target == TARGETS ? TYPES : WHOLE;
  REQUEST(24, 0, x.window, x.atoms[CLIPBOARD], x.atoms[target],
          x.atoms[TAKEN + x.taken], x.copied_at);
}

/* The property, whole, and gone after: a sender in pieces waits for that. */
static void take_property(void) {
  REQUEST(20, 1, x.window, x.atoms[TAKEN + x.taken], 0, 0,
          CLIPBOARD_MOST / 4 + 1);
  x.asked = x.sequence;
}

static void stays(const char *why) {
  say("the desktop's copy stays there: %s", why);
  x.waiting = NOTHING;
}

static void copied(const uint32_t *types, size_t count) {
  bool text = false, secret = false;
  for (size_t i = 0; i < count; i++) {
    text |= types[i] == x.atoms[UTF8];
    secret |= types[i] == x.atoms[SECRET];
  }
  if (secret)
    stays("it is marked as a secret");
  else if (!text)
    stays("it is no text");
  else
    convert(UTF8);
}

static void text_whole(void) {
  static char mimes[] = "text/plain;charset=utf-8\0text/plain\0UTF8_STRING";
  const struct wl_array offered = {.size = sizeof(mimes), .data = mimes};
  x.waiting = NOTHING;
  if (!x.coming.size)
    return;
  x.theirs = x.coming;
  x.side.other->own(x.side.other, &offered);
}

/* The answer to take_property(), with more bytes after its 32. */
static bool property_came(const union message *m) {
  static union {
    uint32_t words[(CLIPBOARD_MOST + 8) / 4];
    char bytes[CLIPBOARD_MOST + 8];
  } data;
  const size_t more = (size_t)m->words[0] * 4,
               size = (size_t)m->words[3] * (m->detail / 8);
  if (more > sizeof(data) || size > more || !receive_all(&data, more))
    return false;
  if (m->sequence != x.asked || x.waiting == NOTHING)
    return true; /* of a copy that was replaced meanwhile */
  if (x.waiting == TYPES) {
    copied(data.words, m->detail == 32 ? size / 4 : 0);
  } else if (x.waiting == WHOLE && m->words[1] == x.atoms[INCR]) {
    x.waiting = PIECES; /* the first comes now that the property is gone */
    x.coming.size = 0;
  } else if (m->words[2] || x.coming.size + size > CLIPBOARD_MOST) {
    stays("it is longer than 65536 bytes");
  } else {
    memcpy(x.coming.bytes + x.coming.size, data.bytes, size);
    x.coming.size += size;
    if (x.waiting == WHOLE || !size) /* the last piece is empty */
      text_whole();
  }
  return true;
}

/* This side's copy, which fits into an empty pipe whole. */
static void x11_fetch(struct side *side, const char *mime, int fd) {
  (void)side;
  (void)mime;
  const int room = fcntl(fd, F_GETPIPE_SZ);
  if (room >= 0 && (size_t)room < x.theirs.size)
    fcntl(fd, F_SETPIPE_SZ, (int)x.theirs.size);
  if (room < 0 || fcntl(fd, F_SETFL, O_WRONLY | O_NONBLOCK) < 0 ||
      write(fd, x.theirs.bytes, x.theirs.size) != (ssize_t)x.theirs.size)
    say("a paste of the desktop's copy was cut short");
}

void x11_poll(struct pollfd fds[X11_FDS]) {
  fds[0] = (struct pollfd){.fd = x.fd, .events = POLLIN};
  fds[1] = (struct pollfd){.fd = x.from, .events = POLLIN};
}

bool x11_ready(const struct pollfd fds[X11_FDS]) {
  union message m;
  if (fds[1].revents)
    other_readable();
  if (!fds[0].revents)
    return true;
  if (!receive_all(&m, sizeof(m)))
    return false;
  const uint8_t type = m.type & 0x7f; /* the bit: another program sent it */
  if (m.type == ANSWER)
    return property_came(&m);
  if (type == x.first_event) { /* the clipboard has another owner */
    const uint32_t owner = m.words[1];
    if (owner == x.window)
      x.owned_at = m.words[4];
    x.waiting = NOTHING;
    if (owner && owner != x.window) {
      x.taken = (x.taken + 1) % (ATOMS - TAKEN);
      if (x.from >= 0) /* an older copy of the other side's, still on its way */
        close(x.from);
      x.from = -1;
      x.copied_at = m.words[4];
      x.coming.size = 0;
      convert(TARGETS);
    }
  } else if (type == 30) {
    requested(&m);
  } else if (type == 31 && x.waiting != NOTHING && m.words[0] == x.copied_at) {
    if (m.words[4])
      take_property();
    else
      stays("the program that has it does not give it");
  } else if (type == 28 && x.waiting == PIECES &&
             m.words[1] == x.atoms[TAKEN + x.taken] && !(m.words[3] & 0xff)) {
    take_property();
  }
  return true;
}
