/*
 * Where waveod-desktop keeps and finds its files, chosen in the web editor and kept for the next start:
 * the store (presets, settings, user IR and capture slots) and the folders of .vfx effects, IRs and NAM captures, which
 * are watched. The GP-150's cabinets are the CAB/ folder inside the effects'.
 */
#pragma once

#include <stdint.h>
#include "platform/ext_host.h"    /* a .vfx the editor sends: ext_vfx_part, into the effects' imported/ folder */

#define STORAGE_PATH 1024

struct desktop_storage {
    char store[STORAGE_PATH];
    int rate;                                   /* of a store yet to be made */
    char vfx[STORAGE_PATH], irs[STORAGE_PATH], nam[STORAGE_PATH];    /* "" = none; the cabinets come with vfx */
};

struct rig;

/* what was kept, over the defaults: a 48 kHz store in the program's data (os_base) and the folders vfx/, irs/ and nam/, each
   the one beside the program if it is there, else the data's (made if missing). A folder cleared is kept as none */
void storage_load(struct desktop_storage *s);
void storage_save(const struct desktop_storage *s);
const char *storage_default_store(void);
/* the file `name` in the program's data or configuration folder (made if missing) */
const char *storage_data_file(const char *name);
const char *storage_config_file(const char *name);

/* the folders read for the first time, before the rig */
void storage_start(const struct desktop_storage *s);
void storage_attach(struct rig *r);             /* once there is a rig: changes reload it */
/* from the main loop: a folder chosen or changed is read again */
void storage_poll(uint32_t now_ms);

const struct desktop_storage *storage_now(void);
void storage_folders(const struct desktop_storage *s);      /* other folders: read at the next poll */
int storage_import(const char *path);                       /* a GP-150 .prst; 0 = written */

void storage_changed(void);                      /* a file was put in a folder: read at the next poll */

/* another store, or the Matribox's factory presets into this one (factory != 0): the program starts again */
void storage_restart(const struct desktop_storage *s, const char *factory);
#define STORAGE_RESTARTED "WAVEOD_RESTARTED"      /* in the environment of a program started again */
int storage_restart_wanted(void);
void storage_exec(int argc, char **argv);       /* at the end of main */
