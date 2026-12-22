#include "lsfg_vkd.h"

LsfgVkDispatch vkd;

bool lsfgVkdInit(PFN_vkGetInstanceProcAddr lookup, VkInstance instance) {
    bool ok = true;
#define LSFG_LOAD(name)                                                        \
    vkd.name = reinterpret_cast<PFN_vk##name>(lookup(instance, "vk" #name));   \
    ok = ok && vkd.name;
    LSFG_VK_FUNCTIONS(LSFG_LOAD)
#undef LSFG_LOAD
    return ok;
}
