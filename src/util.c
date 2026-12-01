#include "util.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

// > ERRORS
static __thread char ERROR_TEXT[1024];

void Error_Set(const char *fmt, ...)
{
    va_list args;
    va_start(args, fmt);
    vsnprintf(ERROR_TEXT, sizeof(ERROR_TEXT), fmt, args);
    va_end(args);
}

const char *Error_Get(void)
{
    return ERROR_TEXT[0] != '\0' ? ERROR_TEXT : "unknown error";
}
// < ERRORS

// > STRINGS
void Util_CopyString(char *dst, size_t size, const char *src)
{
    if (size == 0) return;
    if (src == NULL) src = "";
    size_t length = strlen(src);
    if (length >= size) length = size - 1;
    memmove(dst, src, length);
    dst[length] = '\0';
}

char *Util_StringDup(const char *src)
{
    size_t size = strlen(src) + 1;
    char *copy  = malloc(size);
    if (copy == NULL) { fprintf(stderr, "out of memory\n"); exit(70); }
    memcpy(copy, src, size);
    return copy;
}

char *Util_Trim(char *text)
{
    while (isspace((unsigned char)*text)) text++;
    char *end = text + strlen(text);
    while (end > text && isspace((unsigned char)end[-1])) end--;
    *end = '\0';
    return text;
}

bool Util_ParseInt64(const char *text, int64_t *out)
{
    if (text == NULL || *text == '\0') return false;
    char *end   = NULL;
    errno       = 0;
    long long value = strtoll(text, &end, 10);
    if (errno != 0 || end == text || *end != '\0') return false;
    *out = (int64_t)value;
    return true;
}

bool Util_ParseInt(const char *text, int *out)
{
    int64_t value = 0;
    if (!Util_ParseInt64(text, &value) || value < INT_MIN || value > INT_MAX) return false;
    *out = (int)value;
    return true;
}

// Accepts plain milliseconds ("12500") or clock time ("1:02.5", "0:00:12.500").
bool Util_ParseTimeMs(const char *text, int64_t *out_ms)
{
    if (text == NULL || *text == '\0') return false;
    if (strchr(text, ':') == NULL) return Util_ParseInt64(text, out_ms);

    double parts[3] = { 0 };
    int count = 0;
    const char *cursor = text;
    while (*cursor != '\0' && count < 3) {
        char *end = NULL;
        parts[count++] = strtod(cursor, &end);
        if (end == cursor) return false;
        if (*end == ':') end++;
        else if (*end != '\0') return false;
        cursor = end;
    }
    if (*cursor != '\0') return false;

    double seconds = 0;
    for (int i = 0; i < count; i++) seconds = seconds * 60.0 + parts[i];
    if (seconds < 0) return false;
    *out_ms = (int64_t)(seconds * 1000.0 + 0.5);
    return true;
}

void Util_FormatMs(char *out, size_t size, int64_t ms)
{
    const char *sign = ms < 0 ? "-" : "";
    if (ms < 0) ms = -ms;
    int64_t hours   = ms / 3600000;
    int64_t minutes = (ms / 60000) % 60;
    int64_t seconds = (ms / 1000) % 60;
    int64_t millis  = ms % 1000;
    snprintf(out, size, "%s%lld:%02lld:%02lld.%03lld", sign,
        (long long)hours, (long long)minutes, (long long)seconds, (long long)millis);
}

// IDs become file names, so keep them boring: [A-Za-z0-9_.-], not starting with '.'.
bool Util_IsValidId(const char *id)
{
    size_t length = strlen(id);
    if (length == 0 || length >= ID_LEN || id[0] == '.' || id[0] == '-') return false;
    for (size_t i = 0; i < length; i++) {
        unsigned char c = (unsigned char)id[i];
        bool allowed = isalnum(c) || c == '_' || c == '-' || c == '.';
        if (!allowed) return false;
    }
    return true;
}

void Util_MakeIdFrom(char *out, size_t size, const char *text)
{
    size_t used = 0;
    for (const char *c = text; *c != '\0' && used + 1 < size && used + 1 < ID_LEN - 8; c++) {
        unsigned char ch = (unsigned char)*c;
        if (isalnum(ch))                       out[used++] = (char)tolower(ch);
        else if (used > 0 && out[used-1] != '_') out[used++] = '_';
    }
    while (used > 0 && out[used-1] == '_') used--;
    if (used == 0) { Util_CopyString(out, size, "item"); return; }
    out[used] = '\0';
}
// < STRINGS

// > PATHS
bool Util_IsAbsolutePath(const char *path)
{
    return path[0] == '/';
}

