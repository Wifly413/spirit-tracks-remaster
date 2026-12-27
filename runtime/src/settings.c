/* settings.ini: the player's choices from the settings menu (and where the ROM and
 * BIOS files are), kept next to the program as "key = value" lines.
 *
 * Nothing here is read or written in --control (harness) runs, so tests don't depend
 * on what a player chose. */
#ifdef _WIN32
#include <windows.h>   /* before rt.h: arm.h defines a macro named R */
#include <io.h>        /* _commit, _fileno */
#else
#include <unistd.h>
#endif
#include "rt.h"
#include "region.h"
#include "settings.h"

#define MAX_SET 256   /* (was 64: with the key and button bindings a full file reached it and new settings were dropped) */
static struct { char key[32]; char val[512]; } g_set[MAX_SET];
static int g_nset, g_loaded;
static char g_path[1100];

const char *exe_dir(void) {
    static char d[1024];
    if (d[0]) return d;
#ifdef _WIN32
    DWORD n = GetModuleFileNameA(NULL, d, sizeof d - 1);
    d[n] = 0;
#else
    ssize_t n = readlink("/proc/self/exe", d, sizeof d - 1);
    d[n > 0 ? n : 0] = 0;
#endif
    char *a = strrchr(d, '/'), *b = strrchr(d, '\\'), *c = a > b ? a : b;
    if (c) c[1] = 0; else snprintf(d, sizeof d, "./");
    return d;
}

