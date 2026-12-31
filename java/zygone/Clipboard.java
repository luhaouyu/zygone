// Copyright (C) 2026 ravindu644 <droidcasts@protonmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later
package zygone;

import android.content.ClipData;
import android.content.ClipDescription;
import android.os.Binder;
import android.os.IBinder;
import android.os.Parcel;
import android.os.ParcelFileDescriptor;
import android.os.PersistableBundle;
import android.os.Process;
import android.system.ErrnoException;
import android.system.Os;
import java.io.FileDescriptor;
import java.lang.reflect.InvocationTargetException;
import java.lang.reflect.Method;
import java.nio.charset.StandardCharsets;

/**
 * Android's clipboard, for the server in zygone.Screen. A process of its own, as the shell user: Android gives
 * the clipboard to nobody without a window but the holders of READ_CLIPBOARD_IN_BACKGROUND, which the shell is
 * from Android 10 to 17 and the system user, who Screen is, on none of them. And never as root: from Android 12
 * on a read by a uid that does not own the package it names empties the clipboard.
 *
 * usage: Clipboard FD MOST. FD is a SOCK_SEQPACKET socket to the server, one message each: SHOWN or HIDDEN from
 * it, and TEXT, with the text in UTF-8 after it, both ways. MOST is how long a text may be, in bytes. Ends with
 * the socket, and with system_server.
 */
public final class Clipboard {
    private static final char SHOWN = 'S', HIDDEN = 'H', TEXT = 'T'; // control.h's
    private static final int SHELL = 2000;
    private static final String PACKAGE = "com.android.shell";

    private static FileDescriptor socket;
    private static int most;
    private static IBinder service; // held, as a proxy that is collected takes its linkToDeath() along
    private static Object clipboard;
    private static int listensTo = -1; // the user whose clipboard the listener is on
    private static boolean shown;
    private static final String OURS = "zygone.Clipboard"; // in a clip's extras: the process that set it
    private static long given = -1; // when the last one that went to the guest was copied, as Android stamps each
    private static String said; // the last refusal, so that each is told of once

    public static void main(String[] args) throws Exception {
        socket = ParcelFileDescriptor.adoptFd(Integer.parseInt(args[0])).getFileDescriptor();
        most = Integer.parseInt(args[1]);
        if (Process.myUid() != SHELL)
            throw new IllegalStateException("not the shell user, but " + Process.myUid());
        service = (IBinder) Class.forName("android.os.ServiceManager").getMethod("checkService", String.class)
                .invoke(null, "clipboard");
        if (service == null)
            throw new IllegalStateException("no clipboard service");
        service.linkToDeath(() -> {
            System.err.println("clipboard: Android's UI is gone");
            Runtime.getRuntime().halt(1);
        }, 0);
        clipboard = Class.forName("android.content.IClipboard$Stub").getMethod("asInterface", IBinder.class)
                .invoke(null, service);
        byte[] message = new byte[1 + most];
        for (int size; (size = Os.read(socket, message, 0, message.length)) > 0;)
            heard((char) message[0], new String(message, 1, size - 1, StandardCharsets.UTF_8));
        System.exit(0);
    }

    private static synchronized void heard(char kind, String text) {
        shown = kind == SHOWN || shown && kind != HIDDEN;
        if (kind == SHOWN)
            give();
        else if (kind == TEXT)
            take(text);
    }

    /** What the guest copied becomes Android's. */
    private static void take(String text) {
        ClipData clip = ClipData.newPlainText(null, text);
        PersistableBundle extras = new PersistableBundle();
        // Android 13's preview of a copy would lie under the desktop, or pop up on a phone beside a monitor.
        extras.putBoolean("com.android.systemui.SUPPRESS_CLIPBOARD_OVERLAY", true);
        extras.putInt(OURS, Process.myPid());
        clip.getDescription().setExtras(extras);
        try {
            call("setPrimaryClip", clip);
            say("the guest's copy is Android's too");
        } catch (ReflectiveOperationException | RuntimeException e) {
            say("the guest's copy does not reach Android: " + reason(e));
        }
    }

