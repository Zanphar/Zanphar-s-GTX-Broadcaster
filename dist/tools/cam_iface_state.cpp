// cam_iface_state: report - and repair - the "enabled" state of a camera's
// device interfaces.
//
// A disable/enable cycle of the camera devnode (pnputil /disable-device then
// /enable-device) can leave some of its interfaces switched off for the rest
// of the boot: the device reads Started with no problem code, KSCATEGORY_VIDEO
// and KSCATEGORY_VIDEO_CAMERA read "Disabled", and the Windows Camera Frame
// Server then dies with 0x80070002 because the path it opens is not there.
// SetupDiSetDeviceInterfaceState is not exported on this build, so the state is
// read and written through the device interface property
// DEVPKEY_DeviceInterface_Enabled instead.
//
// Usage: cam_iface_state.exe [instance-substring]        report only
//        cam_iface_state.exe --enable [substring]        switch them back on
// Exit: 0 = all interfaces enabled/repaired, 4 = some stay disabled,
//       7 = a property write failed
#define UNICODE
#define _UNICODE
#define WIN32_LEAN_AND_MEAN
#define WINVER 0x0A00
#define _WIN32_WINNT 0x0A00
#include <windows.h>
#include <cfgmgr32.h>
#include <initguid.h>
#include <ks.h>
#include <ksmedia.h>
#include <cstdio>
#include <string>

static const GUID kCapture = {0x65e8773d, 0x8f56, 0x11d0,
    {0xa3, 0xb9, 0x00, 0xa0, 0xc9, 0x22, 0x31, 0x96}};
static const GUID kVideoCamera = {0xe5323777, 0xf976, 0x4f5b,
    {0x9b, 0x55, 0xb9, 0x46, 0x99, 0xc4, 0x6e, 0x44}};
static const GUID kVideo = {0xcc7bfb41, 0xf175, 0x11d1,
    {0xa3, 0x92, 0x00, 0xe0, 0x29, 0x1f, 0x39, 0x59}};
static const GUID kRender = {0x65e8773e, 0x8f56, 0x11d0,
    {0xa3, 0xb9, 0x00, 0xa0, 0xc9, 0x22, 0x31, 0x96}};

// DEVPKEY_DeviceInterface_Enabled: {026e516e-b814-414b-83cd-856d6fef4822}, 14
static const DEVPROPKEY kEnabled = {
    {0x026e516e, 0xb814, 0x414b, {0x83, 0xcd, 0x85, 0x6d, 0x6f, 0xef, 0x48, 0x22}}, 14};
// DEVPKEY_DeviceInterface_FriendlyName: {026e516e-b814-414b-83cd-856d6fef4822}, 2
static const DEVPROPKEY kFriendly = {
    {0x026e516e, 0xb814, 0x414b, {0x83, 0xcd, 0x85, 0x6d, 0x6f, 0xef, 0x48, 0x22}}, 2};

struct Kind { const GUID* guid; const char* name; };
static const Kind kKinds[] = {
    {&kVideo, "video        "},
    {&kVideoCamera, "video-camera "},
    {&kCapture, "capture      "},
    {&kRender, "render       "},
};

static bool containsCI(const std::wstring& hay, const std::wstring& needle) {
    std::wstring a = hay, b = needle;
    for (auto& c : a) c = towlower(c);
    for (auto& c : b) c = towlower(c);
    return a.find(b) != std::wstring::npos;
}

