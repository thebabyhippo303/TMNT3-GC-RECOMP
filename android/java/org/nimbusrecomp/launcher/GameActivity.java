// SPDX-License-Identifier: GPL-3.0-only
package org.nimbusrecomp.launcher;

import android.content.Context;
import android.net.Uri;
import android.net.wifi.WifiManager;
import android.os.Bundle;
import android.os.ParcelFileDescriptor;
import android.system.Os;
import android.view.SurfaceHolder;

import org.libsdl.app.SDLActivity;
import org.libsdl.app.SDLSurface;

import java.io.File;
import java.util.ArrayList;

/** Isolated :game process running Kami-No-Shinden (libmain.so) + Eye of Providence (libsagas_live_graphics.so). */
public class GameActivity extends SDLActivity {
    static native void nativeSurfaceReady(boolean ready);

    private ParcelFileDescriptor disc;
    private WifiManager.MulticastLock lanLock;      // LAN: the host's announcements arrive as broadcasts
    private WifiManager.WifiLock fastWifi;          // LAN: without it the radio dozes between packets and each one waits (Nimbus 2.4, MainActivity)

    @Override protected void onCreate(Bundle state) {
        try {
            String title = getIntent().getStringExtra("title");
            if (title != null) Os.setenv("NIMBUS_GAME_TITLE", title, true);
            String gid = getIntent().getStringExtra("game");
            if (gid != null) Os.setenv("NIMBUS_GAME_ID", gid, true);
            if (getIntent().getBooleanExtra("local2", false)) Os.setenv("NIMBUS_LOCAL_2P", "both", true);
            else Os.unsetenv("NIMBUS_LOCAL_2P");
        } catch (Exception ignored) { }

        if (getIntent().getStringExtra("lan") != null) {
            WifiManager wifi = (WifiManager) getApplicationContext().getSystemService(Context.WIFI_SERVICE);
            if (wifi != null) {
                lanLock = wifi.createMulticastLock("tnrp-lan");
                lanLock.setReferenceCounted(false);
                lanLock.acquire();
                fastWifi = wifi.createWifiLock(WifiManager.WIFI_MODE_FULL_LOW_LATENCY, "tnrp-lan");
                fastWifi.setReferenceCounted(false);
                fastWifi.acquire();
            }
        }
        super.onCreate(state);
    }

    @Override protected String[] getLibraries() { return new String[] {"SDL3", "main"}; }

