/*
 * Keyboard input and screen output.
 *
 * Windows 10 and later understand ANSI escape sequences. For Windows 7 to 8.1
 * the common ones are translated to console calls here. Set TIO_NO_VT=1 to
 * use that translation on any version.
 */

#include "internal.h"
#include <mmsystem.h>

#ifndef ENABLE_VIRTUAL_TERMINAL_PROCESSING
#define ENABLE_VIRTUAL_TERMINAL_PROCESSING 0x0004
#endif
#ifndef DISABLE_NEWLINE_AUTO_RETURN
#define DISABLE_NEWLINE_AUTO_RETURN 0x0008
#endif
#ifndef ENABLE_VIRTUAL_TERMINAL_INPUT
#define ENABLE_VIRTUAL_TERMINAL_INPUT 0x0200
#endif

static CRITICAL_SECTION lock;
static HANDLE screen = INVALID_HANDLE_VALUE;    // Console behind stdout or stderr, if any
static DWORD startup_mode;
static UINT startup_codepage;
static WORD startup_attributes;
static bool native_ansi;
static bool raw_newline;                        // Line feed only moves down

static CONSOLE_CURSOR_INFO startup_cursor;

static void flush_pending(void);
static void reverse_screen(void);
static bool lock_console(void);
static bool screen_reversed;

/* Runs after all other exit handlers */
static void restore_console(void)
{
    if (!lock_console())
    {
        return;
    }
    flush_pending();
    if (screen != INVALID_HANDLE_VALUE)
    {
        if (screen_reversed)
        {
            reverse_screen();
        }
        SetConsoleTextAttribute(screen, startup_attributes);
        SetConsoleCursorInfo(screen, &startup_cursor);
        SetConsoleMode(screen, startup_mode);
        SetConsoleOutputCP(startup_codepage);
    }
    LeaveCriticalSection(&lock);
}

__attribute__((constructor)) static void console_init(void)
{
    CONSOLE_SCREEN_BUFFER_INFO info;

    InitializeCriticalSection(&lock);
    atexit(restore_console);

    // No newline translation: tio handles its own line endings
    _setmode(STDIN_FILENO, _O_BINARY);
    _setmode(STDOUT_FILENO, _O_BINARY);
    _setmode(STDERR_FILENO, _O_BINARY);

    // Allow delays of a few milliseconds; the default resolution is 16 ms
    timeBeginPeriod(1);

    for (int fd = STDOUT_FILENO; fd <= STDERR_FILENO; fd++)
    {
        HANDLE handle = (HANDLE) _get_osfhandle(fd);
        if (GetConsoleMode(handle, &startup_mode))
        {
            screen = handle;
            break;
        }
    }
    if (screen == INVALID_HANDLE_VALUE || !GetConsoleScreenBufferInfo(screen, &info))
    {
        screen = INVALID_HANDLE_VALUE;
        return;
    }
    startup_attributes = info.wAttributes;
    startup_codepage = GetConsoleOutputCP();
    GetConsoleCursorInfo(screen, &startup_cursor);
    native_ansi = getenv("TIO_NO_VT") == NULL &&
                  SetConsoleMode(screen, startup_mode | ENABLE_PROCESSED_OUTPUT | ENABLE_VIRTUAL_TERMINAL_PROCESSING);
    if (native_ansi)
    {
        // For what Lua prints. Windows 7 has bugs with this code page.
        SetConsoleOutputCP(CP_UTF8);
    }
}

/* ANSI escape sequences for consoles without support for them */

static struct
{
    enum { TEXT, ESCAPE, CHARSET, CSI, STRING, STRING_ESCAPE } state;
    int params[16];
    int count;
    char prefix;
    WORD colors;    // Foreground in bits 0-3, background in bits 4-7
    bool bold;
    bool reverse;
    bool started;
    COORD saved;
} ansi;

/* Swap the text and background colours of the visible screen */
static void reverse_screen(void)
{
    static WORD row[1024];
    CONSOLE_SCREEN_BUFFER_INFO info;
    DWORD count;

    if (!GetConsoleScreenBufferInfo(screen, &info))
    {
        return;
    }
    screen_reversed = !screen_reversed;
    for (COORD at = { .X = 0, .Y = info.srWindow.Top }; at.Y <= info.srWindow.Bottom; at.Y++)
    {
        if (!ReadConsoleOutputAttribute(screen, row, MIN(info.dwSize.X, 1024), at, &count))
        {
            return;
        }
        for (DWORD i = 0; i < count; i++)
        {
            row[i] = (row[i] & 0xff00) | (row[i] & 0x0f) << 4 | (row[i] & 0xf0) >> 4;
        }
        WriteConsoleOutputAttribute(screen, row, count, at, &count);
    }
}

