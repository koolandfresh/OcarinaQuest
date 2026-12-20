#pragma once

// The Windows GUI hides the console by default.
// Developers can request one with --console
// (anywhere on the command line; it is removed before the arguments are
// parsed) or TRIAEVUM_CONSOLE=1: the game attaches to the console of the
// program that started it, or opens its own. Output that is already
// redirected to a file or pipe (scripts, Forge's Play, release probes) stays
// where it goes. Elsewhere the option is accepted and has no effect.
namespace OcarinaQuest {

void AttachDeveloperConsole(int& argc, char** argv);

// Removes every --console from argv (argv[argc] stays nullptr); whether
// there was one.
bool TakeConsoleOption(int& argc, char** argv);

} // namespace OcarinaQuest
