/* Copyright (c) 2026 The Nimbus Project. All rights reserved.
 * tnrp_import: a player's disc or HD pack, whatever it is kept in, for the launchers of finished games on Linux, Windows and Android.
 * The Nimbus 2.4 launcher's import (project_dbz.inc: job_thread, job_7z, job_rar) without its game table: the caller says which games it has. */
#ifndef TNRP_IMPORT_H
#define TNRP_IMPORT_H
#include <SDL3/SDL_atomic.h>
#include <stddef.h>
#include <stdint.h>
#include "import/nxi.h"
#ifdef __cplusplus
extern "C" {
#endif

typedef struct { const char* id; const char* dol_sha256; const char* title; } TnrpGame;     /* six characters; the SHA-256 of its main.dol in hex, or ""; title: for tnrp_find, or NULL */
enum { TNRP_PLAIN = 0, TNRP_ZIP, TNRP_7Z, TNRP_RAR, TNRP_PACKED };              /* TNRP_PACKED: RVZ, WIA, CISO or GCZ */

/* counted like a Job of the 2.4 launcher: done + cur of total. cancel != 0 ends it */
typedef struct { SDL_AtomicInt cancel; uint64_t done, cur, total; } TnrpProgress;

/* what a file is, by its first bytes, never by its name; -1 = it can't be read */
int tnrp_import_kind(const char* path);

/* which of the games a plain disc image is: its code and its main.dol. -1 = none of them, err says why */
int tnrp_disc_game(const char* image, const TnrpGame* games, int n, char* err, size_t ec);

/* whose disc is in src, as far as its first bytes tell, without unpacking it: one of the games, -1 = none (err says why), -2 = only unpacking can tell */
int tnrp_import_look(const char* src, const TnrpGame* games, int n, char* err, size_t ec);

/* the disc in src as a plain image: inside a zip, 7z or RAR (in parts too), packed as RVZ, WIA, CISO or GCZ, or both. Of several discs the one of
 * games[prefer] is taken, else one of another game. It is written to dir/<code>.iso, and only gets that name when it is whole and checked.
 * Returns the game, or -1 with err. Nothing is left behind then. */
int tnrp_import_disc(const char* src, const TnrpGame* games, int n, int prefer, const char* dir, TnrpProgress* p, char* err, size_t ec);

/* a whole HD pack in a zip, 7z or RAR, into the new folder dir. root receives the pack's own folder in it. 1 = done, 0 = err */
int tnrp_import_pack(const char* src, const char* dir, int max_per_folder, TnrpProgress* p, char* root, size_t rc, char* err, size_t ec);

/* FIND MY FILES (tnrp_find.inc): the player's discs and HD packs for these games, wherever they lie. For RAR in parts the first part is listed. */
enum { TNRP_DISC = 0, TNRP_TEXTURES, TNRP_MOVIES };
enum { TNRP_AS_IS = 0, TNRP_IN_ARCHIVE, TNRP_IN_FOLDER };                       /* a plain disc; something to unpack; a pack's folder */
#define TNRP_FIND_MAX 96
typedef struct { int game, what, kind, sure, score; uint64_t size; char path[1100]; } TnrpFound;        /* sure: not only guessed from its name */
/* all zero before the start. cancel ends it and keeps what was found. state: 1 = searching, 2 = over (then item is sorted, the best of each kind first) */
typedef struct { SDL_AtomicInt cancel, state, count, first_done, first_all, rest_at, note_i; uint64_t t0; char note[2][1300]; TnrpFound item[TNRP_FIND_MAX]; } TnrpFind;
/* home: the player's folder. known: places files were linked from before. drives: other drives and cards. skip: a folder to leave out, or NULL. It returns when it is over */
int tnrp_find(const TnrpGame* games, int n, const char* home, const char* const* known, int nknown, const char* const* drives, int ndrives, const char* skip, TnrpFind* f);
int tnrp_find_percent(TnrpFind* f);
int tnrp_find_best(const TnrpFind* f, int i, int linked);                       /* should "import all" take it? linked: this game already has one of its kind */

#ifdef __cplusplus
}
#endif
#endif