static void put_text(const WCHAR *text, DWORD length)
{
    DWORD written;

    if (length > 0)
    {
        WriteConsoleW(screen, text, length, &written, NULL);
    }
}

static void apply_colors(void)
{
    WORD foreground = ansi.colors & 0x0f;
    WORD background = (ansi.colors >> 4) & 0x0f;

    if (ansi.bold)
    {
        foreground |= FOREGROUND_INTENSITY;
    }
    SetConsoleTextAttribute(screen, ansi.reverse ? background | foreground << 4 : foreground | background << 4);
}

/* Windows colours have red and blue the other way round from ANSI */
static WORD ansi_color(int index)
{
    return (index & 1 ? FOREGROUND_RED : 0) | (index & 2 ? FOREGROUND_GREEN : 0) |
           (index & 4 ? FOREGROUND_BLUE : 0) | (index & 8 ? FOREGROUND_INTENSITY : 0);
}

static WORD nearest_color(int r, int g, int b)
{
    int max = MAX(r, MAX(g, b));
    int half = max / 2;

    if (max < 48)
    {
        return 0;
    }
    if (max < 100 && max - MIN(r, MIN(g, b)) < 32)
    {
        return FOREGROUND_INTENSITY; // Dark grey
    }
    return (r > half ? FOREGROUND_RED : 0) | (g > half ? FOREGROUND_GREEN : 0) |
           (b > half ? FOREGROUND_BLUE : 0) | (max > 192 ? FOREGROUND_INTENSITY : 0);
}

static WORD color_256(int index)
{
    if (index < 16)
    {
        return ansi_color(index);
    }
    if (index >= 232)
    {
        int grey = 8 + (index - 232) * 10;
        return nearest_color(grey, grey, grey);
    }
    index -= 16;
    return nearest_color(index / 36 * 51, index / 6 % 6 * 51, index % 6 * 51);
}

static void set_graphics(void)
{
    for (int i = 0; i < MAX(ansi.count, 1); i++)
    {
        int p = ansi.params[i];
        int color = -1;

        if ((p == 38 || p == 48) && i + 2 < ansi.count && ansi.params[i + 1] == 5)
        {
            color = color_256(ansi.params[i + 2] & 255);
            i += 2;
        }
        else if ((p == 38 || p == 48) && i + 4 < ansi.count && ansi.params[i + 1] == 2)
        {
            color = nearest_color(ansi.params[i + 2], ansi.params[i + 3], ansi.params[i + 4]);
            i += 4;
        }
        else if ((p >= 30 && p <= 37) || (p >= 40 && p <= 47))
        {
            color = ansi_color(p % 10);
        }
        else if ((p >= 90 && p <= 97) || (p >= 100 && p <= 107))
        {
            color = ansi_color(p % 10 + 8);
        }
        else if (p == 39 || p == 49)
        {
            color = p == 39 ? startup_attributes & 0x0f : (startup_attributes >> 4) & 0x0f;
        }

        if (color >= 0)
        {
            bool background = (p >= 40 && p <= 49) || p >= 100;
            ansi.colors = background ? (ansi.colors & 0x0f) | color << 4 : (ansi.colors & 0xf0) | color;
        }
        else if (p == 0)
        {
            ansi.colors = startup_attributes & 0xff;
            ansi.bold = ansi.reverse = false;
        }
        else if (p == 1 || p == 22)
        {
            ansi.bold = p == 1;
        }
        else if (p == 7 || p == 27)
        {
            ansi.reverse = p == 7;
        }
    }
    apply_colors();
}

static void move_cursor(int x, int y, const CONSOLE_SCREEN_BUFFER_INFO *info)
{
    COORD position =
    {
        .X = MAX(0, MIN(x, info->dwSize.X - 1)),
        .Y = MAX(0, MIN(y, info->dwSize.Y - 1)),
    };
    SetConsoleCursorPosition(screen, position);
}

