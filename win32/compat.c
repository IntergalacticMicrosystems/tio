/* Assorted POSIX functions missing on Windows */

#include "internal.h"
#include <fnmatch.h>
#include <sys/mman.h>

/* Errors */

int w_fail(DWORD error)
{
    switch (error)
    {
        case ERROR_FILE_NOT_FOUND:
        case ERROR_PATH_NOT_FOUND:      errno = ENOENT; break;
        case ERROR_ACCESS_DENIED:       errno = EACCES; break;
        case ERROR_SHARING_VIOLATION:   errno = EBUSY; break;
        case ERROR_INVALID_PARAMETER:   errno = EINVAL; break;
        case ERROR_SEM_TIMEOUT:
        case WSAETIMEDOUT:              errno = ETIMEDOUT; break;
        case WSAEWOULDBLOCK:            errno = EAGAIN; break;
        case WSAEADDRINUSE:             errno = EADDRINUSE; break;
        case WSAEACCES:                 errno = EACCES; break;
        case WSAEADDRNOTAVAIL:          errno = EADDRNOTAVAIL; break;
        case WSAEAFNOSUPPORT:           errno = EAFNOSUPPORT; break;
        case WSAECONNREFUSED:           errno = ECONNREFUSED; break;
        case WSAECONNABORTED:           errno = ECONNABORTED; break;
        case WSAECONNRESET:             errno = ECONNRESET; break;
        case WSAENOTSOCK:               errno = EBADF; break;
        default:                        errno = EIO; break;
    }
    return -1;
}

const char *w_strerror(int error)
{
    // msvcrt.dll does not know the newer codes
    switch (error)
    {
        case EBUSY:         return "In use by another program";
        case ETIMEDOUT:     return "Timed out";
        case EADDRINUSE:    return "Address already in use";
        case EADDRNOTAVAIL: return "Address not available";
        case EAFNOSUPPORT:  return "Not supported by this version of Windows";
        case ECONNREFUSED:  return "Connection refused";
        case ECONNABORTED:  return "Connection aborted";
        case ECONNRESET:    return "Connection reset";
        default:            return strerror(error);
    }
}

/* Exit */

/* The input thread and signal handlers may call exit() while the main thread
 * uses the port, log and console. So have the main thread stop first. */

HANDLE w_exit_event;
static HANDLE stopped_event;
static DWORD main_thread;
static volatile LONG exiting_thread;

__attribute__((constructor)) static void exit_init(void)
{
    main_thread = GetCurrentThreadId();
    w_exit_event = CreateEventA(NULL, TRUE, FALSE, NULL);
    stopped_event = CreateEventA(NULL, TRUE, FALSE, NULL);
}

bool w_exiting(void)
{
    return exiting_thread != 0;
}

void w_exit(int status)
{
    InterlockedCompareExchange(&exiting_thread, GetCurrentThreadId(), 0);
    w_check_exiting();
    SetEvent(w_exit_event);

    // Go ahead after a second anyway: it may be stuck writing to a pipe
    for (int i = 0; i < 20 && GetCurrentThreadId() != main_thread; i++)
    {
        serial_interrupt();
        if (WaitForSingleObject(stopped_event, 50) == WAIT_OBJECT_0)
        {
            break;
        }
    }
    exit(status);
}

void w_check_exiting(void)
{
    if (exiting_thread != 0 && exiting_thread != (LONG) GetCurrentThreadId())
    {
        if (GetCurrentThreadId() == main_thread)
        {
            SetEvent(stopped_event);
        }
        Sleep(INFINITE);
    }
}

/* Wait for an event, or only for time to pass if handle is NULL */
void w_wait(HANDLE handle, DWORD ms)
{
    HANDLE handles[2] = { w_exit_event, handle };

    if (exiting_thread == (LONG) GetCurrentThreadId())
    {
        WaitForSingleObject(handle ? handle : GetCurrentThread(), ms);
        return;
    }
    WaitForMultipleObjects(handle ? 2 : 1, handles, FALSE, ms);
    w_check_exiting();
}

/* Time */

