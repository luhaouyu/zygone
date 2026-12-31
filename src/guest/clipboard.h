/* Copyright (C) 2026 ravindu644 <droidcasts@protonmail.com>
 * SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef ZG_GUEST_CLIPBOARD_H
#define ZG_GUEST_CLIPBOARD_H

#include <poll.h>
#include <stdbool.h>
#include <wayland-util.h>

/* One of the two clipboards that the addon keeps the same. */
struct side {
  struct side *other;
  /* The other side has a new copy, of these mime types, each ending in a 0:
   * this side's programs get it from now on, through the other's fetch(). */
  void (*own)(struct side *side, const struct wl_array *mimes);
  /* This side's copy goes into fd, which stays the caller's. */
  void (*fetch)(struct side *side, const char *mime, int fd);
};

#define FOR_EACH_MIME(m, mimes)                                                \
  for (const char *m = (mimes)->data;                                          \
       m < (const char *)(mimes)->data + (mimes)->size; m += strlen(m) + 1)

bool has_mime(const struct wl_array *mimes, const char *mime);
void say(const char *format, ...) __attribute__((format(printf, 1, 2)));

/* x11.c. NULL: said why. */
struct side *x11_open(const char *display);
#define X11_FDS 2
void x11_poll(struct pollfd fds[X11_FDS]);
/* false: the X server is gone. */
bool x11_ready(const struct pollfd fds[X11_FDS]);

#endif
