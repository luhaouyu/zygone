/* Copyright (C) 2026 ravindu644 <droidcasts@protonmail.com>
 * SPDX-License-Identifier: GPL-3.0-or-later */
/* Runs in the guest, beside a desktop: keeps the desktop's clipboard and that
 * of Zygone's screen the same. A nested desktop has a clipboard of its own, and
 * tells the screen it is shown on nothing about it.
 *
 * An addon: Zygone neither carries nor starts it, and knows it only as a client
 * of ext_data_control_v1. It is static, so one file does for every libc.
 *
 * usage: zygone-clipboard [ZYGONES_SOCKET]
 *
 * With DISPLAY set the desktop is that X server's, else the Wayland one whose
 * socket is in XDG_RUNTIME_DIR, once it is there. Ends with either of the two.
 */
#include "clipboard.h"

#include "../include/guest_files.h"

#include <errno.h>
#include <ext-data-control-v1-client-protocol.h>
#include <glob.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <wayland-client.h>

struct wayland {
  struct side side; /* first, so a side is one */
  struct wl_display *display;
  struct ext_data_control_manager_v1 *manager;
  struct wl_seat *seat;
  struct ext_data_control_device_v1 *device;
  struct ext_data_control_source_v1 *source; /* ours, while it is the copy */
  struct ext_data_control_offer_v1 *coming, *offer; /* offer: another's copy */
  struct wl_array mimes;                            /* of the newest offer */
};

static bool begun; /* what was there before is not a new copy */

void say(const char *format, ...) {
  va_list args;
  va_start(args, format);
  fputs("zygone-clipboard: ", stderr);
  vfprintf(stderr, format, args);
  fputc('\n', stderr);
  va_end(args);
}

bool has_mime(const struct wl_array *mimes, const char *mime) {
  FOR_EACH_MIME(m, mimes) {
    if (!strcmp(m, mime))
      return true;
  }
  return false;
}

/* Our source, for what the other side has. The bytes never come through here:
 * the pipe of whoever pastes goes to whoever copied. */

static void source_send(void *data, struct ext_data_control_source_v1 *source,
                        const char *mime, int fd) {
  (void)source;
  const struct wayland *w = data;
  w->side.other->fetch(w->side.other, mime, fd);
  close(fd);
}

static void source_cancelled(void *data,
                             struct ext_data_control_source_v1 *source) {
  struct wayland *w = data;
  if (w->source == source)
    w->source = NULL;
  ext_data_control_source_v1_destroy(source);
}

static const struct ext_data_control_source_v1_listener source_listener = {
    .send = source_send, .cancelled = source_cancelled};

static void wayland_own(struct side *side, const struct wl_array *mimes) {
  struct wayland *w = (struct wayland *)side;
  /* The one before is cancelled by this, and destroyed then. */
  w->source = ext_data_control_manager_v1_create_data_source(w->manager);
  ext_data_control_source_v1_add_listener(w->source, &source_listener, w);
  FOR_EACH_MIME(m, mimes) ext_data_control_source_v1_offer(w->source, m);
  ext_data_control_device_v1_set_selection(w->device, w->source);
}

static void wayland_fetch(struct side *side, const char *mime, int fd) {
  const struct wayland *w = (const struct wayland *)side;
  if (w->offer)
    ext_data_control_offer_v1_receive(w->offer, mime, fd);
}

/* What is copied there */

static void offer_mime(void *data, struct ext_data_control_offer_v1 *offer,
                       const char *mime) {
  (void)offer;
  struct wayland *w = data;
  const size_t length = strlen(mime) + 1;
  char *copy = wl_array_add(&w->mimes, length);
  if (copy)
    memcpy(copy, mime, length);
}
static const struct ext_data_control_offer_v1_listener offer_listener = {
    .offer = offer_mime};

