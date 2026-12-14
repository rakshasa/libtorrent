#ifndef LIBTORRENT_DOWNLOAD_CORE_H
#define LIBTORRENT_DOWNLOAD_CORE_H

#include "data/chunk_handle.h"
#include "download_context.h"
#include "download_main.h"
#include "torrent/object.h"

namespace torrent {

class AddressList;
class HashQueue;
class HashTorrent;

} // namespace torrent

namespace torrent::download {

class DownloadCore {
public:
  DownloadCore();
  ~DownloadCore();

  DownloadInfo*       info();
  download_data*      data();
  FileList*           file_list();
  ChunkList*          chunk_list();

  void                initialize(const std::string& hash, const std::string& id, uint32_t tracker_key);

  void                cleanup();
  void                close();

  std::weak_ptr<void> lifetime() const;
  void                release_lifetime();
  DownloadContext*    context();

  DownloadMain*       main();
  const DownloadMain* main() const;
  HashTorrent*        hash_checker();

  Object*             bencode();
  void                set_bencode(Object* o);

  HashQueue*          hash_queue();
  void                set_hash_queue(HashQueue* q);

  const std::string&  complete_hash();
  const char*         chunk_hash(unsigned int index);
  void                set_complete_hash(const std::string& hash);

  int                 connection_type() const;
  void                set_connection_type(int t);

  //
  // Internal:
  //

  void                receive_initial_hash();
  void                receive_hash_done(ChunkHandle handle, const char* hash);

  void                check_chunk_hash(ChunkHandle handle, bool hashing);

  void                receive_storage_error(const std::string& str);
  uint32_t            receive_tracker_success(AddressList* l);
  void                receive_tracker_failed(const std::string& msg);

  void                receive_tick(uint32_t ticks);

  void                receive_update_priorities();

private:
  DownloadCore(const DownloadCore&) = delete;
  DownloadCore& operator=(const DownloadCore&) = delete;

  void                finished_download();

  DownloadContext               m_context;
  std::unique_ptr<DownloadMain> m_main;
  std::unique_ptr<Object>       m_bencode;
  std::unique_ptr<HashTorrent>  m_hash_checker;
  HashQueue*                    m_hash_queue{};

  std::shared_ptr<void>         m_lifetime{std::make_shared<char>()};

  std::string         m_hash;

  int                 m_connection_type{};
  bool                m_cleaned{};
};

inline DownloadInfo*       DownloadCore::info()                                  { return m_main->info(); }
inline download_data*      DownloadCore::data()                                  { return m_main->file_list()->mutable_data(); }
inline FileList*           DownloadCore::file_list()                             { return m_main->file_list(); }
inline ChunkList*          DownloadCore::chunk_list()                            { return m_main->chunk_list(); }
inline std::weak_ptr<void> DownloadCore::lifetime() const                        { return m_lifetime; }
inline DownloadContext*    DownloadCore::context()                               { return &m_context; }
inline DownloadMain*       DownloadCore::main()                                  { return m_main.get(); }
inline const DownloadMain* DownloadCore::main() const                            { return m_main.get(); }
inline HashTorrent*        DownloadCore::hash_checker()                          { return m_hash_checker.get(); }
inline Object*             DownloadCore::bencode()                               { return m_bencode.get(); }
inline void                DownloadCore::set_bencode(Object* o)                  { m_bencode.reset(o); }
inline HashQueue*          DownloadCore::hash_queue()                            { return m_hash_queue; }
inline void                DownloadCore::set_hash_queue(HashQueue* q)            { m_hash_queue = q; }
inline const std::string&  DownloadCore::complete_hash()                         { return m_hash; }
inline const char*         DownloadCore::chunk_hash(unsigned int index)          { return m_hash.c_str() + 20 * index; }
inline void                DownloadCore::set_complete_hash(const std::string& h) { m_hash = h; }
inline int                 DownloadCore::connection_type() const                 { return m_connection_type; }
inline void                DownloadCore::set_connection_type(int t)              { m_connection_type = t; }

inline void
DownloadCore::release_lifetime() {
  m_lifetime.reset();
  m_context.event_opened.clear();
  m_context.event_closed.clear();
}

} // namespace torrent::download

#endif
