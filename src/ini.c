#include "ini.h"
#include "util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// > LIFETIME
void Ini_Init(Ini *ini)
{
    ini->lines = NULL;
    ini->count = 0;
    ini->cap   = 0;
}

static void FreeLine(Ini_Line *line)
{
    free(line->section);
    free(line->key);
    free(line->value);
    free(line->text);
}

void Ini_Free(Ini *ini)
{
    for (int i = 0; i < ini->count; i++) FreeLine(&ini->lines[i]);
    free(ini->lines);
    Ini_Init(ini);
}

static Ini_Line *InsertLine(Ini *ini, int index, EIni_Line type, const char *section)
{
    ARRAY_RESERVE_ONE(ini->lines, ini->count, ini->cap);
    memmove(&ini->lines[index + 1], &ini->lines[index], (size_t)(ini->count - index) * sizeof(Ini_Line));
    ini->count++;
    Ini_Line *line  = &ini->lines[index];
    *line           = (Ini_Line){ 0 };
    line->type      = type;
    line->section   = Util_StringDup(section);
    return line;
}
// < LIFETIME

// > PARSE
bool Ini_Parse(Ini *ini, const char *text)
{
    char *copy      = Util_StringDup(text);
    char section[256] = "";
    int line_number = 0;
    bool ok         = true;

    char *cursor = copy;
    while (*cursor != '\0' && ok) {
        char *end = strchr(cursor, '\n');
        char *next = end != NULL ? end + 1 : cursor + strlen(cursor);
        if (end != NULL) *end = '\0';
        line_number++;

        char *raw = Util_Trim(cursor);
        if (raw[0] == '\0') {
            InsertLine(ini, ini->count, EIni_Line_Blank, section);
        } else if (raw[0] == ';' || raw[0] == '#') {
            Ini_Line *line = InsertLine(ini, ini->count, EIni_Line_Comment, section);
            line->text = Util_StringDup(raw);
        } else if (raw[0] == '[') {
            char *close = strchr(raw, ']');
            if (close == NULL) {
                Error_Set("line %d: section header without ']'", line_number);
                ok = false;
                break;
            }
            *close = '\0';
            Util_CopyString(section, sizeof(section), Util_Trim(raw + 1));
            Ini_Line *line = InsertLine(ini, ini->count, EIni_Line_Section, section);
            line->text = Util_StringDup(section);
        } else {
            char *equals = strchr(raw, '=');
            if (equals == NULL) {
                Error_Set("line %d: expected key=value, got '%s'", line_number, raw);
                ok = false;
                break;
            }
            *equals = '\0';
            Ini_Line *line = InsertLine(ini, ini->count, EIni_Line_Pair, section);
            line->key   = Util_StringDup(Util_Trim(raw));
            line->value = Util_StringDup(Util_Trim(equals + 1));
        }
        cursor = next;
    }
    free(copy);
    return ok;
}

bool Ini_Load(Ini *ini, const char *path)
{
    char *text = Util_ReadFile(path, NULL);
    if (text == NULL) return false;
    Ini_Init(ini);
    bool ok = Ini_Parse(ini, text);
    free(text);
    if (!ok) {
        char reason[512];
        Util_CopyString(reason, sizeof(reason), Error_Get());
        Error_Set("%s: %s", path, reason);
        Ini_Free(ini);
    }
    return ok;
}

bool Ini_LoadOrEmpty(Ini *ini, const char *path)
{
    if (!Util_FileExists(path)) {
        Ini_Init(ini);
        return true;
    }
    return Ini_Load(ini, path);
}
// < PARSE

// > SERIALIZE
char *Ini_Serialize(const Ini *ini)
{
    size_t cap  = 1024;
    size_t used = 0;
    char *out   = malloc(cap);
    out[0] = '\0';

    for (int i = 0; i < ini->count; i++) {
        const Ini_Line *line = &ini->lines[i];
        char piece[4096];
        switch (line->type) {
        case EIni_Line_Blank:   snprintf(piece, sizeof(piece), "\n"); break;
        case EIni_Line_Comment: snprintf(piece, sizeof(piece), "%s\n", line->text); break;
        case EIni_Line_Section: snprintf(piece, sizeof(piece), "[%s]\n", line->text); break;
        case EIni_Line_Pair:    snprintf(piece, sizeof(piece), "%s=%s\n", line->key, line->value); break;
        }
        size_t length = strlen(piece);
        while (used + length + 1 > cap) { cap *= 2; out = realloc(out, cap); }
        memcpy(out + used, piece, length + 1);
        used += length;
    }
    return out;
}

