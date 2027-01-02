// Various functions for loading and saving various states of a
// download to an Object.

#ifndef LIBTORRENT_DOWNLOAD_RESUME_H
#define LIBTORRENT_DOWNLOAD_RESUME_H

#include <torrent/common.h>

namespace torrent {

// When saving resume data for a torrent that is currently active, set
// 'onlyCompleted' to ensure that a crash, etc, will cause incomplete
// files to be hashed.

void resume_load_progress(download::Download download, const Object& object) LIBTORRENT_EXPORT;
void resume_save_progress(download::Download download, Object& object) LIBTORRENT_EXPORT;
void resume_clear_progress(download::Download download, Object& object) LIBTORRENT_EXPORT;

bool resume_load_bitfield(download::Download download, const Object& object) LIBTORRENT_EXPORT;
void resume_save_bitfield(download::Download download, Object& object) LIBTORRENT_EXPORT;

// Set resume data before the hash check starts or completes.
void resume_set_bitfield(download::Download download, bool all_set) LIBTORRENT_EXPORT;
void resume_set_bitfield(download::Download download, const uint8_t* first, const uint8_t* last) LIBTORRENT_EXPORT;
void resume_set_chunks_done(download::Download download, uint32_t chunks_done, uint32_t chunks_wanted) LIBTORRENT_EXPORT;

// Do not call 'resume_load_uncertain_pieces' directly.
void resume_load_uncertain_pieces(download::Download download, const Object& object) LIBTORRENT_EXPORT;
void resume_save_uncertain_pieces(download::Download download, Object& object) LIBTORRENT_EXPORT;

bool resume_check_target_files(download::Download download, const Object& object) LIBTORRENT_EXPORT;

void resume_load_file_priorities(download::Download download, const Object& object) LIBTORRENT_EXPORT;
void resume_save_file_priorities(download::Download download, Object& object) LIBTORRENT_EXPORT;

void resume_load_statistics(download::Download download, const Object& object) LIBTORRENT_EXPORT;
void resume_save_statistics(download::Download download, Object& object) LIBTORRENT_EXPORT;

void resume_load_addresses(download::Download download, const Object& object) LIBTORRENT_EXPORT;
void resume_save_addresses(download::Download download, Object& object) LIBTORRENT_EXPORT;

void resume_load_tracker_settings(download::Download download, const Object& object) LIBTORRENT_EXPORT;
void resume_save_tracker_settings(download::Download download, Object& object) LIBTORRENT_EXPORT;

} // namespace torrent

#endif
