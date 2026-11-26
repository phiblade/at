#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(int argc, char **argv)
{
    const char usage[] = "Usage: at --help\n";

    if (argc == 2 && strcmp(argv[1], "--help") == 0) {
        puts("at language compiler\n");
        fputs(usage, stdout);
        return EXIT_SUCCESS;
    }

    fputs(usage, stderr);
    return EXIT_FAILURE;
}
