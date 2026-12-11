#ifndef LIBTORRENT_TORRENT_RUNTIME_DOWNLOAD_MANAGER_H
#define LIBTORRENT_TORRENT_RUNTIME_DOWNLOAD_MANAGER_H

#include <list>
#include <memory>
#include <string>
#include <vector>
#include <torrent/common.h>
#include <torrent/data/chunk_utils.h>
#include <torrent/download.h>

namespace torrent {

class Manager;

} // namespace torrent

namespace torrent::runtime {

class DownloadManager;
DownloadManager* download_manager() LIBTORRENT_EXPORT;

class LIBTORRENT_EXPORT DownloadManager {
public:
  Download            add_new(std::unique_ptr<Object> object, uint32_t tracker_key);
  Download            add_session(std::unique_ptr<Object> object, uint32_t tracker_key);
  void                remove(Download download);

  void                list(std::list<Download>& downloads) const;
  Download            find(const std::string& infohash) const;

  uint32_t            priority(Download download) const;
  void                set_priority(Download download, uint32_t priority);

protected:
  friend struct std::default_delete<DownloadManager>;
  friend class torrent::RuntimeManager;
  friend class torrent::Manager;
  friend chunk_info_result torrent::chunk_list_address_info(void* address);

  using download_list_type = std::vector<std::unique_ptr<DownloadWrapper>>;
  using iterator           = download_list_type::iterator;

  DownloadManager();
  ~DownloadManager();

  bool                empty() const;
  size_t              size() const;

  iterator            begin();
  iterator            end();
  DownloadWrapper*    back();

  iterator            find_hash(const HashString& hash);
  iterator            find_chunk_list(ChunkList* chunk_list);
  DownloadMain*       find_main(const char* hash);
  DownloadMain*       find_main_obfuscated(const char* hash);

  void                insert(std::unique_ptr<DownloadWrapper>& download);
  void                erase(DownloadWrapper* download);
  void                clear();

private:
  Download            add_internal(Object* object, uint32_t tracker_key, bool is_session);

  download_list_type  m_downloads;
};

inline bool DownloadManager::empty() const { return m_downloads.empty(); }
inline size_t DownloadManager::size() const { return m_downloads.size(); }
inline DownloadManager::iterator DownloadManager::begin() { return m_downloads.begin(); }
inline DownloadManager::iterator DownloadManager::end() { return m_downloads.end(); }
inline DownloadWrapper* DownloadManager::back() { return m_downloads.back().get(); }

} // namespace torrent::runtime

#endif
