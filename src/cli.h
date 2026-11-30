#pragma once
// Command-line interface over the editing engine. See docs/cli.md.

// Exit codes
#define CLI_OK              0
#define CLI_FAILED          1   // Operation failed (not found, invalid input, I/O)
#define CLI_USAGE           2   // Bad command line
#define CLI_INVALID         3   // `project validate` found problems
#define CLI_EXPORT_FAILED   4   // FFmpeg export failed or was cancelled

int     Cli_Run(int argc, char **argv);
void    Cli_PrintUsage(void);
