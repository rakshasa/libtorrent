#ifndef LIBTORRENT_TORRENT_RUNTIME_DOWNLOAD_MANAGER_H
#define LIBTORRENT_TORRENT_RUNTIME_DOWNLOAD_MANAGER_H

#include <memory>
#include <string>
#include <string_view>
#include <torrent/common.h>
#include <torrent/data/chunk_utils.h>
#include <torrent/download/download.h>
#include <torrent/ext/linked_unordered_set.h>
#include <torrent/hash_string.h>

namespace torrent {

class Manager;

} // namespace torrent

namespace torrent::runtime {

class DownloadManager;

DownloadManager* download_manager() LIBTORRENT_EXPORT;

struct LIBTORRENT_EXPORT download_hash {
  using is_transparent = void;

  size_t              operator()(const std::shared_ptr<download::DownloadCore>& download) const noexcept;
  size_t              operator()(download::DownloadCore* download) const noexcept;
  size_t              operator()(const HashString& hash) const noexcept;
  size_t              operator()(const std::string& hash) const noexcept;
};

struct LIBTORRENT_EXPORT download_equal {
  using is_transparent = void;

  template <typename L, typename R>
  bool                operator()(L&& lhs, R&& rhs) const noexcept;

private:
  static std::string_view key(const std::shared_ptr<download::DownloadCore>& download) noexcept;
  static std::string_view key(download::DownloadCore* download) noexcept;
  static std::string_view key(const HashString& hash) noexcept;
  static std::string_view key(const std::string& hash) noexcept;
};

using download_manager_set = ext::linked_unordered_set<std::shared_ptr<download::DownloadCore>, download_hash, download_equal>;

class LIBTORRENT_EXPORT DownloadManager : private download_manager_set {
public:
  using base_type = download_manager_set;
  using iterator  = base_type::const_iterator;

  using base_type::begin;
  using base_type::end;
  using base_type::empty;
  using base_type::find;
  using base_type::size;

  iterator               find_or_throw(const HashString& hash) const;

  download::Download     add_new(std::unique_ptr<Object> object, uint32_t tracker_key);
  download::Download     add_session(std::unique_ptr<Object> object, uint32_t tracker_key);

  void                   remove(download::Download download);

  chunk_info_result      find_with_chunk_address(void* address) const;

  uint32_t               priority(download::Download download) const;
  void                   set_priority(download::Download download, uint32_t priority);

protected:
  // friend struct std::default_delete<DownloadManager>;
  friend class torrent::RuntimeManager;
  friend class torrent::Manager;

  DownloadManager();
  ~DownloadManager();

  std::shared_ptr<download::DownloadCore> back();

  void                insert(const std::shared_ptr<download::DownloadCore>& download);
  void                erase(download::DownloadCore* download);
  void                clear();
  iterator            next_tick_start();

private:
  download::Download  add_internal(Object* object, uint32_t tracker_key, bool is_session);

  iterator            m_tick_start{};
};

inline size_t download_hash::operator()(const std::shared_ptr<download::DownloadCore>& download) const noexcept { return (*this)(download.get()); }
inline size_t download_hash::operator()(const HashString& hash) const noexcept                                  { return std::hash<std::string_view>{}(std::string_view(hash.data(), hash.size())); }
inline size_t download_hash::operator()(const std::string& hash) const noexcept                                 { return std::hash<std::string_view>{}(hash); }

inline std::string_view download_equal::key(const std::shared_ptr<download::DownloadCore>& download) noexcept { return key(download.get()); }
inline std::string_view download_equal::key(const HashString& hash) noexcept                                 { return std::string_view(hash.data(), hash.size()); }
inline std::string_view download_equal::key(const std::string& hash) noexcept                                { return hash; }

template <typename L, typename R>
inline bool
download_equal::operator()(L&& lhs, R&& rhs) const noexcept {
  return key(lhs) == key(rhs);
}

inline std::shared_ptr<download::DownloadCore> DownloadManager::back() { return base_type::back(); }

} // namespace torrent::runtime

#endif
