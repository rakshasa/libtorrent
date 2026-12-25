#ifndef LIBTORRENT_PARSE_DOWNLOAD_CONSTRUCTOR_H
#define LIBTORRENT_PARSE_DOWNLOAD_CONSTRUCTOR_H

#include <list>

#include "torrent/object.h"

namespace torrent {

class Content;
namespace download { class DownloadCore; }
class Path;

class DownloadConstructor {
public:
  void                initialize(Object& b, bool is_session);

  void                parse_tracker(const Object& b);

  void                set_download(download::DownloadCore* d) { m_download = d; }

private:
  void                parse_name(const Object& b);
  void                parse_info(const Object& b);
  static void         parse_magnet_uri(Object& b, const std::string& uri);

  void                add_tracker_group(const Object& b);
  void                add_tracker_single(const Object& b, int group);

  void                parse_single_file(const Object& b, uint32_t chunkSize);
  void                parse_multi_files(const Object& b, uint32_t chunkSize);

  void                parse_info_v2(const Object& b, uint32_t chunk_size);
  void                parse_info_hybrid(const Object& b, uint32_t chunk_size);
  void                parse_piece_layers(const Object& b);

  static Path         create_path(const Object::list_type& plist);

  download::DownloadCore* m_download{};
};

} // namespace torrent

#endif // LIBTORRENT_PARSE_DOWNLOAD_CONSTRUCTOR_H
