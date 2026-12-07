#include <dlfcn.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/wait.h>

extern char** environ;

int main(int argc, char* argv[])
{
    if (argc == 1) {
        const char* helper = getenv("MILLENNIUM_HOOK_HELPER_PATH");
        if (!helper || getenv("DYLD_INSERT_LIBRARIES") || !dlopen(helper, RTLD_NOW)) return 1;
        puts(helper);
        return 0;
    }

    if (!dlopen(argv[1], RTLD_NOW) || !getenv("MILLENNIUM_HOOK_HELPER_PATH")) return 1;
    puts("ready");
    fflush(stdout);
    while (getchar() == '\n') {
        pid_t child;
        char* args[] = { argv[2], NULL };
        if (posix_spawn(&child, args[0], NULL, NULL, args, environ) != 0) return 1;
        int status;
        if (waitpid(child, &status, 0) != child || !WIFEXITED(status) || WEXITSTATUS(status) != 0) return 1;
    }
    return 0;
}