static void erase(int x1, int y1, int x2, int y2, const CONSOLE_SCREEN_BUFFER_INFO *info)
{
    int length = (y2 - y1) * info->dwSize.X + x2 - x1;
    COORD start = { .X = x1, .Y = y1 };
    DWORD written;

    if (length > 0)
    {
        FillConsoleOutputCharacterW(screen, L' ', length, start, &written);
        FillConsoleOutputAttribute(screen, info->wAttributes, length, start, &written);
    }
}

static void run_sequence(char command)
{
    CONSOLE_SCREEN_BUFFER_INFO info;
    int p = ansi.params[0];
    int n = MAX(p, 1);

    if (command == 'm' && ansi.prefix == 0)
    {
        set_graphics();
        return;
    }
    if (!GetConsoleScreenBufferInfo(screen, &info))
    {
        return;
    }

    int x = info.dwCursorPosition.X;
    int y = info.dwCursorPosition.Y;
    int top = info.srWindow.Top;
    int bottom = info.srWindow.Bottom;
    int width = info.dwSize.X;

    if (ansi.prefix)
    {
        CONSOLE_CURSOR_INFO cursor;
        if (ansi.prefix == '?' && (command == 'h' || command == 'l') && p == 25 && GetConsoleCursorInfo(screen, &cursor))
        {
            cursor.bVisible = command == 'h';
            SetConsoleCursorInfo(screen, &cursor);
        }
        else if (ansi.prefix == '?' && (command == 'h' || command == 'l') && p == 5)
        {
            if (screen_reversed != (command == 'h'))
            {
                reverse_screen();
            }
        }
        return;
    }

    switch (command)
    {
        case 'A': move_cursor(x, MAX(y - n, top), &info); break;
        case 'B': move_cursor(x, MIN(y + n, bottom), &info); break;
        case 'C': move_cursor(x + n, y, &info); break;
        case 'D': move_cursor(x - n, y, &info); break;
        case 'E': move_cursor(0, MIN(y + n, bottom), &info); break;
        case 'F': move_cursor(0, MAX(y - n, top), &info); break;
        case 'G': move_cursor(n - 1, y, &info); break;
        case 'd': move_cursor(x, MIN(top + n - 1, bottom), &info); break;
        case 'H':
        case 'f':
            move_cursor(MAX(ansi.params[1], 1) - 1, MIN(top + n - 1, bottom), &info);
            break;
        case 'J':
            erase(p == 0 ? x : 0, p == 0 ? y : top, p == 1 ? x + 1 : width, p == 1 ? y : bottom, &info);
            break;
        case 'K':
            erase(p == 0 ? x : 0, y, p == 1 ? x + 1 : width, y, &info);
            break;
        case 's': ansi.saved = info.dwCursorPosition; break;
        case 'u': SetConsoleCursorPosition(screen, ansi.saved); break;
        default: break;
    }
}

static void line_feed(void)
{
    CONSOLE_SCREEN_BUFFER_INFO before, after;

    GetConsoleScreenBufferInfo(screen, &before);
    put_text(L"\n", 1);
    if (raw_newline && GetConsoleScreenBufferInfo(screen, &after))
    {
        move_cursor(before.dwCursorPosition.X, after.dwCursorPosition.Y, &after);
    }
}

static void escape_char(WCHAR c)
{
    CONSOLE_SCREEN_BUFFER_INFO info;

    ansi.state = TEXT;
    switch (c)
    {
        case '[':
            memset(ansi.params, 0, sizeof(ansi.params));
            ansi.count = 0;
            ansi.prefix = 0;
            ansi.state = CSI;
            break;
        case ']': case 'P': case '_': case '^':
            ansi.state = STRING;
            break;
        case '(': case ')': case '*': case '+': case '#':
            ansi.state = CHARSET;
            break;
        case 'c':
            // Reset: default colours, clear screen
            ansi.count = 0;
            ansi.params[0] = 0;
            set_graphics();
            if (GetConsoleScreenBufferInfo(screen, &info))
            {
                erase(0, info.srWindow.Top, info.dwSize.X, info.srWindow.Bottom, &info);
                move_cursor(0, info.srWindow.Top, &info);
            }
            break;
        case '7':
        case '8':
            ansi.prefix = 0;
            run_sequence(c == '7' ? 's' : 'u');
            break;
        default:
            break;
    }
}