static void device_offer(void *data, struct ext_data_control_device_v1 *device,
                         struct ext_data_control_offer_v1 *offer) {
  (void)device;
  struct wayland *w = data;
  if (w->coming) /* for the middle button's clipboard, which we leave alone */
    ext_data_control_offer_v1_destroy(w->coming);
  w->coming = offer;
  w->mimes.size = 0;
  ext_data_control_offer_v1_add_listener(offer, &offer_listener, w);
}

static void device_selection(void *data,
                             struct ext_data_control_device_v1 *device,
                             struct ext_data_control_offer_v1 *offer) {
  (void)device;
  struct wayland *w = data;
  if (w->offer)
    ext_data_control_offer_v1_destroy(w->offer);
  w->offer = offer;
  w->coming = NULL;
  /* Nothing there now: a program that copied has ended. The other side keeps
   * what it has, and a paste of that gets nothing. */
  if (!offer)
    return;
  /* Our own, back: a source that is replaced is cancelled before anybody hears
   * of the new copy. */
  if (w->source) {
    ext_data_control_offer_v1_destroy(offer);
    w->offer = NULL;
    return;
  }
  /* Klipper puts its last entry into an empty clipboard, and marks it so. */
  if (begun && !has_mime(&w->mimes, "application/x-kde-onlyReplaceEmpty"))
    w->side.other->own(w->side.other, &w->mimes);
}

static void device_finished(void *data,
                            struct ext_data_control_device_v1 *device) {
  (void)data;
  (void)device;
  say("the desktop's seat is gone");
  exit(0);
}

static void device_primary(void *data,
                           struct ext_data_control_device_v1 *device,
                           struct ext_data_control_offer_v1 *offer) {
  (void)device;
  struct wayland *w = data;
  if (offer)
    ext_data_control_offer_v1_destroy(offer);
  if (offer == w->coming)
    w->coming = NULL;
}

static const struct ext_data_control_device_v1_listener device_listener = {
    .data_offer = device_offer,
    .selection = device_selection,
    .finished = device_finished,
    .primary_selection = device_primary};

/* KWin up to 6.4, Debian 13's among them, and wlroots before 0.19 have the
 * protocol under the name it had before it became a standard. The rest is the
 * same, message by message, and the name is all that goes over the socket. */
static void global(void *data, struct wl_registry *registry, uint32_t name,
                   const char *interface, uint32_t version) {
  static struct wl_interface older;
  struct wayland *w = data;
  older = ext_data_control_manager_v1_interface;
  older.name = "zwlr_data_control_manager_v1";
  (void)version;
  const bool standard =
      !strcmp(interface, ext_data_control_manager_v1_interface.name);
  if (!w->manager && (standard || !strcmp(interface, older.name)))
    w->manager = wl_registry_bind(
        registry, name,
        standard ? &ext_data_control_manager_v1_interface : &older, 1);
  else if (!w->seat && !strcmp(interface, wl_seat_interface.name))
    w->seat = wl_registry_bind(registry, name, &wl_seat_interface, 1);
}
static void global_remove(void *data, struct wl_registry *registry,
                          uint32_t name) {
  (void)data;
  (void)registry;
  (void)name;
}
static const struct wl_registry_listener registry_listener = {global,
                                                              global_remove};

/* False: it has no such protocol, or it is gone. */
static bool wayland_open(struct wayland *w, struct wl_display *display) {
  w->side.own = wayland_own;
  w->side.fetch = wayland_fetch;
  w->display = display;
  wl_array_init(&w->mimes);
  wl_registry_add_listener(wl_display_get_registry(display), &registry_listener,
                           w);
  if (wl_display_roundtrip(display) < 0 || !w->manager || !w->seat)
    return false;
  w->device = ext_data_control_manager_v1_get_data_device(w->manager, w->seat);
  ext_data_control_device_v1_add_listener(w->device, &device_listener, w);
  return wl_display_roundtrip(display) >= 0;
}

/* The desktop's socket, of any number, in the folder that is its own. A desktop
 * that crashed leaves one behind that nobody answers. */
