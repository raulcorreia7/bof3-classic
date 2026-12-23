#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

    // NOLINTBEGIN(readability-identifier-naming)

    typedef struct bof3_android_disc_status
    {
        int installed;
        int redump_exact;
        int present_tracks;
        int total_tracks;
        int save_count;
        int mod_count;
        uint64_t installed_bytes;
        uint64_t expected_bytes;
        char format_label[32];
        char primary_name[256];
        char summary[256];
    } bof3_android_disc_status;

    typedef struct bof3_android_fd_entry
    {
        const char* name;
        const char* parent_id;
        int depth;
        int fd;
    } bof3_android_fd_entry;

    typedef void (*bof3_android_progress_fn)(void* user_data, int track_index, int track_count,
                                             const char* track_name, uint64_t bytes_done,
                                             uint64_t total_bytes);

    typedef int (*bof3_android_cancel_fn)(void* user_data);

    typedef struct bof3_android_disc_callbacks
    {
        void* user_data;
        bof3_android_progress_fn on_progress;
        bof3_android_cancel_fn is_cancelled;
    } bof3_android_disc_callbacks;

    int bof3_android_disc_inspect(const char* files_dir, bof3_android_disc_status* out_status);

    int bof3_android_disc_verify(const char* files_dir,
                                 const bof3_android_disc_callbacks* callbacks,
                                 bof3_android_disc_status* out_status, char* err_buf,
                                 size_t err_buf_len);

    int bof3_android_disc_primary_path(const char* files_dir, char* out_path, size_t out_path_len);

    /* Imports a disc from caller-owned POSIX file descriptors (caller closes fds). */
    int bof3_android_disc_import_fds(const char* files_dir, const bof3_android_fd_entry* entries,
                                     size_t entry_count,
                                     const bof3_android_disc_callbacks* callbacks,
                                     bof3_android_disc_status* out_status, char* err_buf,
                                     size_t err_buf_len);

    int bof3_android_disc_clear(const char* files_dir, char* err_buf, size_t err_buf_len);

    const char* bof3_android_disc_sanitize_renderer(const char* raw_mode);

    const char* bof3_android_disc_default_renderer(int has_vulkan);

    // NOLINTEND(readability-identifier-naming)

#ifdef __cplusplus
}
#endif
