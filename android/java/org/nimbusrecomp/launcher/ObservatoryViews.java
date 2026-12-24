// SPDX-License-Identifier: GPL-3.0-only
package org.nimbusrecomp.launcher;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.LinearGradient;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.RadialGradient;
import android.graphics.RectF;
import android.graphics.Shader;
import android.graphics.Typeface;
import android.os.SystemClock;
import android.view.View;

import java.util.Locale;

/** 60 FPS Eye-of-Providence Observatory backdrop + deterministic game-code constellation + procedural Vector Wordmark & Crest plinth. */
final class ObservatoryViews {
    private ObservatoryViews() { }

    static final int GOLD = 0xFFD6B262;
    static final int GOLD_BRIGHT = 0xFFF2D68A;
    static final int MINT = 0xFF57D9A3;
    static final int IVORY = 0xFFF3EFE4;
    static final int SUB = 0xFF9AA8C7;
    static final int CORAL = 0xFFFF7A6B;

    static int hashSeed(String s) {
        int h = 0x811C9DC5;
        for (int i = 0; i < s.length(); ++i) {
            h ^= s.charAt(i);
            h *= 0x01000193;
        }
        return h;
    }

    static int accentFromCode(String code) {
        int h = hashSeed(code);
        float hue = ((h & 0xFFFF) / 65535f) * 360f;
        return android.graphics.Color.HSVToColor(new float[]{hue, 0.54f, 0.90f});
    }

    static int blend(int c1, int c2, float t) {
        int r = (int) (((c1 >>> 16) & 0xFF) * (1 - t) + ((c2 >>> 16) & 0xFF) * t);
        int g = (int) (((c1 >>> 8) & 0xFF) * (1 - t) + ((c2 >>> 8) & 0xFF) * t);
        int b = (int) ((c1 & 0xFF) * (1 - t) + (c2 & 0xFF) * t);
        return 0xFF000000 | (r << 16) | (g << 8) | b;
    }

    /** Fullscreen animated observatory night sky with twinkling stars and unique game-code constellation. */
    static final class SkyView extends View {
        private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final float[] starX = new float[76];
        private final float[] starY = new float[76];
        private final float[] starPhase = new float[76];
        private final float[] starR = new float[76];
        private final float[] consX = new float[7];
        private final float[] consY = new float[7];
        private final int accent;
        private final long t0 = SystemClock.uptimeMillis();
        private LinearGradient skyGrad;
        private RadialGradient glowGrad;
        private int lastW, lastH;

        SkyView(Context ctx, String gameId) {
            super(ctx);
            accent = accentFromCode(gameId);
            long seed = 0x9E3779B97F4A7C15L;
            for (int i = 0; i < gameId.length(); ++i) seed = seed * 1315423911L + gameId.charAt(i);
            for (int i = 0; i < starX.length; ++i) {
                seed = seed * 6364136223846793005L + 1442695040888963407L;
                starX[i] = ((seed >>> 16) & 0xFFFF) / 65535f;
                seed = seed * 6364136223846793005L + 1442695040888963407L;
                starY[i] = ((seed >>> 16) & 0xFFFF) / 65535f * 0.85f;
                seed = seed * 6364136223846793005L + 1442695040888963407L;
                starPhase[i] = (((seed >>> 16) & 0xFFFF) / 65535f) * 6.283f;
                starR[i] = 1.0f + (((seed >>> 8) & 0xFF) / 255f) * 1.9f;
            }
            for (int i = 0; i < consX.length; ++i) {
                int c = i < gameId.length() ? gameId.charAt(i) : (gameId.hashCode() >>> (i * 4));
                seed = seed * 6364136223846793005L + c * 2654435761L;
                consX[i] = 0.56f + (((seed >>> 16) & 0xFFFF) / 65535f) * 0.38f;
                seed = seed * 6364136223846793005L + 1442695040888963407L;
                consY[i] = 0.10f + (((seed >>> 16) & 0xFFFF) / 65535f) * 0.42f;
            }
        }

