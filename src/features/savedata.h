#ifndef PS5T_SAVEDATA_H
#define PS5T_SAVEDATA_H

#include <stdint.h>
#include "../platform/platform.h"
#include "../core/util.h"
#include "../core/tar.h"

#define SAVE_MAX_TITLES 1024
#define SAVE_MAX_RELS 6
#define SAVE_ERR_SPACE (-2)
#define SAVE_TITLE_MAX 64
#define SAVE_HOMEBREW_USER "homebrew"
#define SAVE_HOMEBREW_NAME "Homebrew apps"

typedef struct {
    char title[SAVE_TITLE_MAX];
    char name[128];
    char rels[SAVE_MAX_RELS][192];
    int nrels;
    int ps4;
    int64_t size;
    int64_t files;
    int64_t mtime;
    char fingerprint[65];
} save_title;

int saves_is_homebrew(const plat_user *u);
int saves_is_homebrew_hex(const char *hex);
void saves_homebrew_user(plat_user *u);
int saves_homebrew_name_ok(const char *name);
int saves_restore_homebrew(const char *folder, const char *archive, char *safety, size_t scap, char *err, size_t cap);
int saves_scan_user(const plat_user *u, int include_ps4, save_title *out, int max);
void saves_measure(const plat_user *u, save_title *t);
int saves_archive(const plat_user *u, const save_title *t, const char *out_path);
int saves_plan(const plat_user *u, const save_title *t, tar_plan *plan);
int saves_restore(const plat_user *u, const char *title, const char *archive, int other_user, int *touched, int *relinked,
                  char *err, size_t cap);
int saves_archive_check(const plat_user *u, const char *title, const char *archive, int other_user, char *err, size_t cap);
void saves_recover(void);
int saves_safety_copy(const plat_user *u, const char *title, char *out_path, size_t cap);
void titles_name(const char *title, char *out, size_t cap);
int saves_title_busy(const char *save);
int titles_name_from(const char *text, size_t len, char *out, size_t cap);
int titles_name_at(const char *path, char *out, size_t cap);
int titles_icon_path(const char *title, char *out, size_t cap);
int saves_content_digest(const plat_user *u, const save_title *t, char *out, size_t cap);
int saves_state_check(const plat_user *u, const char *key, const save_title *t, int64_t *when);
void saves_state_set(const plat_user *u, const char *key, const save_title *t);
void saves_state_forget(const char *dest);
void saves_title_json(sbuf *b, const save_title *t);

#endif
