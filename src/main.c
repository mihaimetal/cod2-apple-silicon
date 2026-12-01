// cod2 native arm64 runner — entry point
#include "emu.h"
#include <unistd.h>
#include <limits.h>
#include <libgen.h>
#include <mach-o/dyld.h>

void emu_init(const char *binary);
void recomp_init(void);
void emu_run_main(Cpu *c, int argc, uint32_t argv, uint32_t envp);

char g_app_path[PATH_MAX];   // path of the original .app bundle
char g_data_path[PATH_MAX];  // "Call of Duty 2 Data" directory
int g_multiplayer = 1;  // target: MP client (user only plays multiplayer)

extern char **environ;

int main(int argc, char **argv) {
    const char *root = getenv("COD2_ROOT");
    static char defroot[PATH_MAX];
    if (!root) {   // default: "game" next to the executable (a folder or symlink holding the Mac game install)
        char exe[PATH_MAX], real[PATH_MAX]; uint32_t n = sizeof exe;
        if (_NSGetExecutablePath(exe, &n) || !realpath(exe, real)) strcpy(real, "./cod2");
        snprintf(defroot, sizeof defroot, "%s/game", dirname(real));
        root = defroot;
    }
    int ai = 1;
    for (; ai < argc; ai++) {
        if (!strcmp(argv[ai], "--trace")) g_trace = 1;
        else if (!strcmp(argv[ai], "--mp")) g_multiplayer = 1;
        else if (!strcmp(argv[ai], "--sp")) g_multiplayer = 0;
        else if (!strcmp(argv[ai], "--root") && ai + 1 < argc) root = argv[++ai];
        else if (!strcmp(argv[ai], "--")) { ai++; break; }
        else break;
    }
    snprintf(g_app_path, sizeof g_app_path, "%s/%s", root, g_multiplayer ? "Call of Duty 2 Multiplayer.app" : "Call of Duty 2.app");
    snprintf(g_data_path, sizeof g_data_path, "%s/Call of Duty 2 Data", root);
    if (access(g_app_path, F_OK) || access(g_data_path, F_OK)) {
        fprintf(stderr, "cod2: game not found in %s\n(need \"%s\" and \"Call of Duty 2 Data\"; set it with --root DIR or COD2_ROOT, see README.md)\n",
                root, g_multiplayer ? "Call of Duty 2 Multiplayer.app" : "Call of Duty 2.app");
        return 1;
    }
    char bin[PATH_MAX];
    snprintf(bin, sizeof bin, "%s/Contents/MacOS/%s", g_app_path, g_multiplayer ? "Call of Duty 2 Multiplayer" : "Call of Duty 2");

    emu_init(bin);
    recomp_init();
    Cpu *c = cpu_new(GUEST_STACK_TOP - GUEST_STACK_SZ, GUEST_STACK_TOP);

    // argv / envp in guest memory: argv[0] = binary path, then remaining host args
    int gargc = 1 + (argc - ai);
    uint32_t gargv = gdata_alloc(4 * (gargc + 1), 4);
    wr32(gargv, gstrdup(bin));
    for (int i = ai; i < argc; i++) wr32(gargv + 4 * (1 + i - ai), gstrdup(argv[i]));
    int nenv = 0;
    while (environ[nenv]) nenv++;
    uint32_t genv = gdata_alloc(4 * (nenv + 1), 4);
    for (int i = 0; i < nenv; i++) wr32(genv + 4 * i, gstrdup(environ[i]));

    uint32_t a;
    if ((a = sym_addr("_NXArgc"))) wr32(a, gargc);
    if ((a = sym_addr("_NXArgv"))) wr32(a, gargv);
    if ((a = sym_addr("_environ"))) wr32(a, genv);
    if ((a = sym_addr("___progname"))) wr32(a, gstrdup(g_multiplayer ? "Call of Duty 2 Multiplayer" : "Call of Duty 2"));

    emu_run_main(c, gargc, gargv, genv);
    return 0;
}