void Util_JoinPath(char *out, size_t size, const char *dir, const char *path)
{
    if (Util_IsAbsolutePath(path) || dir == NULL || dir[0] == '\0') {
        Util_CopyString(out, size, path);
        return;
    }
    size_t dir_length = strlen(dir);
    bool has_slash = dir_length > 0 && dir[dir_length - 1] == '/';
    char joined[PATH_LEN * 2];
    snprintf(joined, sizeof(joined), "%s%s%s", dir, has_slash ? "" : "/", path);
    Util_CopyString(out, size, joined);
}

// Collapses "//", "/./" and "dir/.." without touching the filesystem.
void Util_NormalizePath(char *path)
{
    bool absolute = path[0] == '/';
    char *parts[256];
    int count = 0;
    char copy[PATH_LEN * 2];
    Util_CopyString(copy, sizeof(copy), path);

    for (char *token = strtok(copy, "/"); token != NULL && count < 256; token = strtok(NULL, "/")) {
        if (strcmp(token, ".") == 0) continue;
        if (strcmp(token, "..") == 0) {
            bool can_pop = count > 0 && strcmp(parts[count - 1], "..") != 0;
            if (can_pop)            count--;
            else if (!absolute)     parts[count++] = token;
            continue;
        }
        parts[count++] = token;
    }

    char result[PATH_LEN * 2] = { 0 };
    size_t used = 0;
    if (absolute) result[used++] = '/';
    for (int i = 0; i < count; i++) {
        int written = snprintf(result + used, sizeof(result) - used, "%s%s", i > 0 ? "/" : "", parts[i]);
        if (written < 0) break;
        used += (size_t)written;
        if (used >= sizeof(result)) break;
    }
    if (used == 0) Util_CopyString(result, sizeof(result), ".");
    Util_CopyString(path, PATH_LEN, result);
}

bool Util_AbsolutePath(char *out, size_t size, const char *path)
{
    char joined[PATH_LEN];
    if (Util_IsAbsolutePath(path)) {
        Util_CopyString(joined, sizeof(joined), path);
    } else {
        char cwd[PATH_LEN];
        if (getcwd(cwd, sizeof(cwd)) == NULL) {
            Error_Set("cannot read current directory: %s", strerror(errno));
            return false;
        }
        Util_JoinPath(joined, sizeof(joined), cwd, path);
    }
    Util_NormalizePath(joined);
    Util_CopyString(out, size, joined);
    return true;
}

// Both inputs must be absolute and normalized. Result never ends with '/'.
void Util_RelativePath(char *out, size_t size, const char *from_dir, const char *to_path)
{
    size_t common = 0;
    size_t i = 0;
    while (from_dir[i] != '\0' && from_dir[i] == to_path[i]) {
        if (from_dir[i] == '/') common = i;
        i++;
    }
    bool from_ended = from_dir[i] == '\0' && (to_path[i] == '/' || to_path[i] == '\0');
    if (from_ended) common = i;

    char result[PATH_LEN * 2] = { 0 };
    size_t used = 0;
    // Each remaining directory in from_dir becomes "..".
    const char *rest_from = from_dir + common;
    for (const char *c = rest_from; *c != '\0'; c++) {
        bool starts_part = (*c != '/') && (c == rest_from || c[-1] == '/');
        if (starts_part) used += (size_t)snprintf(result + used, sizeof(result) - used, "../");
    }
    const char *rest_to = to_path + common;
    while (*rest_to == '/') rest_to++;
    snprintf(result + used, sizeof(result) - used, "%s", rest_to);

    size_t length = strlen(result);
    while (length > 0 && result[length - 1] == '/') result[--length] = '\0';
    if (length == 0) Util_CopyString(result, sizeof(result), ".");
    Util_CopyString(out, size, result);
}

const char *Util_BaseName(const char *path)
{
    const char *slash = strrchr(path, '/');
    return slash != NULL ? slash + 1 : path;
}

void Util_StemName(char *out, size_t size, const char *path)
{
    Util_CopyString(out, size, Util_BaseName(path));
    char *dot = strrchr(out, '.');
    if (dot != NULL && dot != out) *dot = '\0';
}

void Util_DirName(char *out, size_t size, const char *path)
{
    Util_CopyString(out, size, path);
    char *slash = strrchr(out, '/');
    if (slash == NULL)      Util_CopyString(out, size, ".");
    else if (slash == out)  out[1] = '\0';
    else                    *slash = '\0';
}

bool Util_HasExtension(const char *path, const char *ext)
{
    size_t path_length = strlen(path);
    size_t ext_length  = strlen(ext);
    return path_length > ext_length && strcmp(path + path_length - ext_length, ext) == 0;
}
// < PATHS