static void put_translated(const WCHAR *text, DWORD length)
{
    DWORD start = 0;

    if (!ansi.started)
    {
        ansi.started = true;
        ansi.colors = startup_attributes & 0xff;
    }

    for (DWORD i = 0; i < length; i++)
    {
        WCHAR c = text[i];

        if (ansi.state == TEXT)
        {
            if (c == '\n' || c == 0x1b || c == 0x0e || c == 0x0f || c == 0)
            {
                put_text(text + start, i - start);
                start = i + 1;
                if (c == '\n')
                {
                    line_feed();
                }
                else if (c == 0x1b)
                {
                    ansi.state = ESCAPE;
                }
            }
            continue;
        }

        start = i + 1;
        switch (ansi.state)
        {
            case ESCAPE:
                escape_char(c);
                break;
            case CHARSET:
                ansi.state = TEXT;
                break;
            case CSI:
                if (c >= '0' && c <= '9')
                {
                    ansi.count = MAX(ansi.count, 1);
                    int *param = &ansi.params[ansi.count - 1];
                    *param = MIN(*param * 10 + (c - '0'), 9999);
                }
                else if (c == ';' || c == ':')
                {
                    ansi.count = MIN(MAX(ansi.count, 1) + 1, 16);
                    ansi.params[ansi.count - 1] = 0;
                }
                else if (c >= 0x20 && c < 0x40)
                {
                    ansi.prefix = c;
                }
                else
                {
                    ansi.state = TEXT;
                    if (c >= 0x40 && c < 0x7f)
                    {
                        run_sequence(c);
                    }
                }
                break;
            case STRING:
                ansi.state = c == 0x07 ? TEXT : c == 0x1b ? STRING_ESCAPE : STRING;
                break;
            case STRING_ESCAPE:
                ansi.state = c == '\\' ? TEXT : STRING;
                break;
            default:
                break;
        }
    }
    if (ansi.state == TEXT)
    {
        put_text(text + start, length - start);
    }
}

/* Output */

/* Length of the UTF-8 character starting with this byte */
static int utf8_length(unsigned char c)
{
    return c < 0x80 ? 1 : c >= 0xc2 && c < 0xe0 ? 2 : c >= 0xe0 && c < 0xf0 ? 3 : c >= 0xf0 && c < 0xf5 ? 4 : 1;
}

static void screen_write(const char *data, size_t length)
{
    // Received data arrives a byte at a time, so characters may be split
    static char partial[4];
    static int partial_length;

    WCHAR text[1024];
    DWORD count = 0;

    for (size_t i = 0; i < length; i++)
    {
        unsigned char c = data[i];
        bool continues = (c & 0xc0) == 0x80;

        if (partial_length > 0 && !continues)
        {
            text[count++] = 0xfffd;
            partial_length = 0;
        }
        if (c < 0x80)
        {
            text[count++] = c;
        }
        else if (partial_length == 0 && utf8_length(c) == 1)
        {
            text[count++] = 0xfffd;
        }
        else
        {
            partial[partial_length++] = c;
            if (partial_length == utf8_length(partial[0]))
            {
                count += MultiByteToWideChar(CP_UTF8, 0, partial, partial_length, text + count, 4);
                partial_length = 0;
            }
        }

        if (count > 0 && (count > 1000 || i == length - 1))
        {
            if (native_ansi)
            {
                put_text(text, count);
            }
            else
            {
                put_translated(text, count);
            }
            count = 0;
        }
    }
}

/* tio prints received data a byte at a time, and a console call for each is
 * too slow for 115200 baud. So output is collected here while it handles
 * received data and w_select() finds more, but not for longer than this. */
#define COLLECT_MS 20
static char pending[8192];
static size_t pending_length;
static DWORD pending_since;
static bool collecting;

static ssize_t write_now(int fd, const char *data, size_t length)
{
    size_t done = 0;
    ssize_t result = length;

    if (screen != INVALID_HANDLE_VALUE && w_isatty(fd))
    {
        screen_write(data, length);
    }
    else
    {
        while (done < length)
        {
            int count = _write(fd, data + done, MIN(length - done, 32768));
            if (count <= 0)
            {
                result = -1;
                break;
            }
            done += count;
        }
    }
    return result;
}

static void flush_pending(void)
{
    if (pending_length > 0)
    {
        write_now(STDOUT_FILENO, pending, pending_length);
        pending_length = 0;
    }
}

