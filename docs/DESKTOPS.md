# Desktops

Put a desktop from a Droidspaces container on Zygone's screen, and make it start by itself. Zygone carries no
desktop and no patch for one: the setup is a switch in Droidspaces and one script in the container. Which desktop ran on
which phone is in [Devices](DEVICES.md).

## What the guest gets

Once the container [has the screen](#give-the-container-the-screen), it sees Zygone's Wayland socket at
`/run/zygone/wayland-0`, with the pipes `speaker` for [sound](SOUND.md) and `control` for
[settings](USAGE.md#from-inside-the-guest). A desktop on that socket gets:

- **One screen** with the phone's size, refresh rate and size in millimetres. On a phone with a camera notch it
  begins below the notch, unless "Use the camera area" is on in [Zygone's menu](INPUT.md#zygones-menu).
- **One window,** which fills the screen. A desktop is that window.
- **A scale.** Its own, in whole numbers from 1 to 8, or [Zygone's](USAGE.md#scale), which newer desktops draw
  sharp at any percentage.
- **Touch** from the start, plus a mouse and keyboard when plugged in. See
  [Touch, mouse and keyboard](INPUT.md).
- **Android's clipboard,** with an addon, once it is turned on. See [Copy and paste](CLIPBOARD.md).
- **CPU or GPU pictures.** `linux-dmabuf` buffers are shown without a copy where the phone allows it. See
  [GPU](GPU.md).

## The container

Any [Droidspaces](https://github.com/ravindu644/Droidspaces-OSS) container that boots systemd or OpenRC. For a new one,
the XFCE and bspwm images in Droidspaces' Repository have a desktop set up inside: see
[Desktop images](https://github.com/Droidspaces/Droidspaces-rootfs-builder/blob/main/docs/DESKTOPS.md).

## Give the container the screen

Once, in the Droidspaces app:

1. **Open the container's menu:** tap the three dots on its card.
2. **Edit configuration,** then turn on **Zygone display**, under Integration & hardware. When it cannot be turned
   on, the line under it says why: Zygone's daemon has to run. Several containers can have it on.
3. **Save changes.** The container has the screen from its next start.

### The bind mount by hand

For Droidspaces 7.6.0 and older, which have no switch. Tap the container's card while it is stopped, or press and
hold it, then **Edit Container Configuration**:

1. **Bind Mounts**, under Advanced Options.
2. **Add Bind Mount.** **Folder on the phone:** `/data/local/zygone/guest`. **Path in the container:**
   `/run/zygone`. Leave the switches off, tap **Add**.
3. **Save Changes.** The bind comes with the container's next start.

Several containers can have the bind, but one desktop is shown at a time: the first to connect keeps the screen
until it is gone.

## Install a desktop

One script, [zygone-desktop](desktops/zygone-desktop), runs any desktop. It waits for Zygone's screen, starts the sound,
Xwayland when the desktop needs it, and the desktop, as the user and on the [GPU](GPU.md) that you name in the app. A
small service starts the script with the container.

In the container, as root:

1. **Install the desktop's packages.** These are for Debian 13. Another distribution has the same programs under names
   of its own. Every desktop also needs `pulseaudio`, `mesa-utils`, `curl`, and on Alpine `setpriv` and `dbus`.

   | Desktop | Packages | Command |
   |---|---|---|
   | [XFCE](desktops/xfce/README.md) | `xfce4 xwayland` | `-x startxfce4` |
   | [Plasma](desktops/plasma/README.md) | `plasma-desktop kwin-wayland` | `startplasma-wayland` |
   | [Plasma Mobile](desktops/plasma-mobile/README.md) | `plasma-mobile maliit-keyboard` | `startplasmamobile` |

   Any other desktop works the same way, by the command that starts it. `-x` in front is for an X11 desktop, which gets
   an Xwayland of its own.
2. **Add the script and the service,** with the desktop's command from the table in place of `-x startxfce4`.

   With systemd:

   ```
   D=https://raw.githubusercontent.com/ravindu644/zygone/main/docs/desktops
   curl -fL -o /usr/local/bin/zygone-desktop $D/zygone-desktop && chmod 755 /usr/local/bin/zygone-desktop
   curl -fL -o /etc/systemd/system/zygone-desktop.service $D/zygone-desktop.service
   sed -i 's|COMMAND|-x startxfce4|' /etc/systemd/system/zygone-desktop.service
   systemctl enable zygone-desktop
   ```

   With OpenRC:

   ```
   D=https://raw.githubusercontent.com/ravindu644/zygone/main/docs/desktops
   curl -fL -o /usr/local/bin/zygone-desktop $D/zygone-desktop && chmod 755 /usr/local/bin/zygone-desktop
   curl -fL -o /etc/init.d/zygone-desktop $D/zygone-desktop.initd
   sed -i 's|COMMAND|-x startxfce4|' /etc/init.d/zygone-desktop
   chmod 755 /etc/init.d/zygone-desktop && rc-update add zygone-desktop
   ```

3. **Set up the sound:** PulseAudio needs [one more file](sound/pulseaudio/README.md).
4. **Restart the container.** The desktop comes up with it, in a [takeover](TAKEOVER.md) too.

To share copied text with Android, install the addon of [Copy and paste](CLIPBOARD.md) as well.

To change the desktop later, change its command in the service's file and restart the container.

The OpenRC service ran with XFCE on a computer, and not on a phone yet.

### When a desktop ends

- **A logout** gives the phone back to Android. The desktop comes back when the container or Zygone's daemon is
  started again.
- **A crash,** of the desktop or of its Xwayland, starts it again. After 5 starts in a minute the service
  [gives up](TROUBLESHOOTING.md#the-screen).
- **Zygone stopped:** the script waits for its screen, and starts the desktop on it.
- **Plasma and Plasma Mobile** restart a crashed KWin themselves, but the screen
  [stays black](TROUBLESHOOTING.md#the-screen).

By hand, `systemctl restart zygone-desktop`, or `rc-service zygone-desktop restart`. What the script has to say is in
`journalctl -t zygone-desktop`, or in `/var/log/zygone-desktop.log` with OpenRC.

### From the units of before

A container set up before January 2027 has a service for each desktop, such as `zygone-xfce`, and the GPU's settings in
drop-ins. They go on working. To move to the script, delete them first, as root in the container, and then follow
[Install a desktop](#install-a-desktop) from step 2:

```
cd /etc/systemd/system && systemctl disable zygone-*.path zygone-*.service
rm -r /etc/systemd/system/zygone-* /usr/local/bin/zygone-user
```

A PipeWire setup needs [its file](sound/pipewire/README.md) again too.

## A desktop that is not root

The desktops run as root. For another user:

1. **Create the user.** In the container, as root:

   ```
   useradd -m -s /bin/bash -G aid_inet,aid_net_raw NAME
   usermod -aG droidspaces-gpu NAME      # only for Turnip and Mali
   ```

   Many kernels up to 4.14 give a user no network without the two `aid_` groups. Every container installed by the
   Droidspaces app has them.
2. **Name the user.** In the Droidspaces app, **Edit configuration** in the container's menu, then **Environment
   variables**, under Advanced options. Add the line `DESKTOP_USER=NAME`, and **Save changes**.
3. **Restart the container.**

The desktop, its sound server and Xwayland then run as that user. On XFCE, root's X11 programs are refused from then
on: Xwayland lets in only the user it runs as.

---

Previous: [Getting started](INSTALL.md) | Next: [GPU](GPU.md)
