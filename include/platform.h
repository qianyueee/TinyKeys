#ifndef PLATFORM_H
#define PLATFORM_H

// TinyKeys platform-compatibility layer.
//
// Windows builds keep using the native Win32 API unchanged. macOS builds get a
// thin set of shims (types, key polling, timing, threading) plus a handful of
// abstracted functions implemented per-platform in platform.c.

#include <stdbool.h>
#include <stddef.h>

#ifdef _WIN32

#include <windows.h>
#include <mmsystem.h>

#elif defined(__APPLE__)

#include <stdint.h>
#include <time.h>
#include <unistd.h>
#include <pthread.h>

// --- Win32 types used throughout the codebase -----------------------------
#ifndef MAX_PATH
#define MAX_PATH 260
#endif
typedef uint32_t DWORD;
typedef unsigned int UINT;
typedef unsigned char BYTE;
typedef short SHORT;
typedef void* HANDLE;

// --- Virtual-key constants (numeric Win32 values, used as opaque ids) ------
#define VK_BACK       0x08
#define VK_RETURN     0x0D
#define VK_SHIFT      0x10
#define VK_CONTROL    0x11
#define VK_MENU       0x12
#define VK_CAPITAL    0x14
#define VK_ESCAPE     0x1B
#define VK_SPACE      0x20
#define VK_LEFT       0x25
#define VK_UP         0x26
#define VK_RIGHT      0x27
#define VK_DOWN       0x28
#define VK_LSHIFT     0xA0
#define VK_RSHIFT     0xA1
#define VK_LCONTROL   0xA2
#define VK_RCONTROL   0xA3
#define VK_LMENU      0xA4
#define VK_RMENU      0xA5
#define VK_OEM_1      0xBA  // ';:'
#define VK_OEM_PLUS   0xBB  // '=+'
#define VK_OEM_COMMA  0xBC  // ',<'
#define VK_OEM_MINUS  0xBD  // '-_'
#define VK_OEM_PERIOD 0xBE  // '.>'
#define VK_OEM_2      0xBF  // '/?'
#define VK_OEM_4      0xDB  // '[{'
#define VK_OEM_6      0xDD  // ']}'
#define VK_OEM_7      0xDE  // '\'"'

// --- Physical key polling (mirrors GetAsyncKeyState high bit) --------------
// Returns 0x8000 when the key mapped from the Win32 virtual key is currently
// held, 0 otherwise. Implemented in platform.c via CGEventSourceKeyState.
short GetAsyncKeyState(int vk);

// --- Timing shims ----------------------------------------------------------
static inline DWORD timeGetTime(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (DWORD)((uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u);
}
static inline void Sleep(DWORD ms) { usleep((useconds_t)ms * 1000u); }
static inline void timeBeginPeriod(UINT period) { (void)period; }
static inline void timeEndPeriod(UINT period) { (void)period; }

// --- Critical section shims (pthread mutex) --------------------------------
typedef pthread_mutex_t CRITICAL_SECTION;
static inline void InitializeCriticalSection(CRITICAL_SECTION* cs) { pthread_mutex_init(cs, NULL); }
static inline void EnterCriticalSection(CRITICAL_SECTION* cs) { pthread_mutex_lock(cs); }
static inline void LeaveCriticalSection(CRITICAL_SECTION* cs) { pthread_mutex_unlock(cs); }
static inline void DeleteCriticalSection(CRITICAL_SECTION* cs) { pthread_mutex_destroy(cs); }

// --- libc name shims -------------------------------------------------------
#include <strings.h>
#include <string.h>
#define _stricmp strcasecmp
#define _strdup strdup

#else
#error "TinyKeys supports Windows and macOS only"
#endif

// --- Cross-platform abstractions (implemented per-platform in platform.c) ---

// Configure the console/terminal for the TUI (raw input, ANSI/VT processing,
// mouse-wheel reporting) and restore it on exit.
void platform_terminal_init(void);
void platform_terminal_restore(void);

// Drain pending mouse-wheel input and return the signed number of wheel
// notches since the last call (positive = scroll up).
int platform_wheel_poll(void);

// Directory containing the running executable, including a trailing separator.
void platform_executable_dir(char* out, size_t out_size);

// True if path is absolute for the current platform.
bool platform_path_is_absolute(const char* path);

// True if a file exists at path.
bool platform_file_exists(const char* path);

// Translate a held virtual key into printable text for the save-as field.
// Writes a NUL-terminated UTF-8/ASCII string to out and returns its length.
int platform_key_to_text(int vk, char* out, int out_size);

// Allocate (via malloc/realloc) a list of filenames in dir ending with ext
// (case-insensitive). Caller frees each entry and the list with free().
// Returns the number of entries; *out_list is set to the array (or NULL).
int platform_list_presets(const char* dir, const char* ext, char*** out_list);

#endif // PLATFORM_H
