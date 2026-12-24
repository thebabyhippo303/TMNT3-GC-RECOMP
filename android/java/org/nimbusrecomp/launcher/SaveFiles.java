// SPDX-License-Identifier: GPL-3.0-only
package org.nimbusrecomp.launcher;

import android.content.ContentResolver;
import android.content.Context;
import android.database.Cursor;
import android.net.Uri;
import android.provider.DocumentsContract;
import android.provider.DocumentsContract.Document;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.file.Files;
import java.nio.file.StandardCopyOption;
import java.text.SimpleDateFormat;
import java.util.Date;
import java.util.Locale;

/** The player's saved games, out of the app into a folder of their choice, and back in. Nobody else can reach them where Android keeps them. */
final class SaveFiles {
    private SaveFiles() { }

    private static String now() { return new SimpleDateFormat("yyyy-MM-dd HHmm", Locale.ROOT).format(new Date()); }
    private static boolean mine(String name, String game) { return name.toUpperCase(Locale.ROOT).startsWith(game) && name.toLowerCase(Locale.ROOT).endsWith(".raw"); }

    /** Copies the saves of a game into a new folder below `tree`. Returns that folder's name. */
    static String copyOut(Context c, Uri tree, String game, String title) throws IOException {
        File[] all = Paths.saves(c, game).listFiles((d, n) -> mine(n, game));
        if (all == null || all.length == 0) throw new Importer.Refused("There are no saves of this game yet.");
        ContentResolver r = c.getContentResolver();
        String name = title.replaceAll("[^\\p{L}\\p{N} .,'&()-]", "").trim() + " saves " + now();
        Uri folder = DocumentsContract.createDocument(r, DocumentsContract.buildDocumentUriUsingTree(tree, DocumentsContract.getTreeDocumentId(tree)), Document.MIME_TYPE_DIR, name);
        if (folder == null) throw new Importer.Refused("That folder can't be written to. Choose another one.");
        for (File f : all) {
            Uri to = DocumentsContract.createDocument(r, folder, "application/octet-stream", f.getName());
            if (to == null) throw new IOException();
            try (InputStream in = new FileInputStream(f); OutputStream out = r.openOutputStream(to, "w")) {
                if (out == null) throw new IOException();
                byte[] data = new byte[1 << 16];
                for (int n; (n = in.read(data)) != -1;) out.write(data, 0, n);
            }
            try (android.os.ParcelFileDescriptor fd = r.openFileDescriptor(to, "r")) {
                if (fd == null || fd.getStatSize() >= 0 && fd.getStatSize() != f.length()) throw new IOException();
            }
        }
        return name;
    }

    /** Brings the saves of a game in from a folder. The ones here before are kept beside them. Returns how many came. */
    static int bringIn(Context c, Uri tree, String game) throws IOException {
        ContentResolver r = c.getContentResolver();
        File home = Paths.saves(c, game), fresh = new File(home, ".incoming");
        Importer.wipe(fresh);
        if (!fresh.mkdirs()) throw new IOException();
        int count = 0;
        try {
            String[] columns = {Document.COLUMN_DOCUMENT_ID, Document.COLUMN_DISPLAY_NAME, Document.COLUMN_SIZE};
            try (Cursor rows = r.query(DocumentsContract.buildChildDocumentsUriUsingTree(tree, DocumentsContract.getTreeDocumentId(tree)), columns, null, null, null)) {
                while (rows != null && rows.moveToNext()) {
                    String id = rows.getString(0), name = rows.getString(1);
                    if (id == null || name == null || name.contains("/") || !mine(name, game)) continue;
                    if (rows.getLong(2) > (64L << 20)) throw new Importer.Refused(name + " is too large for a memory card.");
                    try (InputStream in = r.openInputStream(DocumentsContract.buildDocumentUriUsingTree(tree, id)); OutputStream out = new FileOutputStream(new File(fresh, name))) {
                        if (in == null) throw new IOException();
                        byte[] data = new byte[1 << 16];
                        for (int n; (n = in.read(data)) != -1;) out.write(data, 0, n);
                    }
                    ++count;
                }
            }
            if (count == 0) throw new Importer.Refused("There are no saves of " + game + " in that folder. Choose the folder that was copied out.");
            File before = new File(Paths.saves(c, game + " before " + now()).getPath());
            for (File f : fresh.listFiles()) {
                File at = new File(home, f.getName());
                if (at.isFile()) Files.copy(at.toPath(), new File(before, f.getName()).toPath(), StandardCopyOption.REPLACE_EXISTING);
                Files.move(f.toPath(), at.toPath(), StandardCopyOption.REPLACE_EXISTING, StandardCopyOption.ATOMIC_MOVE);
            }
            return count;
        } finally {
            Importer.wipe(fresh);
        }
    }
}
