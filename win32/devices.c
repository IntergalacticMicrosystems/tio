/* List of serial ports */

#include "internal.h"
#include <initguid.h>
#include <setupapi.h>
#include <devpropdef.h>

DEFINE_GUID(COMPORT_INTERFACE, 0x86e0d1e0, 0x8089, 0x11d0, 0x9c, 0xe4, 0x08, 0x00, 0x3e, 0x30, 0x1f, 0x73);

// Windows 8 and later; reading it fails on Windows 7
static const DEVPROPKEY LAST_ARRIVAL =
    { { 0x83da6326, 0x97a6, 0x4088, { 0x94, 0x53, 0xa1, 0x92, 0x3f, 0x57, 0x3b, 0x29 } }, 102 };

#define MAX_DEVICES 256

static w_device_t devices[MAX_DEVICES];
static int device_count;

/* When each port was first seen, for Windows 7 */
static struct
{
    char path[64];
    ULONGLONG since; // Tick count
    bool present;
} seen[MAX_DEVICES];
static int seen_count;

static bool arrival_known;

static void get_property(HDEVINFO set, SP_DEVINFO_DATA *info, DWORD property, char *buffer, int size)
{
    WCHAR value[512] = L"";

    // The last two characters stay zero, as the value may not be terminated
    SetupDiGetDeviceRegistryPropertyW(set, info, property, NULL, (BYTE *) value, sizeof(value) - 2 * sizeof(WCHAR), NULL);
    WideCharToMultiByte(CP_UTF8, 0, value, -1, buffer, size, NULL, NULL);
    buffer[size - 1] = '\0';
}

static double arrival_uptime(HDEVINFO set, SP_DEVINFO_DATA *info)
{
    FILETIME arrival, now;
    DEVPROPTYPE type;

    if (!SetupDiGetDevicePropertyW(set, info, &LAST_ARRIVAL, &type, (BYTE *) &arrival, sizeof(arrival), NULL, 0) ||
        type != DEVPROP_TYPE_FILETIME)
    {
        return -1;
    }
    arrival_known = true;
    GetSystemTimeAsFileTime(&now);
    ULARGE_INTEGER a = { .LowPart = arrival.dwLowDateTime, .HighPart = arrival.dwHighDateTime };
    ULARGE_INTEGER n = { .LowPart = now.dwLowDateTime, .HighPart = now.dwHighDateTime };
    return n.QuadPart > a.QuadPart ? (n.QuadPart - a.QuadPart) / 1e7 : 0;
}

/* Time since this process first saw the port. Ports already there at the first
 * look count as being as old as the system. */
static double seen_uptime(const char *path, bool first_look, ULONGLONG now)
{
    int i = 0;

    while (i < seen_count && _stricmp(seen[i].path, path) != 0)
    {
        i++;
    }
    if (i == MAX_DEVICES)
    {
        return now / 1e3;
    }
    if (i == seen_count)
    {
        seen_count++;
        strcpy(seen[i].path, path);
        seen[i].since = first_look ? 0 : now;
    }
    seen[i].present = true;
    return (now - seen[i].since) / 1e3;
}

static w_device_t *add_device(const char *name)
{
    char path[sizeof(devices->path)];

    // Some virtual ports are not named COMn. They need the prefix to be
    // recognised as a port.
    snprintf(path, sizeof(path), "%s%s", serial_is_port_name(name) ? "" : "\\\\.\\", name);

    if (device_count == MAX_DEVICES)
    {
        return NULL;
    }
    for (int i = 0; i < device_count; i++)
    {
        if (_stricmp(devices[i].path, path) == 0)
        {
            return NULL;
        }
    }
    w_device_t *device = &devices[device_count++];
    memset(device, 0, sizeof(*device));
    strcpy(device->path, path);
    snprintf(device->id, sizeof(device->id), "%s", path);
    device->uptime = -1;
    return device;
}

static void add_plug_and_play_ports(void)
{
    HDEVINFO set = SetupDiGetClassDevsW(&COMPORT_INTERFACE, NULL, NULL, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    SP_DEVINFO_DATA info = { .cbSize = sizeof(info) };

    if (set == INVALID_HANDLE_VALUE)
    {
        return;
    }
    for (DWORD i = 0; SetupDiEnumDeviceInfo(set, i, &info); i++)
    {
        char name[64] = "";
        DWORD size = sizeof(name) - 1;
        HKEY key = SetupDiOpenDevRegKey(set, &info, DICS_FLAG_GLOBAL, 0, DIREG_DEV, KEY_QUERY_VALUE);
        if (key == INVALID_HANDLE_VALUE)
        {
            continue;
        }
        LONG result = RegQueryValueExA(key, "PortName", NULL, NULL, (BYTE *) name, &size);
        RegCloseKey(key);

        w_device_t *device = result == ERROR_SUCCESS && *name ? add_device(name) : NULL;
        if (device == NULL)
        {
            continue;
        }
        get_property(set, &info, SPDRP_SERVICE, device->driver, sizeof(device->driver));
        get_property(set, &info, SPDRP_FRIENDLYNAME, device->description, sizeof(device->description));
        if (*device->description == '\0')
        {
            get_property(set, &info, SPDRP_DEVICEDESC, device->description, sizeof(device->description));
        }
        get_property(set, &info, SPDRP_LOCATION_PATHS, device->id, sizeof(device->id));
        if (*device->id == '\0')
        {
            SetupDiGetDeviceInstanceIdA(set, &info, device->id, sizeof(device->id), NULL);
        }
        device->uptime = arrival_uptime(set, &info);
    }
    SetupDiDestroyDeviceInfoList(set);
}

/* Some virtual port drivers only register their ports here */
static void add_other_ports(void)
{
    HKEY key;

    if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, "HARDWARE\\DEVICEMAP\\SERIALCOMM", 0, KEY_QUERY_VALUE, &key) != ERROR_SUCCESS)
    {
        return;
    }
    for (DWORD i = 0; ; i++)
    {
        char value[256];
        char name[64] = "";
        DWORD value_size = sizeof(value);
        DWORD name_size = sizeof(name) - 1;
        LONG result = RegEnumValueA(key, i, value, &value_size, NULL, NULL, (BYTE *) name, &name_size);
        if (result == ERROR_NO_MORE_ITEMS)
        {
            break;
        }
        if (result == ERROR_SUCCESS && *name)
        {
            add_device(name);
        }
    }
    RegCloseKey(key);
}

int w_list_devices(const w_device_t **list)
{
    static bool first_look = true;
    ULONGLONG now = GetTickCount64();

    device_count = 0;
    add_plug_and_play_ports();
    add_other_ports();

    for (int i = 0; i < seen_count; i++)
    {
        seen[i].present = false;
    }
    for (int i = 0; i < device_count; i++)
    {
        double uptime = seen_uptime(devices[i].path, first_look, now);
        if (devices[i].uptime < 0)
        {
            devices[i].uptime = uptime;
        }
    }
    // Forget unplugged ports, so that they count as new when they return
    for (int i = seen_count - 1; i >= 0; i--)
    {
        if (!seen[i].present)
        {
            seen[i] = seen[--seen_count];
        }
    }
    first_look = false;

    *list = devices;
    return device_count;
}

bool w_arrival_known(void)
{
    return arrival_known;
}
