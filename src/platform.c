#include "../include/platform.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define WHEEL_NOTCH 120  // Win32 WHEEL_DELTA; macOS reports one notch per event

// ===========================================================================
// Windows implementation
// ===========================================================================
#ifdef _WIN32

static HANDLE g_in_handle = NULL;
static DWORD g_saved_in_mode = 0;

void platform_terminal_init(void) {
    SetConsoleOutputCP(65001);

    HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD out_mode = 0;
    GetConsoleMode(out, &out_mode);
    SetConsoleMode(out, out_mode | ENABLE_VIRTUAL_TERMINAL_PROCESSING);

    g_in_handle = GetStdHandle(STD_INPUT_HANDLE);
    GetConsoleMode(g_in_handle, &g_saved_in_mode);
    // Disable line editing, keep mouse events, and turn off quick edit so wheel
    // input reaches the app.
    DWORD desired = g_saved_in_mode;
    desired &= ~(ENABLE_ECHO_INPUT | ENABLE_LINE_INPUT | ENABLE_QUICK_EDIT_MODE);
    desired |= ENABLE_EXTENDED_FLAGS | ENABLE_MOUSE_INPUT;
    SetConsoleMode(g_in_handle, desired);
}

void platform_terminal_restore(void) {
    printf("\033[?25h\n");
    if (g_in_handle) {
        SetConsoleMode(g_in_handle, g_saved_in_mode);
    }
}

int platform_wheel_poll(void) {
    if (!g_in_handle) {
        return 0;
    }

    DWORD event_count = 0;
    INPUT_RECORD records[32];
    int notches = 0;

    if (!GetNumberOfConsoleInputEvents(g_in_handle, &event_count) || event_count == 0) {
        return 0;
    }

    while (event_count > 0) {
        DWORD to_read = event_count > 32 ? 32 : event_count;
        DWORD read = 0;
        if (!ReadConsoleInput(g_in_handle, records, to_read, &read) || read == 0) {
            break;
        }

        for (DWORD i = 0; i < read; i++) {
            if (records[i].EventType != MOUSE_EVENT) {
                continue;
            }
            MOUSE_EVENT_RECORD mouse = records[i].Event.MouseEvent;
            if (mouse.dwEventFlags != MOUSE_WHEELED) {
                continue;
            }
            short delta = (short)HIWORD(mouse.dwButtonState);
            notches += delta / WHEEL_NOTCH;
        }

        if (!GetNumberOfConsoleInputEvents(g_in_handle, &event_count)) {
            break;
        }
    }

    return notches;
}

void platform_executable_dir(char* out, size_t out_size) {
    char module_path[MAX_PATH];
    GetModuleFileNameA(NULL, module_path, MAX_PATH);
    char* last_sep = strrchr(module_path, '\\');
    if (last_sep) {
        last_sep[1] = '\0';
    } else {
        module_path[0] = '\0';
    }
    snprintf(out, out_size, "%s", module_path);
}

bool platform_path_is_absolute(const char* path) {
    return path && ((strlen(path) > 1 && path[1] == ':') ||
                    (path[0] == '\\' && path[1] == '\\'));
}

bool platform_file_exists(const char* path) {
    return GetFileAttributesA(path) != INVALID_FILE_ATTRIBUTES;
}

static void clear_dead_key_state(UINT vk, UINT scan_code) {
    BYTE keyboard_state[256] = {0};
    WCHAR discard[4];
    while (ToUnicode(vk, scan_code, keyboard_state, discard, 4, 0) < 0) {
    }
}

int platform_key_to_text(int vk, char* out, int out_size) {
    BYTE keyboard_state[256] = {0};
    WCHAR translated[4];

    for (int i = 0; i < 256; i++) {
        if (GetAsyncKeyState(i) & 0x8000) {
            keyboard_state[i] = 0x80;
        }
    }

    UINT scan_code = MapVirtualKeyA((UINT)vk, MAPVK_VK_TO_VSC);
    int count = ToUnicode((UINT)vk, scan_code, keyboard_state, translated, 4, 0);
    if (count < 0) {
        clear_dead_key_state((UINT)vk, scan_code);
        return 0;
    }

    int len = 0;
    for (int i = 0; i < count && len < out_size - 1; i++) {
        WCHAR wc = translated[i];
        if ((wc >= 32 && wc <= 126) || wc == L' ') {
            out[len++] = (char)wc;
        }
    }
    out[len] = '\0';
    return len;
}