// > FILES
bool Util_FileExists(const char *path)
{
    struct stat info;
    return stat(path, &info) == 0 && S_ISREG(info.st_mode);
}

bool Util_DirExists(const char *path)
{
    struct stat info;
    return stat(path, &info) == 0 && S_ISDIR(info.st_mode);
}

bool Util_MakeDirs(const char *path)
{
    char partial[PATH_LEN];
    Util_CopyString(partial, sizeof(partial), path);
    for (char *c = partial + 1; ; c++) {
        bool at_end = *c == '\0';
        if (*c == '/' || at_end) {
            char saved = *c;
            *c = '\0';
            if (mkdir(partial, 0755) != 0 && errno != EEXIST) {
                Error_Set("cannot create directory '%s': %s", partial, strerror(errno));
                return false;
            }
            *c = saved;
        }
        if (at_end) break;
    }
    return true;
}

char *Util_ReadFile(const char *path, size_t *out_size)
{
    FILE *file = fopen(path, "rb");
    if (file == NULL) {
        Error_Set("cannot open '%s': %s", path, strerror(errno));
        return NULL;
    }
    size_t cap  = 4096;
    size_t used = 0;
    char *data  = malloc(cap);
    for (;;) {
        if (used + 1 >= cap) { cap *= 2; data = realloc(data, cap); }
        size_t got = fread(data + used, 1, cap - used - 1, file);
        used += got;
        if (got == 0) break;
    }
    bool failed = ferror(file);
    fclose(file);
    if (failed) {
        free(data);
        Error_Set("cannot read '%s'", path);
        return NULL;
    }
    data[used] = '\0';
    if (out_size != NULL) *out_size = used;
    return data;
}

// Writes next to the target and renames, so readers never see half a file.
bool Util_WriteFileAtomic(const char *path, const char *data, size_t size)
{
    char temp_path[PATH_LEN + 32];
    snprintf(temp_path, sizeof(temp_path), "%s.tmp%ld", path, (long)getpid());

    int fd = open(temp_path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) {
        Error_Set("cannot write '%s': %s", temp_path, strerror(errno));
        return false;
    }
    size_t written = 0;
    while (written < size) {
        ssize_t got = write(fd, data + written, size - written);
        if (got < 0) {
            if (errno == EINTR) continue;
            Error_Set("cannot write '%s': %s", temp_path, strerror(errno));
            close(fd);
            unlink(temp_path);
            return false;
        }
        written += (size_t)got;
    }
    fsync(fd);
    close(fd);
    if (rename(temp_path, path) != 0) {
        Error_Set("cannot replace '%s': %s", path, strerror(errno));
        unlink(temp_path);
        return false;
    }
    return true;
}

bool Util_CopyFile(const char *src, const char *dst)
{
    FILE *in = fopen(src, "rb");
    if (in == NULL) {
        Error_Set("cannot open '%s': %s", src, strerror(errno));
        return false;
    }
    char temp_path[PATH_LEN + 32];
    snprintf(temp_path, sizeof(temp_path), "%s.part%ld", dst, (long)getpid());
    FILE *out = fopen(temp_path, "wb");
    if (out == NULL) {
        Error_Set("cannot create '%s': %s", temp_path, strerror(errno));
        fclose(in);
        return false;
    }
    char buffer[1 << 16];
    bool ok = true;
    for (;;) {
        size_t got = fread(buffer, 1, sizeof(buffer), in);
        if (got == 0) { ok = !ferror(in); break; }
        if (fwrite(buffer, 1, got, out) != got) { ok = false; break; }
    }
    fclose(in);
    ok = (fclose(out) == 0) && ok;
    if (!ok || rename(temp_path, dst) != 0) {
        Error_Set("cannot copy '%s' to '%s'", src, dst);
        unlink(temp_path);
        return false;
    }
    return true;
}

bool Util_RemoveFile(const char *path)
{
    if (unlink(path) != 0) {
        Error_Set("cannot remove '%s': %s", path, strerror(errno));
        return false;
    }
    return true;
}

static int CompareNames(const void *a, const void *b)
{
    return strcmp(*(char *const *)a, *(char *const *)b);
}

// Lists regular files in `dir` ending with `ext`, sorted by name. Hidden files are skipped.
int Util_ListFiles(const char *dir, const char *ext, char ***out_names)
{
    *out_names = NULL;
    DIR *handle = opendir(dir);
    if (handle == NULL) return 0;

    char **names = NULL;
    int count = 0, cap = 0;
    struct dirent *entry;
    while ((entry = readdir(handle)) != NULL) {
        if (entry->d_name[0] == '.') continue;
        if (ext != NULL && !Util_HasExtension(entry->d_name, ext)) continue;
        char full[PATH_LEN];
        Util_JoinPath(full, sizeof(full), dir, entry->d_name);
        if (!Util_FileExists(full)) continue;
        ARRAY_RESERVE_ONE(names, count, cap);
        names[count++] = Util_StringDup(entry->d_name);
    }
    closedir(handle);
    if (count > 1) qsort(names, (size_t)count, sizeof(char *), CompareNames);
    *out_names = names;
    return count;
}

