/*
 * Descriptors for the things tio waits on: the serial port, the pipe that
 * carries keyboard input to the main thread, and sockets.
 *
 * They are numbered from SERIAL_FD up, clear of the C runtime's descriptors.
 * That also keeps Winsock handles, whose values could be the same as a C
 * runtime descriptor, out of tio's sight.
 */

#include "internal.h"

#define PIPE_READ_FD   1001
#define PIPE_WRITE_FD  1002
#define SOCKET_FD      1100
#define SOCKET_MAX     32
#define SEND_STALL_MS  1000 // Received data has to wait in the driver meanwhile

/* Keyboard input pipe */

static struct
{
    char buffer[65536];
    size_t head;
    size_t count;
    bool closed;
    HANDLE readable; // Data or end of file
    HANDLE writable;
} fifo;

static CRITICAL_SECTION fifo_lock;

static struct
{
    SOCKET socket;
    HANDLE event;
} sockets[SOCKET_MAX];

__attribute__((constructor)) static void fd_init(void)
{
    InitializeCriticalSection(&fifo_lock);
    fifo.readable = CreateEventA(NULL, TRUE, FALSE, NULL);
    fifo.writable = CreateEventA(NULL, TRUE, TRUE, NULL);
    for (int i = 0; i < SOCKET_MAX; i++)
    {
        sockets[i].socket = INVALID_SOCKET;
    }
}

int w_pipe(int fds[2])
{
    fds[0] = PIPE_READ_FD;
    fds[1] = PIPE_WRITE_FD;
    return 0;
}

static ssize_t fifo_read(char *buffer, size_t count)
{
    size_t done = 0;

    w_wait(fifo.readable, INFINITE);

    EnterCriticalSection(&fifo_lock);
    while (done < count && fifo.count > 0)
    {
        buffer[done++] = fifo.buffer[fifo.head];
        fifo.head = (fifo.head + 1) % sizeof(fifo.buffer);
        fifo.count--;
    }
    if (fifo.count == 0 && !fifo.closed)
    {
        ResetEvent(fifo.readable);
    }
    SetEvent(fifo.writable);
    LeaveCriticalSection(&fifo_lock);

    return done;
}

/* Stores everything, as a POSIX pipe does. tio does not expect less. */
static ssize_t fifo_write(const char *buffer, size_t count)
{
    size_t done = 0;

    while (done < count)
    {
        w_wait(fifo.writable, INFINITE);

        EnterCriticalSection(&fifo_lock);
        while (done < count && fifo.count < sizeof(fifo.buffer))
        {
            fifo.buffer[(fifo.head + fifo.count) % sizeof(fifo.buffer)] = buffer[done++];
            fifo.count++;
        }
        if (fifo.count == sizeof(fifo.buffer))
        {
            ResetEvent(fifo.writable);
        }
        SetEvent(fifo.readable);
        LeaveCriticalSection(&fifo_lock);
    }
    return done;
}

/* Sockets */

static bool is_socket(int fd)
{
    return fd >= SOCKET_FD && fd < SOCKET_FD + SOCKET_MAX && sockets[fd - SOCKET_FD].socket != INVALID_SOCKET;
}

#define SOCKET_OF(fd) (is_socket(fd) ? sockets[(fd) - SOCKET_FD].socket : INVALID_SOCKET)

static int socket_result(int result)
{
    return result == SOCKET_ERROR ? w_fail(WSAGetLastError()) : result;
}

static int add_socket(SOCKET s)
{
    if (s == INVALID_SOCKET)
    {
        return w_fail(WSAGetLastError());
    }
    for (int i = 0; i < SOCKET_MAX; i++)
    {
        if (sockets[i].socket == INVALID_SOCKET)
        {
            sockets[i].socket = s;
            sockets[i].event = WSACreateEvent();
            // Or a program started by --exec could keep the network port in use
            SetHandleInformation((HANDLE) s, HANDLE_FLAG_INHERIT, 0);
            return SOCKET_FD + i;
        }
    }
    closesocket(s);
    errno = EMFILE;
    return -1;
}

/* Have the socket's event signal activity. This makes the socket non-blocking. */
static void watch_socket(int fd)
{
    WSAEventSelect(SOCKET_OF(fd), sockets[fd - SOCKET_FD].event, FD_READ | FD_ACCEPT | FD_CLOSE);
}