        @Override protected void onDraw(Canvas c) {
            int w = getWidth(), h = getHeight();
            if (w <= 0 || h <= 0) return;
            if (w != lastW || h != lastH || skyGrad == null) {
                lastW = w; lastH = h;
                int top = blend(0xFF050814, accent, 0.10f);
                int mid = blend(0xFF0B1128, accent, 0.16f);
                int bot = 0xFF060916;
                skyGrad = new LinearGradient(0, 0, 0, h, new int[]{top, mid, bot}, new float[]{0f, 0.58f, 1f}, Shader.TileMode.CLAMP);
                glowGrad = new RadialGradient(w * 0.28f, h * 0.34f, Math.max(w, h) * 0.52f,
                        (accent & 0x00FFFFFF) | 0x2E000000, 0x00000000, Shader.TileMode.CLAMP);
            }
            paint.setStyle(Paint.Style.FILL);
            paint.setShader(skyGrad);
            c.drawRect(0, 0, w, h, paint);
            paint.setShader(glowGrad);
            c.drawRect(0, 0, w, h, paint);
            paint.setShader(null);

            float sec = (SystemClock.uptimeMillis() - t0) / 1000f;
            for (int i = 0; i < starX.length; ++i) {
                float tw = 0.45f + 0.55f * (float) Math.sin(sec * 1.4f + starPhase[i]);
                int a = Math.min(255, Math.max(30, (int) (185 * tw)));
                paint.setColor((a << 24) | 0xE8EEFF);
                c.drawCircle(starX[i] * w, starY[i] * h, starR[i], paint);
            }

            paint.setStrokeWidth(1.5f);
            for (int i = 0; i + 1 < consX.length; ++i) {
                paint.setColor(0x3AD6B262);
                c.drawLine(consX[i] * w, consY[i] * h, consX[i + 1] * w, consY[i + 1] * h, paint);
            }
            paint.setColor(0x24D6B262);
            c.drawLine(consX[0] * w, consY[0] * h, consX[consX.length - 1] * w, consY[consY.length - 1] * h, paint);
            for (int i = 0; i < consX.length; ++i) {
                float pulse = 0.7f + 0.3f * (float) Math.sin(sec * 2.0f + i);
                paint.setColor(0x38F2D68A);
                c.drawCircle(consX[i] * w, consY[i] * h, 6.5f * pulse, paint);
                paint.setColor(GOLD_BRIGHT);
                c.drawCircle(consX[i] * w, consY[i] * h, 2.5f, paint);
            }
            postInvalidateOnAnimation();
        }
    }

    /** Built-in procedural Vector Wordmark & Heraldic Crest Generator (zero retail bitmap assets). */
    static final class BannerPlinthView extends View {
        private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final Paint wordPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final RectF box = new RectF();
        private final RectF innerBox = new RectF();
        private final Path crestPath = new Path();
        private final Path wordPath = new Path();
        private final Path shadowPath = new Path();
        private final Path clipBoxPath = new Path();
        private final String gameId;
        private String titleUpper;
        private String line1 = "", line2 = "";
        private final int accent;
        private final int points;
        private final int step;
        private final long t0 = SystemClock.uptimeMillis();
        private int cachedW, cachedH;

        BannerPlinthView(Context ctx, String gameId, String gameTitle) {
            super(ctx);
            this.gameId = gameId == null ? "GCGAME" : gameId.toUpperCase(Locale.ROOT);
            this.accent = accentFromCode(this.gameId + ":" + gameTitle);
            int h = hashSeed(gameTitle + "#" + this.gameId);
            this.points = 5 + Math.abs(h % 5);          // 5..9 heraldic star vertices
            this.step = (this.points >= 7) ? 3 : 2;
            wordPaint.setTypeface(Typeface.create("serif", Typeface.BOLD));
            setGameTitle(gameTitle);
        }

        void setGameTitle(String rawTitle) {
            String clean = (rawTitle == null || rawTitle.trim().isEmpty()) ? gameId : rawTitle.trim();
            titleUpper = clean.toUpperCase(Locale.ROOT);
            splitBalancedLines(titleUpper);
            cachedW = 0;
            invalidate();
        }

        private void splitBalancedLines(String s) {
            String[] words = s.split("\\s+");
            if (words.length <= 1 || s.length() <= 15) {
                line1 = s;
                line2 = "";
                return;
            }
            int bestIdx = 1;
            int bestDiff = Integer.MAX_VALUE;
            for (int i = 1; i < words.length; ++i) {
                String a = joinRange(words, 0, i);
                String b = joinRange(words, i, words.length);
                int diff = Math.abs(a.length() - b.length());
                if (diff < bestDiff) {
                    bestDiff = diff;
                    bestIdx = i;
                }
            }
            line1 = joinRange(words, 0, bestIdx);
            line2 = joinRange(words, bestIdx, words.length);
        }

        private static String joinRange(String[] w, int a, int b) {
            StringBuilder sb = new StringBuilder();
            for (int i = a; i < b; ++i) {
                if (i > a) sb.append(" ");
                sb.append(w[i]);
            }
            return sb.toString();
        }

