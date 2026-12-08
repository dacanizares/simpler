#pragma once
// A project is a directory. The filesystem is the source of truth; this struct
// is just a cache of it that can be thrown away and reloaded at any time.
//
//   project.ini  media/*.ini  blocks/*.ini  timelines/*.ini  albums/*.ini  cache/  export/

#include <stdbool.h>
#include "album.h"
#include "block.h"
#include "media.h"
#include "tag.h"
#include "timeline.h"
#include "util.h"

struct Project {
    char        root[PATH_LEN];         // Absolute project directory
    char        name[NAME_LEN];
    char        default_timeline[ID_LEN];

    Media       *media;
    int         media_count;
    int         media_cap;

    Block       *blocks;
    int         block_count;
    int         block_cap;

    Timeline    *timelines;
    int         timeline_count;
    int         timeline_cap;

    Album       *albums;                // Sorted by order
    int         album_count;
    int         album_cap;

    Tag         *tags;                  // project.ini [tags], in file order
    int         tag_count;
    int         tag_cap;

    // Files that could not be parsed. They are reported, never rewritten.
    char        **load_issues;
    int         load_issue_count;
    int         load_issue_cap;
};

#define PROJECT_FILE "project.ini"
#define PROJECT_DEFAULT_PASSKEY "123"

bool    Project_Create(const char *dir, const char *name);
bool    Project_Open(Project *project, const char *dir);
bool    Project_Reload(Project *project);
void    Project_Free(Project *project);
bool    Project_Locate(const char *start_dir, char *out_root, size_t size);
void    Project_Path(const Project *project, const char *relative, char *out, size_t size);

// Validation collects human-readable problems. Returns the number of errors.
typedef struct {
    char    **items;
    int     count;
    int     cap;
} Project_Issues;

int     Project_Validate(Project *project, Project_Issues *issues);
void    Project_FreeIssues(Project_Issues *issues);
int64_t Project_Signature(const Project *project);

// The passkey the GUI asks for before opening a project. project.ini keeps only a salted
// SHA-256 ([project] passkey_salt, passkey_sha256); without them the passkey is "123".
// It only reads project.ini, so nothing else is loaded before the check.
bool    Project_CheckPasskey(const char *root, const char *passkey);
bool    Project_SetPasskey(const char *root, const char *old_passkey, const char *new_passkey);