void Util_FreeList(char **names, int count)
{
    for (int i = 0; i < count; i++) free(names[i]);
    free(names);
}

int64_t Util_FileMtime(const char *path)
{
    struct stat info;
    if (stat(path, &info) != 0) return 0;
    return (int64_t)info.st_mtim.tv_sec * 1000000000LL + info.st_mtim.tv_nsec;
}
// < FILES

// > TIME
double Util_NowSeconds(void)
{
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (double)now.tv_sec + (double)now.tv_nsec / 1e9;
}

void Util_SleepMs(int ms)
{
    struct timespec wait = { ms / 1000, (long)(ms % 1000) * 1000000L };
    nanosleep(&wait, NULL);
}
// < TIME

// > HASH
// SHA-256 (FIPS 180-4), used to store the project passkey without keeping it in clear text.
static const uint32_t SHA256_K[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2
};

static uint32_t RotateRight(uint32_t value, int bits)
{
    return (value >> bits) | (value << (32 - bits));
}

static void Sha256_Block(uint32_t state[8], const unsigned char block[64])
{
    uint32_t w[64];
    for (int i = 0; i < 16; i++) {
        w[i] = (uint32_t)block[i * 4] << 24 | (uint32_t)block[i * 4 + 1] << 16 | (uint32_t)block[i * 4 + 2] << 8 | (uint32_t)block[i * 4 + 3];
    }
    for (int i = 16; i < 64; i++) {
        uint32_t s0 = RotateRight(w[i - 15], 7) ^ RotateRight(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = RotateRight(w[i - 2], 17) ^ RotateRight(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = state[0], b = state[1], c = state[2], d = state[3];
    uint32_t e = state[4], f = state[5], g = state[6], h = state[7];
    for (int i = 0; i < 64; i++) {
        uint32_t s1    = RotateRight(e, 6) ^ RotateRight(e, 11) ^ RotateRight(e, 25);
        uint32_t ch    = (e & f) ^ (~e & g);
        uint32_t temp1 = h + s1 + ch + SHA256_K[i] + w[i];
        uint32_t s0    = RotateRight(a, 2) ^ RotateRight(a, 13) ^ RotateRight(a, 22);
        uint32_t maj   = (a & b) ^ (a & c) ^ (b & c);
        uint32_t temp2 = s0 + maj;
        h = g; g = f; f = e; e = d + temp1;
        d = c; c = b; b = a; a = temp1 + temp2;
    }
    state[0] += a; state[1] += b; state[2] += c; state[3] += d;
    state[4] += e; state[5] += f; state[6] += g; state[7] += h;
}

void Util_Sha256Hex(const void *data, size_t size, char out[65])
{
    uint32_t state[8] = { 0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19 };
    const unsigned char *bytes = data;
    size_t done = 0;
    for (; done + 64 <= size; done += 64) Sha256_Block(state, bytes + done);

    // Padding: 0x80, zeros, then the length in bits as 64-bit big endian.
    unsigned char tail[128] = { 0 };
    size_t rest = size - done;
    memcpy(tail, bytes + done, rest);
    tail[rest] = 0x80;
    size_t tail_size = rest + 1 + 8 <= 64 ? 64 : 128;
    uint64_t bits = (uint64_t)size * 8;
    for (int i = 0; i < 8; i++) tail[tail_size - 1 - i] = (unsigned char)(bits >> (8 * i));
    Sha256_Block(state, tail);
    if (tail_size == 128) Sha256_Block(state, tail + 64);

    for (int i = 0; i < 8; i++) snprintf(out + i * 8, 9, "%08x", state[i]);
}

// Hex text of `count` random bytes from /dev/urandom (out must hold count * 2 + 1).
bool Util_RandomHex(char *out, size_t count)
{
    unsigned char bytes[64];
    if (count > sizeof(bytes)) count = sizeof(bytes);
    FILE *file = fopen("/dev/urandom", "rb");
    if (file == NULL || fread(bytes, 1, count, file) != count) {
        if (file != NULL) fclose(file);
        Error_Set("cannot read random bytes");
        return false;
    }
    fclose(file);
    for (size_t i = 0; i < count; i++) snprintf(out + i * 2, 3, "%02x", bytes[i]);
    return true;
}
// < HASH