        private void rebuildWordmarkPaths(float textLeft, float textRight, float midY, float boxH) {
            wordPath.reset();
            shadowPath.reset();
            float availW = Math.max(40f, textRight - textLeft);
            boolean two = !line2.isEmpty();
            float targetSize = two ? boxH * 0.30f : boxH * 0.40f;
            wordPaint.setLetterSpacing(0.08f);
            wordPaint.setTextSize(targetSize);
            float maxLineW = wordPaint.measureText(line1);
            if (two) maxLineW = Math.max(maxLineW, wordPaint.measureText(line2));
            if (maxLineW > availW) {
                targetSize *= (availW / maxLineW);
                wordPaint.setTextSize(Math.max(11f, targetSize));
            }
            Paint.FontMetrics fm = wordPaint.getFontMetrics();
            float capH = -fm.ascent * 0.76f;
            if (!two) {
                float lw = wordPaint.measureText(line1);
                float x = textLeft + (availW - lw) * 0.5f;
                float y = midY + capH * 0.42f;
                Path tmp = new Path();
                wordPaint.getTextPath(line1, 0, line1.length(), x, y, tmp);
                wordPath.addPath(tmp);
            } else {
                float gap = capH * 0.34f;
                float w1 = wordPaint.measureText(line1);
                float w2 = wordPaint.measureText(line2);
                float y1 = midY - gap * 0.5f;
                float y2 = midY + capH + gap * 0.5f;
                Path p1 = new Path();
                Path p2 = new Path();
                wordPaint.getTextPath(line1, 0, line1.length(), textLeft + (availW - w1) * 0.5f, y1, p1);
                wordPaint.getTextPath(line2, 0, line2.length(), textLeft + (availW - w2) * 0.5f, y2, p2);
                wordPath.addPath(p1);
                wordPath.addPath(p2);
            }
            shadowPath.addPath(wordPath, 1.8f, 2.4f);
        }

        private void drawPlaqueContents(Canvas c, float left, float top, float pw, float ph, float sec, int alphaScale) {
            float crestCx = left + ph * 0.54f;
            float crestCy = top + ph * 0.50f;
            float crestR = ph * 0.34f;

            // Subtle radial accent aura behind heraldic crest
            paint.setStyle(Paint.Style.FILL);
            paint.setShader(new RadialGradient(crestCx, crestCy, ph * 0.62f,
                    ((int) (0x44 * (alphaScale / 255f)) << 24) | (accent & 0x00FFFFFF),
                    0x00000000, Shader.TileMode.CLAMP));
            c.drawRect(left, top, left + pw, top + ph, paint);
            paint.setShader(null);

            // Rotating geometric astrolabe & N-pointed heraldic star polygon
            paint.setStyle(Paint.Style.STROKE);
            paint.setStrokeWidth(1.5f);
            paint.setColor(((int) (0x88 * (alphaScale / 255f)) << 24) | (GOLD & 0x00FFFFFF));
            c.drawCircle(crestCx, crestCy, crestR, paint);
            paint.setColor(((int) (0x44 * (alphaScale / 255f)) << 24) | (accent & 0x00FFFFFF));
            c.drawCircle(crestCx, crestCy, crestR * 0.74f, paint);

            float rot = sec * 0.07f;
            crestPath.reset();
            for (int i = 0; i <= points; ++i) {
                int k = (i * step) % points;
                double ang = rot + (k * Math.PI * 2.0 / points) - Math.PI * 0.5;
                float vx = crestCx + (float) Math.cos(ang) * crestR * 0.90f;
                float vy = crestCy + (float) Math.sin(ang) * crestR * 0.90f;
                if (i == 0) crestPath.moveTo(vx, vy);
                else crestPath.lineTo(vx, vy);
            }
            crestPath.close();
            paint.setStrokeWidth(1.7f);
            paint.setColor(((int) (0xCC * (alphaScale / 255f)) << 24) | (GOLD_BRIGHT & 0x00FFFFFF));
            c.drawPath(crestPath, paint);

            // Eye-of-Providence iris core inside crest
            paint.setStyle(Paint.Style.FILL);
            paint.setColor(((int) (0xEE * (alphaScale / 255f)) << 24) | (accent & 0x00FFFFFF));
            c.drawCircle(crestCx, crestCy, crestR * 0.23f, paint);
            paint.setColor(((int) (0xFF * (alphaScale / 255f)) << 24) | 0x060A18);
            c.drawCircle(crestCx, crestCy, crestR * 0.10f, paint);

            // Sculpted Vector Wordmark (shadow -> metallic bevel stroke -> gold/ivory gradient fill -> animated specular sweep)
            paint.setStyle(Paint.Style.FILL);
            paint.setColor(((int) (0xAA * (alphaScale / 255f)) << 24) | 0x02040C);
            c.drawPath(shadowPath, paint);

            int bevelCol = blend(GOLD, accent, 0.28f);
            paint.setStyle(Paint.Style.STROKE);
            paint.setStrokeJoin(Paint.Join.ROUND);
            paint.setStrokeWidth(2.4f);
            paint.setColor(((int) (0xCC * (alphaScale / 255f)) << 24) | (bevelCol & 0x00FFFFFF));
            c.drawPath(wordPath, paint);

            int gTop = ((alphaScale) << 24) | 0xFFFDF5DC;
            int gMid = ((alphaScale) << 24) | (GOLD_BRIGHT & 0x00FFFFFF);
            int gBot = ((alphaScale) << 24) | (blend(0xFFB38736, accent, 0.22f) & 0x00FFFFFF);
            paint.setStyle(Paint.Style.FILL);
            paint.setShader(new LinearGradient(0, top + ph * 0.15f, 0, top + ph * 0.78f,
                    new int[]{gTop, gMid, gBot}, new float[]{0f, 0.52f, 1f}, Shader.TileMode.CLAMP));
            c.drawPath(wordPath, paint);
            paint.setShader(null);

            if (alphaScale > 200) {
                float sweepPos = ((sec % 4.5f) / 4.5f) * (pw * 1.5f) - pw * 0.25f;
                c.save();
                c.clipPath(wordPath);
                paint.setShader(new LinearGradient(left + sweepPos - 48f, top, left + sweepPos + 48f, top + ph * 0.6f,
                        new int[]{0x00FFFFFF, 0x88FFFFFF, 0x00FFFFFF}, new float[]{0f, 0.5f, 1f}, Shader.TileMode.CLAMP));
                c.drawRect(left, top, left + pw, top + ph, paint);
                paint.setShader(null);
                c.restore();
            }

            // Engraved horizon rule + micro-tracked code legend
            float textLeft = left + ph * 0.98f;
            float textRight = left + pw - 16f;
            float ruleY = top + ph * 0.80f;
            float midX = (textLeft + textRight) * 0.5f;
            paint.setStyle(Paint.Style.STROKE);
            paint.setStrokeWidth(1.0f);
            paint.setColor(((int) (0x66 * (alphaScale / 255f)) << 24) | (GOLD & 0x00FFFFFF));
            c.drawLine(textLeft + 14f, ruleY, midX - 8f, ruleY, paint);
            c.drawLine(midX + 8f, ruleY, textRight - 14f, ruleY, paint);
            paint.setStyle(Paint.Style.FILL);
            c.drawCircle(midX, ruleY, 2.2f, paint);

            if (alphaScale > 180) {
                paint.setColor(SUB);
                paint.setTextAlign(Paint.Align.CENTER);
                paint.setTypeface(Typeface.create("sans-serif-medium", Typeface.NORMAL));
                paint.setTextSize(Math.max(9f, ph * 0.115f));
                c.drawText("NATIVE RECOMPILATION  ·  " + gameId, midX, top + ph * 0.93f, paint);
            }
        }