/* Returns false if output is stuck: another thread has been writing to a pipe
 * that nobody reads for a second when tio should exit */
static bool lock_console(void)
{
    static bool stuck;

    if (!w_exiting())
    {
        EnterCriticalSection(&lock);
        return true;
    }
    for (int i = 0; i < 100 && !stuck; i++)
    {
        if (TryEnterCriticalSection(&lock))
        {
            return true;
        }
        Sleep(10);
    }
    stuck = true;
    return false;
}

void console_collect(bool enable)
{
    if (!lock_console())
    {
        return;
    }
    if (!enable)
    {
        flush_pending();
    }
    collecting = enable;
    LeaveCriticalSection(&lock);
}

bool console_due(void)
{
    return pending_length > 0 && GetTickCount() - pending_since >= COLLECT_MS;
}

ssize_t console_write(int fd, const char *data, size_t length)
{
    ssize_t result = length;

    // Keep anything the C runtime has buffered in order
    fflush(fd == STDOUT_FILENO ? stdout : stderr);

    if (!lock_console())
    {
        return length;
    }
    if (fd != STDOUT_FILENO || length > sizeof(pending) - pending_length)
    {
        flush_pending();
    }
    if (collecting && fd == STDOUT_FILENO && length <= sizeof(pending))
    {
        if (pending_length == 0)
        {
            pending_since = GetTickCount();
        }
        memcpy(pending + pending_length, data, length);
        pending_length += length;
    }
    else
    {
        result = write_now(fd, data, length);
    }
    LeaveCriticalSection(&lock);
    return result;
}

static int print_to(int fd, const char *format, va_list args)
{
    char buffer[1024];
    char *text = buffer;
    va_list again;

    va_copy(again, args);
    int length = __mingw_vsnprintf(buffer, sizeof(buffer), format, args);
    if (length >= (int) sizeof(buffer))
    {
        text = malloc(length + 1);
        if (text)
        {
            __mingw_vsnprintf(text, length + 1, format, again);
        }
    }
    va_end(again);

    if (length > 0 && text)
    {
        console_write(fd, text, length);
    }
    if (text != buffer)
    {
        free(text);
    }
    return length;
}

int w_vprintf(const char *format, va_list args)
{
    return print_to(STDOUT_FILENO, format, args);
}

int w_printf(const char *format, ...)
{
    va_list args;
    va_start(args, format);
    int result = print_to(STDOUT_FILENO, format, args);
    va_end(args);
    return result;
}

int w_fprintf(FILE *stream, const char *format, ...)
{
    va_list args;
    va_start(args, format);
    int result = stream == stdout ? print_to(STDOUT_FILENO, format, args) :
                 stream == stderr ? print_to(STDERR_FILENO, format, args) :
                 __mingw_vfprintf(stream, format, args);
    va_end(args);
    return result;
}

int w_putchar(int c)
{
    char byte = c;
    console_write(STDOUT_FILENO, &byte, 1);
    return (unsigned char) c;
}

/* Input */

/* Escape sequence a POSIX terminal sends for a key, or NULL */
static const char *key_sequence(WORD key)
{
    switch (key)
    {
        case VK_UP:     return "\x1b[A";
        case VK_DOWN:   return "\x1b[B";
        case VK_RIGHT:  return "\x1b[C";
        case VK_LEFT:   return "\x1b[D";
        case VK_HOME:   return "\x1b[H";
        case VK_END:    return "\x1b[F";
        case VK_INSERT: return "\x1b[2~";
        case VK_DELETE: return "\x1b[3~";
        case VK_PRIOR:  return "\x1b[5~";
        case VK_NEXT:   return "\x1b[6~";
        case VK_F1:     return "\x1bOP";
        case VK_F2:     return "\x1bOQ";
        case VK_F3:     return "\x1bOR";
        case VK_F4:     return "\x1bOS";
        case VK_F5:     return "\x1b[15~";
        case VK_F6:     return "\x1b[17~";
        case VK_F7:     return "\x1b[18~";
        case VK_F8:     return "\x1b[19~";
        case VK_F9:     return "\x1b[20~";
        case VK_F10:    return "\x1b[21~";
        case VK_F11:    return "\x1b[23~";
        case VK_F12:    return "\x1b[24~";
        default:        return NULL;
    }
}