static struct wl_display *find_desktop(const char *zygones) {
  const char *folder = getenv("XDG_RUNTIME_DIR");
  char pattern[256];
  struct stat ours, st;
  if (!folder || stat(zygones, &ours) < 0 ||
      snprintf(pattern, sizeof(pattern), "%s/wayland-*", folder) >=
          (int)sizeof(pattern)) {
    say("no %s, or no XDG_RUNTIME_DIR to look for the desktop in", zygones);
    return NULL;
  }
  for (;; sleep(1)) {
    glob_t found;
    struct wl_display *display = NULL;
    if (glob(pattern, 0, NULL, &found) == 0)
      for (size_t i = 0; !display && i < found.gl_pathc; i++)
        if (stat(found.gl_pathv[i], &st) == 0 && S_ISSOCK(st.st_mode) &&
            (st.st_ino != ours.st_ino || st.st_dev != ours.st_dev))
          display = wl_display_connect(found.gl_pathv[i]);
    globfree(&found);
    if (display)
      return display;
  }
}

/* Before the poll: all that came is dealt with, and all we said is sent. */
static bool prepare(struct wl_display *display, struct pollfd *fd) {
  while (wl_display_prepare_read(display) < 0)
    if (wl_display_dispatch_pending(display) < 0)
      return false;
  *fd = (struct pollfd){.fd = wl_display_get_fd(display), .events = POLLIN};
  if (wl_display_flush(display) >= 0)
    return true;
  fd->events |= POLLOUT;
  return errno == EAGAIN;
}

static bool finish(struct wl_display *display, const struct pollfd *fd) {
  if (!fd->revents)
    wl_display_cancel_read(display);
  else if (wl_display_read_events(display) < 0)
    return false;
  return wl_display_dispatch_pending(display) >= 0;
}

int main(int argc, char **argv) {
  static struct wayland zygone, desktop;
  const char *const path = argc > 1 ? argv[1] : GUEST_SOCKET;
  const char *const x = getenv("DISPLAY");
  signal(SIGPIPE, SIG_IGN); /* whoever pastes may be gone */
  /* The desktop first. Whoever connects to Zygone gets its screen, and alone
   * there we would keep it from every other guest. */
  struct side *inside = &desktop.side;
  if (x && *x) {
    inside = x11_open(x);
    if (!inside)
      return 1;
  } else {
    struct wl_display *display = find_desktop(path);
    if (!display)
      return 1;
    if (!wayland_open(&desktop, display)) {
      say("this desktop lets no program at its clipboard: it has neither "
          "ext_data_control_v1 nor wlr_data_control_v1");
      return 1;
    }
  }
  struct wl_display *display = wl_display_connect(path);
  if (!display || !wayland_open(&zygone, display)) {
    say("no clipboard at %s", path);
    return 1;
  }
  zygone.side.other = inside;
  inside->other = &zygone.side;
  begun = true;
  if (zygone.offer) /* Android's, as the desktop's user knows it */
    inside->own(inside, &zygone.mimes);
  say("shared with the desktop's");
  for (;;) {
    struct pollfd fds[2 + X11_FDS] = {
        {.fd = -1}, {.fd = -1}, {.fd = -1}, {.fd = -1}};
    if (!prepare(zygone.display, &fds[0]))
      break;
    if (desktop.display && !prepare(desktop.display, &fds[1]))
      break;
    if (!desktop.display)
      x11_poll(&fds[2]);
    /* What the desktop said just now may have been for this side. */
    if (wl_display_flush(zygone.display) < 0 && errno != EAGAIN)
      break;
    if (poll(fds, 2 + X11_FDS, -1) < 0 && errno != EINTR)
      break;
    if (!finish(zygone.display, &fds[0]) ||
        (desktop.display && !finish(desktop.display, &fds[1])) ||
        (!desktop.display && !x11_ready(&fds[2])))
      break;
  }
  say("the desktop is gone, or the screen is");
  return 0;
}