bool Ini_Save(const Ini *ini, const char *path)
{
    char *text  = Ini_Serialize(ini);
    bool ok     = Util_WriteFileAtomic(path, text, strlen(text));
    free(text);
    return ok;
}
// < SERIALIZE

// > QUERIES
static int FindPair(const Ini *ini, const char *section, const char *key)
{
    for (int i = 0; i < ini->count; i++) {
        const Ini_Line *line = &ini->lines[i];
        bool match = line->type == EIni_Line_Pair && strcmp(line->section, section) == 0 && strcmp(line->key, key) == 0;
        if (match) return i;
    }
    return -1;
}

const char *Ini_Get(const Ini *ini, const char *section, const char *key)
{
    int index = FindPair(ini, section, key);
    return index >= 0 ? ini->lines[index].value : NULL;
}

const char *Ini_GetOr(const Ini *ini, const char *section, const char *key, const char *fallback)
{
    const char *value = Ini_Get(ini, section, key);
    return value != NULL ? value : fallback;
}

bool Ini_GetInt64(const Ini *ini, const char *section, const char *key, int64_t *out)
{
    const char *value = Ini_Get(ini, section, key);
    return value != NULL && Util_ParseInt64(value, out);
}

bool Ini_HasSection(const Ini *ini, const char *section)
{
    for (int i = 0; i < ini->count; i++) {
        if (ini->lines[i].type == EIni_Line_Section && strcmp(ini->lines[i].text, section) == 0) return true;
    }
    return false;
}
// < QUERIES

// > EDITS
void Ini_EnsureSection(Ini *ini, const char *section)
{
    if (Ini_HasSection(ini, section)) return;
    bool needs_gap = ini->count > 0 && ini->lines[ini->count - 1].type != EIni_Line_Blank;
    if (needs_gap) InsertLine(ini, ini->count, EIni_Line_Blank, "");
    Ini_Line *line = InsertLine(ini, ini->count, EIni_Line_Section, section);
    line->text = Util_StringDup(section);
}

// Index just after the last pair (or header) of `section`, so new keys stay grouped.
static int SectionInsertIndex(const Ini *ini, const char *section)
{
    int index = -1;
    for (int i = 0; i < ini->count; i++) {
        const Ini_Line *line = &ini->lines[i];
        bool is_header = line->type == EIni_Line_Section && strcmp(line->text, section) == 0;
        bool is_pair   = line->type == EIni_Line_Pair && strcmp(line->section, section) == 0;
        if (is_header || is_pair) index = i + 1;
    }
    return index;
}

void Ini_Set(Ini *ini, const char *section, const char *key, const char *value)
{
    int index = FindPair(ini, section, key);
    if (index >= 0) {
        free(ini->lines[index].value);
        ini->lines[index].value = Util_StringDup(value);
        return;
    }
    Ini_EnsureSection(ini, section);
    int insert_at   = SectionInsertIndex(ini, section);
    Ini_Line *line  = InsertLine(ini, insert_at, EIni_Line_Pair, section);
    line->key       = Util_StringDup(key);
    line->value     = Util_StringDup(value);
}

void Ini_SetInt64(Ini *ini, const char *section, const char *key, int64_t value)
{
    char text[32];
    snprintf(text, sizeof(text), "%lld", (long long)value);
    Ini_Set(ini, section, key, text);
}

static void RemoveLine(Ini *ini, int index)
{
    FreeLine(&ini->lines[index]);
    memmove(&ini->lines[index], &ini->lines[index + 1], (size_t)(ini->count - index - 1) * sizeof(Ini_Line));
    ini->count--;
}

void Ini_Remove(Ini *ini, const char *section, const char *key)
{
    int index;
    while ((index = FindPair(ini, section, key)) >= 0) RemoveLine(ini, index);
}

void Ini_ClearSection(Ini *ini, const char *section)
{
    for (int i = ini->count - 1; i >= 0; i--) {
        bool is_pair = ini->lines[i].type == EIni_Line_Pair && strcmp(ini->lines[i].section, section) == 0;
        if (is_pair) RemoveLine(ini, i);
    }
}

void Ini_RemoveSection(Ini *ini, const char *section)
{
    for (int i = 0; i < ini->count; i++) {
        if (ini->lines[i].type != EIni_Line_Section || strcmp(ini->lines[i].text, section) != 0) continue;
        int end = i + 1;
        while (end < ini->count && ini->lines[end].type != EIni_Line_Section) end++;
        for (int j = end - 1; j >= i; j--) RemoveLine(ini, j);
        i--;
    }
}
// < EDITS
