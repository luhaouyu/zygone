/* Copyright (C) 2026 ravindu644 <droidcasts@protonmail.com>
 * SPDX-License-Identifier: GPL-3.0-or-later */
/* A monitor as three versions of Android write it in 'dumpsys display', and
 * what is written back for it. A dumpsys of its own is put first in PATH.
 * usage: monitor FOLDER */
#include "zygone.h"

#undef ZG_DIR
#define ZG_DIR "."

#include <errno.h>
#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>

const char *const PAYLOAD_JAR = "", *const PAYLOAD_LIB = "";

/* What would have run on the phone. */
static void run_java(uid_t user, int fds, const char *const argv[]) {
  (void)user;
  (void)fds;
  FILE *file = fopen("java", "w");
  for (int i = 0; file && argv[i]; i++)
    fprintf(file, "%s%s", i ? " " : "", argv[i]);
  _exit(!file || fclose(file));
}

#define exec_java run_java

#include "../src/android/screen.c"

static int failed;

static void expect(const char *what, long long got, long long want) {
  if (got == want)
    return;
  fprintf(stderr, "%s: got %lld, wanted %lld\n", what, got, want);
  failed = 1;
}

static void android_says(const char *text) {
  if (!write_file("display.txt", text, strlen(text), 0600))
    failed = 1;
}

#define PHONE                                                                  \
  "  DisplayDeviceInfo{\"Built-in Screen\": uniqueId=\"local:19\", 1440 x "    \
  "3040, modeId 1, density 560, 522.5 x 521.2 dpi, touch INTERNAL, type "      \
  "INTERNAL, state ON}\n"                                                      \
  "    mCurrentLayerStack=0\n    mCurrentOrientation=0\n"                      \
  "    mCurrentLayerStackRect=Rect(0, 0 - 1080, 2280)\n"                       \
  "    mCurrentDisplayRect=Rect(0, 0 - 1440, 3040)\n"

/* A 4K television that runs at 1080p, on Android 10. */
#define TEN                                                                    \
  "  DisplayDeviceInfo{\"HDMI Screen\": uniqueId=\"local:3\", 1920 x 1080, "   \
  "modeId 5, defaultModeId 4, supportedModes [{id=4, width=3840, "             \
  "height=2160, fps=30.000002}, {id=5, width=1920, height=1080, "              \
  "fps=59.94}], colorMode 0, density 320, 40.0 x 40.0 dpi, touch EXTERNAL, "   \
  "type HDMI, state ON}\n"

/* A monitor that Android 15 only mirrors to: the phone, upright in the
 * middle. */
#define FIFTEEN                                                                \
  "  DisplayDeviceInfo{\"HDMI Screen\": uniqueId=\"local:4619827551948\", "    \
  "2560 x 1440, modeId 7, renderFrameRate 143.9, supportedModes [{id=7, "      \
  "width=2560, height=1440, fps=143.9, vsync=143.9, synthetic=false, "         \
  "alternativeRefreshRates=[], supportedHdrTypes=[]}], density 320, 108.7 x "  \
  "107.9 dpi, touch EXTERNAL, type EXTERNAL, state ON}\n"                      \
  "    mCurrentLayerStack=2\n    mCurrentOrientation=1\n"                      \
  "    mCurrentLayerStackRect=Rect(0, 0 - 1080, 2280)\n"                       \
  "    mCurrentDisplayRect=Rect(939, 0 - 1621, 1440)\n"

/* Its modes say more since Android 16 QPR2. */
#define SEVENTEEN                                                              \
  "  DisplayDeviceInfo{\"HDMI Screen\": uniqueId=\"local:-88\", 1920 x 1080, " \
  "modeId 3, supportedModes [{id=2, parentModeId=-1, sfModeId=0, flags=0, "    \
  "width=1920, height=1080, fps=50.0}, {id=3, parentModeId=-1, sfModeId=1, "   \
  "flags=0, width=1920, height=1080, fps=75.0}], density 213, 213.0 x 213.0 "  \
  "dpi, touch EXTERNAL, type EXTERNAL, state ON}\n"

/* What the release has a process of its own write. */
static void given_back(const char *what, const char *wanted) {
  char java[256] = {0};
  FILE *file = fopen("java", "r");
  if (!file || !fgets(java, sizeof(java), file))
    java[0] = 0;
  if (file)
    fclose(file);
  if (strcmp(java, wanted) != 0) {
    fprintf(stderr, "%s: got '%s'\n", what, java);
    failed = 1;
  }
}

static struct screen_info read_one(const char *what, bool there) {
  struct screen_info screen = {0};
  expect(what, monitor_read(&screen, ANY_MONITOR), there);
  return screen;
}

int main(int argc, char **argv) {
  static const char dumpsys[] = "#!/bin/sh\ncat display.txt\n";
  char path[4096];
  if (argc != 2 || (mkdir(argv[1], 0700) < 0 && errno != EEXIST) ||
      chdir(argv[1]) < 0 ||
      !write_file("dumpsys", dumpsys, strlen(dumpsys), 0700))
    return 1;
  snprintf(path, sizeof(path), ".:%s", getenv("PATH"));
  setenv("PATH", path, 1);

  android_says(PHONE);
  read_one("a phone alone", false);

  android_says(PHONE TEN);
  struct screen_info s = read_one("Android 10", true);
  expect("its id", s.monitor, 3);
  expect("its width, as it runs", s.width, 1920);
  expect("its height", s.height, 1080);
  expect("its rate", s.hz, 60);
  expect("a television's size is not believed", s.width_mm, 508);

  android_says(PHONE SEVENTEEN);
  s = read_one("Android 17", true);
  expect("an id with its first bit set", s.monitor, -88);
  expect("the rate of the mode it runs in", s.hz, 75);
  expect("SurfaceFlinger's guess of the size is not taken", s.height_mm, 285);

  android_says(PHONE TEN SEVENTEEN);
  expect("the one asked for, of two", monitor_read(&s, -88) ? s.monitor : 0,
         -88);
  expect("and none in its place", monitor_read(&s, 8), false);
  android_says(PHONE FIFTEEN);
  s = read_one("Android 15", true);
  expect("its own width, not the phone's", s.width, 2560);
  expect("its own height", s.height, 1440);
  expect("its rate", s.hz, 144);
  expect("its size", s.width_mm, 598);

  monitor_release();
  expect("a monitor that was not taken is left alone", access("java", F_OK),
         -1);
  monitor_take(s.monitor);
  expect("taken", on_monitor(), 4619827551948);
  monitor_release();
  expect("and given back", on_monitor(), 0);
  given_back("Android's own values, written back",
             "zygone.Monitor 4619827551948 1 2 1 0 0 1080 2280 939 0 1621 "
             "1440");

  /* As a Galaxy S10 on Android 15 has it in its sleep, with the same place. */
  char asleep[] = FIFTEEN;
  memcpy(strstr(asleep, "state ON}"), "state OFF", 9);
  memcpy(strstr(asleep, "Stack=2"), "Stack=0", 7);
  android_says(asleep);
  monitor_take(s.monitor);
  monitor_release();
  given_back("off, while the phone sleeps",
             "zygone.Monitor 4619827551948 0 0 1 0 0 1080 2280 939 0 1621 "
             "1440");

  unlink("java");
  monitor_take(s.monitor);
  android_says(PHONE);
  monitor_release();
  expect("one that is unplugged gets nothing", access("java", F_OK), -1);
  expect("and is not taken any more", on_monitor(), 0);
  return failed;
}
