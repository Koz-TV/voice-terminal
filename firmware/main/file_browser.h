#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define FILE_BROWSER_MAX_ENTRIES 64
#define FILE_BROWSER_MAX_NAME 32
#define FILE_BROWSER_MAX_PATH 128

typedef enum {
    FILE_TYPE_UNKNOWN = 0,
    FILE_TYPE_WAV,
    FILE_TYPE_MP3,
    FILE_TYPE_DIR,
} file_type_t;

typedef struct {
    char name[FILE_BROWSER_MAX_NAME];
    file_type_t type;
    uint32_t size_bytes;
} file_entry_t;

typedef struct {
    file_entry_t entries[FILE_BROWSER_MAX_ENTRIES];
    size_t count;
    size_t selected;
    size_t scroll_offset;  // For display scrolling
    char current_path[FILE_BROWSER_MAX_PATH];
} file_browser_t;

/**
 * Initialize file browser and scan directory.
 * @param fb   File browser state
 * @param path Directory path to scan (e.g., "/sdcard/recordings")
 * @return true if directory was scanned successfully
 */
bool file_browser_init(file_browser_t* fb, const char* path);

/**
 * Scan directory for audio files (WAV, MP3).
 * Clears current entries and populates with new scan.
 * @param fb   File browser state
 * @param path Directory path to scan
 * @return true if scan succeeded
 */
bool file_browser_scan(file_browser_t* fb, const char* path);

/**
 * Move selection to next entry.
 */
void file_browser_select_next(file_browser_t* fb);

/**
 * Move selection to previous entry.
 */
void file_browser_select_prev(file_browser_t* fb);

/**
 * Get currently selected entry.
 * @return Pointer to selected entry, or NULL if empty
 */
file_entry_t* file_browser_get_selected(file_browser_t* fb);

/**
 * Get full path of currently selected file.
 * @param fb      File browser state
 * @param out     Output buffer
 * @param out_len Buffer size
 * @return true if path was written
 */
bool file_browser_get_selected_path(file_browser_t* fb, char* out, size_t out_len);

/**
 * Get number of entries.
 */
static inline size_t file_browser_count(file_browser_t* fb) {
    return fb ? fb->count : 0;
}

/**
 * Check if browser is empty.
 */
static inline bool file_browser_is_empty(file_browser_t* fb) {
    return !fb || fb->count == 0;
}

/**
 * Get file type from filename extension.
 */
file_type_t file_browser_get_type(const char* filename);

/**
 * Format file size for display (e.g., "1.2 MB", "456 KB").
 * @param size_bytes File size in bytes
 * @param out        Output buffer
 * @param out_len    Buffer size
 */
void file_browser_format_size(uint32_t size_bytes, char* out, size_t out_len);
