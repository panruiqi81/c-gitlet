#include "gitlet.h"

static int run(int n, char **v) {
    if (n < 2) return -1;
    const char *cmd = v[1];
    if (n == 2 && !strcmp(cmd, "init")) return gitletInit();
    if (!fileExists(HEAD_FILE)) {
        fprintf(stderr, "请先执行 gitlet init。\n");
        return -1;
    }
    if (n == 2) {
        if (!strcmp(cmd,"log")) return gitletLog();
        if (!strcmp(cmd,"global-log")) return gitletGlobalLog();
        if (!strcmp(cmd,"status")) return gitletStatus();
    }
    if (n == 3) {
        struct { const char *name; int (*fn)(const char *); } ops[] = {
            {"add",gitletAdd}, {"rm",gitletRm}, {"commit",gitletCommit},
            {"branch",gitletBranch}, {"rm-branch",gitletRmBranch},
            {"checkout",gitletCheckout}, {"reset",gitletReset},
            {"merge",gitletMerge}, {"find",gitletFind}, {"rm-remote",gitletRmRemote}
        };
        for (size_t i=0; i<sizeof ops/sizeof *ops; ++i)
            if (!strcmp(cmd,ops[i].name)) return ops[i].fn(v[2]);
    }
    if (n == 4) {
        if (!strcmp(cmd,"checkout") && !strcmp(v[2],"--")) return gitletCheckoutFile(NULL,v[3]);
        if (!strcmp(cmd,"add-remote")) return gitletAddRemote(v[2],v[3]);
        if (!strcmp(cmd,"push")) return gitletPush(v[2],v[3]);
        if (!strcmp(cmd,"fetch")) return gitletFetch(v[2],v[3]);
        if (!strcmp(cmd,"pull")) return gitletPull(v[2],v[3]);
    }
    if (n == 5 && !strcmp(cmd,"checkout") && !strcmp(v[3],"--"))
        return gitletCheckoutFile(v[2],v[4]);
    fprintf(stderr,"命令或参数错误，请查看 README.md。\n");
    return -1;
}

int main(int argc, char **argv) {
    if (!run(argc,argv)) return EXIT_SUCCESS;
    fprintf(stderr,"Gitlet 操作失败。\n");
    return EXIT_FAILURE;
}
