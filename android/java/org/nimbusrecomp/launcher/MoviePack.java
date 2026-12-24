// SPDX-License-Identifier: GPL-3.0-only
package org.nimbusrecomp.launcher;

import android.content.ContentResolver;
import android.database.Cursor;
import android.net.Uri;
import android.provider.DocumentsContract;
import android.provider.DocumentsContract.Document;

import org.json.JSONArray;
import org.json.JSONObject;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;

/** A pack of HD movies as the renderer reads it: a folder with a manifest.json of the kind "nimbus.movies.v1" and the files it names. */
final class MoviePack {
    private MoviePack() { }

    /** The folder with the manifest, in or below dir. How many movies it has goes into count[0]. */
    static File check(File dir, String game, int[] count) throws IOException {
        for (int level = 0; level < 4; ++level) {
            File manifest = new File(dir, "manifest.json");
            if (manifest.isFile()) {
                String text = new String(Files.readAllBytes(manifest.toPath()), StandardCharsets.UTF_8);
                if (!text.contains("nimbus.movies.v1")) break;
                String of = PackDocuments.gameId(text);
                if (!of.isEmpty() && !of.equals(game)) throw new Importer.Refused("These HD movies are for " + of + ", not for " + game + ".");
                try {
                    JSONArray all = new JSONObject(text).getJSONArray("movies");
                    for (int i = 0; i < all.length(); ++i) {
                        String file = all.getJSONObject(i).optString("file");
                        if (!file.isEmpty() && !file.contains("..") && new File(dir, file).isFile()) ++count[0];
                    }
                } catch (org.json.JSONException e) { break; }
                if (count[0] == 0) break;
                return dir;
            }
            File[] below = dir.listFiles(f -> f.isDirectory() && !f.getName().startsWith(".") && !f.getName().equals("__MACOSX"));
            if (below == null || below.length != 1) break;
            dir = below[0];
        }
        throw new Importer.Refused("This isn't a pack of HD movies.");
    }

    /** The same from a folder that can be read where it lies. */
    static void copyFolder(File from, File to, int depth) throws IOException {
        File[] all = from.listFiles();
        if (depth > 8 || all == null || !to.isDirectory() && !to.mkdirs()) throw new IOException();
        for (File f : all) {
            if (f.getName().startsWith(".")) continue;
            if (f.isDirectory()) copyFolder(f, new File(to, f.getName()), depth + 1);
            else Files.copy(f.toPath(), new File(to, f.getName()).toPath());
        }
    }

    static void copyTree(ContentResolver r, Uri tree, File to) throws IOException {
        copy(r, tree, DocumentsContract.getTreeDocumentId(tree), to, 0);
    }
    private static void copy(ContentResolver r, Uri tree, String id, File to, int depth) throws IOException {
        if (depth > 8 || !to.isDirectory() && !to.mkdirs()) throw new IOException();
        String[] columns = {Document.COLUMN_DOCUMENT_ID, Document.COLUMN_DISPLAY_NAME, Document.COLUMN_MIME_TYPE};
        try (Cursor rows = r.query(DocumentsContract.buildChildDocumentsUriUsingTree(tree, id), columns, null, null, null)) {
            if (rows == null) throw new IOException();
            while (rows.moveToNext()) {
                String child = rows.getString(0), name = rows.getString(1);
                if (child == null || name == null || name.contains("/") || name.startsWith(".")) continue;
                if (Document.MIME_TYPE_DIR.equals(rows.getString(2))) { copy(r, tree, child, new File(to, name), depth + 1); continue; }
                try (InputStream in = r.openInputStream(DocumentsContract.buildDocumentUriUsingTree(tree, child)); OutputStream out = new FileOutputStream(new File(to, name))) {
                    if (in == null) throw new IOException();
                    byte[] data = new byte[1 << 18];
                    for (int n; (n = in.read(data)) != -1;) out.write(data, 0, n);
                }
            }
        }
    }
}
