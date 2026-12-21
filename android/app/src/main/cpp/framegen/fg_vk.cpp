#include "fg_vk.h"

bool FgVk::load_instance(VkInstance instance)
{
    bool ok = true;
#define FG_LOAD(name) \
    name = reinterpret_cast<PFN_vk##name>(GetInstanceProcAddr(instance, "vk" #name)); \
    ok = ok && name;
    FG_INSTANCE_FUNCTIONS(FG_LOAD)
#undef FG_LOAD
    return ok;
}

bool FgVk::load_device(VkDevice device)
{
    bool ok = true;
#define FG_LOAD(name) \
    name = reinterpret_cast<PFN_vk##name>(GetDeviceProcAddr(device, "vk" #name)); \
    ok = ok && name;
    FG_DEVICE_FUNCTIONS(FG_LOAD)
#undef FG_LOAD
    return ok;
}
