/*
 * Serial port access, including the termios and ioctl() calls tio makes.
 *
 * One overlapped read is always outstanding. Its event is what w_select() and
 * w_poll() wait on, and its buffer is what serial_read() hands out.
 */

#include "internal.h"
#include <sys/ioctl.h>

#define WRITE_STALL_MS 5000

static struct
{
    HANDLE handle;
    OVERLAPPED rx;
    OVERLAPPED tx;
    char buffer[16384];
    DWORD length;           // Bytes received into buffer...
    DWORD position;         // ...and how many of those have been read
    bool pending;           // A read is outstanding
    DWORD read_started;     // Tick count
    DWORD error;            // Set once the device has gone
    tcflag_t iflag;
    bool hardware_flow;
    bool software_flow;
    bool dtr;               // Windows cannot report these two, so remember them
    bool rts;
    COMMTIMEOUTS old_timeouts;
} port = { .handle = INVALID_HANDLE_VALUE };

/* The input thread may flush or close the port while the main thread uses it */
static CRITICAL_SECTION lock;

__attribute__((constructor)) static void serial_init(void)
{
    InitializeCriticalSection(&lock);
}

/* Port names */

static const char *base_name(const char *path)
{
    return strncmp(path, "\\\\.\\", 4) == 0 || strncmp(path, "//./", 4) == 0 ? path + 4 : path;
}

bool serial_is_port_name(const char *path)
{
    const char *name = base_name(path);

    if (name != path)
    {
        return *name != '\0';
    }
    if (_strnicmp(name, "COM", 3) != 0 || name[3] == '\0')
    {
        return false;
    }
    return strspn(name + 3, "0123456789") == strlen(name + 3);
}

bool serial_exists(const char *path)
{
    char target[1024];
    return QueryDosDeviceA(base_name(path), target, sizeof(target)) != 0;
}

/* Receiving */

static void start_read(void)
{
    DWORD count;

    port.length = 0;
    port.position = 0;
    port.read_started = GetTickCount();
    ResetEvent(port.rx.hEvent);
    if (ReadFile(port.handle, port.buffer, sizeof(port.buffer), &count, &port.rx) || GetLastError() == ERROR_IO_PENDING)
    {
        // Either way the event reports completion
        port.pending = true;
    }
    else
    {
        port.error = GetLastError();
        SetEvent(port.rx.hEvent);
    }
}

/* Apply the input mappings a POSIX terminal driver would do */
static void map_input(void)
{
    DWORD out = 0;

    if ((port.iflag & (INLCR | IGNCR | ICRNL)) == 0)
    {
        return;
    }
    for (DWORD i = 0; i < port.length; i++)
    {
        char c = port.buffer[i];
        if (c == '\r')
        {
            if (port.iflag & IGNCR)
            {
                continue;
            }
            if (port.iflag & ICRNL)
            {
                c = '\n';
            }
        }
        else if (c == '\n' && (port.iflag & INLCR))
        {
            c = '\r';
        }
        port.buffer[out++] = c;
    }
    port.length = out;
}

/* Collect finished reads. Returns true if there is data or an error to report. */
static bool update_read(void)
{
    while (port.error == 0 && port.position == port.length)
    {
        if (!port.pending)
        {
            start_read();
            continue;
        }

        DWORD count = 0;
        if (GetOverlappedResult(port.handle, &port.rx, &count, FALSE))
        {
            port.pending = false;
            port.position = 0;
            port.length = count;
            map_input();
            if (count == 0)
            {
                // Timed out. If that was at once, the driver does not support
                // the timeout: do not keep the processor busy.
                bool early = GetTickCount() - port.read_started < 100;
                start_read();
                if (early)
                {
                    Sleep(5);
                }
                return port.error != 0;
            }
        }
        else if (GetLastError() == ERROR_IO_INCOMPLETE)
        {
            return false;
        }
        else
        {
            DWORD error = GetLastError();
            COMSTAT status;
            DWORD line_errors;
            port.pending = false;
            port.length = port.position = 0;
            if (error != ERROR_OPERATION_ABORTED || !ClearCommError(port.handle, &line_errors, &status))
            {
                port.error = error;
            }
        }
    }
    return true;
}

