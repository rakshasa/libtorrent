#ifndef LIBTORRENT_PROTOCOL_PEER_CONNECTION_BASE_H
#define LIBTORRENT_PROTOCOL_PEER_CONNECTION_BASE_H

#include "data/chunk_handle.h"
#include "net/data_buffer.h"
#include "net/socket_stream.h"
#include "protocol/encryption_info.h"
#include "protocol/peer_chunks.h"
#include "protocol/peer_connection_state.h"
#include "protocol/protocol_base.h"
#include "protocol/request_list.h"
#include "torrent/system/poll.h"
#include "torrent/peer/choke_status.h"
#include "torrent/peer/peer.h"

namespace torrent {

// Base class for peer connection classes. Rename to PeerConnection
// when the migration is complete?
//
// This should really be modularized abit, there's too much stuff in
// PeerConnectionBase and its children. Do we use additional layers of
// inheritance or member instances?

class choke_queue;
class DownloadProtocol;

class PeerConnectionBase : public Peer, public SocketStream {
public:
  using ProtocolRead  = ProtocolBase;
  using ProtocolWrite = ProtocolBase;

#if USE_EXTRA_DEBUG == 666
  // For testing, use a really small buffer.
  typedef ProtocolBuffer<256>  EncryptBuffer;
#else
  using EncryptBuffer = ProtocolBuffer<16384>;
#endif

  PeerConnectionBase();
  ~PeerConnectionBase() override;

  const char*         type_name() const override      { return "pcb"; }

  void                initialize(DownloadProtocol* download, PeerInfo* p, int fd, Bitfield* bitfield, EncryptionInfo* encryptionInfo, ProtocolExtension* extensions);
  void                cleanup();

  const auto&         up() const                      { return m_up; }
  const auto&         down() const                    { return m_down; }

  void                set_upload_snubbed(bool v);

  bool                is_seeder() const               { return m_peer_chunks.is_seeder(); }
  bool                is_not_seeder() const           { return !m_peer_chunks.is_seeder(); }

  bool                is_encrypted() const            { return m_encryption.is_encrypted(); }
  bool                is_obfuscated() const           { return m_encryption.is_obfuscated(); }

  PeerInfo*           mutable_peer_info()             { return m_peerInfo; }

  PeerChunks*         peer_chunks()                   { return &m_peer_chunks; }
  const PeerChunks*   c_peer_chunks() const           { return &m_peer_chunks; }

  choke_status*       up_choke()                      { return &m_up.choke; }
  choke_status*       down_choke()                    { return &m_down.choke; }

  DownloadProtocol*   download()                      { return m_download; }
  RequestList*        request_list()                  { return &m_request_list; }
  const RequestList*  request_list() const            { return &m_request_list; }

  ProtocolExtension*  extensions()                    { return m_extensions; }
  DataBuffer*         extension_message()             { return &m_extension_message; }

  void                do_peer_exchange()              { m_up.schedule_pex_exchange(); }
  void                set_peer_exchange(bool state);

  // These must be implemented by the child class.
  virtual void        initialize_custom() = 0;
  virtual void        update_interested() = 0;

  // Returns 0 to keep the connection, else the ConnectionList::disconnect_* flags to close it with.
  virtual int         receive_keepalive() = 0;

  bool                receive_upload_choke(bool choke);
  bool                receive_download_choke(bool choke);

  void                event_error() override;

  void                cancel_transfer(BlockTransfer* transfer);

  // Insert into the poll unless we're blocking for throttling etc.
  void                read_insert_poll_safe();
  void                write_insert_poll_safe();

  // Communication with the protocol extensions
  virtual void        receive_metadata_piece(uint32_t piece, const char* data, uint32_t length);

  bool                should_connection_unchoke(choke_queue* cq) const;

protected:
  friend class choke_queue;
  friend class HandshakeManager;

  static constexpr uint32_t extension_must_encrypt = ~uint32_t();
  static constexpr size_t   max_hash_requests      = 64;
  static constexpr size_t   max_sent_hash_requests = 2;

  // A peer that rejects a hash request might only have a part of the layers so far.
  static constexpr std::chrono::seconds hash_reject_delay = 60s;

  auto&               down_mutable();

  void                load_up_chunk();
  void                up_chunk_preload(uint32_t preload_type);

  void                read_request_piece(const Piece& p);
  void                read_cancel_piece(const Piece& p);

  // Throws if the peer sent a fast extension message without having announced the extension.
  void                require_fast_support() const;

  void                read_allowed_fast(uint32_t index);
  void                read_rejected_request(const Piece& piece);

  // A peer with the fast extension gets an answer to every request, the piece or a reject.
  void                reject_request(const Piece& piece);
  void                reject_upload_queue();
  void                write_rejected_requests();
  bool                read_hash_request(uint32_t length);
  bool                read_hashes(uint32_t length);
  bool                read_hash_reject(uint32_t length);

  void                write_prepare_piece();
  void                write_prepare_extension(int type, const DataBuffer& message);
  void                write_prepare_hashes(const HashRequest& request, const std::vector<sha256_hash>& hashes);
  void                write_prepare_message(const DataBuffer& message);

  bool                down_chunk_start(const Piece& p);
  void                down_chunk_finished();

  bool                down_chunk();
  bool                down_chunk_from_buffer();
  bool                down_chunk_skip();
  bool                down_chunk_skip_from_buffer();

  uint32_t            down_chunk_process(const void* buffer, uint32_t length);
  uint32_t            down_chunk_skip_process(const void* buffer, uint32_t length);

  bool                down_extension();
  bool                down_hashes();

  bool                up_chunk();
  inline uint32_t     up_chunk_encrypt(uint32_t quota);

  bool                up_extension();

  void                down_chunk_release();
  void                up_chunk_release();

  bool                should_request();
  bool                should_request_allowed_fast();
  bool                try_request_pieces();

  bool                send_pex_message();
  bool                send_pending_extension();
  bool                send_pending_hashes();
  void                send_hash_requests();

  DownloadProtocol*   m_download{};

  PeerChunks          m_peer_chunks;

  RequestList         m_request_list;
  protocol::StateUp   m_up;
  protocol::StateDown m_down;

  std::chrono::microseconds m_time_last_read{};

  // The body of an extension or hashes message.
  DataBuffer          m_extension_message;
  uint32_t            m_extension_offset;

  std::vector<HashRequest> m_hash_requests;

  // Our requests that the peer has not answered, and the answer that is being read.
  std::vector<HashRequest>  m_sent_hash_requests;
  std::chrono::microseconds m_time_hash_reject{};
  HashRequest               m_hashes_request;
  std::vector<sha256_hash>  m_hashes;
  size_t                    m_hashes_position{};

  std::unique_ptr<EncryptBuffer> m_encrypt_buffer;

  EncryptionInfo      m_encryption;
  ProtocolExtension*  m_extensions{};

  bool                m_incore_continous{};
};

inline auto& PeerConnectionBase::down_mutable() { return m_down; }

inline void
PeerConnectionBase::read_insert_poll_safe() {
  if (m_down.protocol->get_state() != ProtocolRead::IDLE)
    return;

  this_thread::poll()->insert_read(this);
}

inline void
PeerConnectionBase::write_insert_poll_safe() {
  if (m_up.protocol->get_state() != ProtocolWrite::IDLE)
    return;

  this_thread::poll()->insert_write(this);
}

} // namespace torrent

#endif