    @Override protected String[] getArguments() {
        String game = getIntent().getStringExtra("game");
        ArrayList<String> a = new ArrayList<>();
        a.add("--log"); a.add(Paths.log(this).getPath());
        try {
            disc = getContentResolver().openFileDescriptor(Uri.parse(getIntent().getStringExtra("disc")), "r");
        } catch (Exception e) {
            android.util.Log.w("tnrp", "the disc can't be opened: " + e);
            disc = null;                            // the host says so and stops, and the launcher shows it
        }
        a.add("--core"); a.add(Paths.core(this, game).getPath());
        File libDir = new File(getApplicationInfo().nativeLibraryDir);
        String rels = getIntent().getStringExtra("rels");
        if (rels != null && !rels.trim().isEmpty()) {
            for (String spec : rels.trim().split("\\s+")) {
                if (spec.isEmpty()) continue;
                int eq = spec.indexOf('=');
                if (eq > 0) {
                    String lhs = spec.substring(0, eq);
                    String fname = spec.substring(eq + 1);
                    a.add("--rel-image");
                    a.add(lhs + "=" + new File(libDir, fname).getPath());
                } else {
                    a.add("--rel-image"); a.add(spec);
                }
            }
        }
        String idle = getIntent().getStringExtra("idle");
        if (idle != null && !idle.trim().isEmpty()) { a.add("--idle"); a.add(idle.trim()); }
        a.add("--disc"); a.add(disc != null ? "/proc/self/fd/" + disc.getFd() : "(disc unavailable)");
        a.add("--eop"); a.add(new File(libDir, "libsagas_live_graphics.so").getPath());
        a.add("--eop-dir"); a.add(Paths.eopDir(this).getPath());
        int tfps = getIntent().getIntExtra("fps", 0);
        if (tfps > 0) { a.add("--target-fps"); a.add(Integer.toString(tfps)); }
        try {
            String seedSha = getIntent().getStringExtra("shaderSeed");
            if (seedSha == null || seedSha.isEmpty()) seedSha = getString(R.string.shader_seed_digest);
            final String perGameAsset = "shaders/" + game + "/" + ShaderSeed.NAME;
            File shaders = ShaderSeed.prepare(getCodeCacheDir(), game, seedSha, () -> {
                try { return getAssets().open(perGameAsset); }
                catch (java.io.IOException fallback) { return getAssets().open("shaders/" + ShaderSeed.NAME); }
            });
            if (shaders != null) {
                a.add("--shader-seed"); a.add(shaders.getAbsolutePath());
            }
        } catch (java.io.IOException ignored) { }

        String pack = getIntent().getStringExtra("texturePack");
        if (pack != null && new File(pack).isDirectory()) {
            a.add("--texture-pack"); a.add(pack);
        }
        String movies = getIntent().getStringExtra("moviePack");
        if (movies != null && new File(movies).isDirectory()) {
            a.add("--movie-pack"); a.add(movies);
        }
        a.add("--save-dir"); a.add(Paths.saves(this, game).getPath());
        a.add("--state-dir"); a.add(Paths.states(this, game).getPath());
        String lan = getIntent().getStringExtra("lan");
        if ("host".equals(lan)) {
            a.add("--lan-host"); a.add("--lan-name"); a.add(android.os.Build.MODEL);
        } else if ("join".equals(lan)) {
            String address = getIntent().getStringExtra("hostAddress");
            a.add("--lan-join");
            a.add(address == null || address.isEmpty() ? "auto" : address);
            a.add("--lan-name"); a.add(android.os.Build.MODEL);
        }
        return a.toArray(new String[0]);
    }

    /** The drawing surface's coming and going goes to the renderer, which draws only while there is one: before SDL takes it down. */
    @Override protected SDLSurface createSDLSurface(Context context) {
        return new SDLSurface(context) {
            @Override public void surfaceCreated(SurfaceHolder holder) { super.surfaceCreated(holder); nativeSurfaceReady(true); }
            @Override public void surfaceDestroyed(SurfaceHolder holder) { nativeSurfaceReady(false); super.surfaceDestroyed(holder); }
        };
    }

    private android.app.AlertDialog leaving;

    @Override public boolean dispatchKeyEvent(android.view.KeyEvent event) {
        if (event.getKeyCode() == android.view.KeyEvent.KEYCODE_BACK) {
            if (event.getAction() == android.view.KeyEvent.ACTION_UP) onBackPressed();
            return true;
        }
        return super.dispatchKeyEvent(event);
    }

    /** Back asks first: what wasn't saved would be gone. */
    @Override public void onBackPressed() {
        if (leaving != null && leaving.isShowing()) return;
        leaving = new android.app.AlertDialog.Builder(this)
                .setMessage("Leave the game? What you haven't saved is lost.")
                .setPositiveButton("Leave", (d, w) -> finish())
                .setNegativeButton("Keep playing", null).show();
        leaving.getButton(android.app.AlertDialog.BUTTON_NEGATIVE).requestFocus();
    }

    @Override protected void onDestroy() {
        super.onDestroy();                          // the game ends and saves in here: it still reads the disc
        if (fastWifi != null && fastWifi.isHeld()) fastWifi.release();
        if (lanLock != null && lanLock.isHeld()) lanLock.release();
        if (disc != null) try { disc.close(); } catch (Exception ignored) { }
        System.exit(0);                             // the next game starts in a fresh process
    }
}