/* Cancel the outstanding read and forget what was received */
static void stop_read(void)
{
    DWORD count;

    if (port.pending)
    {
        CancelIoEx(port.handle, &port.rx);
        GetOverlappedResult(port.handle, &port.rx, &count, TRUE);
        port.pending = false;
    }
    port.length = port.position = 0;
}

bool serial_ready(void)
{
    EnterCriticalSection(&lock);
    bool ready = port.handle == INVALID_HANDLE_VALUE || update_read();
    LeaveCriticalSection(&lock);
    return ready;
}

HANDLE serial_event(void)
{
    return port.rx.hEvent;
}

ssize_t serial_read(void *buffer, size_t count)
{
    ssize_t result;

    EnterCriticalSection(&lock);
    if (port.handle == INVALID_HANDLE_VALUE)
    {
        errno = EBADF;
        result = -1;
    }
    else if (!update_read())
    {
        errno = EAGAIN;
        result = -1;
    }
    else if (port.error)
    {
        result = w_fail(port.error);
    }
    else
    {
        result = MIN(count, port.length - port.position);
        memcpy(buffer, port.buffer + port.position, result);
        port.position += result;
        if (port.position == port.length)
        {
            // Listen again at once, so that the driver's buffer cannot fill up
            start_read();
        }
    }
    LeaveCriticalSection(&lock);
    return result;
}

/* Sending */

ssize_t serial_write(const void *buffer, size_t count)
{
    size_t done = 0;

    while (done < count)
    {
        DWORD written = 0;
        DWORD error = 0;

        // Small enough that slow ports make progress within the write timeout
        DWORD chunk = MIN(count - done, 1024);

        ResetEvent(port.tx.hEvent);
        if (!WriteFile(port.handle, (const char *) buffer + done, chunk, &written, &port.tx) &&
            GetLastError() != ERROR_IO_PENDING)
        {
            error = GetLastError();
        }
        else if (!GetOverlappedResult(port.handle, &port.tx, &written, TRUE))
        {
            error = GetLastError();
        }
        w_check_exiting();

        done += written;
        if (error)
        {
            return w_fail(error);
        }
        if (written == 0)
        {
            // Nothing sent for WRITE_STALL_MS: held up by flow control
            PurgeComm(port.handle, PURGE_TXCLEAR);
            return w_fail(ERROR_SEM_TIMEOUT);
        }
    }
    return done;
}

int tcdrain(int fd)
{
    DWORD errors;
    COMSTAT status;
    DWORD start = GetTickCount();
    DWORD remaining = 0;

    if (!is_serial(fd))
    {
        return 0;
    }

    // FlushFileBuffers() never returns if flow control holds data back, so
    // wait for the queue to empty first and give up if it stops moving
    while (ClearCommError(port.handle, &errors, &status) && status.cbOutQue > 0)
    {
        if (status.cbOutQue != remaining)
        {
            remaining = status.cbOutQue;
            start = GetTickCount();
        }
        else if (GetTickCount() - start > WRITE_STALL_MS)
        {
            return w_fail(ERROR_SEM_TIMEOUT);
        }
        w_wait(NULL, 1);
    }
    if (!port.hardware_flow && !port.software_flow)
    {
        FlushFileBuffers(port.handle);
    }
    return 0;
}

int tcflush(int fd, int queue)
{
    (void) queue;

    if (is_serial(fd))
    {
        EnterCriticalSection(&lock);
        if (port.handle != INVALID_HANDLE_VALUE)
        {
            // The next wait starts a new read. Not here, because tio flushes
            // before it has applied its settings.
            stop_read();
            PurgeComm(port.handle, PURGE_TXABORT | PURGE_TXCLEAR | PURGE_RXCLEAR);
        }
        LeaveCriticalSection(&lock);
    }
    return 0;
}

int tcsendbreak(int fd, int duration)
{
    (void) fd;
    (void) duration;

    if (!SetCommBreak(port.handle))
    {
        return w_fail(GetLastError());
    }
    w_wait(NULL, 250);
    ClearCommBreak(port.handle);
    return 0;
}

/* Opening and closing */

