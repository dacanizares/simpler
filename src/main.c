// Flat Video Editor
//
//   video gui [PROJECT]   graphical editor
//   video COMMAND ...     command-line editing (see `video help`)

#include <string.h>
#include "cli.h"
#include "gui.h"

int main(int argc, char **argv)
{
    bool wants_gui = argc >= 2 && strcmp(argv[1], "gui") == 0;
    if (wants_gui) {
        const char *project_dir = argc >= 3 ? argv[2] : NULL;
        return Editor_Run(project_dir);
    }
    return Cli_Run(argc, argv);
}
