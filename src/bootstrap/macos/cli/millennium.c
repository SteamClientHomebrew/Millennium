// millennium — the macOS command for Millennium. See cli/README.md.

#if !defined(__APPLE__) || !(defined(__aarch64__) || defined(__x86_64__))
#error "millennium targets arm64 and x86_64 macOS."
#endif

#include <CommonCrypto/CommonDigest.h>
#include <copyfile.h>
#include <removefile.h>
#include <crt_externs.h>
#include <dirent.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <libgen.h>
#include <libproc.h>
#include <limits.h>
#include <mach-o/dyld.h>
#include <mach/mach.h>
#include <mach/mach_vm.h>
#include <mach/thread_status.h>
#include <os/log.h>
#include <spawn.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/sysctl.h>
#include <unistd.h>

#include "native.h"

#define STEAM_MAIN_SUFFIX "/Steam.AppBundle/Steam/Contents/MacOS/steam_osx"
#define STEAM_BUNDLE_ID "com.valvesoftware.steam"
#define BOOTSTRAP_NAME "libmillennium_bootstrap.dylib"
#define DEBUG_MARKER ".cef-enable-remote-debugging"
#define PATH_LINK "/usr/local/bin/millennium"
#define AGENT_LABEL "com.millennium.loader"
// The loader thread returns here and faults, which tells load_into it is done. It
// lies in __PAGEZERO: always unmapped, and a valid address on arm64 and x86_64,
// so the fault reports exactly this address on both.
#define RETURN_SENTINEL 0xdead0000ull

extern NDR_record_t NDR_record;

#pragma pack(4)
typedef struct {
    mach_msg_header_t Head;
    mach_msg_body_t body;
    mach_msg_port_descriptor_t thread;
    mach_msg_port_descriptor_t task;
    NDR_record_t NDR;
    exception_type_t exception;
    mach_msg_type_number_t codeCnt;
    int64_t code[2];
    char trailer[64];
} exc_request_t;
#pragma pack()

static const char* runtime_dir(void)
{
    static char dir[PATH_MAX];
    if (!dir[0]) {
        const char* home = getenv("HOME");
        snprintf(dir, sizeof(dir), "%s/Library/Application Support/Millennium/runtime", home ? home : "");
    }
    return dir;
}

static int lock_runtime(const char* runtime, int create)
{
    char path[PATH_MAX];
    snprintf(path, sizeof(path), "%s", runtime);
    // Uninstall removes runtime, so lock its parent.
    char* data_dir = dirname(path);
    if (create) mkpath_np(data_dir, 0755);
    return open(data_dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_EXLOCK);
}

// Match steam_osx by its executable path. /Applications/Steam.app shares the
// bundle id and executable name but is only the launcher, and a CEF helper may
// carry the path in its arguments.
static int is_steam_main(pid_t pid, char* out_path, size_t out_size)
{
    char path[PROC_PIDPATHINFO_MAXSIZE];
    int len = proc_pidpath(pid, path, sizeof(path));
    size_t suffix = strlen(STEAM_MAIN_SUFFIX);
    if (len <= 0 || (size_t)len < suffix || strcmp(path + len - suffix, STEAM_MAIN_SUFFIX) != 0) return 0;
    if (out_path && out_size) snprintf(out_path, out_size, "%s", path);
    return 1;
}

static pid_t find_steam(char* out_path, size_t out_size)
{
    pid_t pids[4096];
    int n = proc_listallpids(pids, sizeof(pids));
    for (int i = 0; i < n; i++) {
        if (pids[i] > 0 && is_steam_main(pids[i], out_path, out_size)) return pids[i];
    }
    return 0;
}

static void drop_debug_marker(const char* steam_path)
{
    char dir[PATH_MAX];
    snprintf(dir, sizeof(dir), "%s", steam_path);
    char marker[PATH_MAX];
    snprintf(marker, sizeof(marker), "%s/%s", dirname(dir), DEBUG_MARKER);
    unlink(marker);  // keep Steam's TCP debug port closed
}

#if defined(__aarch64__)
#define THREAD_FLAVOR ARM_THREAD_STATE64
#else
#define THREAD_FLAVOR x86_THREAD_STATE64
#endif