int w_socket(int family, int type, int protocol)
{
    static bool started = false;

    if (!started)
    {
        WSADATA data;
        int error = WSAStartup(MAKEWORD(2, 2), &data);
        if (error)
        {
            return w_fail(error);
        }
        started = true;
    }
    int fd = add_socket(socket(family, type, protocol));
    if (fd != -1 && family == AF_INET6)
    {
        // Accept IPv4 clients too, like other systems
        DWORD off = 0;
        setsockopt(SOCKET_OF(fd), IPPROTO_IPV6, IPV6_V6ONLY, (char *) &off, sizeof(off));
    }
    return fd;
}

int w_accept(int fd, struct sockaddr *addr, socklen_t *len)
{
    int client = add_socket(accept(SOCKET_OF(fd), addr, len));
    if (client != -1)
    {
        watch_socket(client);
    }
    return client;
}

int w_bind(int fd, const struct sockaddr *addr, socklen_t len)
{
    return socket_result(bind(SOCKET_OF(fd), addr, len));
}

int w_listen(int fd, int backlog)
{
    int result = socket_result(listen(SOCKET_OF(fd), backlog));
    if (result == 0)
    {
        watch_socket(fd);
    }
    return result;
}

int w_connect(int fd, const struct sockaddr *addr, socklen_t len)
{
    return socket_result(connect(SOCKET_OF(fd), addr, len));
}

int w_setsockopt(int fd, int level, int name, const void *value, socklen_t len)
{
    // On Windows SO_REUSEADDR would let a second program take over a port that
    // is in use. What it is wanted for, restarting quickly, works without it.
    if (level == SOL_SOCKET && name == SO_REUSEADDR)
    {
        return 0;
    }
    return socket_result(setsockopt(SOCKET_OF(fd), level, name, value, len));
}

ssize_t w_send(int fd, const void *buffer, size_t count, int flags)
{
    SOCKET s = SOCKET_OF(fd);
    int result = send(s, buffer, count, flags);

    if (result == SOCKET_ERROR && WSAGetLastError() == WSAEWOULDBLOCK)
    {
        // POSIX tio blocks here. Do too, but not for ever.
        struct pollfd wait = { .fd = s, .events = POLLWRNORM };
        if (WSAPoll(&wait, 1, SEND_STALL_MS) == 1)
        {
            result = send(s, buffer, count, flags);
        }
        else
        {
            WSASetLastError(WSAETIMEDOUT);
        }
    }
    return socket_result(result);
}

/* Waiting */

static bool is_ready(int fd)
{
    if (is_serial(fd))
    {
        return serial_ready();
    }
    if (fd == PIPE_READ_FD)
    {
        return WaitForSingleObject(fifo.readable, 0) == WAIT_OBJECT_0;
    }
    if (is_socket(fd))
    {
        // Clear the event before looking, so that anything later sets it again
        WSAResetEvent(sockets[fd - SOCKET_FD].event);
        struct pollfd check = { .fd = SOCKET_OF(fd), .events = POLLRDNORM };
        return WSAPoll(&check, 1, 0) != 0;
    }
    return true;
}

static HANDLE wait_handle(int fd)
{
    return is_serial(fd) ? serial_event() : fd == PIPE_READ_FD ? fifo.readable : sockets[fd - SOCKET_FD].event;
}

/* Wait until some descriptors are ready or the timeout (-1 for none) expires.
 * Moves the ready ones to the front of the array and returns their number. */
static int wait_ready(int *fds, int count, int timeout)
{
    HANDLE handles[MAXIMUM_WAIT_OBJECTS];   // The last one is for exiting
    ULONGLONG deadline = GetTickCount64() + (timeout > 0 ? timeout : 0);

    if (count >= MAXIMUM_WAIT_OBJECTS)
    {
        errno = EINVAL;
        return -1;
    }
    while (true)
    {
        int ready = 0;
        for (int i = 0; i < count; i++)
        {
            int fd = fds[i];
            if (is_ready(fd))
            {
                fds[i] = fds[ready];
                fds[ready++] = fd;
            }
        }
        ULONGLONG now = GetTickCount64();
        if (ready > 0 || (timeout >= 0 && now >= deadline))
        {
            return ready;
        }
        for (int i = 0; i < count; i++)
        {
            handles[i] = wait_handle(fds[i]);
        }
        handles[count] = w_exit_event;
        DWORD result = WaitForMultipleObjects(count + 1, handles, FALSE, timeout < 0 ? INFINITE : (DWORD) (deadline - now));
        w_check_exiting();
        if (result == WAIT_FAILED)
        {
            return w_fail(GetLastError());
        }
    }
}