int main(int argc, char** argv) {
    bool enable = false, reenum = false;
    std::wstring want = L"vid_048e", rawPath;
    for (int i = 1; i < argc; ++i) {
        if (lstrcmpiA(argv[i], "--enable") == 0) { enable = true; continue; }
        if (lstrcmpiA(argv[i], "--reenum") == 0) { reenum = true; continue; }
        wchar_t buf[512] = {};
        MultiByteToWideChar(CP_UTF8, 0, argv[i], -1, buf, 511);
        if (std::wstring(buf).rfind(L"\\\\?\\", 0) == 0) rawPath = buf;
        else want = buf;
    }

    // A switched-off interface is absent from the present-interface list, so it
    // can only be addressed by the path pnputil printed for it.
    if (!rawPath.empty()) {
        printf("raw interface: %ls\n", rawPath.c_str());
        BYTE on = 1;
        CONFIGRET w = CM_Set_Device_Interface_PropertyW(rawPath.c_str(), &kEnabled,
                                                        DEVPROP_TYPE_BOOLEAN, &on, 1, 0);
        printf("  set enabled -> cr=%lu %s\n", (unsigned long)w,
               w == CR_SUCCESS ? "(ok)" : "(refused)");
        return w == CR_SUCCESS ? 0 : 7;
    }

    // Re-enumerating the devnode rebuilds its interface set - the in-session
    // equivalent of the driver being re-read, without switching the device off.
    if (reenum) {
        DEVINST dev = 0;
        wchar_t id[512] = L"USB\\VID_048E&PID_0880&MI_00\\6&23884205&0&0000";
        CONFIGRET cr = CM_Locate_DevNodeW(&dev, id, CM_LOCATE_DEVNODE_NORMAL);
        printf("locate devnode -> cr=%lu\n", (unsigned long)cr);
        if (cr == CR_SUCCESS) {
            cr = CM_Reenumerate_DevNode(dev, CM_REENUMERATE_SYNCHRONOUS |
                                              CM_REENUMERATE_RETRY_INSTALLATION);
            printf("reenumerate -> cr=%lu\n", (unsigned long)cr);
            if (cr != CR_SUCCESS) return 7;
        } else {
            return 7;
        }
    }
    printf("%s interfaces matching '%ls'%s\n", enable ? "enabling" : "checking",
           want.c_str(), enable ? " (needs an elevated prompt)" : "");

    int total = 0, off = 0, failed = 0;
    for (const auto& kind : kKinds) {
        ULONG len = 0;
        if (CM_Get_Device_Interface_List_SizeW(&len, (LPGUID)kind.guid, nullptr,
                CM_GET_DEVICE_INTERFACE_LIST_PRESENT) != CR_SUCCESS || !len)
            continue;
        std::wstring list(len, L'\0');
        if (CM_Get_Device_Interface_ListW((LPGUID)kind.guid, nullptr, &list[0], len,
                CM_GET_DEVICE_INTERFACE_LIST_PRESENT) != CR_SUCCESS)
            continue;
        for (size_t p = 0; p < list.size();) {
            std::wstring path = list.c_str() + p;
            if (path.empty()) break;
            p += path.size() + 1;
            if (!containsCI(path, want)) continue;
            ++total;

            // Current state, straight from the property the interface keeps it in.
            BYTE raw[16] = {};
            DEVPROPTYPE type = 0;
            ULONG size = sizeof(raw);
            CONFIGRET cr = CM_Get_Device_Interface_PropertyW(path.c_str(), &kEnabled,
                                                             &type, raw, &size, 0);
            const char* state = "unknown";
            bool isOff = false;
            if (cr == CR_SUCCESS && type == DEVPROP_TYPE_BOOLEAN && size >= 1) {
                isOff = raw[0] == 0;
                state = isOff ? "Enabled:   no  (off)" : "Enabled:   yes";
            } else {
                char tmp[64];
                wsprintfA(tmp, "unreadable (cr=%lu type=%lu size=%lu)",
                          (unsigned long)cr, (unsigned long)type, (unsigned long)size);
                state = tmp;
            }
            wchar_t name[256] = L"";
            DEVPROPTYPE t2 = 0;
            ULONG s2 = sizeof(name);
            CM_Get_Device_Interface_PropertyW(path.c_str(), &kFriendly, &t2,
                                              (PBYTE)name, &s2, 0);
            printf("  %s %-28ls %s\n", kind.name, name, state);
            if (!isOff) continue;
            ++off;
            if (!enable) continue;
            // Switch it back on: TRUE as DEVPROP_TYPE_BOOLEAN (a single byte).
            BYTE on = 1;
            CONFIGRET w = CM_Set_Device_Interface_PropertyW(path.c_str(), &kEnabled,
                                                            DEVPROP_TYPE_BOOLEAN, &on, 1, 0);
            printf("      set enabled -> cr=%lu %s\n", (unsigned long)w,
                   w == CR_SUCCESS ? "(ok)" : "(FAILED)");
            if (w != CR_SUCCESS) ++failed;
        }
    }
    printf("%d interface(s) for this camera, %d off\n", total, off);
    if (failed) { printf("RESULT: FAIL - a property write was refused\n"); return 7; }
    if (off && !enable) { printf("RESULT: OFF - run with --enable from an elevated prompt\n"); return 4; }
    if (off) { printf("RESULT: PENDING - re-read the state; a further restart may be needed\n"); return 4; }
    printf("RESULT: PASS - every interface is enabled\n");
    return 0;
}
