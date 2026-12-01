// cod2 native arm64 runner — shared helpers for the Mac toolbox bridges (CF, files, Carbon).
#pragma once
#include <stdint.h>
#include <limits.h>
#include <CoreFoundation/CoreFoundation.h>

extern char g_app_path[PATH_MAX];    // original .app bundle
extern char g_data_path[PATH_MAX];   // "Call of Duty 2 Data"

// CF bridge (cf.c)
uint32_t cf_put(CFTypeRef o, int owned);   // host object -> guest handle; owned: caller's +1 moves to the map
CFTypeRef cf_get(uint32_t g);              // guest handle / CFSTR constant -> host object
char *cf_cstr(CFStringRef s);              // malloc'd UTF-8
CFBundleRef app_bundle(void);

// FSRef (80 bytes) / FSSpec (70 bytes) carry an interned host path (files.c)
void fsref_set(uint32_t ref, const char *path);
const char *fsref_path(uint32_t ref);      // NULL if not one of ours
void fsspec_set(uint32_t spec, const char *path);
const char *fsspec_path(uint32_t spec);
