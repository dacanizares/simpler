#pragma once
#ifndef IDE_SYNTAX_HL
 #include "__core.h"
#endif

// > SUBMODULE: TEXT
// Internal helpers for editing UTF-8 text buffers by byte offset.
// `size` is the length of the text in bytes (without the NUL). The text is
// expected to be valid UTF-8; with invalid bytes the helpers still never loop
// or read past `size` (a stray continuation byte stays with the byte before it).

// > UTF-8 BOUNDARIES
bool GUI_Utf8IsContinuation(char byte);
int  GUI_Utf8Next(const char *text, int size, int offset);
int  GUI_Utf8Prev(const char *text, int size, int offset);
int  GUI_Utf8Floor(const char *text, int size, int offset);
void GUI_Utf8SnapRange(const char *text, int size, int *start, int *end);
bool GUI_Utf8IsLatin1Printable(int codepoint);
// > WORDS
int  GUI_TextWordPrev(const char *text, int size, int offset);
int  GUI_TextWordNext(const char *text, int size, int offset);
int  GUI_TextClassAt(const char *text, int size, int offset);
void GUI_TextWordAt(const char *text, int size, int offset, int *start, int *end);
// > BUFFER MUTATIONS
int  GUI_TextReplace(char *buffer, int buffer_size, int start, int end, const char *insert, int insert_size);
int  GUI_TextInsert(char *buffer, int buffer_size, int offset, const char *insert, int insert_size);
int  GUI_TextErase(char *buffer, int buffer_size, int start, int end);


// > IMPLEMENTATION
#ifdef IMPLEMENT_ALL

// True for the 10xxxxxx bytes that continue a multibyte sequence.
bool GUI_Utf8IsContinuation(char byte)
{
    return ((unsigned char)byte & 0xC0) == 0x80;
}

// Boundary after the codepoint that starts at or contains `offset`.
// Returns `size` at the end of the text.
int GUI_Utf8Next(const char *text, int size, int offset)
{
    if (offset < 0) return 0;
    if (offset >= size) return size;
    int next = offset + 1;
    while (next < size && GUI_Utf8IsContinuation(text[next])) next++;
    return next;
}

// Boundary of the codepoint before `offset` (or the start of the codepoint
// that contains it). Returns 0 at the start.
int GUI_Utf8Prev(const char *text, int size, int offset)
{
    if (offset > size) offset = size;
    if (offset <= 0) return 0;
    int prev = offset - 1;
    while (prev > 0 && GUI_Utf8IsContinuation(text[prev])) prev--;
    return prev;
}

// Nearest boundary at or before `offset`, clamped to [0, size].
int GUI_Utf8Floor(const char *text, int size, int offset)
{
    if (offset <= 0) return 0;
    if (offset >= size) return size;
    while (offset > 0 && GUI_Utf8IsContinuation(text[offset])) offset--;
    return offset;
}

// Orders and clamps the byte range [start, end) and widens it to codepoint
// boundaries, so it never cuts a multibyte sequence. An empty range stays
// empty, at the boundary at or before it.
void GUI_Utf8SnapRange(const char *text, int size, int *start, int *end)
{
    if (*start > *end) {
        int swap = *start;
        *start = *end;
        *end = swap;
    }
    if (*start == *end) {
        *start = GUI_Utf8Floor(text, size, *start);
        *end = *start;
        return;
    }
    *start = GUI_Utf8Floor(text, size, *start);
    *end = IntMax(0, IntMin(*end, size));
    int floor_end = GUI_Utf8Floor(text, size, *end);
    *end = (floor_end == *end) ? floor_end : GUI_Utf8Next(text, size, floor_end);
}

// True for the codepoints a text input accepts and the default font loads:
// printable Latin-1 (32-126 and 160-255) and U+20AC (€).
bool GUI_Utf8IsLatin1Printable(int codepoint)
{
    return (codepoint >= 32 && codepoint <= 126)
        || (codepoint >= 160 && codepoint <= 255)
        || codepoint == 0x20AC;
}

