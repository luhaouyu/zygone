# Copy and paste

Text that is copied in Android can be pasted on the desktop, and the other way round. It takes an addon in the
container and a setting on the phone, once each. It does not work in a [takeover](TAKEOVER.md), where Android's
clipboard is gone with its UI.

## Install the addon

The addon is a small program, `zygone-clipboard`, from the `zygone-addons.tar.gz` of each
[release](https://github.com/ravindu644/zygone/releases). It is the same file for every distribution, and needs no
package beside it.

1. **Install it.** In the container, as root:

   ```
   curl -fL https://github.com/ravindu644/zygone/releases/latest/download/zygone-addons.tar.gz |
       tar -xz -C /usr/local/bin --strip-components=1 arm64/zygone-clipboard
   ```

   When `uname -m` there does not say `aarch64`, the phone's kernel is a 32-bit one: write `armhf` in place of `arm64`.
2. **Update the script that starts it,** if the desktop was set up before the addon was there:

   ```
   curl -fL -o /usr/local/bin/zygone-desktop https://raw.githubusercontent.com/ravindu644/zygone/main/docs/desktops/zygone-desktop
   ```

3. **Restart the container.** [`zygone-desktop`](DESKTOPS.md#install-a-desktop) starts the addon with the desktop.

To update the addon, do steps 1 and 3 again. To remove it, delete `/usr/local/bin/zygone-clipboard`.

## Turn it on

On the phone, in a root shell:

```
/data/local/zygone/bin/zygone clipboard on
```

It works at once, and stays on after a reboot. `clipboard off` ends it. It is off at first because every program in
the container can read what you copy in Android while it is on. The container cannot turn it on by itself.

## Use it

- **From Android to the desktop:** copy the text in any app, go to the desktop, and paste it there.
- **From the desktop to Android:** copy the text, go [back to Android](INPUT.md#zygones-menu), and paste it in any app.

What is copied last wins, on whichever side. With the desktop on a monitor and Android on the phone, a copy is on the
other side at once.

## What crosses

- **Text, up to 64 KB.** No pictures and no files. Longer text stays where it is, and nothing is cut.
- **Not the middle mouse button's.** Text that is only marked, not copied, stays on the desktop.
- **No secrets,** if they are marked: what a password manager copies as sensitive stays where it is, in either
  direction. One that does not mark it is a text like any other.
- **Nothing while the desktop is hidden.** What you copy in Android goes over once you go back to the desktop, and only
  the last copy. What a hidden desktop copies does not reach Android.

## Which desktops

- **X11 desktops,** such as XFCE, on the Xwayland that `zygone-desktop -x` starts.
- **Wayland desktops that let a program at their clipboard,** through `ext_data_control_v1` or `wlr_data_control_v1`. By
  their source code KWin (Plasma), sway, labwc and Phosh do. GNOME, Weston and cage do not.

What ran so far is in [Devices](DEVICES.md#the-clipboard).

A desktop that something else than `zygone-desktop` starts needs the addon started beside it, as the desktop's own user.
It finds a Wayland desktop in `XDG_RUNTIME_DIR`, and an X11 one by `DISPLAY`, which must not be set for a Wayland
desktop. It ends with the desktop.

When nothing is pasted, see [Troubleshooting](TROUBLESHOOTING.md#copy-and-paste).

---

Previous: [Sound](SOUND.md) | Next: [Takeover](TAKEOVER.md)
