#pragma once
// Minimal INI document that remembers every line it read.
//
// Saving an Ini that was loaded from disk keeps comments, blank lines and keys
// the application does not know about, so hand edits are never thrown away.
//
// Syntax:  [section]   key=value   ; comment   # comment
// Keys and values are trimmed. Values are literal (no quoting, no escapes).

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum {
    EIni_Line_Blank,
    EIni_Line_Comment,
    EIni_Line_Section,
    EIni_Line_Pair
} EIni_Line;

typedef struct {
    EIni_Line   type;
    char        *section;   // Section this line belongs to ("" before the first header)
    char        *key;       // Pair only
    char        *value;     // Pair only
    char        *text;      // Comment text, or section name for headers
} Ini_Line;

typedef struct {
    Ini_Line    *lines;
    int         count;
    int         cap;
} Ini;

void        Ini_Init(Ini *ini);
void        Ini_Free(Ini *ini);
bool        Ini_Parse(Ini *ini, const char *text);
bool        Ini_Load(Ini *ini, const char *path);
bool        Ini_LoadOrEmpty(Ini *ini, const char *path);
char       *Ini_Serialize(const Ini *ini);
bool        Ini_Save(const Ini *ini, const char *path);

const char *Ini_Get(const Ini *ini, const char *section, const char *key);
const char *Ini_GetOr(const Ini *ini, const char *section, const char *key, const char *fallback);
bool        Ini_GetInt64(const Ini *ini, const char *section, const char *key, int64_t *out);
bool        Ini_HasSection(const Ini *ini, const char *section);

void        Ini_Set(Ini *ini, const char *section, const char *key, const char *value);
void        Ini_SetInt64(Ini *ini, const char *section, const char *key, int64_t value);
void        Ini_Remove(Ini *ini, const char *section, const char *key);
void        Ini_ClearSection(Ini *ini, const char *section);
// Removes the section header and every line up to the next section (an explicit deletion).
void        Ini_RemoveSection(Ini *ini, const char *section);
void        Ini_EnsureSection(Ini *ini, const char *section);
