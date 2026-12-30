#include <dlfcn.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/wait.h>

extern char** environ;

int main(int argc, char* argv[])
{
    if (argc > 1 && !dlopen(argv[1], RTLD_NOW)) return 1;
    if (argc > 3 && !dlopen(argv[3], RTLD_NOW)) return 1;
    const char* inserts = getenv("DYLD_INSERT_LIBRARIES");
    puts(inserts ? inserts : "<unset>");

    if (argc == 1) {
        const char* helper = getenv("MILLENNIUM_HOOK_HELPER_PATH");
        if (!helper || !dlopen(helper, RTLD_NOW)) return 1;
        puts(helper);
        return 0;
    }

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
