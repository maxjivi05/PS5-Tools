#include "lsfg_dll.h"

#include <cstdio>
#include <string>

int main(int argc, char **argv)
{
    if (argc != 3) {
        fprintf(stderr, "usage: %s <Lossless.dll> <cache>\n", argv[0]);
        return 2;
    }
    const lsfg::DllStatus built = lsfg::buildCache(argv[1], argv[2], nullptr);
    printf("build %d\n", static_cast<int>(built));
    lsfg::ModuleSet set;
    const lsfg::DllStatus loaded = lsfg::loadCache(argv[2], set);
    printf("load %d modules %zu lsfg3 %d lsfg4 %d\n", static_cast<int>(loaded), set.modules.size(), set.hasLsfg3(), set.hasLsfg4());
    return built == lsfg::DllStatus::Ok && loaded == lsfg::DllStatus::Ok ? 0 : 1;
}
