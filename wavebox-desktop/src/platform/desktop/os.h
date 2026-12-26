/* What each system does its own way: os_linux.c and os_windows.c. Paths have "/" in both. */
#pragma once

#include <pthread.h>
#include <stddef.h>
#include <stdint.h>

struct stat;

#ifndef PTHREAD_RECURSIVE_MUTEX_INITIALIZER_NP         /* MinGW's name for it */
#define PTHREAD_RECURSIVE_MUTEX_INITIALIZER_NP PTHREAD_RECURSIVE_MUTEX_INITIALIZER
#endif

void os_start(void);                            /* first thing in main */
void os_poll(void);                             /* from the main loop: the system's messages */
void os_home(char *out, size_t size);           /* the person's folder */
/* where the program keeps its files: options (1) or data (0); it need not exist */
void os_base(int options, char *out, size_t size);
int os_absolute(const char *path);              /* from the root */
int os_beside(char *out, size_t size, const char *name);        /* `name` in the program's folder; 0 = it is there */
void os_machine_id(char *out, size_t size);     /* "" = none; what market_helper.py seals with */
uint64_t os_changed(const struct stat *st);     /* when a file did, as finely as the system says */
int os_has_screen(void);
void os_keep_files(void);                       /* what is open is not handed to programs started from now on */
void os_any_cpu(void);                          /* this thread may run on all of them */
/* the program over again with these arguments; returns only when it cannot */
void os_restart(char **args);

/* The main loop takes the engine for an interrupt: one that stops it and never runs beside it. So both keep to one CPU, the
   engine above the main loop. */
int os_engine_cpu(void);                        /* picks the CPU; 0 = the system lets the engine go above the rest */
void os_engine_here(void);                      /* this thread runs the engine */
void os_main_here(void);                        /* this one runs the main loop */

/* a path as the web editor has it, always from "/": on Windows /C:/x, with the drives in "/" (os_drives) */
void os_from_page(char *path);                  /* in place */
const char *os_page_root(void);                 /* what goes before a path on its way to the page: "" or "/" */
int os_drives(char names[][4], int max);        /* 0 = there are none: "/" is a folder */
