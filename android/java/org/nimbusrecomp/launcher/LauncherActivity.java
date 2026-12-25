// SPDX-License-Identifier: GPL-3.0-only
package org.nimbusrecomp.launcher;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.Intent;
import android.content.SharedPreferences;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.StateListDrawable;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.provider.DocumentsContract;
import android.text.InputFilter;
import android.text.TextUtils;
import android.text.method.DigitsKeyListener;
import android.util.Patterns;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.Button;
import android.widget.EditText;
import android.widget.FrameLayout;
import android.widget.HorizontalScrollView;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

import java.io.File;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.io.OutputStream;
import java.io.RandomAccessFile;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.List;

/** The Nimbus Recompilation Project: Android launcher for one game or several. */
public class LauncherActivity extends Activity {
    private static final int PICK_DISC = 1, PICK_PACK = 2, PICK_TREE = 3, PICK_SAVES_OUT = 6, PICK_SAVES_IN = 7, PICK_SHADERS_OUT = 8;

    private int game;                               // which of the program's games is shown
    private String[] gameIds, gameTitles, gameDols;
    private Button[] gameBtns = new Button[0];
    private TextView titleLbl;
    private FrameLayout stage;
    private String gameId;
    private String gameTitle;
    private String dolSha;
    private String eopVersion;
    private String kamiVersion;

    private SharedPreferences prefs;
    private ObservatoryViews.SkyView skyView;
    private ObservatoryViews.BannerPlinthView bannerView;
    private TextView subtitleView, descView, discStatus, coreStatus, packStatus, footerNote;
    private Button playBtn, local2Btn, lanHostBtn, lanJoinBtn, chooseDiscBtn, findBtn, packBtn, menuBtn;
    private final Button[] scaleBtns = new Button[6];
    private Button vsyncBtn, hudBtn;
    private EditText hostIpField;

    private boolean busy = false;
    private boolean startedGame = false;
    private int internalScale = 2;
    private boolean vsyncOn = false;
    private boolean hudOn = true;
    private String padMenu = "guide";

    // Which button of a controller opens the game's menu: what the renderer calls it, and what people do.
    private static final String[][] PAD_MENUS = {{"guide", "Guide / Home"}, {"back", "Back / Select"}, {"leftstick", "Left stick (L3)"},
            {"rightstick", "Right stick (R3)"}, {"misc1", "Share / Capture"}, {"none", "Back + Start only"}};
    private static final String[] SIZES = {"640 x 480", "1280 x 960", "1920 x 1440", "2560 x 1920", "3200 x 2400", "3840 x 2880"};

    private boolean importing;                      // Choose Disc is the Stop button then
    private boolean packIsMovies;
    private Uri waitingFor;                         // a RAR in parts that goes on when All files access is there
    private boolean waitingIsPack;
    private boolean findAfterAccess;                // Find My Files was asked for before it was there
    private FindPage findPage;

    @Override protected void onCreate(Bundle state) {
        super.onCreate(state);
        if (state != null) {
            waitingFor = state.getParcelable("waitingFor");
            waitingIsPack = state.getBoolean("waitingIsPack");
            packIsMovies = state.getBoolean("packIsMovies");
            findAfterAccess = state.getBoolean("findAfterAccess");
            startedGame = state.getBoolean("startedGame");
        }
        gameIds = getResources().getStringArray(R.array.game_ids);
        gameTitles = getResources().getStringArray(R.array.game_titles);
        gameDols = getResources().getStringArray(R.array.game_dols);
        eopVersion = getString(R.string.eop_version).trim();
        kamiVersion = getString(R.string.kami_version).trim();

        prefs = getSharedPreferences("tnrp_launcher", MODE_PRIVATE);
        bringDiscs(getSharedPreferences("launcher", MODE_PRIVATE));
        pick(Math.max(0, java.util.Arrays.asList(gameIds).indexOf(prefs.getString("game", ""))));
        readEopSettings();

        stage = new FrameLayout(this);
        skyView = new ObservatoryViews.SkyView(this, gameId);
        stage.addView(skyView, new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));

        ScrollView scroller = new ScrollView(this);
        scroller.setFillViewport(true);
        LinearLayout columns = new LinearLayout(this);
        columns.setOrientation(LinearLayout.HORIZONTAL);
        int pad = dp(20);
        columns.setPadding(pad, dp(16), pad, dp(16));
        columns.setGravity(Gravity.CENTER_VERTICAL);