int platform_list_presets(const char* dir, const char* ext, char*** out_list) {
    char pattern[MAX_PATH];
    snprintf(pattern, sizeof(pattern), "%s*%s", dir, ext);

    char** list = NULL;
    int count = 0;

    WIN32_FIND_DATAA find_data;
    HANDLE handle = FindFirstFileA(pattern, &find_data);
    if (handle == INVALID_HANDLE_VALUE) {
        *out_list = NULL;
        return 0;
    }

    do {
        if (find_data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            continue;
        }
        char** grown = (char**)realloc(list, sizeof(char*) * (count + 1));
        if (!grown) {
            continue;
        }
        list = grown;
        list[count] = _strdup(find_data.cFileName);
        if (list[count]) {
            count++;
        }
    } while (FindNextFileA(handle, &find_data));

    FindClose(handle);
    *out_list = list;
    return count;
}

// ===========================================================================
// macOS implementation
// ===========================================================================
#elif defined(__APPLE__)

#include <termios.h>
#include <fcntl.h>
#include <dirent.h>
#include <mach-o/dyld.h>
#include <limits.h>
#include <ctype.h>
#include <ApplicationServices/ApplicationServices.h>
#include <Carbon/Carbon.h>

// --- Win32 VK -> macOS virtual key code -------------------------------------
// kVK_* values (Carbon/Events.h). -1 means "no mapping".
static const int s_letter_keycode[26] = {
    kVK_ANSI_A, kVK_ANSI_B, kVK_ANSI_C, kVK_ANSI_D, kVK_ANSI_E, kVK_ANSI_F,
    kVK_ANSI_G, kVK_ANSI_H, kVK_ANSI_I, kVK_ANSI_J, kVK_ANSI_K, kVK_ANSI_L,
    kVK_ANSI_M, kVK_ANSI_N, kVK_ANSI_O, kVK_ANSI_P, kVK_ANSI_Q, kVK_ANSI_R,
    kVK_ANSI_S, kVK_ANSI_T, kVK_ANSI_U, kVK_ANSI_V, kVK_ANSI_W, kVK_ANSI_X,
    kVK_ANSI_Y, kVK_ANSI_Z
};
static const int s_digit_keycode[10] = {
    kVK_ANSI_0, kVK_ANSI_1, kVK_ANSI_2, kVK_ANSI_3, kVK_ANSI_4,
    kVK_ANSI_5, kVK_ANSI_6, kVK_ANSI_7, kVK_ANSI_8, kVK_ANSI_9
};

// Map a single Win32 virtual key to a macOS keycode (-1 if unmapped).
static int vk_to_keycode(int vk) {
    if (vk >= 'A' && vk <= 'Z') return s_letter_keycode[vk - 'A'];
    if (vk >= '0' && vk <= '9') return s_digit_keycode[vk - '0'];
    switch (vk) {
        case VK_BACK:       return kVK_Delete;
        case VK_RETURN:     return kVK_Return;
        case VK_ESCAPE:     return kVK_Escape;
        case VK_SPACE:      return kVK_Space;
        case VK_CAPITAL:    return kVK_CapsLock;
        case VK_LEFT:       return kVK_LeftArrow;
        case VK_RIGHT:      return kVK_RightArrow;
        case VK_UP:         return kVK_UpArrow;
        case VK_DOWN:       return kVK_DownArrow;
        case VK_LSHIFT:     return kVK_Shift;
        case VK_RSHIFT:     return kVK_RightShift;
        case VK_LCONTROL:   return kVK_Control;
        case VK_RCONTROL:   return kVK_RightControl;
        case VK_LMENU:      return kVK_Option;
        case VK_RMENU:      return kVK_RightOption;
        case VK_OEM_MINUS:  return kVK_ANSI_Minus;
        case VK_OEM_PLUS:   return kVK_ANSI_Equal;
        case VK_OEM_4:      return kVK_ANSI_LeftBracket;
        case VK_OEM_6:      return kVK_ANSI_RightBracket;
        case VK_OEM_1:      return kVK_ANSI_Semicolon;
        case VK_OEM_7:      return kVK_ANSI_Quote;
        case VK_OEM_COMMA:  return kVK_ANSI_Comma;
        case VK_OEM_PERIOD: return kVK_ANSI_Period;
        case VK_OEM_2:      return kVK_ANSI_Slash;
        default:            return -1;
    }
}

