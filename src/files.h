/*
 * File manager core for the microSD card. Plain C over POSIX calls, no UI.
 *
 * The UI thread asks; one worker thread calls files_step() in a loop and does
 * all the work, so a long copy never freezes the screen, and folders can still
 * be browsed while it runs. Rules: nothing is ever overwritten (a clash gets
 * "name (2)"), a copy that fails or is cancelled leaves no partial file, and a
 * moved file is renamed in place rather than copied and deleted.
 */
#ifndef FILES_H
#define FILES_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

#define FILES_MAX   2000                    /* entries shown per folder */
#define FILES_PATH  512
#define FILES_TEXT  16384                   /* largest text file that can be edited */

typedef struct { char name[256]; uint32_t size; int32_t when; bool dir; } files_entry_t;  /* when: minutes since 1970, local */
enum { FILES_UNLOADED, FILES_LOADING, FILES_READY, FILES_NO_CARD };
enum { VIEW_NONE, VIEW_LOADING, VIEW_TEXT, VIEW_IMAGE, VIEW_FAILED };

typedef struct {
    int  state, count, version;             /* version changes with every new listing */
    bool truncated, root;
    const char *dir;                        /* folder shown; "/" = top of the card */
    uint64_t total, free;                   /* bytes, 0 = not known yet */
    bool busy; int percent; const char *doing, *item;
    int  result; bool result_ok; const char *message;      /* result counts up when a job ends */
    int  clip; bool clip_cut;               /* items waiting to be pasted */
    int  view; bool view_readonly;
} files_status_t;

/* UI thread. Names refer to the folder shown. Jobs are refused (false) while one is running. */
void files_status(files_status_t *out);
const files_entry_t *files_entry(int i);
void files_open(const char *name);          /* a subfolder, ".." for up, "" to reload */
bool files_mkdir(const char *name);
bool files_new_text(const char *name);
bool files_rename(const char *from, const char *to);
bool files_delete(const char *const *names, int n);
bool files_clip_set(const char *const *names, int n, bool cut);
void files_clip_clear(void);
bool files_paste(void);
void files_cancel(void);
const char *files_bad_name(const char *name);      /* NULL if fine, else why not */
void files_full_path(const char *name, char *out); /* out: FILES_PATH */

bool files_view_text(const char *name);
bool files_view_image(const char *name, int w, int h);
const char *files_text(void);               /* while VIEW_TEXT */
const uint16_t *files_image(void);          /* while VIEW_IMAGE, w x h RGB565 */
void files_view_close(void);
bool files_save_text(const char *name, const char *text);

/* One folder into e (FILES_MAX entries), folders first. Count, or -1 if it can't be opened. Any worker. */
int  files_list(const char *dir, files_entry_t *e, bool *more);

/* Worker thread */
bool files_step(void);                      /* false = nothing to do */

/* Supplied by the host */
bool anastasia_host_card_space(uint64_t *total, uint64_t *free);
#ifdef __cplusplus
}
#endif
#endif
