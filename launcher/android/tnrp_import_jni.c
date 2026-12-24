/* SPDX-License-Identifier: GPL-3.0-only
 * The Android app's door to the import (tnrp_import.h), class org.nimbusrecomp.launcher.Importer. Names and messages cross as UTF-8 bytes, as in the
 * Nimbus 2.4 app (android_import.c): a file name is untrusted text. One import at a time; the window asks how far it is and can stop it. */
#include <jni.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "tnrp_import.h"

#define FN(name) Java_org_nimbusrecomp_launcher_Importer_##name
static TnrpProgress now;

static char* text(JNIEnv* e, jbyteArray a) { const jsize n = (*e)->GetArrayLength(e, a); char* p = malloc((size_t)n + 1); if (!p) return NULL; (*e)->GetByteArrayRegion(e, a, 0, n, (jbyte*)p); p[n] = 0; return p; }
static void give(JNIEnv* e, jbyteArray out, const char* s) { const jsize cap = (*e)->GetArrayLength(e, out); jsize n = (jsize)strlen(s); if (n > cap) n = cap; if (n) (*e)->SetByteArrayRegion(e, out, 0, n, (const jbyte*)s); }
typedef struct { int n; TnrpGame* g; } Games;
static void games_in(JNIEnv* e, jobjectArray ids, jobjectArray dols, Games* out) {
    out->n = 0; out->g = NULL;
    const jsize n = (*e)->GetArrayLength(e, ids);
    if (n <= 0) return;
    out->g = calloc((size_t)n, sizeof(TnrpGame));
    if (!out->g) return;
    for (jsize i = 0; i < n; i++) {
        jbyteArray a = (*e)->GetObjectArrayElement(e, ids, i), b = (*e)->GetObjectArrayElement(e, dols, i);
        out->g[i].id = text(e, a); out->g[i].dol_sha256 = text(e, b); out->n++; (*e)->DeleteLocalRef(e, a); (*e)->DeleteLocalRef(e, b);
        if (!out->g[i].id || !out->g[i].dol_sha256 || strlen(out->g[i].id) != 6) {
            for (int k = 0; k < out->n; k++) { free((char*)out->g[k].id); free((char*)out->g[k].dol_sha256); }
            free(out->g); out->g = NULL; out->n = 0; return;
        }
    }
}
static void games_out(Games* g) {
    if (!g->g) return;
    for (int i = 0; i < g->n; i++) { free((char*)g->g[i].id); free((char*)g->g[i].dol_sha256); }
    free(g->g); g->g = NULL; g->n = 0;
}

JNIEXPORT jint JNICALL FN(kind0)(JNIEnv* e, jclass k, jbyteArray path) { (void)k; char* p = text(e, path); const int r = p ? tnrp_import_kind(p) : -1; free(p); return r; }
JNIEXPORT jint JNICALL FN(game0)(JNIEnv* e, jclass k, jbyteArray image, jobjectArray ids, jobjectArray dols, jbyteArray err) {
    (void)k; Games g; games_in(e, ids, dols, &g); char* p = text(e, image); char why[300] = "";
    const int r = p && g.n ? tnrp_disc_game(p, g.g, g.n, why, sizeof why) : -1; free(p); games_out(&g); give(e, err, why); return r;
}
JNIEXPORT jint JNICALL FN(disc0)(JNIEnv* e, jclass k, jbyteArray src, jobjectArray ids, jobjectArray dols, jint prefer, jbyteArray dir, jbyteArray err) {
    (void)k; Games g; games_in(e, ids, dols, &g); char* s = text(e, src); char* d = text(e, dir); char why[300] = ""; SDL_SetAtomicInt(&now.cancel, 0);
    const int r = s && d && prefer >= 0 && prefer < g.n ? tnrp_import_disc(s, g.g, g.n, prefer, d, &now, why, sizeof why) : -1;
    free(s); free(d); games_out(&g); give(e, err, why); return r;
}
/* max: more images than this in one folder are spread over several (creating files in a crowded folder is slow on some devices' storage) */
JNIEXPORT jboolean JNICALL FN(pack0)(JNIEnv* e, jclass k, jbyteArray src, jbyteArray dir, jint max, jbyteArray root, jbyteArray err) {
    (void)k; char* s = text(e, src); char* d = text(e, dir); char why[300] = "", at[4096] = ""; SDL_SetAtomicInt(&now.cancel, 0);
    const int ok = s && d && tnrp_import_pack(s, d, max, &now, at, sizeof at, why, sizeof why);
    free(s); free(d); give(e, root, at); give(e, err, why); return ok ? JNI_TRUE : JNI_FALSE;
}
JNIEXPORT jint JNICALL FN(percent)(JNIEnv* e, jclass k) { (void)e; (void)k; const uint64_t t = now.total, d = now.done + now.cur; return t ? (jint)(d >= t ? 100 : d * 100 / t) : 0; }
JNIEXPORT void JNICALL FN(cancel)(JNIEnv* e, jclass k) { (void)e; (void)k; SDL_SetAtomicInt(&now.cancel, 1); }
/* of a RAR: is it one of several parts? */
JNIEXPORT jboolean JNICALL FN(parts0)(JNIEnv* e, jclass k, jbyteArray path) {
    (void)k; char* p = text(e, path); int several = 0, first = 1, fresh = 0; char why[300] = ""; if (!p) return JNI_FALSE;
    nxi_rar_probe_volume(p, &several, &first, &fresh, why, sizeof why); free(p); return several ? JNI_TRUE : JNI_FALSE;
}

