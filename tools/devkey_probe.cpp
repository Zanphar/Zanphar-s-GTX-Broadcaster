// devkey_probe - prints PnP device properties for one instance so the
// DEVPKEY property IDs (not shipped as symbols by MinGW) can be identified.
#include <windows.h>
#include <cfgmgr32.h>
#include <cstdio>
#include <string>

static void dump(DEVINST dev, ULONG pid) {
    DEVPROPKEY key = { { 0xa45c254e, 0xdf1c, 0x4efd,
        { 0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0 } }, pid };
    wchar_t buf[1024] = {};
    DEVPROPTYPE type = 0;
    ULONG size = sizeof(buf);
    CONFIGRET cr = CM_Get_DevNode_PropertyW(dev, &key, &type, (PBYTE)buf, &size, 0);
    std::wprintf(L"pid %-3lu cr=%u type=%lu size=%lu | %ls\n",
        pid, (unsigned)cr, (unsigned long)type, (unsigned long)size, buf);
}

int wmain(int argc, wchar_t** argv) {
    if (argc < 2) return 2;
    DEVINST dev = 0;
    if (CM_Locate_DevNodeW(&dev, argv[1], CM_LOCATE_DEVNODE_NORMAL) != CR_SUCCESS) {
        std::wprintf(L"locate failed\n");
        return 3;
    }
    for (ULONG pid : { 2UL, 3UL, 4UL, 6UL, 9UL, 13UL, 14UL }) dump(dev, pid);
    return 0;
}