int serial_open(const char *path)
{
    char device[256];

    if (port.handle != INVALID_HANDLE_VALUE)
    {
        errno = EBUSY;
        return -1;
    }

    // The \\.\ prefix is needed for COM10 and above
    snprintf(device, sizeof(device), "\\\\.\\%s", base_name(path));
    HANDLE handle = CreateFileA(device, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, NULL);
    if (handle == INVALID_HANDLE_VALUE)
    {
        DWORD error = GetLastError();
        return w_fail(error == ERROR_ACCESS_DENIED ? ERROR_SHARING_VIOLATION : error);
    }

    // Return received data immediately, or nothing after half a second.
    // The latter lets an unplugged device be noticed with any driver.
    COMMTIMEOUTS timeouts =
    {
        .ReadIntervalTimeout = MAXDWORD,
        .ReadTotalTimeoutMultiplier = MAXDWORD,
        .ReadTotalTimeoutConstant = 500,
        .WriteTotalTimeoutConstant = WRITE_STALL_MS,
    };
    DWORD errors;
    COMSTAT status;
    SetupComm(handle, 65536, 16384);
    ClearCommError(handle, &errors, &status);
    COMMTIMEOUTS old_timeouts = { 0 };
    GetCommTimeouts(handle, &old_timeouts);
    if (!SetCommTimeouts(handle, &timeouts))
    {
        DWORD error = GetLastError();
        CloseHandle(handle);
        return w_fail(error);
    }

    EnterCriticalSection(&lock);
    memset(&port, 0, sizeof(port));
    port.handle = handle;
    port.rx.hEvent = CreateEventA(NULL, TRUE, FALSE, NULL);
    port.tx.hEvent = CreateEventA(NULL, TRUE, FALSE, NULL);
    port.dtr = true;
    port.rts = true;
    port.old_timeouts = old_timeouts;
    LeaveCriticalSection(&lock);

    return SERIAL_FD;
}

void serial_close(void)
{
    EnterCriticalSection(&lock);
    if (port.handle != INVALID_HANDLE_VALUE)
    {
        CancelIoEx(port.handle, NULL);
        stop_read();
        SetCommTimeouts(port.handle, &port.old_timeouts);
        CloseHandle(port.handle);
        CloseHandle(port.rx.hEvent);
        CloseHandle(port.tx.hEvent);
        memset(&port, 0, sizeof(port));
        port.handle = INVALID_HANDLE_VALUE;
    }
    LeaveCriticalSection(&lock);
}

/* Make a write in another thread return */
void serial_interrupt(void)
{
    EnterCriticalSection(&lock);
    if (port.handle != INVALID_HANDLE_VALUE)
    {
        CancelIoEx(port.handle, NULL);
    }
    LeaveCriticalSection(&lock);
}

/* Settings */

_Static_assert(sizeof(DCB) <= sizeof(((struct termios *) 0)->w_dcb), "termios cannot hold a DCB");

static int set_dcb(const DCB *current, DCB *dcb)
{
    if (memcmp(current, dcb, sizeof(*dcb)) != 0 && !SetCommState(port.handle, dcb))
    {
        return w_fail(GetLastError());
    }
    return 0;
}

int tcgetattr(int fd, struct termios *tio)
{
    DCB dcb = { .DCBlength = sizeof(dcb) };

    if (!is_serial(fd))
    {
        return console_getattr(fd, tio);
    }
    if (!GetCommState(port.handle, &dcb))
    {
        return w_fail(GetLastError());
    }
    memset(tio, 0, sizeof(*tio));
    tio->w_saved = true;
    memcpy(tio->w_dcb, &dcb, sizeof(dcb));
    return 0;
}