    /** Android's goes to the guest, if it is a new one. The guest's own does not go back. */
    private static synchronized void give() {
        if (!shown)
            return;
        try {
            listen();
            // First, as Android tells the user of who reads a clip, and not of who only asks what it is.
            ClipDescription what = (ClipDescription) call("getPrimaryClipDescription", null);
            if (what == null) { // which of them, Android does not say
                say("Android's is empty, or the phone is locked");
                return;
            }
            PersistableBundle extras = what.getExtras();
            if (what.getTimestamp() == given || extras != null && extras.getInt(OURS) == Process.myPid())
                return;
            // ClipDescription.EXTRA_IS_SENSITIVE of Android 13, which password managers set before it too
            if (extras != null && extras.getBoolean("android.content.extra.IS_SENSITIVE")) {
                say("Android's is marked as a secret, and stays there");
                return;
            }
            ClipData clip = (ClipData) call("getPrimaryClip", null);
            CharSequence text = clip == null || clip.getItemCount() == 0 ? null : clip.getItemAt(0).getText();
            if (text == null || text.length() == 0) {
                say("Android's is no text, and stays there");
                return;
            }
            byte[] bytes = text.toString().getBytes(StandardCharsets.UTF_8);
            if (bytes.length > most) {
                say("Android's stays there: " + bytes.length + " bytes, and " + most + " is the most");
                return;
            }
            byte[] message = new byte[1 + bytes.length];
            message[0] = (byte) TEXT;
            System.arraycopy(bytes, 0, message, 1, bytes.length);
            Os.write(socket, message, 0, message.length);
            given = what.getTimestamp();
            say("Android's is the guest's too");
        } catch (ReflectiveOperationException | RuntimeException | ErrnoException | java.io.IOException e) {
            say("Android's does not reach the guest: " + reason(e));
        }
    }

    /** Hears of each copy in Android: a Binder of our own stands in for the hidden listener, as in Screen. */
    private static void listen() throws ReflectiveOperationException {
        int user = user();
        if (user == listensTo)
            return;
        Binder listener = new Binder() {
            @Override
            protected boolean onTransact(int code, Parcel data, Parcel reply, int flags) {
                if (code != IBinder.FIRST_CALL_TRANSACTION) // dispatchPrimaryClipChanged()
                    return false;
                data.enforceInterface("android.content.IOnPrimaryClipChangedListener");
                give();
                return true;
            }
        };
        call("addPrimaryClipChangedListener", Class.forName("android.content.IOnPrimaryClipChangedListener$Stub")
                .getMethod("asInterface", IBinder.class).invoke(null, listener));
        listensTo = user;
    }

    private static int user() throws ReflectiveOperationException {
        return (Integer) Class.forName("android.app.ActivityManager").getMethod("getCurrentUser").invoke(null);
    }

    /**
     * The hidden IClipboard's method of that name, whose parameters grew from Android 10 to 14, and phone makers
     * add their own (scrcpy met those of vivo and Honor). They are told by type: the first text is the package and
     * the others an attribution, the first number is the user and the others the device, 0 for the phone itself.
     */
    private static Object call(String name, Object value) throws ReflectiveOperationException {
        for (Method method : Class.forName("android.content.IClipboard").getMethods()) {
            if (!method.getName().equals(name))
                continue;
            Class<?>[] types = method.getParameterTypes();
            Object[] arguments = new Object[types.length];
            boolean named = false, numbered = false;
            for (int i = 0; i < types.length; i++) {
                if (types[i] == String.class) {
                    arguments[i] = named ? null : PACKAGE;
                    named = true;
                } else if (types[i] == int.class) {
                    arguments[i] = numbered ? 0 : user();
                    numbered = true;
                } else if (types[i] == boolean.class) {
                    arguments[i] = true; // vivo's: the user asked for it
                } else {
                    arguments[i] = value;
                }
            }
            try {
                return method.invoke(clipboard, arguments);
            } catch (IllegalArgumentException e) {
                throw new NoSuchMethodException(method + " is one we do not know");
            }
        }
        throw new NoSuchMethodException(name);
    }

    private static Throwable reason(Exception e) {
        return e instanceof InvocationTargetException ? e.getCause() : e;
    }

    /** Never the text itself: the log is read by others. */
    private static void say(String line) {
        if (!line.equals(said))
            System.err.println("clipboard: " + line);
        said = line;
    }
}
