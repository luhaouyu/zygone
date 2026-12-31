/* Copyright (C) 2026 ravindu644 <droidcasts@protonmail.com>
 * SPDX-License-Identifier: GPL-3.0-or-later */
/* The guest's clipboard and Android's, kept the same while the guest is shown.
 * This process may not read Android's: zygone.Clipboard does, and only text
 * goes between the two, over the socket that control.h describes. */
#include "internal.h"

#include "../include/control.h"

#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

/* Once for each reason, not for each copy: a guest may copy in a loop. */
static void stays(struct server *server, const char *why, size_t size) {
  if (server->clipboard.said != why)
    server_log("clipboard: the guest's copy stays there: %s (%zu bytes)", why,
               size);
  server->clipboard.said = why;
}

static void stop_reading(struct server *server) {
  if (!server->clipboard.source)
    return;
  wl_event_source_remove(server->clipboard.source);
  close(server->clipboard.from);
  free(server->clipboard.text);
  server->clipboard.source = NULL;
  server->clipboard.text = NULL;
}

static void close_helper(struct server *server) {
  stop_reading(server);
  if (!server->clipboard.helper)
    return;
  wl_event_source_remove(server->clipboard.helper);
  close(server->clipboard.fd);
  server->clipboard.helper = NULL;
}

/* Never waits: the helper may be waiting for a busy Android. */
static bool tell(struct server *server, const char *message, size_t size) {
  return send(server->clipboard.fd, message, size,
              MSG_NOSIGNAL | MSG_DONTWAIT) == (ssize_t)size;
}

/* text begins with CLIPBOARD_TEXT, and has room for one byte more than may go:
 * a copy that fills it is too long. */
static int copy_readable(int fd, uint32_t mask, void *data) {
  (void)mask;
  struct server *server = data;
  char *const text = server->clipboard.text;
  const size_t used = server->clipboard.size;
  const ssize_t n = read(fd, text + used, CLIPBOARD_MOST + 2 - used);
  if (n < 0 && (errno == EAGAIN || errno == EINTR))
    return 0;
  if (n > 0) {
    server->clipboard.size += (size_t)n;
    if (server->clipboard.size < CLIPBOARD_MOST + 2)
      return 0;
    stays(server, "it is longer than 65536 bytes", used + (size_t)n - 1);
  } else if (n < 0) {
    stays(server, strerror(errno), used - 1);
  } else if (used == 1) {
    stays(server, "it is empty", 0);
  } else if (!tell(server, text, used)) {
    stays(server, "Android is busy", used - 1);
  } else {
    server->clipboard.said = NULL;
  }
  stop_reading(server);
  return 0;
}

void clipboard_copied(struct server *server, struct data_source *source) {
  static const char *const texts[] = {"text/plain;charset=utf-8", "UTF8_STRING",
                                      "text/plain"};
  if (!server->clipboard.helper)
    return;
  stop_reading(server); /* a copy that this one replaced */
  /* What a hidden desktop does by itself must not take the place of what its
   * user copies in Android. */
  if (!server->shown) {
    stays(server, "the desktop is hidden", 0);
    return;
  }
  if (data_source_secret(source)) {
    stays(server, "it is marked as a secret", 0);
    return;
  }
  const char *mime = NULL;
  for (size_t i = 0; !mime && i < sizeof(texts) / sizeof(texts[0]); i++)
    if (data_source_has(source, texts[i]))
      mime = texts[i];
  if (!mime) {
    stays(server, "it is no text", 0);
    return;
  }
  int ends[2];
  if (pipe2(ends, O_CLOEXEC) < 0) {
    stays(server, strerror(errno), 0);
    return;
  }
  /* Our end alone: a program that writes into it may not know EAGAIN. */
  fcntl(ends[0], F_SETFL, O_NONBLOCK);
  server->clipboard.text = malloc(CLIPBOARD_MOST + 2);
  server->clipboard.source =
      server->clipboard.text
          ? wl_event_loop_add_fd(server->loop, ends[0], WL_EVENT_READABLE,
                                 copy_readable, server)
          : NULL;
  if (server->clipboard.source) {
    server->clipboard.from = ends[0];
    server->clipboard.text[0] = CLIPBOARD_TEXT;
    server->clipboard.size = 1;
    data_source_send(source, mime, ends[1]);
  } else {
    stays(server, "no memory", 0);
    free(server->clipboard.text);
    server->clipboard.text = NULL;
    close(ends[0]);
  }
  close(ends[1]);
}

/* Again once there is room, if the helper waits for a busy Android. */
static void tell_shown(struct server *server) {
  const char message = server->shown ? CLIPBOARD_SHOWN : CLIPBOARD_HIDDEN;
  const bool told = tell(server, &message, 1);
  if (!told && errno != EAGAIN) {
    server_log("clipboard: no longer shared with Android: %s", strerror(errno));
    close_helper(server);
    return;
  }
  server->clipboard.behind = !told;
  wl_event_source_fd_update(server->clipboard.helper,
                            told ? WL_EVENT_READABLE
                                 : WL_EVENT_READABLE | WL_EVENT_WRITABLE);
}

static int helper_ready(int fd, uint32_t mask, void *data) {
  struct server *server = data;
  static char message[1 + CLIPBOARD_MOST];
  const ssize_t n = recv(fd, message, sizeof(message), MSG_DONTWAIT);
  if (n < 0 && (errno == EAGAIN || errno == EINTR)) {
    if (mask & WL_EVENT_WRITABLE)
      tell_shown(server);
    return 0;
  }
  if (n <= 0) {
    server_log("clipboard: no longer shared with Android");
    close_helper(server);
  } else if (n > 1 && message[0] == CLIPBOARD_TEXT &&
             (server->shown || !server->clipboard.behind)) {
    /* One that crossed with our word that the guest is hidden is still its: it
     * was copied before that, and the helper sends no text twice. */
    stop_reading(server); /* or an older copy would replace it in Android */
    data_set_text(server, message + 1, (size_t)n - 1);
  }
  return 0;
}

void clipboard_shown(struct server *server) {
  if (server->clipboard.helper)
    tell_shown(server);
}

void server_clipboard(struct server *server, int fd) {
  close_helper(server);
  server->clipboard.fd = fd;
  server->clipboard.said = NULL;
  server->clipboard.behind = false;
  server->clipboard.helper = wl_event_loop_add_fd(
      server->loop, fd, WL_EVENT_READABLE, helper_ready, server);
  if (!server->clipboard.helper) {
    server_log("clipboard: not shared, no memory");
    close(fd);
    return;
  }
  if (server->shown)
    tell_shown(server);
}

void clipboard_finish(struct server *server) { close_helper(server); }
