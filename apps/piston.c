#include "piston.h"

static void ps(const char *s)
{
    extern void kputs(const char *);
    kputs(s);
}

void piston_command(const char *args)
{
    while (*args == ' ')
        args++;

    if (!*args) {
        ps("Piston - YellowFinOS package manager\n");
        ps("Usage: piston <command>\n");
        ps("  update              Refresh package index\n");
        ps("  search <package>    Search packages\n");
        ps("  intake <package>    Install a package\n");
        ps("  explode <package>   Remove a package\n");
        ps("  upgrade             Upgrade installed packages\n");
        ps("  sys_upgrade         Upgrade YellowfinOS\n");
        ps("  version             Show Piston version\n");
        return;
    }

    if (*args == 'v') {
        ps("Piston 0.1.0\n");
        return;
    }

    if (*args == 'u' && args[1] == 'p') {
        ps("Piston: package index support is not implemented yet.\n");
        return;
    }

    if (*args == 's' && args[1] == 'e') {
        ps("Piston: package search is not implemented yet.\n");
        return;
    }

    if (*args == 'i' && args[1] == 'n') {
        ps("Piston: package intake is not implemented yet.\n");
        return;
    }

    if (*args == 'e' && args[1] == 'x') {
        ps("Piston: package removal is not implemented yet.\n");
        return;
    }

    if (*args == 'u' && args[1] == 'p' && args[2] == 'g') {
        ps("Piston: upgrade support is not implemented yet.\n");
        return;
    }

    if (*args == 's' && args[1] == 'y') {
        ps("Piston: system upgrade is not implemented yet.\n");
        return;
    }

    ps("Piston: unknown command.\n");
}