/* ---- Find My Files. find0 returns when the search is over; the window asks from its own thread how far it is */
static TnrpFind found;
static char** texts(JNIEnv* e, jobjectArray a, int* n) {
    *n = (*e)->GetArrayLength(e, a); char** v = calloc((size_t)*n + 1, sizeof *v); if (!v) { *n = 0; return NULL; }
    for (int i = 0; i < *n; i++) { jbyteArray b = (*e)->GetObjectArrayElement(e, a, i); v[i] = text(e, b); (*e)->DeleteLocalRef(e, b); }
    return v;
}
static void texts_out(char** v, int n) { for (int i = 0; v && i < n; i++) free(v[i]); free(v); }
JNIEXPORT void JNICALL FN(findReset)(JNIEnv* e, jclass k) { (void)e; (void)k; memset(&found, 0, sizeof found); }
JNIEXPORT jint JNICALL FN(find0)(JNIEnv* e, jclass k, jobjectArray ids, jobjectArray dols, jobjectArray titles, jbyteArray home, jobjectArray known, jobjectArray drives) {
    (void)k; Games g; games_in(e, ids, dols, &g); int nt, nk, nd; char** t = texts(e, titles, &nt); char** kn = texts(e, known, &nk); char** dr = texts(e, drives, &nd); char* h = text(e, home);
    for (int i = 0; i < g.n && i < nt; i++) g.g[i].title = t[i];
    const int r = g.n && h ? tnrp_find(g.g, g.n, h, (const char* const*)kn, nk, (const char* const*)dr, nd, NULL, &found) : 0;
    free(h); games_out(&g); texts_out(t, nt); texts_out(kn, nk); texts_out(dr, nd); return r;
}
JNIEXPORT void JNICALL FN(findStop)(JNIEnv* e, jclass k) { (void)e; (void)k; SDL_SetAtomicInt(&found.cancel, 1); }
JNIEXPORT jint JNICALL FN(findPercent)(JNIEnv* e, jclass k) { (void)e; (void)k; return SDL_GetAtomicInt(&found.state) ? tnrp_find_percent(&found) : 0; }
JNIEXPORT jint JNICALL FN(findCount)(JNIEnv* e, jclass k) { (void)e; (void)k; return SDL_GetAtomicInt(&found.count); }
static jbyteArray bytes(JNIEnv* e, const char* s) { const jsize n = (jsize)strlen(s); jbyteArray a = (*e)->NewByteArray(e, n); if (a) (*e)->SetByteArrayRegion(e, a, 0, n, (const jbyte*)s); return a; }
JNIEXPORT jbyteArray JNICALL FN(findNote0)(JNIEnv* e, jclass k) { (void)k; return bytes(e, found.note[SDL_GetAtomicInt(&found.note_i) & 1]); }
/* game, what, kind, "the best of its kind", size, path */
JNIEXPORT jbyteArray JNICALL FN(findItem0)(JNIEnv* e, jclass k, jint i) {
    (void)k; if (i < 0 || i >= SDL_GetAtomicInt(&found.count)) return NULL; const TnrpFound* f = &found.item[i]; char b[1300];
    snprintf(b, sizeof b, "%d\t%d\t%d\t%d\t%llu\t%s", f->game, f->what, f->kind, tnrp_find_best(&found, i, 0), (unsigned long long)f->size, f->path); return bytes(e, b);
}