int tcsetattr(int fd, int action, const struct termios *tio)
{
    DCB current = { .DCBlength = sizeof(current) };
    DCB dcb;

    (void) action;

    if (!is_serial(fd))
    {
        return console_setattr(fd, tio);
    }
    if (!GetCommState(port.handle, &current))
    {
        return w_fail(GetLastError());
    }
    if (tio->w_saved)
    {
        memcpy(&dcb, tio->w_dcb, sizeof(dcb));
        return set_dcb(&current, &dcb);
    }

    bool two_stop_bits = tio->c_cflag & CSTOPB;

    EnterCriticalSection(&lock);
    port.iflag = tio->c_iflag;
    port.hardware_flow = tio->c_cflag & CRTSCTS;
    port.software_flow = tio->c_iflag & (IXON | IXOFF);
    LeaveCriticalSection(&lock);

    dcb = current;
    dcb.BaudRate = tio->c_ospeed;
    dcb.ByteSize = 5 + (tio->c_cflag & CSIZE);
    dcb.StopBits = !two_stop_bits ? ONESTOPBIT : dcb.ByteSize == 5 ? ONE5STOPBITS : TWOSTOPBITS;
    if ((tio->c_cflag & PARENB) == 0)
    {
        dcb.Parity = NOPARITY;
    }
    else if (tio->c_cflag & CMSPAR)
    {
        dcb.Parity = tio->c_cflag & PARODD ? MARKPARITY : SPACEPARITY;
    }
    else
    {
        dcb.Parity = tio->c_cflag & PARODD ? ODDPARITY : EVENPARITY;
    }

    dcb.fBinary = TRUE;
    dcb.fParity = FALSE;
    dcb.fErrorChar = FALSE;
    dcb.fNull = FALSE;
    dcb.fAbortOnError = FALSE;
    dcb.fDsrSensitivity = FALSE;
    dcb.fOutxDsrFlow = FALSE;
    dcb.fOutxCtsFlow = port.hardware_flow;
    dcb.fRtsControl = port.hardware_flow ? RTS_CONTROL_HANDSHAKE : port.rts ? RTS_CONTROL_ENABLE : RTS_CONTROL_DISABLE;
    dcb.fDtrControl = port.dtr ? DTR_CONTROL_ENABLE : DTR_CONTROL_DISABLE;
    dcb.fOutX = port.software_flow;
    dcb.fInX = port.software_flow;
    dcb.fTXContinueOnXoff = TRUE;
    dcb.XonChar = 0x11;
    dcb.XoffChar = 0x13;

    return set_dcb(&current, &dcb);
}

int cfsetispeed(struct termios *tio, speed_t speed)
{
    tio->c_ispeed = speed;
    return 0;
}

int cfsetospeed(struct termios *tio, speed_t speed)
{
    tio->c_ospeed = speed;
    return 0;
}

void cfmakeraw(struct termios *tio)
{
    tio->w_saved = false;
}

/* Modem lines */

static int get_lines(int *state)
{
    DWORD status;

    if (!GetCommModemStatus(port.handle, &status))
    {
        return w_fail(GetLastError());
    }
    *state = (port.dtr ? TIOCM_DTR : 0) |
             (port.rts ? TIOCM_RTS : 0) |
             (status & MS_CTS_ON ? TIOCM_CTS : 0) |
             (status & MS_DSR_ON ? TIOCM_DSR : 0) |
             (status & MS_RLSD_ON ? TIOCM_CD : 0) |
             (status & MS_RING_ON ? TIOCM_RI : 0);
    return 0;
}

static int set_lines(int state)
{
    bool dtr = state & TIOCM_DTR;
    bool rts = state & TIOCM_RTS;

    if (rts != port.rts && !port.hardware_flow)
    {
        if (!EscapeCommFunction(port.handle, rts ? SETRTS : CLRRTS))
        {
            return w_fail(GetLastError());
        }
        port.rts = rts;
    }
    else if (dtr == port.dtr)
    {
        return 0;
    }

    // Microsoft's USB CDC driver only sends a new RTS state along with DTR, so
    // set DTR even if it has not changed
    if (!EscapeCommFunction(port.handle, dtr ? SETDTR : CLRDTR))
    {
        return w_fail(GetLastError());
    }
    port.dtr = dtr;
    return 0;
}

int ioctl(int fd, int request, void *arg)
{
    if (is_serial(fd) && request == TIOCMGET)
    {
        return get_lines(arg);
    }
    if (is_serial(fd) && request == TIOCMSET)
    {
        return set_lines(*(int *) arg);
    }
    errno = EINVAL;
    return -1;
}
