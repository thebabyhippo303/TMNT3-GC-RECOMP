// SPDX-License-Identifier: GPL-3.0-only
package org.nimbusrecomp.launcher;

import android.content.ContentResolver;
import android.content.Context;
import android.database.Cursor;
import android.net.Uri;
import android.os.ParcelFileDescriptor;
import android.provider.DocumentsContract;
import android.provider.OpenableColumns;
import android.system.Os;
import android.system.OsConstants;

import java.io.Closeable;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.List;

/** Discs and HD packs in whatever they are kept: the same import the launchers for Linux and Windows have (tnrp_import.c). */
final class Importer {
    static final int UNREADABLE = -1, PLAIN = 0, ZIP = 1, SEVEN = 2, RAR = 3, PACKED = 4;

    static {
        System.loadLibrary("SDL3");
        System.loadLibrary("tnrp_import");
    }

    private Importer() { }

    private static native int kind0(byte[] path);
    private static native int game0(byte[] image, byte[][] ids, byte[][] dols, byte[] err);
    private static native int disc0(byte[] src, byte[][] ids, byte[][] dols, int prefer, byte[] dir, byte[] err);
    private static native boolean pack0(byte[] src, byte[] dir, int max, byte[] root, byte[] err);
    private static native boolean parts0(byte[] path);
    static native int percent();
    static native void cancel();

    /** Why a file can't be used, in words for the player. */
    static final class Refused extends IOException {
        Refused(String why) { super(why); }
    }

    /** One of several parts of a RAR was chosen, and the others can't be read without All files access. */
    static final class NeedsAccess extends IOException { }

    private static byte[] utf(String s) { return s.getBytes(StandardCharsets.UTF_8); }
    private static byte[][] utf(String[] all) {
        byte[][] out = new byte[all.length][];
        for (int i = 0; i < all.length; ++i) out[i] = utf(all[i].trim());
        return out;
    }
    private static String str(byte[] b) {
        int n = 0;
        while (n < b.length && b[n] != 0) ++n;
        return new String(b, 0, n, StandardCharsets.UTF_8);
    }

    static int kind(Source s) { return kind0(utf(s.path)); }

    /** Which game a plain image is. Its code, its main.dol and its size are checked. */
    static int game(Source s, String[] ids, String[] dols) throws Refused {
        byte[] err = new byte[300];
        int g = game0(utf(s.path), utf(ids), utf(dols), err);
        if (g < 0) throw new Refused(str(err));
        return g;
    }
    /** Unpacks the disc into dir as CODE.iso and returns the game it is of. */
    static int disc(Source s, String[] ids, String[] dols, int prefer, File dir) throws Refused {
        byte[] err = new byte[300];
        int g = disc0(utf(s.path), utf(ids), utf(dols), prefer, utf(dir.getPath()), err);
        if (g < 0) throw new Refused(str(err));
        return g;
    }
    /** Unpacks a whole archive into dir and returns the pack's own folder in it. */
    static File pack(Source s, File dir) throws Refused {
        byte[] err = new byte[300], root = new byte[4096];
        if (!pack0(utf(s.path), utf(dir.getPath()), 250, root, err)) throw new Refused(str(err));
        return new File(str(root));
    }

    // ---------------- documents as paths the native code can open
    static String name(ContentResolver r, Uri uri) {
        if ("file".equals(uri.getScheme())) return new File(uri.getPath()).getName();
        try (Cursor c = r.query(uri, new String[]{OpenableColumns.DISPLAY_NAME}, null, null, null)) {
            if (c != null && c.moveToFirst() && !c.isNull(0)) return c.getString(0);
        } catch (Exception ignored) { }
        return "";
    }

    static final class Source implements Closeable {
        String path;
        private final List<ParcelFileDescriptor> held = new ArrayList<>();
        private File own;                           // a folder of ours that goes when this is closed

        /** Opens a document and returns a path to it, or null when it can only be read from front to back (some cloud storage). */
        private String hold(ContentResolver r, Uri uri) throws IOException {
            ParcelFileDescriptor fd = r.openFileDescriptor(uri, "r");
            if (fd == null) throw new Refused("The file can't be opened.");
            try {
                if (OsConstants.S_ISREG(Os.fstat(fd.getFileDescriptor()).st_mode)) { held.add(fd); return "/proc/self/fd/" + fd.getFd(); }
            } catch (android.system.ErrnoException ignored) { }
            fd.close();
            return null;
        }
        private static void copy(ContentResolver r, Uri uri, File to) throws IOException {
            try (InputStream in = r.openInputStream(uri); OutputStream out = new FileOutputStream(to)) {
                if (in == null) throw new Refused("The file can't be opened.");
                byte[] data = new byte[1 << 18];
                for (int n; (n = in.read(data)) != -1;) out.write(data, 0, n);
            }
        }
        @Override public void close() {
            for (ParcelFileDescriptor fd : held) try { fd.close(); } catch (IOException ignored) { }
            if (own != null) wipe(own);
        }
    }

