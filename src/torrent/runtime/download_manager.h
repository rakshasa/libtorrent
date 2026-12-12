#ifndef LIBTORRENT_TORRENT_RUNTIME_DOWNLOAD_MANAGER_H
#define LIBTORRENT_TORRENT_RUNTIME_DOWNLOAD_MANAGER_H

#include <list>
#include <memory>
#include <string>
#include <torrent/common.h>
#include <torrent/data/chunk_utils.h>
#include <torrent/download.h>
#include <torrent/ext/linked_unordered_set.h>

namespace torrent {

class Manager;

} // namespace torrent

namespace torrent::runtime {

class DownloadManager;

DownloadManager* download_manager() LIBTORRENT_EXPORT;

struct download_hash {
  using is_transparent = void;

  size_t              operator()(const std::unique_ptr<DownloadWrapper>& download) const noexcept;
  size_t              operator()(DownloadWrapper* download) const noexcept;
  size_t              operator()(DownloadWrapper& download) const noexcept;
  size_t              operator()(const HashString& hash) const noexcept;
  size_t              operator()(const std::string& hash) const noexcept;
};

struct download_equal {
  using is_transparent = void;

  bool                operator()(const std::unique_ptr<DownloadWrapper>& lhs, const std::unique_ptr<DownloadWrapper>& rhs) const noexcept;
  bool                operator()(const std::unique_ptr<DownloadWrapper>& lhs, DownloadWrapper* rhs) const noexcept;
  bool                operator()(DownloadWrapper* lhs, const std::unique_ptr<DownloadWrapper>& rhs) const noexcept;
  bool                operator()(const std::unique_ptr<DownloadWrapper>& lhs, DownloadWrapper& rhs) const noexcept;
  bool                operator()(DownloadWrapper& lhs, const std::unique_ptr<DownloadWrapper>& rhs) const noexcept;
  bool                operator()(const std::unique_ptr<DownloadWrapper>& lhs, const HashString& rhs) const noexcept;
  bool                operator()(const HashString& lhs, const std::unique_ptr<DownloadWrapper>& rhs) const noexcept;
  bool                operator()(const std::unique_ptr<DownloadWrapper>& lhs, const std::string& rhs) const noexcept;
  bool                operator()(const std::string& lhs, const std::unique_ptr<DownloadWrapper>& rhs) const noexcept;
};

class LIBTORRENT_EXPORT DownloadManager : private ext::linked_unordered_set<std::unique_ptr<DownloadWrapper>, download_hash, download_equal> {
public:
  using base_type = ext::linked_unordered_set<std::unique_ptr<DownloadWrapper>, download_hash, download_equal>;
  using iterator  = base_type::const_iterator;

  Download            add_new(std::unique_ptr<Object> object, uint32_t tracker_key);
  Download            add_session(std::unique_ptr<Object> object, uint32_t tracker_key);

  void                remove(Download download);

  void                list(std::list<Download>& downloads) const;

  Download            find(const std::string& infohash) const;
  chunk_info_result   find_with_chunk_address(void* address) const;

  uint32_t            priority(Download download) const;
  void                set_priority(Download download, uint32_t priority);

protected:
  // friend struct std::default_delete<DownloadManager>;
  friend class torrent::RuntimeManager;
  friend class torrent::Manager;

  DownloadManager();
  ~DownloadManager();

  using base_type::begin;
  using base_type::end;
  using base_type::empty;
  using base_type::size;

  DownloadWrapper*    back();

  iterator            find_hash(const HashString& hash);
  DownloadMain*       find_main(const char* hash);
  DownloadMain*       find_main_obfuscated(const char* hash);

  void                insert(std::unique_ptr<DownloadWrapper>& download);
  void                erase(DownloadWrapper* download);
  void                clear();

private:
  Download            add_internal(Object* object, uint32_t tracker_key, bool is_session);
};

inline DownloadWrapper* DownloadManager::back() { return base_type::back().get(); }

} // namespace torrent::runtime

#endif
