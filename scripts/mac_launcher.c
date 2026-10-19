/* Native Launch Services entrypoint for the private Mac application. */
#include <limits.h>
#include <mach-o/dyld.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

int main(int argc, char** argv)
{
    char path[PATH_MAX];
    uint32_t size = sizeof(path);
    if (_NSGetExecutablePath(path, &size) != 0) return 1;
    char* name = strrchr(path, '/');
    if (!name || (size_t)(name + 1 - path) + sizeof("launch.sh") > sizeof(path)) return 1;
    strcpy(name + 1, "launch.sh");
    char** arguments = calloc((size_t)argc + 2, sizeof(char*));
    if (!arguments) return 1;
    arguments[0] = "/bin/sh";
    arguments[1] = path;
    for (int i = 1; i < argc; ++i) arguments[i + 1] = argv[i];
    execv(arguments[0], arguments);
    perror("Could not launch Pokemon XD");
    free(arguments);
    return 1;
}
