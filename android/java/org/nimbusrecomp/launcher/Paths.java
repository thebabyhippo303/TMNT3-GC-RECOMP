// SPDX-License-Identifier: GPL-3.0-only
package org.nimbusrecomp.launcher;

import android.content.Context;
import java.io.File;

final class Paths {
    private Paths() { }

    static File work(Context c) { return dir(new File(c.getFilesDir(), "work")); }
    static File core(Context c, String game) {
        return new File(c.getApplicationInfo().nativeLibraryDir, "lib" + game + ".so");
    }
    static File saves(Context c, String game) { return dir(new File(work(c), "saves/" + game)); }
    /** Save states, each game's own. Before, all games of a program shared one folder: a state's name begins with its game's code. */
    static File states(Context c, String game) {
        File mine = dir(new File(work(c), "states/" + game));
        File[] shared = new File(work(c), "saves/states").listFiles((d, n) -> n.startsWith(game + "-"));
        if (shared != null) for (File f : shared) if (!new File(mine, f.getName()).exists()) f.renameTo(new File(mine, f.getName()));
        return mine;
    }
    static File discs(Context c) { return dir(new File(work(c), "discs")); }
    static File movies(Context c) { return dir(new File(work(c), "movies")); }
    static File eopDir(Context c) { return dir(new File(work(c), "eop")); }
    static File eopUserDir(Context c) { return dir(new File(eopDir(c), "user")); }
    static File log(Context c) {
        File ext = c.getExternalFilesDir("logs");
        return new File(ext != null ? dir(ext) : dir(new File(work(c), "logs")), "last-run.log");
    }
    static File shadersExportDir(Context c) {
        File ext = c.getExternalFilesDir("shaders");
        return ext != null ? dir(ext) : dir(new File(work(c), "shaders-export"));
    }
    static File dir(File f) { f.mkdirs(); return f; }
}