        @Override protected void onDraw(Canvas c) {
            int w = getWidth(), h = getHeight();
            if (w <= 0 || h <= 0) return;
            float ph = h * 0.72f;
            float pw = w - 10f;
            float left = 5f;
            float top = 4f;

            if (w != cachedW || h != cachedH) {
                cachedW = w;
                cachedH = h;
                rebuildWordmarkPaths(left + ph * 0.98f, left + pw - 16f, top + ph * 0.42f, ph);
            }

            float sec = (SystemClock.uptimeMillis() - t0) / 1000f;

            // Double-beveled Observatory plaque
            box.set(left, top, left + pw, top + ph);
            innerBox.set(left + 3.5f, top + 3.5f, left + pw - 3.5f, top + ph - 3.5f);
            paint.setStyle(Paint.Style.FILL);
            paint.setShader(new LinearGradient(0, top, 0, top + ph,
                    new int[]{0xFF0C132E, 0xFF070B1C}, null, Shader.TileMode.CLAMP));
            c.drawRoundRect(box, 12f, 12f, paint);
            paint.setShader(null);

            clipBoxPath.reset();
            clipBoxPath.addRoundRect(innerBox, 9f, 9f, Path.Direction.CW);
            c.save();
            c.clipPath(clipBoxPath);
            drawPlaqueContents(c, left, top, pw, ph, sec, 255);
            c.restore();

            paint.setStyle(Paint.Style.STROKE);
            paint.setStrokeWidth(1.8f);
            paint.setColor(GOLD);
            c.drawRoundRect(box, 12f, 12f, paint);
            paint.setStrokeWidth(0.9f);
            paint.setColor(0x55F2D68A);
            c.drawRoundRect(innerBox, 9f, 9f, paint);

            // Vertically mirrored water shimmer reflection below the gold plaque
            float refTop = top + ph + 5f;
            float availRef = h - refTop - 2f;
            if (availRef > 8f) {
                float shimmer = (float) Math.sin(sec * 2.4f) * 1.4f;
                c.save();
                c.clipRect(left, refTop, left + pw, h);
                c.translate(shimmer, refTop + ph * 0.34f);
                c.scale(1f, -0.34f);
                c.translate(0, -top);
                drawPlaqueContents(c, left, top, pw, ph, sec, 64);
                c.restore();
            }
            postInvalidateOnAnimation();
        }
    }
}