static char *trim(char *s) {
    while (*s == ' ' || *s == '\t') s++;
    char *e = s + strlen(s);
    while (e > s && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r' || e[-1] == '\n')) *--e = 0;
    return s;
}

void settings_load(void) {
    extern int g_control;
    if (g_loaded) return;
    g_loaded = 1;
    if (g_control && !getenv("PH_CONTROL_SETTINGS")) return;   /* (tests: PH_CONTROL_SETTINGS=FILE reads a player's settings, read only) */
    if (g_control) snprintf(g_path, sizeof g_path, "%s", getenv("PH_CONTROL_SETTINGS"));
    else snprintf(g_path, sizeof g_path, "%ssettings.ini", exe_dir());
    FILE *f = fopen(g_path, "r");
    if (!f) return;
    char line[700];
    while (fgets(line, sizeof line, f)) {
        char *s = trim(line);
        if (!*s || *s == '#' || *s == ';' || *s == '[') continue;
        char *eq = strchr(s, '=');
        if (!eq) continue;
        *eq = 0;
        setting_set(trim(s), trim(eq + 1));
    }
    fclose(f);
}

int file_commit(FILE *f, const char *tmp, const char *path, int ok, int sync) {
    if (ferror(f) || fflush(f) != 0) ok = 0;
#ifdef _WIN32
    if (ok && sync && _commit(_fileno(f)) != 0) ok = 0;
#else
    if (ok && sync && fsync(fileno(f)) != 0) ok = 0;
#endif
    if (fclose(f) != 0) ok = 0;
    if (ok) {
#ifdef _WIN32
        ok = 0;   /* (an antivirus or a cloud copy may hold the old file for a moment) */
        for (int i = 0; i < 6 && !ok; i++) { if (i) Sleep(15); ok = MoveFileExA(tmp, path, MOVEFILE_REPLACE_EXISTING | (sync ? MOVEFILE_WRITE_THROUGH : 0)) != 0; }
#else
        ok = rename(tmp, path) == 0;
#endif
    }
    if (!ok) remove(tmp);
    return ok;
}
int file_write_safe(const char *path, const void *data, size_t n) {
    char tmp[1200]; snprintf(tmp, sizeof tmp, "%s.tmp", path);
    FILE *f = fopen(tmp, "wb");
    if (!f) return 0;
    return file_commit(f, tmp, path, fwrite(data, 1, n, f) == n, 1);
}

int settings_save(void) {
    extern int g_control;
    if (g_control || !g_path[0]) return 1;
    char tmp[1110]; snprintf(tmp, sizeof tmp, "%s.tmp", g_path);
    FILE *f = fopen(tmp, "w");
    if (!f) { LOG(0, "cannot write %s\n", tmp); return 0; }
    fprintf(f, "# %s: settings. The settings menu (Esc, or Back + Start)\n"
               "# writes this file; you can also edit it while the game is closed.\n", game_title());
    for (int i = 0; i < g_nset; i++) fprintf(f, "%s = %s\n", g_set[i].key, g_set[i].val);
    if (file_commit(f, tmp, g_path, 1, 0)) return 1;
    LOG(0, "cannot write %s\n", g_path); return 0;
}

const char *setting_get(const char *key, const char *dflt) {
    settings_load();
    for (int i = 0; i < g_nset; i++) if (!strcmp(g_set[i].key, key)) return g_set[i].val;
    return dflt;
}
int setting_int(const char *key, int dflt) {
    const char *v = setting_get(key, NULL);
    return v && *v ? atoi(v) : dflt;
}
void setting_set(const char *key, const char *val) {
    for (int i = 0; i < g_nset; i++)
        if (!strcmp(g_set[i].key, key)) { snprintf(g_set[i].val, sizeof g_set[i].val, "%s", val); return; }
    if (g_nset >= MAX_SET) return;
    snprintf(g_set[g_nset].key, sizeof g_set[g_nset].key, "%s", key);
    snprintf(g_set[g_nset].val, sizeof g_set[g_nset].val, "%s", val);
    g_nset++;
}
void setting_set_int(const char *key, int v) { char b[16]; snprintf(b, sizeof b, "%d", v); setting_set(key, b); }
int settings_text(char *buf, int n) {   /* every setting as "key=value" lines (clips.c keeps them with a clip) */
    settings_load();
    int used = 0; if (n > 0) buf[0] = 0;
    for (int i = 0; i < g_nset && used < n; i++) { int w = snprintf(buf + used, (size_t)(n - used), "%s=%s\n", g_set[i].key, g_set[i].val); if (w < 0 || w >= n - used) break; used += w; }
    return used;
}

/* The language the game starts in: the DS's own language setting (user settings at 027FFC80 +0x64, bits 0-2), by which
 * the cartridge picks its text: 1 English, 2 French, 3 German, 4 Italian, 5 Spanish. (The European cartridges carry the
 * five; the USA ones English, French and Spanish.) Settings > Gameplay > Language, "language" in settings.ini (auto, en,
 * fr, de, it, es; also the English names); 0 automatic: the computer's own language. It takes effect the next time the
 * game starts. ST_LANG or PH_LANGUAGE for test runs. */
int g_language_boot = -1;   /* 0 Automatic, 1..5 as the DS numbers them: the one this run started with */
int language_count(void) { return 6; }   /* (with Automatic) */
const char *language_key(void) { return "language"; }
static const char k_lang_keys[6][5] = {"auto", "en", "fr", "de", "it", "es"};
const char *language_setting_name(int i) { return k_lang_keys[i < 0 || i > 5 ? 0 : i]; }
static int language_parse(const char *v) {
    static const char full[6][10] = {"Automatic", "English", "French", "German", "Italian", "Spanish"};
    if (!v || !*v) return -1;
    if (*v >= '0' && *v <= '5' && !v[1]) return *v - '0';
    for (int i = 0; i < 6; i++) if (!strcmp(v, full[i]) || !strncmp(v, k_lang_keys[i], i ? 2 : 4)) return i;
    return -1;
}
int language_choice(void) {
    extern int g_control;
    int v = language_parse(getenv("ST_LANG"));
    if (v < 0) v = language_parse(getenv("PH_LANGUAGE"));
    if (v < 0) v = language_parse(setting_get("language", ""));
    return v < 0 ? g_control != 0 : v;   /* (tests: English unless told) */
}
int os_language(void) {   /* the computer's language, as the DS numbers it (English when the game hasn't it) */
#ifdef _WIN32
    switch (GetUserDefaultUILanguage() & 0x3FF) {
    case LANG_FRENCH: return 2;
    case LANG_GERMAN: return 3;
    case LANG_ITALIAN: return 4;
    case LANG_SPANISH: return 5;
    }
#else
    const char *k[] = {"LANGUAGE", "LC_ALL", "LC_MESSAGES", "LANG"};
    for (int i = 0; i < 4; i++) {
        const char *v = getenv(k[i]);
        if (!v || !*v || !strcmp(v, "C") || !strcmp(v, "POSIX")) continue;
        for (int l = 1; l < 6; l++) if (!strncmp(v, k_lang_keys[l], 2)) return l;
        return 1;
    }
#endif
    return 1;
}
int language_ds(void) {   /* the DS's language number for the boot (and the menu's "after restart") */
    if (g_language_boot < 0) g_language_boot = language_choice();
    return g_language_boot ? g_language_boot : os_language();
}
int settings_language(void) { return language_ds(); }
const char *language_dir(void) {   /* the folder of the cartridge with that language's messages and menus */
    static const char *const k[] = {"English", "French", "German", "Italian", "Spanish"};
    return k[language_ds() - 1];
}
const char *language_folder(void) {   /* (the name the original port gives it) */
    return language_dir();
}

/* Spirit Tracks' item button (Settings > Gameplay): hold to aim (0) or a press to ready it and the next to use it
 * (1, Toggle); the aimed reticle's speed with the stick (0 slow, 1 normal, 2 fast) */
int g_item_toggle, g_aim_speed = 1;
/* the shops' counter and the train cars' screens: 0 the game's own, as on the DS (this remaster's default: the same game,
 * sharper); 1 the port's boards, all on one screen */
int g_boards;

/* starting the program again (a new save profile): the same command line */
int g_saved_argc; char **g_saved_argv;
/* Spirit Tracks' Music / Sound effects volumes, 0..100 (st_sound.c; kept here, outside the save states) */
int g_snd_music = 100, g_snd_sfx = 100;
void program_restart(void) {
    void save_flush_last(void); save_flush_last();
#ifdef _WIN32
    wchar_t exe[1024]; GetModuleFileNameW(NULL, exe, 1024);
    STARTUPINFOW si; PROCESS_INFORMATION pi; memset(&si, 0, sizeof si); si.cb = sizeof si;
    if (CreateProcessW(exe, GetCommandLineW(), NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi)) {
        CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
    }
    exit(0);
#else
    if (g_saved_argv) execv("/proc/self/exe", g_saved_argv);
    exit(0);
#endif
}

