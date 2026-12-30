#ifndef LIBTORRENT_PROTOCOL_PEER_CONNECTION_BASE_H
#define LIBTORRENT_PROTOCOL_PEER_CONNECTION_BASE_H

#include "data/chunk_handle.h"
#include "net/data_buffer.h"
#include "net/socket_stream.h"
#include "protocol/encryption_info.h"
#include "protocol/peer_chunks.h"
#include "protocol/peer_connection_state.h"
#include "protocol/peer_writer.h"
#include "protocol/protocol_base.h"
#include "protocol/request_list.h"
#include "protocol/upload_reader.h"
#include "torrent/system/callbacks.h"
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
class ThrottleList;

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

  // What a writer is given ahead. The blocks should last until this thread gets to add more, while
  // quota given to a slow peer is kept from the others.
  static constexpr uint32_t max_message_bytes_ahead = 4 << 10;
  static constexpr uint32_t max_block_bytes_ahead   = 1 << 20;
  static constexpr uint32_t max_quota_ahead         = 64 << 10;

  // The main thread sends to the peers without help up to about what a gigabit line carries. Below
  // that a writer costs more in wakeups than it saves, and with a slow disk it is no faster.
  static constexpr uint32_t min_rate_for_writer     = 128 << 20;

  auto&               down_mutable();

  // The connection sends by itself without a writer, also when there is no thread for it. One is
  // only created between two messages, and kept until the connection is closed.
  static bool         is_writer_worthwhile(const ThrottleList* throttle);
  bool                should_create_writer() const;
  void                create_writer();
  void                cleanup_writer();

  PeerWriter::Report  take_writer_report();
  uint32_t            take_writer_quota(const PeerWriter::Report& report, uint32_t block_bytes);
  void                release_writer_blocks(PeerWriter::block_list& blocks);

  void                insert_write();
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
  void                reject_unsent_blocks(const PeerWriter::block_list& blocks);
  bool                has_unwritten_rejects();
  void                write_rejected_requests();

  void                write_prepare_piece();
  void                write_prepare_extension(int type, const DataBuffer& message);

  // Move what was prepared to the input of the writer.
  void                move_messages_to_writer(PeerWriter::Input& input);
  void                move_extension_to_writer(PeerWriter::Input& input);
  void                move_piece_to_writer(PeerWriter::Input& input);

  bool                down_chunk_start(const Piece& p);
  void                down_chunk_finished();

  bool                down_chunk();
  bool                down_chunk_from_buffer();
  bool                down_chunk_skip();
  bool                down_chunk_skip_from_buffer();

  uint32_t            down_chunk_process(const void* buffer, uint32_t length);
  uint32_t            down_chunk_skip_process(const void* buffer, uint32_t length);

  bool                down_extension();

  bool                up_chunk();
  inline uint32_t     up_chunk_encrypt(uint32_t quota);

  bool                up_extension();
  void                up_extension_finished();

  void                down_chunk_release();
  void                up_chunk_release();

  bool                should_request();
  bool                should_request_allowed_fast();
  bool                try_request_pieces();

  bool                send_pex_message();
  bool                send_pending_extension();

  DownloadProtocol*   m_download{};

  PeerChunks          m_peer_chunks;

  RequestList         m_request_list;
  protocol::StateUp   m_up;
  protocol::StateDown m_down;

  std::chrono::microseconds m_time_last_read{};

  DataBuffer          m_extension_message;
  uint32_t            m_extension_offset;

  UploadReader        m_upload_reader;

  // Everything is sent by the writer if there is one, 'event_write' then only gives it more to send.
  std::shared_ptr<PeerWriter>    m_writer;
  system::callback_id            m_callback_write{system::make_callback_id()};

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

  insert_write();
}

} // namespace torrent

#endif
