#include <cstddef>
#include <cstdlib>

#include <NickelHook.h>

static struct nh_info BionicKobo = {
    .name           = "BionicKobo",
    .desc           = "",
    .uninstall_flag = "/mnt/onboard/bk_uninstall",
};

static struct nh_hook BionicKoboHook[] = {
    {0},
};

static struct nh_dlsym BionicKoboDlsym[] = {
    {0},
};

NickelHook(
    .init  = nullptr,
    .info  = &BionicKobo,
    .hook  = BionicKoboHook,
    .dlsym = BionicKoboDlsym,
)