// Replaces the bytes [start, end) of the NUL-terminated `buffer` with
// `insert_size` bytes of `insert`. The range is snapped to codepoint
// boundaries; what does not fit in `buffer_size` (NUL included) is cut at a
// codepoint boundary. Returns the offset right after the inserted text.
int GUI_TextReplace(char *buffer, int buffer_size, int start, int end, const char *insert, int insert_size)
{
    int size = StringSize(buffer);
    GUI_Utf8SnapRange(buffer, size, &start, &end);

    int room = (buffer_size - 1) - (size - (end - start));
    if (insert_size > room) {
        insert_size = GUI_Utf8Floor(insert, insert_size, IntMax(0, room));
    }

    // Move the tail (and its NUL), then copy the new bytes in
    memmove(buffer + start + insert_size, buffer + end, (size_t)(size - end + 1));
    if (insert_size > 0) {
        memcpy(buffer + start, insert, (size_t)insert_size);
    }
    return start + insert_size;
}

// Inserts at `offset`. Returns the offset after the inserted text.
int GUI_TextInsert(char *buffer, int buffer_size, int offset, const char *insert, int insert_size)
{
    return GUI_TextReplace(buffer, buffer_size, offset, offset, insert, insert_size);
}

// Erases [start, end), widened to whole codepoints. Returns where it started.
int GUI_TextErase(char *buffer, int buffer_size, int start, int end)
{
    return GUI_TextReplace(buffer, buffer_size, start, end, "", 0);
}

// Start of the word before `offset` (Ctrl+Left): skips the spaces before it,
// then the run of codepoints of the same class (GUI_TextClassAt), a word or a
// run of signs.
int GUI_TextWordPrev(const char *text, int size, int offset)
{
    offset = GUI_Utf8Floor(text, size, Clamp(offset, 0, size));
    while (offset > 0 && text[offset - 1] == ' ') offset--;
    int kind = offset > 0 ? GUI_TextClassAt(text, size, GUI_Utf8Prev(text, size, offset)) : -1;
    while (offset > 0 && GUI_TextClassAt(text, size, GUI_Utf8Prev(text, size, offset)) == kind)
        offset = GUI_Utf8Prev(text, size, offset);
    return offset;
}

// End of the word after `offset` (Ctrl+Right): skips the spaces after it,
// then the run of codepoints of the same class, a word or a run of signs.
int GUI_TextWordNext(const char *text, int size, int offset)
{
    offset = GUI_Utf8Floor(text, size, Clamp(offset, 0, size));
    while (offset < size && text[offset] == ' ') offset++;
    int kind = GUI_TextClassAt(text, size, offset);
    while (offset < size && GUI_TextClassAt(text, size, offset) == kind)
        offset = GUI_Utf8Next(text, size, offset);
    return offset;
}

// Class of the codepoint that starts at `offset`, for double-click: 2 for
// letters and digits (ASCII or Latin-1), 1 for any other sign, 0 for a
// space and -1 past the end.
int GUI_TextClassAt(const char *text, int size, int offset)
{
    if (offset < 0 || offset >= size) return -1;
    int codepoint_size  = 0;
    int c               = GetCodepointNext(text + offset, &codepoint_size);
    if (c == ' ') return 0;
    bool letter =   (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                    (c >= 0xC0 && c <= 0xFF && c != 0xD7 && c != 0xF7);    // Not × or ÷
    return letter ? 2 : 1;
}

// Range [start, end) of the run of codepoints of the same class around the
// boundary `offset` (double-click): a word, a run of signs or of spaces. When
// the codepoints on each side differ, a word wins over a sign and a sign over
// a space.
void GUI_TextWordAt(const char *text, int size, int offset, int *start, int *end)
{
    offset      = GUI_Utf8Floor(text, size, Clamp(offset, 0, size));
    int before  = offset > 0 ? GUI_TextClassAt(text, size, GUI_Utf8Prev(text, size, offset)) : -1;
    int kind    = IntMax(before, GUI_TextClassAt(text, size, offset));
    *start  = offset;
    *end    = offset;
    if (kind < 0) return;   // Empty text
    while (*start > 0 && GUI_TextClassAt(text, size, GUI_Utf8Prev(text, size, *start)) == kind)
        *start = GUI_Utf8Prev(text, size, *start);
    while (GUI_TextClassAt(text, size, *end) == kind)
        *end = GUI_Utf8Next(text, size, *end);
}

#endif // IMPLEMENT_ALL