void w_sleep_us(unsigned long long us)
{
    console_collect(false);
    w_wait(NULL, (us + 999) / 1000);
}

/* Files */

/* Directory tio.exe is in; the caller frees it */
char *w_program_dir(void)
{
    char path[MAX_PATH] = "";

    GetModuleFileNameA(NULL, path, sizeof(path) - 1);
    char *end = strrchr(path, '\\');
    if (end)
    {
        *end = '\0';
    }
    return strdup(path);
}

void *mmap(void *addr, size_t len, int prot, int flags, int fd, off_t offset)
{
    char *data = malloc(len ? len : 1);
    size_t done = 0;

    (void) addr;
    (void) prot;
    (void) flags;
    (void) offset;

    while (data && done < len)
    {
        int count = _read(fd, data + done, len - done);
        if (count <= 0)
        {
            free(data);
            return NULL; // What tio checks for, rather than MAP_FAILED
        }
        done += count;
    }
    return data;
}

int munmap(void *addr, size_t len)
{
    (void) len;
    free(addr);
    return 0;
}

char *stpncpy(char *dst, const char *src, size_t n)
{
    size_t len = strnlen(src, n);

    memcpy(dst, src, len);
    memset(dst + len, 0, n - len);
    return dst + len;
}

/* Shell commands */

/* Run a command with its output sent to a descriptor. Returns -1 with errno
 * set if it could not be started. */
int w_run_shell(int fd, const char *command, int *exit_status)
{
    SECURITY_ATTRIBUTES inherit = { .nLength = sizeof(inherit), .bInheritHandle = TRUE };
    STARTUPINFOA startup = { .cb = sizeof(startup), .dwFlags = STARTF_USESTDHANDLES };
    PROCESS_INFORMATION process;
    HANDLE output, output_write;
    char shell[MAX_PATH];
    char *line = NULL;
    char buffer[4096];
    DWORD count, status = 0;

    // On 64-bit Windows this is the normal cmd.exe. The system directory a
    // 32-bit program sees has a 32-bit one, which cannot find ssh or wsl.
    count = GetWindowsDirectoryA(shell, sizeof(shell) - 22);
    strcpy(shell + count, "\\Sysnative\\cmd.exe");
    if (GetFileAttributesA(shell) == INVALID_FILE_ATTRIBUTES)
    {
        count = GetSystemDirectoryA(shell, sizeof(shell) - 9);
        strcpy(shell + count, "\\cmd.exe");
    }

    // With /s, cmd removes the outer quotes and leaves the rest alone
    if (__mingw_asprintf(&line, "cmd.exe /d /s /c \"%s\"", command) == -1)
    {
        errno = ENOMEM;
        return -1;
    }
    if (!CreatePipe(&output, &output_write, &inherit, 0))
    {
        free(line);
        return w_fail(GetLastError());
    }
    SetHandleInformation(output, HANDLE_FLAG_INHERIT, 0);
    startup.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    startup.hStdOutput = output_write;
    startup.hStdError = output_write;

    BOOL started = CreateProcessA(shell, line, NULL, NULL, TRUE, 0, NULL, NULL, &startup, &process);
    DWORD error = GetLastError();
    CloseHandle(output_write);
    free(line);
    if (!started)
    {
        CloseHandle(output);
        return w_fail(error);
    }

    // Until the command ends, not until the pipe closes: something it started
    // in the background may keep that open
    bool ended = false;
    while (true)
    {
        if (PeekNamedPipe(output, NULL, 0, NULL, &count, NULL) && count > 0)
        {
            // Keep reading after a write error so that the command can finish
            ReadFile(output, buffer, MIN(count, sizeof(buffer)), &count, NULL);
            w_write(fd, buffer, count);
        }
        else if (ended)
        {
            break;
        }
        else
        {
            w_wait(process.hProcess, 10);
            ended = WaitForSingleObject(process.hProcess, 0) == WAIT_OBJECT_0;
        }
    }
    CloseHandle(output);
    GetExitCodeProcess(process.hProcess, &status);
    CloseHandle(process.hProcess);
    CloseHandle(process.hThread);

    *exit_status = status;
    return 0;
}
