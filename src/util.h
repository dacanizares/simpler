#pragma once
// Small helpers shared by the engine: errors, strings, paths and files.
// Nothing here knows about video; everything is plain POSIX C.

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define PATH_LEN    1024
#define ID_LEN      64
#define NAME_LEN    128

// Every engine module operates on a Project (defined in project.h).
typedef struct Project Project;

// > ERRORS
// Engine functions return false and leave a human-readable message here.
// The buffer is per-thread so background jobs do not clobber the GUI's errors.
void        Error_Set(const char *fmt, ...);
const char *Error_Get(void);

// > STRINGS
void        Util_CopyString(char *dst, size_t size, const char *src);
char       *Util_StringDup(const char *src);
char       *Util_Trim(char *text);
bool        Util_ParseInt64(const char *text, int64_t *out);
bool        Util_ParseInt(const char *text, int *out);
bool        Util_ParseTimeMs(const char *text, int64_t *out_ms);
void        Util_FormatMs(char *out, size_t size, int64_t ms);
bool        Util_IsValidId(const char *id);
void        Util_MakeIdFrom(char *out, size_t size, const char *text);

// > PATHS
bool        Util_IsAbsolutePath(const char *path);
void        Util_JoinPath(char *out, size_t size, const char *dir, const char *path);
void        Util_NormalizePath(char *path);
bool        Util_AbsolutePath(char *out, size_t size, const char *path);
void        Util_RelativePath(char *out, size_t size, const char *from_dir, const char *to_path);
const char *Util_BaseName(const char *path);
void        Util_StemName(char *out, size_t size, const char *path);
void        Util_DirName(char *out, size_t size, const char *path);
bool        Util_HasExtension(const char *path, const char *ext);

// > FILES
bool        Util_FileExists(const char *path);
bool        Util_DirExists(const char *path);
bool        Util_MakeDirs(const char *path);
char       *Util_ReadFile(const char *path, size_t *out_size);
bool        Util_WriteFileAtomic(const char *path, const char *data, size_t size);
bool        Util_CopyFile(const char *src, const char *dst);
bool        Util_RemoveFile(const char *path);
int         Util_ListFiles(const char *dir, const char *ext, char ***out_names);
void        Util_FreeList(char **names, int count);
int64_t     Util_FileMtime(const char *path);

// > HASH
void        Util_Sha256Hex(const void *data, size_t size, char out[65]);
bool        Util_RandomHex(char *out, size_t count);

// > TIME
double      Util_NowSeconds(void);
void        Util_SleepMs(int ms);

// > DYNAMIC ARRAYS
// Grows `array` (with `count` and `cap` fields) so one more element fits.
#define ARRAY_RESERVE_ONE(array, count, cap) \
    do { \
        if ((count) >= (cap)) { \
            int new_cap_ = (cap) == 0 ? 16 : (cap) * 2; \
            void *grown_ = realloc((array), (size_t)new_cap_ * sizeof(*(array))); \
            if (grown_ == NULL) { fprintf(stderr, "out of memory\n"); exit(70); } \
            (array) = grown_; \
            (cap) = new_cap_; \
        } \
    } while (0)