        // ---------------- LEFT COLUMN: Observatory Hero Card (Banner + Metadata + Setup + Display)
        LinearLayout hero = glassCard();
        LinearLayout.LayoutParams heroLp = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1.32f);
        heroLp.rightMargin = dp(16);

        TextView eyebrow = label("THE NIMBUS RECOMPILATION PROJECT", 11, ObservatoryViews.GOLD, true);
        eyebrow.setLetterSpacing(0.14f);
        hero.addView(eyebrow);

        if (gameIds.length > 1) {                   // one button for each game; scrolls horizontally when many games
            LinearLayout games = row(dp(8));
            games.setPadding(0, dp(8), 0, dp(6));
            gameBtns = new Button[gameIds.length];
            String[] names = shortTitles(gameTitles);
            boolean scroll = gameIds.length > 3;
            for (int i = 0; i < gameIds.length; ++i) {
                final int n = i;
                Button b = pillButton(names[i], v -> showGame(n));
                b.setMaxLines(2);
                b.setEllipsize(TextUtils.TruncateAt.END);
                if (scroll) {
                    b.setMinWidth(dp(132));
                    b.setMaxWidth(dp(196));
                    games.addView(b, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT));
                } else {
                    games.addView(b, weighted());
                }
                gameBtns[i] = b;
            }
            if (scroll) {
                HorizontalScrollView hsv = new HorizontalScrollView(this);
                hsv.setHorizontalScrollBarEnabled(true);
                hsv.setFillViewport(true);
                hsv.addView(games, new FrameLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT));
                hero.addView(hsv, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
            } else {
                hero.addView(games);
            }
        }

        titleLbl = label(gameTitle, 23, ObservatoryViews.IVORY, true);
        titleLbl.setPadding(0, dp(3), 0, dp(1));
        hero.addView(titleLbl);

        subtitleView = label("", 12.5f, ObservatoryViews.SUB, false);
        hero.addView(subtitleView);

        FrameLayout bannerBox = new FrameLayout(this);
        LinearLayout.LayoutParams bLp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, dp(gameIds.length > 1 ? 104 : 126));
        bLp.topMargin = dp(10);
        bLp.bottomMargin = dp(4);
        hero.addView(bannerBox, bLp);
        this.bannerBox = bannerBox;

        descView = label("Your own disc as ISO, GCM, NKit, RVZ, WIA, CISO or GCZ, or in a ZIP, 7z or RAR.",
                12f, ObservatoryViews.SUB, false);
        descView.setPadding(0, 0, 0, dp(8));
        hero.addView(descView);

        // Status rows + file pickers
        discStatus = label("", 13f, ObservatoryViews.IVORY, false);
        coreStatus = label("", 12.5f, ObservatoryViews.MINT, false);
        packStatus = label("", 12.5f, ObservatoryViews.SUB, false);
        hero.addView(discStatus);
        hero.addView(coreStatus);
        hero.addView(packStatus);

        LinearLayout fileBtns = row(dp(8));
        fileBtns.setPadding(0, dp(8), 0, dp(10));
        chooseDiscBtn = actionButton("Choose Disc…", false, v -> { if (importing) Importer.cancel(); else pickDocument(PICK_DISC); });
        findBtn = actionButton("Find My Files", false, v -> askFind());
        packBtn = actionButton("HD Packs…", false, v -> choosePack());
        fileBtns.addView(chooseDiscBtn, weighted());
        fileBtns.addView(findBtn, weighted());
        fileBtns.addView(packBtn, weighted());
        hero.addView(fileBtns);

        // Display & Renderer quick-sync row (writes straight to Eye of Providence settings.ini / performance.ini)
        TextView dispHdr = label("RENDERER & DISPLAY", 11f, ObservatoryViews.GOLD, true);
        dispHdr.setLetterSpacing(0.11f);
        hero.addView(dispHdr);

        LinearLayout scaleRow = row(dp(6));
        scaleRow.setPadding(0, dp(5), 0, dp(6));
        String[] sLabels = {"1x\n480p", "2x\n960p", "3x\n1440p", "4x\n1920p", "5x\n2400p", "6x\n4K"};
        for (int i = 0; i < 6; ++i) {
            final int sc = i + 1;
            scaleBtns[i] = pillButton(sLabels[i], v -> {
                internalScale = sc;
                writeEopSetting("scale", sc);
                refreshUi();
            });
            scaleRow.addView(scaleBtns[i], weighted());
        }
        hero.addView(scaleRow);

        LinearLayout togRow = row(dp(8));
        vsyncBtn = pillButton("VSync: Off", v -> {
            vsyncOn = !vsyncOn;
            writeEopSetting("vsync", vsyncOn ? 1 : 0);
            refreshUi();
        });
        hudBtn = pillButton("Perf HUD: On", v -> {
            hudOn = !hudOn;
            writeHud();
            refreshUi();
        });
        togRow.addView(vsyncBtn, weighted());
        togRow.addView(hudBtn, weighted());
        menuBtn = pillButton("", v -> {
            int at = 0;
            for (int i = 0; i < PAD_MENUS.length; ++i) if (PAD_MENUS[i][0].equals(padMenu)) at = i;
            padMenu = PAD_MENUS[(at + 1) % PAD_MENUS.length][0];
            writeEopSetting("padkey:menu", padMenu);
            refreshUi();
        });
        togRow.addView(menuBtn, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1.7f));
        hero.addView(togRow);

        columns.addView(hero, heroLp);

        // ---------------- RIGHT COLUMN: Launch & LAN Lockstep Card
        LinearLayout launchCard = glassCard();
        LinearLayout.LayoutParams rightLp = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 0.92f);

        TextView launchHdr = label("LAUNCH & MULTIPLAYER", 11f, ObservatoryViews.GOLD, true);
        launchHdr.setLetterSpacing(0.12f);
        launchCard.addView(launchHdr);

        playBtn = actionButton("▶   PLAY", true, v -> startGame(false, null));
        playBtn.setTextSize(TypedValue.COMPLEX_UNIT_SP, 18);
        LinearLayout.LayoutParams pLp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, dp(52));
        pLp.topMargin = dp(10);
        pLp.bottomMargin = dp(8);
        launchCard.addView(playBtn, pLp);

        local2Btn = actionButton("LOCAL 2 PLAYERS", false, v -> startGame(true, null));
        LinearLayout.LayoutParams l2Lp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, dp(44));
        l2Lp.bottomMargin = dp(12);
        launchCard.addView(local2Btn, l2Lp);

        TextView lanHdr = label("TWO DEVICES, ONE NETWORK (PHONE AND PC)", 10.5f, ObservatoryViews.GOLD, true);
        lanHdr.setLetterSpacing(0.10f);
        launchCard.addView(lanHdr);

        LinearLayout lanBtns = row(dp(8));
        lanBtns.setPadding(0, dp(6), 0, dp(8));
        lanHostBtn = actionButton("HOST ON LAN", false, v -> startGame(false, "host"));
        lanJoinBtn = actionButton("JOIN ON LAN", false, v -> startGame(false, "join"));
        lanBtns.addView(lanHostBtn, weighted());
        lanBtns.addView(lanJoinBtn, weighted());
        launchCard.addView(lanBtns);

        hostIpField = new EditText(this);
        hostIpField.setHint("Host IPv4 (blank = auto-discover)");
        hostIpField.setSingleLine(true);
        hostIpField.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13.5f);
        hostIpField.setTextColor(ObservatoryViews.IVORY);
        hostIpField.setHintTextColor(0xFF6E7D9E);
        hostIpField.setKeyListener(DigitsKeyListener.getInstance("0123456789."));
        hostIpField.setFilters(new InputFilter[]{new InputFilter.LengthFilter(15)});
        hostIpField.setPadding(dp(12), dp(8), dp(12), dp(8));
        GradientDrawable ipBg = new GradientDrawable();
        ipBg.setColor(0xCC070B1A);
        ipBg.setCornerRadius(dp(10));
        ipBg.setStroke(dp(1), 0x55D6B262);
        hostIpField.setBackground(ipBg);
        hostIpField.setText(prefs.getString("lan_ip", ""));
        launchCard.addView(hostIpField, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        footerNote = label("Back + Start opens the menu in the game.",
                11.5f, ObservatoryViews.SUB, false);
        footerNote.setPadding(0, dp(12), 0, 0);
        launchCard.addView(footerNote);

        LinearLayout more = row(dp(8));
        more.setPadding(0, dp(10), 0, 0);
        more.addView(pillButton("Saves & Shaders…", v -> chooseSaves()), weighted());
        more.addView(pillButton("Controls & About", v -> about()), weighted());
        launchCard.addView(more);

        columns.addView(launchCard, rightLp);
        scroller.addView(columns);
        stage.addView(scroller, new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
        setContentView(stage);
        showGame(game);
        stage.post(() -> (playBtn.isEnabled() ? playBtn : chooseDiscBtn).requestFocus());       // for controllers
        firstAccess();
        mirrorShadersAsync();
    }

    private FrameLayout bannerBox;

    /** What this program says about one of its games, by its place in the lists. */
    private void pick(int n) {
        game = n;
        gameId = gameIds[n].trim();
        gameTitle = gameTitles[n].trim();
        dolSha = getResources().getStringArray(R.array.game_dols)[n].trim();
    }

    private void showGame(int n) {
        if (busy) return;
        pick(n);
        prefs.edit().putString("game", gameId).apply();
        titleLbl.setText(gameTitle);
        subtitleView.setText("Nintendo GameCube  ·  " + gameId + "  ·  Eye of Providence " + eopVersion);
        bannerView = new ObservatoryViews.BannerPlinthView(this, gameId, gameTitle);
        bannerBox.removeAllViews();
        bannerBox.addView(bannerView, new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
        stage.removeView(skyView);
        skyView = new ObservatoryViews.SkyView(this, gameId);
        stage.addView(skyView, 0, new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
        String savedUri = prefs.getString("disc." + gameId, "");
        if (savedUri.isEmpty()) refreshUi();
        else checkLinked(null);
    }

    /** Earlier releases of these apps kept the chosen discs and texture packs in another settings file. They come along once. */
    private void bringDiscs(SharedPreferences before) {
        if (prefs.getBoolean("discs_brought", false)) return;
        SharedPreferences.Editor now = prefs.edit().putBoolean("discs_brought", true);
        for (java.util.Map.Entry<String, ?> one : before.getAll().entrySet()) {
            String key = one.getKey();
            Object value = one.getValue();
            if (prefs.contains(key)) continue;
            if (value instanceof String && (key.equals("game") || key.startsWith("disc.") || key.startsWith("pack."))) now.putString(key, (String) value);
            if (value instanceof Integer && key.startsWith("textureCount.")) now.putInt(key, (Integer) value);
        }
        now.apply();
    }

    /** What tells the games apart: of "Hero Story: Dawn" and "Hero Story: Dusk", "Dawn" and "Dusk". */
    private static String[] shortTitles(String[] all) {
        int same = all[0].length();
        for (String t : all) {
            int k = 0;
            while (k < same && k < t.length() && t.charAt(k) == all[0].charAt(k)) ++k;
            same = k;
        }
        while (same > 0 && all[0].charAt(same - 1) != ' ') --same;
        String[] out = new String[all.length];
        for (int i = 0; i < all.length; ++i) out[i] = same < all[i].length() ? all[i].substring(same) : all[i];
        return out;
    }

    /** Android may end this window while its file window is open: what it was opened for has to be known afterwards. */
    @Override protected void onSaveInstanceState(Bundle state) {
        super.onSaveInstanceState(state);
        state.putParcelable("waitingFor", waitingFor);
        state.putBoolean("waitingIsPack", waitingIsPack);
        state.putBoolean("packIsMovies", packIsMovies);
        state.putBoolean("findAfterAccess", findAfterAccess);
        state.putBoolean("startedGame", startedGame);
    }

    @Override protected void onResume() {
        super.onResume();
        if (startedGame) afterGame(0);
        refreshUi();
        afterAccess();
    }

    /** The game runs in a process of its own and goes on saving for a moment after its window is gone. Until that process is over nothing is said about how
     *  it ended, and no other game starts in it (Nimbus 2.4, LauncherActivity.gameRunning). */
    private boolean gameRunning() {
        List<android.app.ActivityManager.RunningAppProcessInfo> all = getSystemService(android.app.ActivityManager.class).getRunningAppProcesses();
        if (all != null) for (android.app.ActivityManager.RunningAppProcessInfo p : all) if (p.processName.equals(getPackageName() + ":game")) return true;
        return false;
    }

    private void afterGame(int waited) {
        if (isDestroyed() || !startedGame) return;
        if (gameRunning() && waited < 300) {        // half a minute at most
            busy = true;
            footerNote.setText("The game is closing…");
            refreshUi();
            footerNote.postDelayed(() -> afterGame(waited + 1), 100);
            return;
        }
        startedGame = false;
        busy = false;
        String how = howItEnded();
        footerNote.setText(how);
        readEopSettings();                          // the game's menu may have changed them
        mirrorShadersAsync();
        refreshUi();
        if (!how.equals("Game closed."))
            new AlertDialog.Builder(this).setTitle("How the game ended").setMessage(how + "\n\nYour saves are kept.")
                    .setPositiveButton(android.R.string.ok, null).show();
    }

    // ---------------- All files access, as in the Nimbus 2.4 app: asked for once, at the first start. With it a file is read where it lies, every part of a
    // RAR beside it too, and Find My Files can look. Without it single files can still be chosen.
    /** Neither answer is enough alone. Some devices say yes after a fresh install and still refuse: with the access a file can be made at the top of the
     *  storage. Others (Retroid Pocket 5, Android 13) let that file be made without it. */
    private boolean filesAllowed() {
        if (!android.os.Environment.isExternalStorageManager()) return false;
        File top = android.os.Environment.getExternalStorageDirectory();
        if (top == null || !top.isDirectory()) return true;
        File probe = new File(top, ".nimbus-access-probe-" + android.os.Process.myPid());
        try { return probe.createNewFile(); }
        catch (java.io.IOException e) { return false; }
        finally { probe.delete(); }
    }

    private void openAccess() {
        try { startActivity(new Intent(android.provider.Settings.ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION, Uri.parse("package:" + getPackageName()))); }
        catch (Exception e) {
            try { startActivity(new Intent(android.provider.Settings.ACTION_MANAGE_ALL_FILES_ACCESS_PERMISSION)); }
            catch (Exception none) { footerNote.setText("This device has no switch for All files access."); }
        }
    }

    private void askAccess(Runnable before) {
        new AlertDialog.Builder(this).setTitle("Allow access to your files")
                .setMessage("This app can find your own discs and HD packs in Downloads and other folders. Android asks you to allow \"All files access\" once."
                        + " Your files are only read, and nothing is uploaded.")
                .setPositiveButton("Open settings", (d, w) -> { before.run(); openAccess(); })
                .setNegativeButton("Not now", null).show();
    }

    private void firstAccess() {
        if (prefs.getBoolean("allfiles_asked", false) || filesAllowed()) return;
        prefs.edit().putBoolean("allfiles_asked", true).apply();
        askAccess(() -> { });
    }

    /** Back from Android's switch: what waited for it goes on by itself. */
    private void afterAccess() {
        if (waitingFor == null && !findAfterAccess || busy) return;
        final Uri uri = waitingFor;
        final boolean find = findAfterAccess, pack = waitingIsPack;
        waitingFor = null;
        findAfterAccess = false;
        if (!filesAllowed()) {
            footerNote.setText(find ? "Find My Files needs All files access." : "The other parts of this RAR can only be read with All files access.");
            return;
        }
        if (find) findFiles();
        else if (pack) importPackAsync(uri, false);
        else takeDisc(uri);
    }

    // ---------------- Find My Files
    String titleOf(int n) { return gameTitles[n].trim(); }

    void askFind() {
        if (busy) return;
        if (filesAllowed()) findFiles(); else askAccess(() -> findAfterAccess = true);
    }

    /** Is it this very file that is linked? */
    boolean linkedFrom(Importer.Found f) {
        String id = gameIds[f.game].trim();
        if (f.what == Importer.DISC && f.kind == Importer.AS_IS) {
            File at = Importer.readable(this, Uri.parse(prefs.getString("disc." + id, "file:///")));
            return linked(f.game, f.what) && f.file.equals(at);
        }
        return linked(f.game, f.what) && f.file.getPath().equals(prefs.getString("from." + f.what + "." + id, ""));
    }

    boolean linked(int n, int what) {
        String id = gameIds[n].trim();
        if (what == Importer.DISC) return id.equals(prefs.getString("disc_ok." + id, ""));
        String name = prefs.getString((what == Importer.MOVIES ? "movies." : "pack.") + id, "");
        return !name.isEmpty() && new File(what == Importer.MOVIES ? Paths.movies(this) : new File(Paths.work(this), "textures/" + id), name).isDirectory();
    }

    private void findFiles() {
        List<String> known = new ArrayList<>(), drives = new ArrayList<>();
        for (java.util.Map.Entry<String, ?> one : prefs.getAll().entrySet()) {       // the folders files were linked from before
            if (!one.getKey().startsWith("disc.") && !one.getKey().startsWith("last_") || !(one.getValue() instanceof String) || ((String) one.getValue()).isEmpty()) continue;
            File f = Importer.readable(this, Uri.parse((String) one.getValue()));
            if (f != null && f.getParent() != null && !f.getPath().startsWith(getFilesDir().getPath())) known.add(f.getParent());
        }
        for (android.os.storage.StorageVolume v : getSystemService(android.os.storage.StorageManager.class).getStorageVolumes())
            if (!v.isPrimary() && v.getDirectory() != null) drives.add(v.getDirectory().getPath());
        Importer.findReset();
        busy = true;
        findPage = new FindPage(this, stage);
        findPage.searching();
        refreshUi();
        new Thread(() -> {
            List<Importer.Found> all = Importer.find(gameIds, gameDols, gameTitles, known, drives);
            runOnUiThread(() -> {
                busy = false;
                if (isDestroyed() || findPage == null) return;
                refreshUi();
                findPage.show(all);
            });
        }, "tnrp-find").start();
    }

    void closeFind() {
        if (findPage == null) return;
        findPage.close();
        findPage = null;
        refreshUi();
        findBtn.requestFocus();
    }

    /** Takes in what was found, one after the other. */
    boolean busy() { return busy; }

    void takeFound(List<Importer.Found> wanted) {
        final int before = game;
        inBackground("Taking in what was found…", true, () -> {
            int good = 0;
            List<String> bad = new ArrayList<>();
            for (Importer.Found f : wanted) {
                final String id = gameIds[f.game].trim(), title = gameTitles[f.game].trim();
                runOnUiThread(() -> { if (findPage != null) findPage.working(f, title); });
                try {
                    Uri uri = Uri.fromFile(f.file);
                    share = f.kind == Importer.AS_IS ? 0 : -1;
                    if (f.what == Importer.DISC) try (Importer.Source s = Importer.open(this, uri)) {
                        if (f.kind != Importer.AS_IS) unpack(s, f.game);
                        else link(Importer.game(s, gameIds, gameDols), uri);
                    }
                    else if (f.what == Importer.TEXTURES) takeTextures(uri, f.kind == Importer.IN_FOLDER, id);
                    else takeMovies(uri, f.kind == Importer.IN_FOLDER, id);
                    if (f.what != Importer.DISC || f.kind != Importer.AS_IS) prefs.edit().putString("from." + f.what + "." + id, f.file.getPath()).apply();
                    ++good;
                } catch (Importer.Refused | TexturePack.Invalid e) {
                    bad.add(f.file.getName() + ": " + e.getMessage());
                    if ("Stopped.".equals(e.getMessage())) break;
                } catch (java.io.IOException e) {
                    android.util.Log.w("tnrp", f.file + ": " + e);
                    bad.add(f.file.getName() + ": it can't be read, or there isn't enough free space.");
                }
            }
            final String note = good + " of " + wanted.size() + " linked." + (bad.isEmpty() ? "" : " " + String.join(" ", bad));
            done(note, () -> {
                showGame(wanted.size() == 1 ? wanted.get(0).game : before);
                footerNote.setText(note);
                if (findPage != null) findPage.over(note);
            });
        });
    }

    @Override public void onBackPressed() {
        if (findPage == null) { super.onBackPressed(); return; }
        if (importing) Importer.cancel();
        else if (busy) Importer.findStop();         // what was found so far stays
        else closeFind();
    }

    private void refreshUi() {
        boolean coreOk = Paths.core(this, gameId).isFile();
        boolean discOk = !prefs.getString("disc." + gameId, "").isEmpty()
                && gameId.equals(prefs.getString("disc_ok." + gameId, ""));
        discStatus.setText(discOk ? "✓  Disc: " + gameId + " checked" : "•  Disc: none yet");
        discStatus.setTextColor(discOk ? ObservatoryViews.MINT : ObservatoryViews.GOLD_BRIGHT);
        coreStatus.setText(coreOk
                ? "✓  Core & Stack: lib" + gameId + ".so  ·  Kami " + kamiVersion + "  ·  EoP " + eopVersion
                : "✗  Bundled arm64 core missing");
        coreStatus.setTextColor(coreOk ? ObservatoryViews.MINT : ObservatoryViews.CORAL);

        int textures = linkedPack() == null ? 0 : prefs.getInt("textureCount." + gameId, 0);
        int movies = linkedMovies() == null ? 0 : prefs.getInt("movieCount." + gameId, 0);
        packStatus.setText(textures + movies == 0 ? "•  HD packs: none"
                : "✓  HD: " + (textures > 0 ? textures + " textures" : "") + (textures > 0 && movies > 0 ? ", " : "") + (movies > 0 ? movies + " movies" : ""));
        packStatus.setTextColor(textures + movies > 0 ? ObservatoryViews.MINT : ObservatoryViews.SUB);

        for (int i = 0; i < gameBtns.length; ++i) {
            stylePill(gameBtns[i], i == game);
            gameBtns[i].setEnabled(!busy);
        }
        boolean ready = !busy && coreOk && discOk;
        playBtn.setEnabled(ready);
        playBtn.setAlpha(ready ? 1.0f : 0.45f);
        local2Btn.setEnabled(ready);
        local2Btn.setAlpha(ready ? 1.0f : 0.45f);
        lanHostBtn.setEnabled(ready);
        lanHostBtn.setAlpha(ready ? 1.0f : 0.45f);
        lanJoinBtn.setEnabled(ready);
        lanJoinBtn.setAlpha(ready ? 1.0f : 0.45f);
        chooseDiscBtn.setEnabled(!busy || importing);
        chooseDiscBtn.setText(importing ? "Stop" : "Choose Disc…");
        findBtn.setEnabled(!busy);
        packBtn.setEnabled(!busy);

        for (int i = 0; i < 6; ++i) stylePill(scaleBtns[i], internalScale == i + 1);
        String button = padMenu;
        for (String[] m : PAD_MENUS) if (m[0].equals(padMenu)) button = m[1];
        menuBtn.setText("Menu button: " + button);
        vsyncBtn.setText(vsyncOn ? "VSync: On" : "VSync: Off");
        stylePill(vsyncBtn, vsyncOn);
        hudBtn.setText(hudOn ? "Perf HUD: On" : "Perf HUD: Off");
        stylePill(hudBtn, hudOn);
    }

    private Uri initialPickerUri(int code) {
        final boolean disc = code == PICK_DISC;
        String key = disc ? "last_rom_uri" : "last_pack_uri";
        String saved = prefs.getString(key, "");
        if (!saved.isEmpty()) return Uri.parse(saved);
        String docId = disc ? "primary:Roms/gc" : "primary:Download";
        return DocumentsContract.buildDocumentUri("com.android.externalstorage.documents", docId);
    }

    private void pickDocument(int code) {
        Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT);
        i.addCategory(Intent.CATEGORY_OPENABLE);
        i.setType("*/*");
        i.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION | Intent.FLAG_GRANT_PERSISTABLE_URI_PERMISSION);
        if (Build.VERSION.SDK_INT >= 26) {
            i.putExtra(DocumentsContract.EXTRA_INITIAL_URI, initialPickerUri(code));
        }
        startActivityForResult(i, code);
    }

    private void pickDirectory(int code) {
        Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE);
        i.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION | Intent.FLAG_GRANT_PERSISTABLE_URI_PERMISSION);
        if (Build.VERSION.SDK_INT >= 26) {
            i.putExtra(DocumentsContract.EXTRA_INITIAL_URI, initialPickerUri(code));
        }
        startActivityForResult(i, code);
    }

    @Override protected void onActivityResult(int req, int res, Intent data) {
        if (res != RESULT_OK || data == null || data.getData() == null) return;
        Uri uri = data.getData();
        if (req == PICK_DISC) takeDisc(uri);
        else if (req == PICK_SAVES_OUT || req == PICK_SAVES_IN) moveSaves(uri, req == PICK_SAVES_OUT);
        else if (req == PICK_SHADERS_OUT) exportShaders(uri);
        else if (req == PICK_PACK) {
            prefs.edit().putString("last_pack_uri", uri.toString()).apply();
            importPackAsync(uri, false);
        } else if (req == PICK_TREE) {
            prefs.edit().putString("last_pack_uri", uri.toString()).apply();
            importPackAsync(uri, true);
        }
    }

    // ---------------- discs. All of them are checked by the native import, on a thread of their own.
    private interface Work { void run() throws Exception; }
    private int turn;
    private volatile int share = -1;                // how much of a ZIP of textures is in, in percent; -1: the native import counts
    int percent() { return share >= 0 ? share : Importer.percent(); }

    /** Runs work in the background. Its failure is shown in words; nothing that was linked before is lost by it. */
    private void inBackground(String doing, boolean withProgress, Work work) {
        final int mine = ++turn;                    // when this one is over, the next may already run
        busy = true;
        importing = withProgress;
        footerNote.setText(doing);
        refreshUi();
        final boolean[] over = {false};
        if (withProgress) getWindow().addFlags(android.view.WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        else getWindow().clearFlags(android.view.WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        if (withProgress) {
            footerNote.postDelayed(new Runnable() {
                @Override public void run() {
                    if (over[0] || isDestroyed() || mine != turn) return;
                    footerNote.setText(doing + "  " + percent() + "%");
                    footerNote.postDelayed(this, 250);
                }
            }, 250);
        }
        new Thread(() -> {
            String why = null;
            boolean access = false;
            try { work.run(); }
            catch (Importer.NeedsAccess e) {
                access = !filesAllowed();
                why = access ? "" : "Only this one part can be read where it is. Copy all parts of the RAR into one folder of this device.";
                if (!access) waitingFor = null;
            }
            catch (Importer.Refused | TexturePack.Invalid e) { why = e.getMessage(); }
            catch (Exception | LinkageError e) {
                android.util.Log.w("tnrp", doing + ": " + e);
                why = "That didn't work. Is there enough free space, and is the file still there?";
            }
            final String message = why;
            final boolean open = access;
            runOnUiThread(() -> {
                over[0] = true;
                if (isDestroyed() || mine != turn) return;
                busy = importing = false;
                getWindow().clearFlags(android.view.WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
                if (message != null) footerNote.setText(message);
                refreshUi();
                if (open) openAccess();         // Android's own switch; then it goes on by itself (afterAccess)
            });
        }, "tnrp-import").start();
    }

    private void done(String message, Runnable more) {
        runOnUiThread(() -> {
            if (isDestroyed()) return;
            busy = importing = false;
            footerNote.setText(message);
            if (more != null) more.run();
            refreshUi();
        });
    }

    private void link(int n, Uri uri) {
        String id = gameIds[n].trim();
        prefs.edit().putString("disc." + id, uri.toString()).putString("disc_ok." + id, id).apply();
        File unpacked = new File(Paths.discs(this), id + ".iso");
        if (unpacked.isFile() && !Uri.fromFile(unpacked).equals(uri)) unpacked.delete();        // nobody needs it any more
    }

    /** Unpacks a disc into this app's own folder. */
    private int unpack(Importer.Source s, int prefer) throws java.io.IOException {
        File incoming = Paths.dir(new File(Paths.discs(this), "incoming"));
        try {
            int n = Importer.disc(s, gameIds, gameDols, prefer, incoming);
            File at = new File(Paths.discs(this), gameIds[n].trim() + ".iso");
            java.nio.file.Files.move(new File(incoming, at.getName()).toPath(), at.toPath(), java.nio.file.StandardCopyOption.REPLACE_EXISTING);
            link(n, Uri.fromFile(at));
            return n;
        } finally {
            Importer.wipe(incoming);
        }
    }

    private void takeDisc(Uri uri) {
        final int wanted = game;
        inBackground("Taking in the disc…", true, () -> {
            int n;
            share = -1;
            try (Importer.Source s = Importer.open(this, uri)) {
                if (Importer.kind(s) == Importer.PLAIN) {
                    n = Importer.game(s, gameIds, gameDols);
                    Uri keep = uri;
                    try { getContentResolver().takePersistableUriPermission(uri, Intent.FLAG_GRANT_READ_URI_PERMISSION); }
                    catch (SecurityException e) {
                        File file = Importer.readable(this, uri);
                        if (file == null) throw new Importer.Refused("Android won't let this app keep using that file. Choose it from the device's own storage.");
                        keep = Uri.fromFile(file);
                    }
                    link(n, keep);
                } else n = unpack(s, wanted);
            } catch (Importer.NeedsAccess e) { waitingFor = uri; waitingIsPack = false; throw e; }
            File file = Importer.readable(this, uri);
            prefs.edit().putString("last_rom_uri", uri.toString()).putString("from." + Importer.DISC + "." + gameIds[n].trim(), file == null ? "" : file.getPath()).apply();
            done("", () -> { showGame(n); footerNote.setText("Disc checked: " + gameTitle + "."); playBtn.requestFocus(); });
        });
    }

    /** Is the linked disc still there and right? then: what to do when it is. */
    private void checkLinked(Runnable then) {
        final int n = game;
        final String id = gameId, uri = prefs.getString("disc." + id, "");
        if (uri.isEmpty()) { refreshUi(); return; }
        inBackground("Checking the disc…", false, () -> {
            try (Importer.Source s = Importer.open(this, Uri.parse(uri))) {
                if (!gameIds[Importer.game(s, gameIds, gameDols)].trim().equals(id)) throw new Importer.Refused("The linked disc is of another game.");
            } catch (Exception e) {
                prefs.edit().remove("disc_ok." + id).apply();       // it stays chosen, for when the card or drive is back
                throw e;
            }
            prefs.edit().putString("disc_ok." + id, id).apply();
            done("", () -> { if (then != null && n == game && hasWindowFocus()) then.run(); });
        });
    }

    private File packParent() {
        return Paths.dir(new File(Paths.work(this), "textures/" + gameId));
    }

    private File linkedPack() {
        String name = prefs.getString("pack." + gameId, "");
        if (name.isEmpty()) return null;
        File f = new File(packParent(), name);
        return f.isDirectory() ? f : null;
    }

    private File linkedMovies() {
        String name = prefs.getString("movies." + gameId, "");
        File f = new File(Paths.movies(this), name);
        return !name.isEmpty() && f.isDirectory() ? f : null;
    }

    private void choosePack() {
        List<CharSequence> items = new ArrayList<>(java.util.Arrays.asList("HD textures: ZIP, 7z or RAR", "HD textures: folder", "HD movies: ZIP, 7z or RAR", "HD movies: folder"));
        final boolean textures = linkedPack() != null, movies = linkedMovies() != null;
        if (textures) items.add("Remove the HD textures");
        if (movies) items.add("Remove the HD movies");
        new AlertDialog.Builder(this).setTitle("HD packs for " + gameTitle)
                .setItems(items.toArray(new CharSequence[0]), (d, which) -> {
                    packIsMovies = which == 2 || which == 3;
                    if (which == 0 || which == 2) pickDocument(PICK_PACK);
                    else if (which == 1 || which == 3) pickDirectory(PICK_TREE);
                    else removePack(which == 5 || !textures);
                })
                .setNegativeButton(android.R.string.cancel, null).show();
    }

    private void removePack(boolean movies) {
        final String id = gameId;
        final File prev = movies ? linkedMovies() : linkedPack();
        if (prev == null) return;
        new AlertDialog.Builder(this).setTitle(movies ? "Remove the HD movies?" : "Remove the HD textures?")
                .setMessage("The pack you chose and your saves stay as they are.")
                .setNegativeButton(android.R.string.cancel, null)
                .setPositiveButton("Remove", (d, w) -> inBackground("Removing…", false, () -> {
                    if (!prefs.edit().remove((movies ? "movies." : "pack.") + id).remove((movies ? "movieCount." : "textureCount.") + id).commit()) throw new java.io.IOException();
                    if (movies) Importer.wipe(prev); else TexturePack.discard(prev);
                    done("The game's own " + (movies ? "movies" : "textures") + " again.", null);
                })).show();
    }

    /** tree: the pack is a folder. */
    private void importPackAsync(Uri uri, boolean tree) {
        final boolean movies = packIsMovies;
        final String id = gameId, title = gameTitle;
        inBackground(movies ? "Taking in the HD movies…" : "Taking in the HD textures…", !tree, () -> {
            int n;
            try { n = movies ? takeMovies(uri, tree, id) : takeTextures(uri, tree, id); }
            catch (Importer.NeedsAccess e) { waitingFor = uri; waitingIsPack = true; throw e; }
            File file = Importer.readable(this, uri);
            prefs.edit().putString("from." + (movies ? Importer.MOVIES : Importer.TEXTURES) + "." + id, file == null ? "" : file.getPath()).apply();
            done(n + (movies ? " HD movies for " : " HD textures for ") + title + ".", null);
        });
    }

    /** Takes in a pack of textures, from an archive or a folder. The one from before stays until this one is linked. */
    private int takeTextures(Uri uri, boolean tree, String id) throws java.io.IOException {
        share = 0;
        final File parent = Paths.dir(new File(Paths.work(this), "textures/" + id)), prev = new File(parent, prefs.getString("pack." + id, "-"));
        File unpacked = null;
        try (TexturePack pack = new TexturePack(parent, id, PackDocuments::gameId, count ->
                runOnUiThread(() -> { if (!isDestroyed()) footerNote.setText("Taking in the HD textures… " + count); }))) {
            if (tree && "file".equals(uri.getScheme())) PackDocuments.readFolder(new File(uri.getPath()), "", pack);
            else if (tree) PackDocuments.readTree(getContentResolver(), uri, pack);
            else try (Importer.Source s = Importer.open(this, uri)) {
                int kind = Importer.kind(s);
                if (kind == Importer.ZIP) PackDocuments.readZip(getContentResolver(), uri, pack, getCacheDir(), part -> share = part);
                else if (kind == Importer.SEVEN || kind == Importer.RAR) {
                    share = -1;                     // the import itself counts
                    unpacked = new File(Paths.work(this), "incoming-pack");
                    Importer.wipe(unpacked);
                    PackDocuments.readFolder(Importer.pack(s, Paths.dir(unpacked)), "", pack);
                } else throw new Importer.Refused("This isn't a ZIP, 7z or RAR.");
            }
            File root = pack.checkedDirectory();
            if (!prefs.edit().putString("pack." + id, root.getName()).putInt("textureCount." + id, pack.count()).commit()) throw new java.io.IOException();
            pack.keep();
            TexturePack.discard(prev);
            return pack.count();
        } catch (java.util.zip.ZipException e) {
            throw new Importer.Refused("The ZIP is damaged. Download the pack again.");
        } finally {
            if (unpacked != null) Importer.wipe(unpacked);
        }
    }

    private int takeMovies(Uri uri, boolean tree, String id) throws java.io.IOException {
        share = -1;
        final String before = prefs.getString("movies." + id, "");
        File incoming = new File(Paths.movies(this), "incoming");
        Importer.wipe(incoming);
        Paths.dir(incoming);
        try {
            File root = incoming;
            if (tree && "file".equals(uri.getScheme())) MoviePack.copyFolder(new File(uri.getPath()), incoming, 0);
            else if (tree) MoviePack.copyTree(getContentResolver(), uri, incoming);
            else try (Importer.Source s = Importer.open(this, uri)) { root = Importer.pack(s, incoming); }
            int[] count = {0};
            root = MoviePack.check(root, id, count);
            File at = new File(Paths.movies(this), id + "-" + System.currentTimeMillis());
            if (!root.renameTo(at)) throw new java.io.IOException();
            if (!prefs.edit().putString("movies." + id, at.getName()).putInt("movieCount." + id, count[0]).commit()) throw new java.io.IOException();
            if (!before.isEmpty()) Importer.wipe(new File(Paths.movies(this), before));
            return count[0];
        } finally {
            Importer.wipe(incoming);
        }
    }

    // ---------------- saves & shaders
    private void mirrorShadersAsync() {
        new Thread(() -> SaveFiles.mirrorShaders(this), "tnrp-shader-mirror").start();
    }

    private void chooseSaves() {
        if (busy) return;
        String heading = gameIds.length > 1 ? "Saves & Shaders" : "Saves & Shaders · " + gameTitle;
        new AlertDialog.Builder(this).setTitle(heading)
                .setItems(new CharSequence[]{
                        "Copy saves of " + gameTitle + " to a folder…",
                        "Bring saves of " + gameTitle + " in from a folder…",
                        "Export captured shaders…"
                }, (d, which) -> pickDirectory(which == 0 ? PICK_SAVES_OUT : which == 1 ? PICK_SAVES_IN : PICK_SHADERS_OUT))
                .setNegativeButton(android.R.string.cancel, null).show();
    }

    private void exportShaders(Uri tree) {
        final String label = gameIds.length > 1 ? getString(R.string.app_name) : gameTitle;
        inBackground("Exporting captured shaders…", false, () -> {
            SaveFiles.ShaderExport r = SaveFiles.copyShadersOut(this, tree, label);
            done("Exported " + r.count + (r.count == 1 ? " shader" : " shaders") + " to \"" + r.folder + "\" (" + ShaderSeed.NAME + ").", null);
        });
    }

    private void moveSaves(Uri tree, boolean out) {
        final String id = gameId, title = gameTitle;
        if (out) {
            inBackground("Copying the saves…", false, () -> done("Your saves are in the folder \"" + SaveFiles.copyOut(this, tree, id, title) + "\".", null));
            return;
        }
        new AlertDialog.Builder(this).setTitle("Bring these saves in?")
                .setMessage("They take the place of the saves of " + title + " in this app. The ones here now are kept too.")
                .setNegativeButton(android.R.string.cancel, null)
                .setPositiveButton("Bring in", (d, w) -> inBackground("Bringing the saves in…", false, () -> {
                    int n = SaveFiles.bringIn(this, tree, id);
                    done(n + (n == 1 ? " memory card" : " memory cards") + " brought in for " + title + ".", null);
                })).show();
    }

    private void about() {
        new AlertDialog.Builder(this).setTitle("Controls & About")
                .setMessage("CONTROLLER\nBack + Start opens the menu in the game: picture, sound, buttons, cheats and save states. Another button for it can be chosen here."
                        + " The buttons themselves can be changed in that menu.\n\nTOUCH\nThe buttons on the screen go away while a controller is used.\n\n"
                        + "LAN\nBoth players need the same version of this program and the same disc. PC and phone can play together.\n\n"
                        + "ABOUT\nA native recompilation by The Nimbus Recompilation Project. It runs on Kami-No-Shinden " + kamiVersion + " and Eye of Providence " + eopVersion
                        + ". No game data is included. Free software under the GNU GPL, version 3. It contains UnRAR by Alexander Roshal, zstd by Meta Platforms, the LZMA SDK by Igor Pavlov,"
                        + " bzip2 by Julian Seward and SDL by Sam Lantinga.")
                .setPositiveButton(android.R.string.ok, null).show();
    }

    // Eye of Providence keeps its settings in two files of its own. They hold here too: a change made in the game's menu shows
    // in this window, and a button of this window changes that line only.
    private List<String> eopLines(String name) {
        List<String> lines = new ArrayList<>();
        File ini = new File(Paths.eopUserDir(this), name);
        if (!ini.isFile()) return lines;
        try {
            for (String ln : new String(java.nio.file.Files.readAllBytes(ini.toPath()), StandardCharsets.UTF_8).split("\r?\n"))
                if (!ln.trim().isEmpty()) lines.add(ln.trim());
        } catch (Exception ignored) { }
        return lines;
    }

    private void readEopSettings() {
        boolean known = false;
        for (String ln : eopLines("settings.ini")) {
            if (ln.startsWith("scale=")) {
                known = true;
                try { internalScale = Integer.parseInt(ln.substring(6).trim()); } catch (NumberFormatException ignored) { }
            } else if (ln.startsWith("vsync=")) vsyncOn = !ln.endsWith("=0");
            else if (ln.startsWith("padkey:menu=")) padMenu = ln.substring(12).trim();
        }
        internalScale = Math.max(1, Math.min(6, internalScale));
        if (!known) writeEopSetting("scale", internalScale);
        List<String> perf = eopLines("performance.ini");
        boolean any = false;
        hudOn = false;
        for (String ln : perf) for (String row : HUD_ROWS) if (ln.startsWith(row + "=")) { any = true; hudOn |= !ln.endsWith("=0"); }
        if (!any) { hudOn = true; writeHud(); }
    }

    private static final String[] HUD_ROWS = {"fps", "speed", "maximum", "load", "frametime", "vi", "resolution"};

    private void writeEopFile(String name, List<String> lines) {
        File at = new File(Paths.eopUserDir(this), name), part = new File(at.getPath() + ".part");
        try (OutputStream out = new FileOutputStream(part)) {
            out.write((String.join("\n", lines) + "\n").getBytes(StandardCharsets.UTF_8));
        } catch (java.io.IOException e) {
            part.delete();
            if (footerNote != null) footerNote.setText("The setting can't be saved. Is the storage full?");
            return;
        }
        if (!part.renameTo(at) && footerNote != null) footerNote.setText("The setting can't be saved.");
    }

    private void writeEopSetting(String key, Object value) {
        List<String> kept = new ArrayList<>();
        for (String ln : eopLines("settings.ini")) if (!ln.startsWith(key + "=")) kept.add(ln);
        kept.add(key + "=" + value);
        writeEopFile("settings.ini", kept);
    }

    /** The rows of the performance display. Its size and corner, chosen in the game's menu, stay. */
    private void writeHud() {
        List<String> rows = new ArrayList<>();
        for (String ln : eopLines("performance.ini")) if (!java.util.Arrays.asList(HUD_ROWS).contains(ln.split("=")[0])) rows.add(ln);
        for (String row : HUD_ROWS) rows.add(row + "=" + (hudOn ? 1 : 0));
        writeEopFile("performance.ini", rows);
    }

    private void startGame(boolean local2, String lanMode) {
        if (busy) return;
        String uriStr = prefs.getString("disc." + gameId, "");
        if (uriStr.isEmpty()) return;
        String ip = hostIpField.getText().toString().trim();
        prefs.edit().putString("lan_ip", ip).apply();
        if ("join".equals(lanMode) && !ip.isEmpty() && !Patterns.IP_ADDRESS.matcher(ip).matches()) {
            footerNote.setText("Enter a valid IPv4 host address or leave blank for auto-discovery.");
            return;
        }
        Intent intent = new Intent(this, GameActivity.class);
        intent.putExtra("game", gameId);
        intent.putExtra("title", gameTitle);
        intent.putExtra("rels", getResources().getStringArray(R.array.game_rels)[game]);
        intent.putExtra("idle", getResources().getStringArray(R.array.game_idles)[game]);
        intent.putExtra("fps", getResources().getIntArray(R.array.game_fps)[game]);
        try {
            String[] seeds = getResources().getStringArray(R.array.game_shader_seeds);
            if (game < seeds.length && seeds[game] != null && !seeds[game].isEmpty()) intent.putExtra("shaderSeed", seeds[game]);
        } catch (Exception ignored) { }
        intent.putExtra("disc", uriStr);
        intent.putExtra("local2", local2);
        File pack = linkedPack();
        if (pack != null) intent.putExtra("texturePack", pack.getPath());
        if (linkedMovies() != null) intent.putExtra("moviePack", linkedMovies().getPath());
        if (lanMode != null) {
            intent.putExtra("lan", lanMode);
            if ("join".equals(lanMode)) intent.putExtra("hostAddress", ip.isEmpty() ? "auto" : ip);
        }
        checkLinked(() -> {
            Paths.log(this).delete();
            footerNote.setText("host".equals(lanMode) ? "Waiting for a player to choose JOIN ON LAN. You are player 1."
                    : "join".equals(lanMode) ? "Looking for the host. You are player 2." : "");
            startedGame = true;
            startActivity(intent);
        });
    }

    /** How the last game ended, from its log: why a LAN game is over, a crash, a stop with a reason, or "Game closed.". */
    private String howItEnded() {
        try (RandomAccessFile log = new RandomAccessFile(Paths.log(this), "r")) {
            long size = log.length();
            byte[] tail = new byte[(int) Math.min(size, 65536)];
            log.seek(size - tail.length);
            log.readFully(tail);
            String[] lines = new String(tail, StandardCharsets.UTF_8).split("\\r?\\n");
            String prefix = "kami-gc: LAN: ";
            for (int i = lines.length - 1; i >= 0; --i) {
                if (!lines[i].startsWith(prefix)) continue;
                String status = lines[i].substring(prefix.length());
                if (status.startsWith("in step at ") || status.startsWith("in session with ") || status.startsWith("joining ")
                        || status.startsWith("looking for ") || status.startsWith("hosting ") || status.contains(" joined; sending ")) break;
                return status;
            }
            for (int i = lines.length - 1; i >= 0; --i) {
                String l = lines[i];
                if (l.startsWith("crash: ")) return "The game crashed: " + l.substring(7);
                if (l.startsWith("kami-gc: stopped after")) return "Game closed.";
                if (i == lines.length - 1) {        // it never got to its own end: was it Android?
                    String android = endedByAndroid();
                    if (android != null) return android;
                }
                if (l.startsWith("kami-gc: ") && !l.contains("JAudio") && !l.contains("EFB peeks")) return "The game stopped: " + l.substring(9);
            }
        } catch (Exception ignored) { }
        return "Game closed.";
    }

    /** Why Android ended the game's process, or null when it ended by itself. */
    private String endedByAndroid() {
        for (android.app.ApplicationExitInfo e : getSystemService(android.app.ActivityManager.class).getHistoricalProcessExitReasons(getPackageName(), 0, 4)) {
            if (!e.getProcessName().endsWith(":game")) continue;
            switch (e.getReason()) {
                case android.app.ApplicationExitInfo.REASON_LOW_MEMORY: return "Android closed the game: the device ran out of memory. A lower resolution or no HD textures needs less.";
                case android.app.ApplicationExitInfo.REASON_CRASH: case android.app.ApplicationExitInfo.REASON_CRASH_NATIVE: return "The game crashed.";
                case android.app.ApplicationExitInfo.REASON_ANR: return "The game no longer answered, and Android closed it.";
                case android.app.ApplicationExitInfo.REASON_SIGNALED: return "The game was ended from outside (signal " + e.getStatus() + ").";
                case android.app.ApplicationExitInfo.REASON_USER_REQUESTED: return "Game closed.";
                default: return null;
            }
        }
        return null;
    }

    // ---------------- UI factory helpers
    int dp(float v) {
        return Math.round(TypedValue.applyDimension(TypedValue.COMPLEX_UNIT_DIP, v, getResources().getDisplayMetrics()));
    }

    LinearLayout glassCard() {
        LinearLayout box = new LinearLayout(this);
        box.setOrientation(LinearLayout.VERTICAL);
        int p = dp(16);
        box.setPadding(p, dp(14), p, dp(14));
        GradientDrawable bg = new GradientDrawable(GradientDrawable.Orientation.TOP_BOTTOM,
                new int[]{0xE00D142E, 0xEC080D1F});
        bg.setCornerRadius(dp(16));
        bg.setStroke(dp(1.2f), 0x66D6B262);
        box.setBackground(bg);
        return box;
    }

    LinearLayout row(int gapPx) {
        LinearLayout r = new LinearLayout(this);
        r.setOrientation(LinearLayout.HORIZONTAL);
        r.setDividerPadding(0);
        if (gapPx > 0) {
            GradientDrawable div = new GradientDrawable();
            div.setSize(gapPx, 1);
            r.setDividerDrawable(div);
            r.setShowDividers(LinearLayout.SHOW_DIVIDER_MIDDLE);
        }
        return r;
    }

    LinearLayout.LayoutParams weighted() {
        return new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
    }

    TextView label(String txt, float sp, int color, boolean bold) {
        TextView t = new TextView(this);
        t.setText(txt);
        t.setTextSize(TypedValue.COMPLEX_UNIT_SP, sp);
        t.setTextColor(color);
        t.setTypeface(Typeface.create("sans-serif", bold ? Typeface.BOLD : Typeface.NORMAL));
        return t;
    }

    Button actionButton(String txt, boolean goldPrimary, View.OnClickListener cb) {
        Button b = new Button(this);
        b.setText(txt);
        b.setAllCaps(false);
        b.setTypeface(Typeface.create("sans-serif-medium", Typeface.BOLD));
        b.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13.5f);
        b.setTextColor(goldPrimary ? 0xFF0A0E1C : ObservatoryViews.IVORY);
        b.setFocusable(true);
        b.setPadding(dp(12), dp(8), dp(12), dp(8));

        GradientDrawable normal = new GradientDrawable(GradientDrawable.Orientation.TOP_BOTTOM,
                goldPrimary ? new int[]{0xFFF2D68A, 0xFFD2A84E} : new int[]{0xFF17224A, 0xFF101836});
        normal.setCornerRadius(dp(11));
        normal.setStroke(dp(1.2f), goldPrimary ? 0xFFFFE7A3 : 0x66D6B262);

        GradientDrawable focused = new GradientDrawable(GradientDrawable.Orientation.TOP_BOTTOM,
                goldPrimary ? new int[]{0xFFFFE7A3, 0xFFE2BA62} : new int[]{0xFF22336B, 0xFF18244F});
        focused.setCornerRadius(dp(11));
        focused.setStroke(dp(2f), ObservatoryViews.MINT);

        StateListDrawable states = new StateListDrawable();
        states.addState(new int[]{android.R.attr.state_focused}, focused);
        states.addState(new int[]{android.R.attr.state_pressed}, focused);
        states.addState(new int[]{}, normal);
        b.setBackground(states);
        b.setOnClickListener(cb);
        return b;
    }

    Button pillButton(String txt, View.OnClickListener cb) {
        Button b = new Button(this);
        b.setText(txt);
        b.setAllCaps(false);
        b.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
        b.setFocusable(true);
        b.setPadding(dp(8), dp(6), dp(8), dp(6));
        b.setMinimumHeight(dp(34));
        b.setMinHeight(dp(34));
        b.setOnClickListener(cb);
        stylePill(b, false);
        return b;
    }

    private void stylePill(Button b, boolean active) {
        if (b == null) return;
        b.setTextColor(active ? 0xFF071318 : ObservatoryViews.IVORY);
        b.setTypeface(Typeface.create("sans-serif", active ? Typeface.BOLD : Typeface.NORMAL));
        GradientDrawable normal = new GradientDrawable(GradientDrawable.Orientation.TOP_BOTTOM,
                active ? new int[]{0xFF6AE8B4, 0xFF3AB887} : new int[]{0xFF131D3F, 0xFF0D1530});
        normal.setCornerRadius(dp(9));
        normal.setStroke(dp(1f), active ? 0xFF98F7CE : 0x449AA8C7);

        GradientDrawable focused = new GradientDrawable(GradientDrawable.Orientation.TOP_BOTTOM,
                active ? new int[]{0xFF88F5C8, 0xFF4AC997} : new int[]{0xFF1E2D5E, 0xFF152046});
        focused.setCornerRadius(dp(9));
        focused.setStroke(dp(2f), ObservatoryViews.GOLD_BRIGHT);

        StateListDrawable states = new StateListDrawable();
        states.addState(new int[]{android.R.attr.state_focused}, focused);
        states.addState(new int[]{android.R.attr.state_pressed}, focused);
        states.addState(new int[]{}, normal);
        b.setBackground(states);
    }
}
