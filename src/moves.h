#pragma once
// Moves log: every media file move (Media_Move) is written to <project>/moves.ini, which travels
// with the project. Another computer with a copy of the same library replays the moves it has not
// run yet (rename(2) only, never a copy, never overwriting), so heavy libraries never have to be
// copied again. How far the log ran on each computer is kept in cache/moves-local.ini, under the
// computer's /etc/machine-id; it is only a shortcut: every entry is also checked on disk.
//
//   moves.ini              [move.N] time, media, from, to (relative to the project, or absolute)
//   cache/moves-local.ini  [<machine-id>] applied=N, done=list, entry.N=what happened here
//   cache/moves-report.txt conflicts, entries whose file is nowhere, and missing media

#include <stdbool.h>
#include "util.h"

#define MOVES_FILE      "moves.ini"
#define MOVES_LOCAL     "cache/moves-local.ini"
#define MOVES_REPORT    "cache/moves-report.txt"

typedef enum {
    EMove_Done,         // Done on this computer (or the file is already at `to`)
    EMove_Pending,      // The file is at `from` and `to` is free: replaying moves it
    EMove_Conflict,     // Files at both `from` and `to`: someone has to choose
    EMove_Missing,      // The file is at neither place (nor further along the log)
    EMove_Failed        // The rename failed (another disk, permissions): see detail
} EMove_State;

typedef struct {
    int         number;
    char        time[32];
    char        media_id[ID_LEN];
    char        from[PATH_LEN];         // As logged
    char        to[PATH_LEN];
    char        from_path[PATH_LEN];    // Absolute, on this computer
    char        to_path[PATH_LEN];
    EMove_State state;
    bool        moved_now;              // Moved by the last Moves_Apply
    char        detail[PATH_LEN];
} Move_Entry;

typedef struct {
    Move_Entry  *entries;               // In log order
    int         count;
    int         applied;                // Entries 1..applied ran on this computer
    int         pending, conflicts, missing, failed, moved_now;
} Moves;

// Appends one move to the log and marks it done on this computer.
bool        Moves_Record(Project *project, const char *media_id, const char *from_path, const char *to_path);
// Reads the log and finds the state of every entry on this computer (nothing changes on disk).
bool        Moves_Load(Project *project, Moves *moves);
// Replays the pending entries in order, then reloads the state and writes the report. Media
// paths of the project are resolved again. Returns false only when the log cannot be read.
bool        Moves_Apply(Project *project, Moves *moves);
// Marks an entry as done on this computer (a conflict or missing file the user dealt with).
bool        Moves_MarkDone(Project *project, int number);
// cache/moves-report.txt: the problems of `moves` and the media whose file is missing.
bool        Moves_WriteReport(Project *project, const Moves *moves, char *out_path, size_t size);
const char *Moves_StateName(EMove_State state);
void        Moves_Free(Moves *moves);