// Start `th` in pthread_create_from_mach_thread(tid, NULL, dlopen, path), so a
// real pthread with TLS runs dlopen. Its return goes to RETURN_SENTINEL, which
// faults into the exception port and lets load_into reap the thread.
static kern_return_t start_loader_thread(task_t task, thread_act_t th, void* spawn, void* dlopen_fn, mach_vm_address_t path, mach_vm_address_t stack_top)
{
    const uint64_t tid_slot = path + 0x800;  // scratch space in the path's page
#if defined(__aarch64__)
    (void)task;
    arm_thread_state64_t state;
    memset(&state, 0, sizeof(state));
    __darwin_arm_thread_state64_set_pc_fptr(state, spawn);
    state.__x[0] = tid_slot;
    state.__x[1] = 0;
    state.__x[2] = (uint64_t)dlopen_fn;
    state.__x[3] = path;
    state.__lr = RETURN_SENTINEL;
    state.__sp = stack_top;
    return thread_set_state(th, ARM_THREAD_STATE64, (thread_state_t)&state, ARM_THREAD_STATE64_COUNT);
#else
    // The return address lives on the stack; a function entered by `call` sees
    // rsp = 8 (mod 16).
    const uint64_t sentinel = RETURN_SENTINEL;
    const mach_vm_address_t sp = stack_top - sizeof(sentinel);
    mach_vm_write(task, sp, (vm_offset_t)&sentinel, sizeof(sentinel));
    x86_thread_state64_t state;
    memset(&state, 0, sizeof(state));
    state.__rip = (uint64_t)spawn;
    state.__rdi = tid_slot;
    state.__rsi = 0;
    state.__rdx = (uint64_t)dlopen_fn;
    state.__rcx = path;
    state.__rsp = sp;
    return thread_set_state(th, x86_THREAD_STATE64, (thread_state_t)&state, x86_THREAD_STATE64_COUNT);
#endif
}

// A Rosetta-translated task only takes arm64 thread state, so the x86_64 path
// works on Intel Macs but not against a translated Steam.
static int is_translated(pid_t pid)
{
    struct kinfo_proc info;
    size_t size = sizeof(info);
    int mib[] = { CTL_KERN, KERN_PROC, KERN_PROC_PID, pid };
    return sysctl(mib, 4, &info, &size, NULL, 0) == 0 && (info.kp_proc.p_flag & P_TRANSLATED);
}

