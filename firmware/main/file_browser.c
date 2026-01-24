#include "file_browser.h"

#include <dirent.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

file_type_t file_browser_get_type(const char* filename) {
    if (!filename) return FILE_TYPE_UNKNOWN;

    const char* ext = strrchr(filename, '.');
    if (!ext) return FILE_TYPE_UNKNOWN;

    if (strcasecmp(ext, ".wav") == 0) return FILE_TYPE_WAV;
    if (strcasecmp(ext, ".mp3") == 0) return FILE_TYPE_MP3;

    return FILE_TYPE_UNKNOWN;
}

void file_browser_format_size(uint32_t size_bytes, char* out, size_t out_len) {
    if (!out || out_len == 0) return;

    if (size_bytes >= 1024 * 1024) {
        snprintf(out, out_len, "%.1f MB", (float)size_bytes / (1024 * 1024));
    } else if (size_bytes >= 1024) {
        snprintf(out, out_len, "%.1f KB", (float)size_bytes / 1024);
    } else {
        snprintf(out, out_len, "%lu B", (unsigned long)size_bytes);
    }
}

bool file_browser_scan(file_browser_t* fb, const char* path) {
    if (!fb || !path) return false;

    // Clear current entries
    fb->count = 0;
    fb->selected = 0;
    fb->scroll_offset = 0;
    strncpy(fb->current_path, path, sizeof(fb->current_path) - 1);
    fb->current_path[sizeof(fb->current_path) - 1] = '\0';

    DIR* dir = opendir(path);
    if (!dir) {
        return false;
    }

    struct dirent* entry;
    while ((entry = readdir(dir)) != NULL && fb->count < FILE_BROWSER_MAX_ENTRIES) {
        // Skip hidden files and . / ..
        if (entry->d_name[0] == '.') continue;

        // Check file type
        file_type_t type;
        if (entry->d_type == DT_DIR) {
            type = FILE_TYPE_DIR;
        } else {
            type = file_browser_get_type(entry->d_name);
            // Skip unknown file types (non-audio files)
            if (type == FILE_TYPE_UNKNOWN) continue;
        }

        // Add entry
        file_entry_t* fe = &fb->entries[fb->count];
        strncpy(fe->name, entry->d_name, FILE_BROWSER_MAX_NAME - 1);
        fe->name[FILE_BROWSER_MAX_NAME - 1] = '\0';
        fe->type = type;

        // Get file size (use 256 for dirent name which can be up to 255 chars)
        char fullpath[FILE_BROWSER_MAX_PATH + 256];
        snprintf(fullpath, sizeof(fullpath), "%s/%s", path, entry->d_name);

        struct stat st;
        if (stat(fullpath, &st) == 0) {
            fe->size_bytes = (uint32_t)st.st_size;
        } else {
            fe->size_bytes = 0;
        }

        fb->count++;
    }

    closedir(dir);

    // Sort entries: directories first, then by name (simple bubble sort)
    for (size_t i = 0; i < fb->count; i++) {
        for (size_t j = i + 1; j < fb->count; j++) {
            bool swap = false;

            // Directories come first
            if (fb->entries[j].type == FILE_TYPE_DIR &&
                fb->entries[i].type != FILE_TYPE_DIR) {
                swap = true;
            }
            // Same type: sort alphabetically
            else if (fb->entries[i].type == fb->entries[j].type) {
                if (strcasecmp(fb->entries[i].name, fb->entries[j].name) > 0) {
                    swap = true;
                }
            }

            if (swap) {
                file_entry_t tmp = fb->entries[i];
                fb->entries[i] = fb->entries[j];
                fb->entries[j] = tmp;
            }
        }
    }

    return true;
}

bool file_browser_init(file_browser_t* fb, const char* path) {
    if (!fb) return false;
    memset(fb, 0, sizeof(*fb));
    return file_browser_scan(fb, path);
}

void file_browser_select_next(file_browser_t* fb) {
    if (!fb || fb->count == 0) return;
    if (fb->selected < fb->count - 1) {
        fb->selected++;
    } else {
        fb->selected = 0;  // Wrap to beginning
    }
}

void file_browser_select_prev(file_browser_t* fb) {
    if (!fb || fb->count == 0) return;
    if (fb->selected > 0) {
        fb->selected--;
    } else {
        fb->selected = fb->count - 1;  // Wrap to end
    }
}

file_entry_t* file_browser_get_selected(file_browser_t* fb) {
    if (!fb || fb->count == 0) return NULL;
    return &fb->entries[fb->selected];
}

bool file_browser_get_selected_path(file_browser_t* fb, char* out, size_t out_len) {
    if (!fb || !out || out_len == 0 || fb->count == 0) return false;

    file_entry_t* entry = file_browser_get_selected(fb);
    if (!entry) return false;

    int written = snprintf(out, out_len, "%s/%s", fb->current_path, entry->name);
    return written > 0 && (size_t)written < out_len;
}
