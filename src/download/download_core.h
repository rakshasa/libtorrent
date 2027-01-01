#ifndef LIBTORRENT_DOWNLOAD_CORE_H
#define LIBTORRENT_DOWNLOAD_CORE_H

#include "data/chunk_handle.h"
#include "data/chunk_list.h"
#include "download_context.h"
#include "download_protocol.h"
#include "piece_layers.h"
#include "torrent/data/file_list.h"
#include "torrent/object.h"

namespace torrent {
class HashQueue;
namespace data { class HashChecker; }
}

namespace torrent::download {

class DownloadCore {
public:
  DownloadCore();
  ~DownloadCore();

  auto*               info();
  auto*               data();
  auto*               context();

  auto*               file_list();
  auto*               chunk_list();

  // Set for BEP 52 torrents, before initialize().
  auto*               piece_layers();
  void                set_piece_layers(std::unique_ptr<PieceLayers> layers);

  auto*               protocol();
  auto*               protocol() const;
  auto*               hash_checker();

  void                initialize(const std::string& hash, const std::string& id, uint32_t tracker_key);
  void                set_metadata_size(size_t size);

  void                cleanup();
  void                close();
  void                update_priorities();

  Object*             bencode();
  void                set_bencode(Object* o);

  HashQueue*          hash_queue();
  void                set_hash_queue(HashQueue* q);

  const std::string&  complete_hash();
  void                set_complete_hash(const std::string& hash);

  //
  // Internal:
  //

  void                receive_tick(uint32_t ticks);

private:
  DownloadCore(const DownloadCore&) = delete;
  DownloadCore& operator=(const DownloadCore&) = delete;

  void                receive_initial_hash();
  void                receive_chunk_hash_done(const ChunkHandle& handle, bool matches);

  DownloadContext                   m_context;

  FileList                          m_file_list;
  ChunkList                         m_chunk_list;
  std::unique_ptr<PieceLayers>      m_piece_layers;

  std::unique_ptr<DownloadProtocol> m_protocol;
  std::unique_ptr<Object>           m_bencode;

  std::unique_ptr<data::HashChecker> m_hash_checker;
  HashQueue*                         m_hash_queue{};

  std::string         m_hash;
  bool                m_cleaned{};
};

inline auto* DownloadCore::info()           { return m_protocol->info(); }
inline auto* DownloadCore::data()           { return m_file_list.mutable_data(); }
inline auto* DownloadCore::file_list()      { return &m_file_list; }
inline auto* DownloadCore::chunk_list()     { return &m_chunk_list; }
inline auto* DownloadCore::piece_layers()   { return m_piece_layers.get(); }
inline auto* DownloadCore::context()        { return &m_context; }
inline auto* DownloadCore::protocol()       { return m_protocol.get(); }
inline auto* DownloadCore::protocol() const { return m_protocol.get(); }
inline auto* DownloadCore::hash_checker()   { return m_hash_checker.get(); }

inline Object*            DownloadCore::bencode()                               { return m_bencode.get(); }
inline void               DownloadCore::set_bencode(Object* o)                  { m_bencode.reset(o); }
inline void               DownloadCore::set_piece_layers(std::unique_ptr<PieceLayers> layers) { m_piece_layers = std::move(layers); }
inline HashQueue*         DownloadCore::hash_queue()                            { return m_hash_queue; }
inline void               DownloadCore::set_hash_queue(HashQueue* q)            { m_hash_queue = q; }
inline const std::string& DownloadCore::complete_hash()                         { return m_hash; }
inline void               DownloadCore::set_complete_hash(const std::string& h) { m_hash = h; }

} // namespace torrent::download

#endif