    static void wipe(File f) {
        if (f.isDirectory() && !java.nio.file.Files.isSymbolicLink(f.toPath())) {
            File[] all = f.listFiles();
            if (all != null) for (File one : all) wipe(one);
        }
        f.delete();
    }

    private static File ownFolder(Context c) throws IOException {
        File f = File.createTempFile("source-", "", c.getCacheDir());
        if (!f.delete() || !f.mkdirs()) throw new IOException("no folder");
        return f;
    }

    /** The file behind a document, when this app may read it where it lies (Nimbus 2.4, RuntimeStore.uriToReadableFile). Then the parts beside it can be read too. */
    static File readable(Context c, Uri uri) {
        try {
            File f = null;
            if ("file".equals(uri.getScheme())) f = new File(uri.getPath());
            else {
                String doc = DocumentsContract.getDocumentId(uri);
                if (doc.startsWith("raw:")) f = new File(doc.substring(4));
                else if (doc.startsWith("primary:")) f = new File("/storage/emulated/0/" + doc.substring(8));
                else if (doc.startsWith("home:")) f = new File("/storage/emulated/0/Documents/" + doc.substring(5));
            }
            if (f != null && f.isFile() && f.canRead()) return f;
        } catch (Exception ignored) { }
        try (ParcelFileDescriptor fd = c.getContentResolver().openFileDescriptor(uri, "r")) {       // Downloads, memory cards: the provider opened a real file
            String at = fd == null ? null : Os.readlink("/proc/self/fd/" + fd.getFd());
            if (at != null && at.startsWith("/storage/")) {
                File f = new File(at);
                if (f.isFile() && f.canRead()) return f;
            }
        } catch (Exception ignored) { }
        return null;
    }

    /** Opens a document. One that can only be read from front to back (some cloud storage) is copied first. */
    static Source open(Context c, Uri uri) throws IOException {
        Source s = new Source();
        try {
            File file = readable(c, uri);
            if (file != null) { s.path = file.getPath(); return s; }
            if ("file".equals(uri.getScheme())) throw new java.io.FileNotFoundException();
            s.path = s.hold(c.getContentResolver(), uri);
            if (s.path == null) {
                s.own = ownFolder(c);
                File copy = new File(s.own, "document");
                Source.copy(c.getContentResolver(), uri, copy);
                s.path = copy.getPath();
            }
            if (kind(s) == RAR && parts0(utf(s.path))) throw new NeedsAccess();
            return s;
        } catch (IOException | RuntimeException e) {
            s.close();
            if (e instanceof SecurityException || e instanceof java.io.FileNotFoundException)
                throw new Refused("The file can't be opened any more. It was moved, renamed or deleted. Choose it again.");
            throw e;
        }
    }

    // ---------------- Find My Files: the search of the Nimbus 2.4 launcher (tnrp_find.inc)
    static final int DISC = 0, TEXTURES = 1, MOVIES = 2, AS_IS = 0, IN_ARCHIVE = 1, IN_FOLDER = 2;

    private static native int find0(byte[][] ids, byte[][] dols, byte[][] titles, byte[] home, byte[][] known, byte[][] drives);
    private static native byte[] findNote0();
    private static native byte[] findItem0(int i);
    static native void findReset();
    static native void findStop();
    static native int findPercent();
    static native int findCount();

    static final class Found {
        final int game, what, kind;
        final boolean best;                         // the best of its kind for its game
        final long size;
        final File file;
        Found(String[] f) {
            game = Integer.parseInt(f[0]); what = Integer.parseInt(f[1]); kind = Integer.parseInt(f[2]); best = f[3].equals("1"); size = Long.parseLong(f[4]); file = new File(f[5]);
        }
    }

    static String findNote() { return new String(findNote0(), StandardCharsets.UTF_8); }

    /** Searches, a minute at most. findReset comes before it, on the window's thread. */
    static List<Found> find(String[] ids, String[] dols, String[] titles, List<String> known, List<String> drives) {
        int n = find0(utf(ids), utf(dols), utf(titles), utf("/storage/emulated/0"), utf(known.toArray(new String[0])), utf(drives.toArray(new String[0])));
        List<Found> all = new ArrayList<>();
        for (int i = 0; i < n; ++i) all.add(new Found(new String(findItem0(i), StandardCharsets.UTF_8).split("\t", 6)));
        return all;
    }
}