static int load_into(pid_t pid, const char* dylib)
{
    if (is_translated(pid)) {
        fprintf(stderr, "millennium: Steam (pid %d) runs under Rosetta and cannot be loaded into; quit it and open Steam natively\n", pid);
        return 1;
    }
    if (is_translated(getpid())) {
        fprintf(stderr, "millennium: this command runs under Rosetta; run it natively\n");
        return 1;
    }

    void* dlopen_addr = dlsym(RTLD_DEFAULT, "dlopen");
    void* spawn_addr = dlsym(RTLD_DEFAULT, "pthread_create_from_mach_thread");
    if (!dlopen_addr || !spawn_addr) {
        fprintf(stderr, "millennium: cannot resolve dlopen / pthread_create_from_mach_thread\n");
        return 1;
    }

    mach_port_t task = MACH_PORT_NULL;
    kern_return_t kr = task_for_pid(mach_task_self(), pid, &task);
    if (kr != KERN_SUCCESS) {
        fprintf(stderr, "millennium: task_for_pid(%d) failed: %s — is the binary signed with cs.debugger?\n",
                pid, mach_error_string(kr));
        return 1;
    }

    // the path of the dylib to load; it stays mapped for dlopen to read
    size_t len = strlen(dylib) + 1;
    mach_vm_address_t path_region = 0;
    mach_vm_allocate(task, &path_region, 0x1000, VM_FLAGS_ANYWHERE);
    mach_vm_write(task, path_region, (vm_offset_t)dylib, (mach_msg_type_number_t)len);

    mach_vm_address_t stack = 0;
    mach_vm_allocate(task, &stack, 0x200000, VM_FLAGS_ANYWHERE);

    // a fresh thread, suspended until the fault handler is armed
    thread_act_t th = MACH_PORT_NULL;
    mach_port_t exc = MACH_PORT_NULL;
    exc_request_t req;
    memset(&req, 0, sizeof(req));
    kr = thread_create(task, &th);
    if (kr != KERN_SUCCESS) {
        fprintf(stderr, "millennium: thread_create failed: %s\n", mach_error_string(kr));
        goto done;
    }

    mach_port_allocate(mach_task_self(), MACH_PORT_RIGHT_RECEIVE, &exc);
    mach_port_insert_right(mach_task_self(), exc, exc, MACH_MSG_TYPE_MAKE_SEND);
    thread_set_exception_ports(th, EXC_MASK_BAD_ACCESS | EXC_MASK_BAD_INSTRUCTION, exc,
                               EXCEPTION_DEFAULT | MACH_EXCEPTION_CODES, THREAD_FLAVOR);

    kr = start_loader_thread(task, th, spawn_addr, dlopen_addr, path_region, (stack + 0x200000 - 0x1000) & ~0xFULL);
    if (kr != KERN_SUCCESS) {
        fprintf(stderr, "millennium: thread_set_state failed: %s\n", mach_error_string(kr));
        goto done;
    }
    thread_resume(th);

    // Faulting at the sentinel means pthread_create_from_mach_thread returned and
    // the pthread running dlopen exists; this thread and its stack are done.
    kr = mach_msg(&req.Head, MACH_RCV_MSG | MACH_RCV_TIMEOUT, 0, sizeof(req), exc, 8000, MACH_PORT_NULL);
    if (kr != KERN_SUCCESS) {
        fprintf(stderr, "millennium: the loader thread did not finish: %s\n", mach_error_string(kr));
    } else if (req.exception != EXC_BAD_ACCESS || (uint64_t)req.code[1] != RETURN_SENTINEL) {
        fprintf(stderr, "millennium: the loader thread faulted (exception %d at 0x%llx)\n", req.exception, (unsigned long long)req.code[1]);
        kr = KERN_FAILURE;
    }

done:
    if (th != MACH_PORT_NULL) {
        thread_terminate(th);
        mach_port_deallocate(mach_task_self(), th);
    }
    if (exc != MACH_PORT_NULL) mach_port_mod_refs(mach_task_self(), exc, MACH_PORT_RIGHT_RECEIVE, -1);
    mach_vm_deallocate(task, stack, 0x200000);
    mach_port_deallocate(mach_task_self(), task);
    return kr == KERN_SUCCESS ? 0 : 1;
}

static int bootstrap_path(char* out, size_t size)
{
    snprintf(out, size, "%s/current/%s", runtime_dir(), BOOTSTRAP_NAME);
    return access(out, R_OK) == 0;
}

static int cmd_load(void)
{
    char boot[PATH_MAX];
    if (!bootstrap_path(boot, sizeof(boot))) {
        fprintf(stderr, "millennium: no staged runtime — run `millennium setup` first\n");
        return 1;
    }
    char steam_path[PATH_MAX];
    pid_t pid = find_steam(steam_path, sizeof(steam_path));
    if (!pid) {
        fprintf(stderr, "millennium: Steam is not running — open it first\n");
        return 1;
    }
    drop_debug_marker(steam_path);
    if (load_into(pid, boot) != 0) return 1;
    printf("millennium: load requested for Steam (pid %d)\n", pid);
    return 0;
}

static char g_boot[PATH_MAX];

static void on_steam_launch(pid_t pid)
{
    static os_log_t log;
    if (!log) log = os_log_create("app.steambrew.millennium", "agent");
    char steam_path[PATH_MAX];
    if (!is_steam_main(pid, steam_path, sizeof(steam_path))) return;
    drop_debug_marker(steam_path);
    if (load_into(pid, g_boot) == 0) {
        os_log(log, "requested load into steam_osx (pid %d)", pid);
    } else {
        os_log_error(log, "could not load into steam_osx (pid %d)", pid);
    }
}

static const char* kPayload[] = {
    "libmillennium.dylib",
    "libmillennium_bootstrap.dylib",
    "libmillennium_child_hook.dylib",
    "libmillennium_hhx64.dylib",
    "millennium",
};

