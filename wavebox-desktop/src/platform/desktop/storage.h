/*
 * Where waveod-desktop keeps and finds its files, chosen in the window's Storage page and kept for the next start:
 * the store (presets, settings, user IR and capture slots) and the folders of .vfx effects, IRs and NAM captures, which
 * are watched. The GP-150's cabinets are the CAB/ folder inside the effects'.
 */
#pragma once

#include <stdint.h>

#define STORAGE_PATH 1024

struct desktop_storage {
    char store[STORAGE_PATH];
    int rate;                                   /* of a store yet to be made */
    char vfx[STORAGE_PATH], irs[STORAGE_PATH], nam[STORAGE_PATH];    /* "" = none; the cabinets come with vfx */
};

struct rig;

/* what was kept, over the defaults: a 48 kHz store and the folders vfx/, irs/ and nam/ (made if missing), all in
   ~/.local/share/waveod-desktop. A folder cleared in the window is kept as none */
void storage_load(struct desktop_storage *s);
void storage_save(const struct desktop_storage *s);
const char *storage_default_store(void);
/* the file `name` in the program's configuration folder (made if missing) */
const char *storage_config_file(const char *name);

/* the folders read for the first time, before the rig */
void storage_start(const struct desktop_storage *s);
void storage_attach(struct rig *r);             /* once there is a rig: changes reload it */
/* from the main loop: a folder chosen or changed is read again */
void storage_poll(uint32_t now_ms);

const struct desktop_storage *storage_now(void);
void storage_folders(const struct desktop_storage *s);      /* other folders: read at the next poll */
void storage_status(char *out, unsigned size);              /* what was found */
int storage_import(const char *path);                       /* a GP-150 .prst; 0 = written */

/* a .vfx sent by the editor, in parts from offset 0; with the last one it is checked and written into the effects'
   imported/ folder, to be read at the next poll. 0 = ok so far, else why not */
const char *storage_vfx_part(uint32_t total, uint32_t offset, const uint8_t *data, uint32_t n);

void storage_changed(void);                      /* a file was put in a folder: read at the next poll */

/* another store, or the Matribox's factory presets into this one (factory != 0): the program starts again */
void storage_restart(const struct desktop_storage *s, const char *factory);
int storage_restart_wanted(void);
void storage_exec(int argc, char **argv);       /* at the end of main */