static bool keycode_down(int keycode) {
    if (keycode < 0) return false;
    return CGEventSourceKeyState(kCGEventSourceStateHIDSystemState, (CGKeyCode)keycode);
}

short GetAsyncKeyState(int vk) {
    bool down;
    switch (vk) {
        case VK_SHIFT:   down = keycode_down(kVK_Shift)   || keycode_down(kVK_RightShift);   break;
        case VK_CONTROL: down = keycode_down(kVK_Control) || keycode_down(kVK_RightControl); break;
        case VK_MENU:    down = keycode_down(kVK_Option)  || keycode_down(kVK_RightOption);  break;
        default:         down = keycode_down(vk_to_keycode(vk));                             break;
    }
    return down ? (short)0x8000 : 0;
}

// --- Terminal --------------------------------------------------------------
static struct termios g_saved_termios;
static bool g_termios_saved = false;

void platform_terminal_init(void) {
    if (tcgetattr(STDIN_FILENO, &g_saved_termios) == 0) {
        g_termios_saved = true;
        struct termios raw = g_saved_termios;
        raw.c_lflag &= ~(ICANON | ECHO | ISIG);
        raw.c_iflag &= ~(IXON | ICRNL);
        raw.c_cc[VMIN] = 0;
        raw.c_cc[VTIME] = 0;
        tcsetattr(STDIN_FILENO, TCSANOW, &raw);
    }
    // Non-blocking stdin so wheel polling never stalls the input loop.
    int flags = fcntl(STDIN_FILENO, F_GETFL, 0);
    if (flags != -1) {
        fcntl(STDIN_FILENO, F_SETFL, flags | O_NONBLOCK);
    }
    // Enable xterm mouse reporting (button events) with SGR extended coords.
    fputs("\033[?1000h\033[?1006h", stdout);
    fflush(stdout);
}

void platform_terminal_restore(void) {
    fputs("\033[?1000l\033[?1006l\033[?25h\n", stdout);
    fflush(stdout);
    if (g_termios_saved) {
        tcsetattr(STDIN_FILENO, TCSANOW, &g_saved_termios);
    }
}

// Parse SGR mouse sequences (ESC [ < b ; x ; y M|m) from a rolling buffer and
// return the accumulated wheel notches. Wheel up = button 64, down = 65.
int platform_wheel_poll(void) {
    static char buf[256];
    static size_t len = 0;

    ssize_t n;
    char tmp[128];
    while ((n = read(STDIN_FILENO, tmp, sizeof(tmp))) > 0) {
        size_t copy = (size_t)n;
        if (copy > sizeof(buf) - len) {
            copy = sizeof(buf) - len;
        }
        memcpy(buf + len, tmp, copy);
        len += copy;
        if (len == sizeof(buf)) {
            break;  // buffer full; parse what we have
        }
    }

    int notches = 0;
    size_t i = 0;
    size_t consumed = 0;
    while (i < len) {
        // Look for the start of an SGR mouse sequence: ESC '[' '<'
        if (i + 2 < len && buf[i] == '\033' && buf[i + 1] == '[' && buf[i + 2] == '<') {
            size_t j = i + 3;
            int button = 0;
            bool have_button = false;
            while (j < len && buf[j] >= '0' && buf[j] <= '9') {
                button = button * 10 + (buf[j] - '0');
                have_button = true;
                j++;
            }
            if (j >= len) {
                break;  // incomplete sequence; keep remainder for next call
            }
            if (have_button && buf[j] == ';') {
                // Skip x;y until the final 'M' or 'm'.
                while (j < len && buf[j] != 'M' && buf[j] != 'm') {
                    j++;
                }
                if (j >= len) {
                    break;  // incomplete; keep remainder
                }
                if (button == 64) notches += 1;
                else if (button == 65) notches -= 1;
                i = j + 1;
                consumed = i;
                continue;
            }
        }
        i++;
        consumed = i;
    }

    // Shift any unconsumed tail (a partial sequence) to the front.
    if (consumed > 0 && consumed < len) {
        memmove(buf, buf + consumed, len - consumed);
        len -= consumed;
    } else if (consumed >= len) {
        len = 0;
    }

    return notches;
}