static int is_luavm(const char* name)
{
    return strncmp(name, "libmillennium_luavm", 19) == 0 || strncmp(name, "millennium.luavm", 16) == 0;
}

// Remove a file, symlink or directory tree.
static void remove_tree(const char* path)
{
    removefile(path, NULL, REMOVEFILE_RECURSIVE);
}

static int spawn(char* const argv[], int quiet)
{
    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    if (quiet) {
        posix_spawn_file_actions_addopen(&actions, STDOUT_FILENO, "/dev/null", O_WRONLY, 0);
        posix_spawn_file_actions_adddup2(&actions, STDOUT_FILENO, STDERR_FILENO);
    }
    pid_t pid;
    const int spawned = posix_spawnp(&pid, argv[0], &actions, NULL, argv, *_NSGetEnviron());
    posix_spawn_file_actions_destroy(&actions);
    if (spawned != 0) return -1;
    int status;
    pid_t waited;
    do {
        waited = waitpid(pid, &status, 0);
    } while (waited < 0 && errno == EINTR);
    return waited == pid && WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

// The payload file names: kPayload plus whichever luavm the build produced.
static size_t collect_payload(const char* from, char list[][NAME_MAX + 1], size_t max)
{
    size_t n = 0;
    for (size_t i = 0; i < sizeof(kPayload) / sizeof(*kPayload) && n < max; i++) {
        snprintf(list[n++], NAME_MAX + 1, "%s", kPayload[i]);
    }
    DIR* d = opendir(from);
    if (d) {
        struct dirent* e;
        while ((e = readdir(d)) && n < max) {
            if (is_luavm(e->d_name)) snprintf(list[n++], NAME_MAX + 1, "%s", e->d_name);
        }
        closedir(d);
    }
    return n;
}

// A release is named by the SHA-256 of its payload (names and bytes), truncated
// to 64 bits — identical builds land in the same release directory.
static int payload_hash(const char* from, char list[][NAME_MAX + 1], size_t n, char out[17])
{
    CC_SHA256_CTX ctx;
    CC_SHA256_Init(&ctx);
    char buf[65536];
    for (size_t i = 0; i < n; i++) {
        char path[PATH_MAX];
        snprintf(path, sizeof(path), "%s/%s", from, list[i]);
        FILE* f = fopen(path, "rb");
        if (!f) {
            fprintf(stderr, "millennium: missing build artifact %s\n", path);
            return -1;
        }
        CC_SHA256_Update(&ctx, list[i], (CC_LONG)strlen(list[i]) + 1);
        size_t got;
        while ((got = fread(buf, 1, sizeof(buf), f)) > 0) CC_SHA256_Update(&ctx, buf, (CC_LONG)got);
        fclose(f);
    }
    unsigned char digest[CC_SHA256_DIGEST_LENGTH];
    CC_SHA256_Final(digest, &ctx);
    for (int i = 0; i < 8; i++) snprintf(out + i * 2, 3, "%02x", digest[i]);
    return 0;
}

static int point_current(const char* runtime, const char* release_name)
{
    char tmp[PATH_MAX], cur[PATH_MAX];
    snprintf(tmp, sizeof(tmp), "%s/.current.%d", runtime, getpid());
    snprintf(cur, sizeof(cur), "%s/current", runtime);
    unlink(tmp);
    if (symlink(release_name, tmp) == 0 && rename(tmp, cur) == 0) return 0;
    perror("millennium: could not switch current release");
    unlink(tmp);
    return -1;
}

static void prune(const char* runtime, const char* keep)
{
    DIR* d = opendir(runtime);
    if (!d) return;
    struct dirent* e;
    while ((e = readdir(d))) {
        int stale = (strncmp(e->d_name, "release-", 8) == 0 && (!keep || strcmp(e->d_name, keep) != 0)) ||
                    strncmp(e->d_name, ".stage.", 7) == 0 || strncmp(e->d_name, ".current.", 9) == 0;
        if (!stale) continue;
        char path[PATH_MAX];
        snprintf(path, sizeof(path), "%s/%s", runtime, e->d_name);
        remove_tree(path);
    }
    closedir(d);
}

static int read_current(const char* runtime, char target[PATH_MAX])
{
    char link[PATH_MAX];
    snprintf(link, sizeof(link), "%s/current", runtime);
    const ssize_t len = readlink(link, target, PATH_MAX - 1);
    if (len <= 0) return -1;
    target[len] = '\0';
    return 0;
}

static void on_steam_exit(void)
{
    const char* runtime = runtime_dir();
    const int lock = lock_runtime(runtime, 0);
    if (lock < 0) return;

    char current[PATH_MAX];
    if (!find_steam(NULL, 0) && read_current(runtime, current) == 0) prune(runtime, current);
    close(lock);
}

static int cmd_watch(void)
{
    if (!bootstrap_path(g_boot, sizeof(g_boot))) {
        fprintf(stderr, "millennium: no staged runtime — run `millennium setup` first\n");
        return 1;
    }
    puts("millennium: watching Steam");
    watch_app_lifecycle(STEAM_BUNDLE_ID, on_steam_launch, on_steam_exit);
    return 0;
}

// Resolve the build directory: --from, else the directory this binary runs from.
static int resolve_from(const char* from, char out[PATH_MAX])
{
    if (from) {
        snprintf(out, PATH_MAX, "%s", from);
        return 0;
    }
    char self[PATH_MAX], argv0[PATH_MAX];
    uint32_t n = sizeof(argv0);
    if (_NSGetExecutablePath(argv0, &n) != 0 || !realpath(argv0, self)) {
        fprintf(stderr, "millennium: pass --from <build-dir>\n");
        return -1;
    }
    snprintf(out, PATH_MAX, "%s", dirname(self));
    return 0;
}

static int stage_runtime(const char* runtime, const char* from_arg)
{
    char from[PATH_MAX];
    if (resolve_from(from_arg, from) != 0) return 1;

    char list[16][NAME_MAX + 1];
    size_t n = collect_payload(from, list, 16);
    char hash[17] = { 0 };
    if (payload_hash(from, list, n, hash) != 0) return 1;

    char release_name[32], release[PATH_MAX];
    snprintf(release_name, sizeof(release_name), "release-%s", hash);
    snprintf(release, sizeof(release), "%s/%s", runtime, release_name);

    if (access(release, F_OK) != 0) {
        char stage[PATH_MAX];
        snprintf(stage, sizeof(stage), "%s/.stage.%d", runtime, getpid());
        remove_tree(stage);
        mkdir(stage, 0755);
        for (size_t i = 0; i < n; i++) {
            char src[PATH_MAX], dst[PATH_MAX];
            snprintf(src, sizeof(src), "%s/%s", from, list[i]);
            snprintf(dst, sizeof(dst), "%s/%s", stage, list[i]);
            if (copyfile(src, dst, NULL, COPYFILE_ALL | COPYFILE_CLONE) != 0) {
                fprintf(stderr, "millennium: failed to copy %s\n", src);
                remove_tree(stage);
                return 1;
            }
        }
        if (spawn((char*[]){ "xattr", "-dr", "com.apple.quarantine", stage, NULL }, 0) != 0) {
            fprintf(stderr, "millennium: could not clear quarantine\n");
            remove_tree(stage);
            return 1;
        }
        if (rename(stage, release) != 0) {
            perror("millennium: could not stage the release");
            remove_tree(stage);
            return 1;
        }
    }

    if (point_current(runtime, release_name) != 0) return 1;
    // Replacement Helpers inherit the running release's paths.
    if (!find_steam(NULL, 0)) prune(runtime, release_name);
    printf("millennium: staged %s\n", release_name);
    return 0;
}

static int cmd_status(void)
{
    char target[PATH_MAX];
    if (read_current(runtime_dir(), target) == 0) {
        printf("runtime: %s\n", target);
    } else {
        printf("runtime: not staged\n");
    }
    printf("steam:   %s\n", find_steam(NULL, 0) ? "running" : "not running");
    return 0;
}

static void agent_plist_path(char* out, size_t size)
{
    snprintf(out, size, "%s/Library/LaunchAgents/%s.plist", getenv("HOME"), AGENT_LABEL);
}

static int register_agent(const char* runtime)
{
    char domain[16], service[64];
    snprintf(domain, sizeof(domain), "gui/%u", (unsigned)getuid());
    snprintf(service, sizeof(service), "%s/%s", domain, AGENT_LABEL);
    if (spawn((char*[]){ "launchctl", "print", service, NULL }, 1) == 0) return 0;

    char agents[PATH_MAX], plist[PATH_MAX], cli[PATH_MAX];
    snprintf(agents, sizeof(agents), "%s/Library/LaunchAgents", getenv("HOME"));
    mkpath_np(agents, 0755);
    agent_plist_path(plist, sizeof(plist));
    snprintf(cli, sizeof(cli), "%s/current/millennium", runtime);
    if (write_agent_plist(plist, AGENT_LABEL, cli) != 0) {
        fprintf(stderr, "millennium: could not write the LaunchAgent\n");
        return 1;
    }
    if (spawn((char*[]){ "launchctl", "bootstrap", domain, plist, NULL }, 0) != 0) {
        fprintf(stderr, "millennium: could not register the LaunchAgent\n");
        unlink(plist);
        return 1;
    }
    return 0;
}

static int setup_or_install(const char* from, int install)
{
    const char* runtime = runtime_dir();
    const int lock = lock_runtime(runtime, 1);
    if (lock < 0) {
        perror("millennium: could not lock the data directory");
        return 1;
    }

    mkpath_np(runtime, 0755);
    int result = stage_runtime(runtime, from);
    if (result == 0 && install) result = register_agent(runtime);
    close(lock);
    if (result == 0 && install) puts("millennium: installed");
    return result;
}

static int cmd_uninstall(void)
{
    const char* runtime = runtime_dir();
    const int lock = lock_runtime(runtime, 0);
    if (lock < 0 && errno != ENOENT) {
        perror("millennium: could not lock the data directory");
        return 1;
    }
    char plist[PATH_MAX], uid[16];
    agent_plist_path(plist, sizeof(plist));
    snprintf(uid, sizeof(uid), "gui/%u", (unsigned)getuid());
    spawn((char*[]){ "launchctl", "bootout", uid, plist, NULL }, 1);
    unlink(plist);

    char cli[PATH_MAX], link[PATH_MAX];
    snprintf(cli, sizeof(cli), "%s/current/millennium", runtime);
    const ssize_t len = readlink(PATH_LINK, link, sizeof(link) - 1);
    if (len >= 0 && (link[len] = '\0', strcmp(link, cli) == 0)) unlink(PATH_LINK);
    if (lock >= 0) {
        char current[PATH_MAX];
        snprintf(current, sizeof(current), "%s/current", runtime);
        unlink(current);
        prune(runtime, NULL);
        rmdir(runtime);
        close(lock);
    }
    printf("millennium: removed staged runtime (plugins and config kept)\n");
    return 0;
}

static int usage(void)
{
    fprintf(stderr,
            "usage: millennium <command>\n"
            "  install [--from DIR] stage the runtime and register autostart\n"
            "  setup [--from DIR]   stage the runtime\n"
            "  load                 request a load into Steam\n"
            "  watch                watch Steam launches and exits\n"
            "  status               show runtime + Steam state\n"
            "  uninstall            remove the staged runtime + autostart\n");
    return 2;
}

int main(int argc, char** argv)
{
    setlinebuf(stdout);  // keep progress lines in order with errors when piped
    if (argc < 2) return usage();
    const char* cmd = argv[1];
    if (strcmp(cmd, "install") == 0 || strcmp(cmd, "setup") == 0) {
        const char* from = (argc >= 4 && strcmp(argv[2], "--from") == 0) ? argv[3] : NULL;
        return setup_or_install(from, cmd[0] == 'i');
    }
    if (strcmp(cmd, "load") == 0) return cmd_load();
    if (strcmp(cmd, "watch") == 0) return cmd_watch();
    if (strcmp(cmd, "status") == 0) return cmd_status();
    if (strcmp(cmd, "uninstall") == 0) return cmd_uninstall();
    return usage();
}