/* Convert a key press to the bytes a POSIX terminal sends */
static int key_bytes(const KEY_EVENT_RECORD *key, char *out)
{
    static WCHAR high_surrogate;

    WCHAR c = key->uChar.UnicodeChar;
    WORD code = key->wVirtualKeyCode;
    DWORD modifiers = key->dwControlKeyState;
    bool ctrl = modifiers & (LEFT_CTRL_PRESSED | RIGHT_CTRL_PRESSED);
    bool alt = modifiers & (LEFT_ALT_PRESSED | RIGHT_ALT_PRESSED);
    int length = 0;

    if (!key->bKeyDown && !(code == VK_MENU && c != 0))
    {
        // Releasing Alt delivers a character typed on the numeric keypad
        return 0;
    }
    if (c == 0)
    {
        const char *sequence = key_sequence(code);
        if (sequence)
        {
            strcpy(out, sequence);
            return strlen(sequence);
        }
        if (!ctrl || (code != VK_SPACE && code != '2'))
        {
            return 0;
        }
    }

    if (code == VK_BACK)
    {
        c = ctrl ? 0x08 : 0x7f;
    }
    else if (code == VK_SPACE && ctrl)
    {
        c = 0;
    }

    if (IS_HIGH_SURROGATE(c))
    {
        high_surrogate = c;
        return 0;
    }
    if (alt && !ctrl && key->bKeyDown)
    {
        // Ctrl and Alt together are AltGr, which types a character of its own
        out[length++] = 0x1b;
    }

    WCHAR text[2] = { high_surrogate, c };
    bool pair = high_surrogate && IS_LOW_SURROGATE(c);
    high_surrogate = 0;
    return length + WideCharToMultiByte(CP_UTF8, 0, pair ? text : text + 1, pair ? 2 : 1, out + length, 8, NULL, NULL);
}

ssize_t console_read(char *buffer, size_t count)
{
    static INPUT_RECORD records[64];
    static DWORD available, next;
    static char bytes[16];      // What the current key sends...
    static int size, repeats;   // ...and how often it still has to

    HANDLE input = (HANDLE) _get_osfhandle(STDIN_FILENO);
    size_t length = 0;

    // Keeps what does not fit in the buffer for the next call
    while (true)
    {
        while (repeats > 0 && length + size <= count)
        {
            memcpy(buffer + length, bytes, size);
            length += size;
            repeats--;
        }
        if (repeats > 0 || (length > 0 && next == available))
        {
            return length;
        }
        if (next == available)
        {
            next = available = 0;
            if (!ReadConsoleInputW(input, records, 64, &available))
            {
                return w_fail(GetLastError());
            }
        }
        const INPUT_RECORD *record = &records[next++];
        size = record->EventType == KEY_EVENT ? key_bytes(&record->Event.KeyEvent, bytes) : 0;
        repeats = size > 0 ? MAX(record->Event.KeyEvent.wRepeatCount, 1) : 0;
    }
}

/* Terminal settings */

int console_getattr(int fd, struct termios *tio)
{
    DWORD mode;

    if (!GetConsoleMode((HANDLE) _get_osfhandle(fd), &mode))
    {
        errno = ENOTTY;
        return -1;
    }
    memset(tio, 0, sizeof(*tio));
    tio->w_saved = true;
    tio->w_mode = mode;
    return 0;
}

int console_setattr(int fd, const struct termios *tio)
{
    HANDLE handle = (HANDLE) _get_osfhandle(fd);
    DWORD mode = tio->w_mode;

    if (fd == STDIN_FILENO)
    {
        if (!tio->w_saved)
        {
            mode &= ~(ENABLE_LINE_INPUT | ENABLE_ECHO_INPUT | ENABLE_PROCESSED_INPUT |
                      ENABLE_MOUSE_INPUT | ENABLE_WINDOW_INPUT | ENABLE_VIRTUAL_TERMINAL_INPUT);
        }
    }
    else
    {
        raw_newline = !tio->w_saved;
        if (raw_newline && native_ansi)
        {
            mode |= DISABLE_NEWLINE_AUTO_RETURN;
        }
    }
    // Early versions of Windows 10 lack DISABLE_NEWLINE_AUTO_RETURN
    return SetConsoleMode(handle, mode) || SetConsoleMode(handle, mode & ~DISABLE_NEWLINE_AUTO_RETURN)
           ? 0 : w_fail(GetLastError());
}
