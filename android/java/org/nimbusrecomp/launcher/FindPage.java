// SPDX-License-Identifier: GPL-3.0-only
package org.nimbusrecomp.launcher;

import android.text.TextUtils;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.Button;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.ScrollView;
import android.widget.TextView;

import java.util.ArrayList;
import java.util.Collections;
import java.util.List;
import java.util.Locale;

/** FIND MY FILES, the page of the Nimbus 2.4 launcher: the search with its bar, what it found, and taking in one of it or all that is new. */
final class FindPage {
    private final LauncherActivity a;
    private final FrameLayout stage;
    private final View behind;                      // the launcher itself: out of the way, also for a controller
    private final LinearLayout card, list, buttons;
    private final TextView head, note;
    private final ProgressBar bar;
    private List<Importer.Found> all = new ArrayList<>();
    private boolean closed;

    FindPage(LauncherActivity a, FrameLayout stage) {
        this.a = a;
        this.stage = stage;
        behind = stage.getChildAt(stage.getChildCount() - 1);
        behind.setVisibility(View.GONE);
        card = a.glassCard();
        head = a.label("FIND MY FILES", 18, ObservatoryViews.GOLD_BRIGHT, true);
        card.addView(head);
        note = a.label("", 12.5f, ObservatoryViews.SUB, false);
        note.setPadding(0, a.dp(4), 0, a.dp(8));
        note.setMaxLines(3);
        note.setEllipsize(TextUtils.TruncateAt.END);
        card.addView(note);
        bar = new ProgressBar(a, null, android.R.attr.progressBarStyleHorizontal);
        bar.setMax(100);
        bar.setProgressTintList(android.content.res.ColorStateList.valueOf(ObservatoryViews.MINT));
        card.addView(bar, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, a.dp(10)));
        ScrollView scroll = new ScrollView(a);
        list = new LinearLayout(a);
        list.setOrientation(LinearLayout.VERTICAL);
        scroll.addView(list);
        card.addView(scroll, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f));
        buttons = a.row(a.dp(8));
        buttons.setPadding(0, a.dp(10), 0, 0);
        card.addView(buttons);
        FrameLayout.LayoutParams at = new FrameLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT);
        at.setMargins(a.dp(20), a.dp(16), a.dp(20), a.dp(16));
        stage.addView(card, at);
    }

    void close() {
        closed = true;
        stage.removeView(card);
        behind.setVisibility(View.VISIBLE);
    }

    private Button button(String text, boolean gold, Runnable what) {
        Button b = a.actionButton(text, gold, v -> what.run());
        buttons.addView(b, a.weighted());
        return b;
    }

    private void follow(boolean search) {
        bar.setVisibility(View.VISIBLE);
        bar.post(new Runnable() {
            @Override public void run() {
                if (closed || bar.getVisibility() != View.VISIBLE) return;
                bar.setProgress(search ? Importer.findPercent() : a.percent());
                if (search) {
                    int n = Importer.findCount();
                    note.setText("Looking in " + Importer.findNote() + (n > 0 ? "\n" + n + " found so far" : ""));
                }
                bar.postDelayed(this, 150);
            }
        });
    }

    void searching() {
        follow(true);
        button("Stop and show what was found", false, Importer::findStop).requestFocus();
    }

    void show(List<Importer.Found> found) {
        all = found;
        fill(found.isEmpty() ? "Nothing found: no disc and no HD pack of this program in your files." : null);
    }

    private boolean wanted(Importer.Found f) { return f.best && !a.linked(f.game, f.what); }

    private void fill(String say) {
        bar.setVisibility(View.GONE);
        list.removeAllViews();
        buttons.removeAllViews();
        List<Importer.Found> fresh = new ArrayList<>();
        for (Importer.Found f : all) if (wanted(f)) fresh.add(f);
        note.setText(say != null ? say : all.size() + " found, " + fresh.size() + " new. Choose one, or take in everything new.");
        View first = null;
        for (Importer.Found f : all) {
            String kind = f.what == Importer.DISC ? "Disc" : f.what == Importer.TEXTURES ? "HD textures" : "HD movies";
            String how = f.kind == Importer.AS_IS ? "used where it lies" : f.kind == Importer.IN_FOLDER ? "folder" : "is unpacked";
            String tag = wanted(f) ? "  ·  BEST" : a.linkedFrom(f) ? "  ·  LINKED" : "";
            Button b = a.pillButton(a.titleOf(f.game) + "  ·  " + kind + "  ·  " + size(f.size) + "  ·  " + how + tag + "\n" + f.file.getPath(), v -> take(Collections.singletonList(f)));
            b.setGravity(Gravity.START | Gravity.CENTER_VERTICAL);
            b.setMaxLines(3);
            b.setEllipsize(TextUtils.TruncateAt.MIDDLE);
            LinearLayout.LayoutParams at = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            at.topMargin = a.dp(6);
            list.addView(b, at);
            if (first == null) first = b;
        }
        View go = fresh.isEmpty() ? null : button("Take in everything new (" + fresh.size() + ")", true, () -> take(fresh));
        button("Search again", false, () -> { a.closeFind(); a.askFind(); });
        View back = button("Back", false, a::closeFind);
        (go != null ? go : first != null && say == null ? first : back).requestFocus();
    }

    private void take(List<Importer.Found> what) {
        if (a.busy()) return;
        list.removeAllViews();
        buttons.removeAllViews();
        button("Stop", false, Importer::cancel).requestFocus();
        bar.setProgress(0);
        follow(false);
        a.takeFound(what);
    }

    void working(Importer.Found f, String title) { note.setText("Taking in " + title + "\n" + f.file.getPath()); }

    void over(String what) { fill(what); }

    private static String size(long n) { return n >= 1L << 30 ? String.format(Locale.ROOT, "%.1f GB", n / (double) (1L << 30)) : Math.max(1, n >> 20) + " MB"; }
}
