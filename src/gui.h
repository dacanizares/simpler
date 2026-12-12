#pragma once
// Graphical editor built with raylib + imKairos' immediate-mode GUI.
// It is only a view over the engine: every edit goes through the same
// project/media/block/timeline functions the CLI uses, and is saved immediately.

#include <stdbool.h>

int     Editor_Run(const char *project_dir);