static void copy_fds(int *fds, const fd_set *set)
{
    for (unsigned int i = 0; i < set->fd_count; i++)
    {
        fds[i] = set->fd_array[i];
    }
}

int w_select(int nfds, fd_set *read, fd_set *write, fd_set *except, struct timeval *timeout)
{
    int fds[FD_SETSIZE];
    int count = read->fd_count;

    (void) nfds;
    (void) write;
    (void) except;

    w_check_exiting();
    copy_fds(fds, read);
    int ready = wait_ready(fds, count, 0);

    // Show what was received, unless there is more to add to it
    bool more = false;
    for (int i = 0; i < ready; i++)
    {
        more |= is_serial(fds[i]);
    }
    if (!more || console_due())
    {
        console_collect(false);
    }
    if (ready == 0)
    {
        copy_fds(fds, read);
        ready = wait_ready(fds, count, timeout ? timeout->tv_sec * 1000 + timeout->tv_usec / 1000 : -1);
    }
    FD_ZERO(read);
    for (int i = 0; i < ready; i++)
    {
        FD_SET((SOCKET) fds[i], read);
        if (is_serial(fds[i]))
        {
            console_collect(true);
        }
    }
    return ready;
}

int w_poll(struct pollfd *fds, unsigned long count, int timeout)
{
    int fd = fds[0].fd;

    if (count != 1)
    {
        errno = EINVAL;
        return -1;
    }
    console_collect(false);
    int ready = wait_ready(&fd, 1, timeout);
    fds[0].revents = ready > 0 ? POLLIN : 0;
    return ready;
}

/* Files */

int w_open(const char *path, int flags, ...)
{
    int mode = 0;

    if (serial_is_port_name(path))
    {
        return serial_open(path);
    }
    if (flags & O_CREAT)
    {
        va_list args;
        va_start(args, flags);
        mode = va_arg(args, int);
        va_end(args);
    }
    return _open(path, flags | _O_BINARY, mode & (_S_IREAD | _S_IWRITE));
}

int w_close(int fd)
{
    if (is_serial(fd))
    {
        serial_close();
        return 0;
    }
    if (fd == PIPE_WRITE_FD)
    {
        EnterCriticalSection(&fifo_lock);
        fifo.closed = true;
        SetEvent(fifo.readable);
        LeaveCriticalSection(&fifo_lock);
        return 0;
    }
    if (is_socket(fd))
    {
        closesocket(SOCKET_OF(fd));
        WSACloseEvent(sockets[fd - SOCKET_FD].event);
        sockets[fd - SOCKET_FD].socket = INVALID_SOCKET;
        return 0;
    }
    return _close(fd);
}

ssize_t w_read(int fd, void *buffer, size_t count)
{
    if (is_serial(fd))
    {
        return serial_read(buffer, count);
    }
    if (fd == PIPE_READ_FD)
    {
        console_collect(false);
        return fifo_read(buffer, count);
    }
    if (is_socket(fd))
    {
        return socket_result(recv(SOCKET_OF(fd), buffer, count, 0));
    }
    if (fd == STDIN_FILENO && w_isatty(fd))
    {
        return console_read(buffer, count);
    }
    return _read(fd, buffer, count);
}

ssize_t w_write(int fd, const void *buffer, size_t count)
{
    if (is_serial(fd))
    {
        return serial_write(buffer, count);
    }
    if (fd == PIPE_WRITE_FD)
    {
        return fifo_write(buffer, count);
    }
    if (fd == STDOUT_FILENO)
    {
        return console_write(fd, buffer, count);
    }
    return _write(fd, buffer, count);
}

int w_access(const char *path, int mode)
{
    if (serial_is_port_name(path))
    {
        errno = ENOENT;
        return serial_exists(path) ? 0 : -1;
    }
    return _access(path, mode);
}

int w_isatty(int fd)
{
    DWORD mode;

    // Not _isatty(), which is also true for the NUL device
    return is_serial(fd) || (fd >= 0 && fd <= STDERR_FILENO && GetConsoleMode((HANDLE) _get_osfhandle(fd), &mode));
}