void platform_executable_dir(char* out, size_t out_size) {
    char raw_path[PATH_MAX];
    uint32_t size = sizeof(raw_path);
    if (_NSGetExecutablePath(raw_path, &size) != 0) {
        snprintf(out, out_size, "./");
        return;
    }
    char real_path[PATH_MAX];
    if (!realpath(raw_path, real_path)) {
        snprintf(real_path, sizeof(real_path), "%s", raw_path);
    }
    char* last_sep = strrchr(real_path, '/');
    if (last_sep) {
        last_sep[1] = '\0';
    } else {
        snprintf(real_path, sizeof(real_path), "./");
    }
    snprintf(out, out_size, "%s", real_path);
}

bool platform_path_is_absolute(const char* path) {
    return path && path[0] == '/';
}

bool platform_file_exists(const char* path) {
    return access(path, F_OK) == 0;
}

int platform_key_to_text(int vk, char* out, int out_size) {
    out[0] = '\0';
    int keycode = vk_to_keycode(vk);
    if (keycode < 0) {
        return 0;
    }

    TISInputSourceRef source = TISCopyCurrentKeyboardLayoutInputSource();
    if (!source) {
        return 0;
    }
    CFDataRef layout_data =
        (CFDataRef)TISGetInputSourceProperty(source, kTISPropertyUnicodeKeyLayoutData);
    if (!layout_data) {
        CFRelease(source);
        return 0;
    }
    const UCKeyboardLayout* layout =
        (const UCKeyboardLayout*)CFDataGetBytePtr(layout_data);

    UInt32 modifiers = 0;  // carbon modifier state, shifted right by 8 below
    if (GetAsyncKeyState(VK_SHIFT) & 0x8000) {
        modifiers |= (shiftKey >> 8) & 0xFF;
    }

    UniChar chars[4] = {0};
    UniCharCount actual = 0;
    UInt32 dead_key_state = 0;
    OSStatus status = UCKeyTranslate(
        layout, (UInt16)keycode, kUCKeyActionDown, modifiers,
        LMGetKbdType(), kUCKeyTranslateNoDeadKeysBit,
        &dead_key_state, sizeof(chars) / sizeof(chars[0]), &actual, chars);
    CFRelease(source);

    if (status != noErr) {
        return 0;
    }

    int len = 0;
    for (UniCharCount i = 0; i < actual && len < out_size - 1; i++) {
        UniChar wc = chars[i];
        if (wc >= 32 && wc <= 126) {
            out[len++] = (char)wc;
        }
    }
    out[len] = '\0';
    return len;
}

static bool has_suffix_ci(const char* name, const char* ext) {
    size_t name_len = strlen(name);
    size_t ext_len = strlen(ext);
    return name_len >= ext_len && strcasecmp(name + name_len - ext_len, ext) == 0;
}

int platform_list_presets(const char* dir, const char* ext, char*** out_list) {
    *out_list = NULL;

    const char* scan_dir = (dir && dir[0]) ? dir : "./";
    DIR* d = opendir(scan_dir);
    if (!d) {
        return 0;
    }

    char** list = NULL;
    int count = 0;
    struct dirent* entry;
    while ((entry = readdir(d)) != NULL) {
        if (entry->d_name[0] == '.') {
            continue;
        }
        if (!has_suffix_ci(entry->d_name, ext)) {
            continue;
        }
        char** grown = (char**)realloc(list, sizeof(char*) * (count + 1));
        if (!grown) {
            continue;
        }
        list = grown;
        list[count] = strdup(entry->d_name);
        if (list[count]) {
            count++;
        }
    }
    closedir(d);

    *out_list = list;
    return count;
}

#endif
