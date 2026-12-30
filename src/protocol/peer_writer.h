#ifndef LIBTORRENT_PROTOCOL_PEER_WRITER_H
#define LIBTORRENT_PROTOCOL_PEER_WRITER_H

#include <array>
#include <condition_variable>
#include <functional>
#include <list>
#include <memory>
#include <mutex>
#include <vector>
#include <sys/uio.h>

#include "data/chunk_handle.h"
#include "data/memory_chunk.h"
#include "protocol/encryption_info.h"
#include "torrent/data/piece.h"
#include "torrent/system/common.h"
#include "torrent/system/event.h"

namespace torrent {

class PeerWriteThread;

// Sends for one peer connection in a PeerWriteThread, until the socket is full or the quota is used.
//
// The main thread adds messages, blocks that are in memory, and quota for the blocks. Messages are
// sent ahead of blocks that haven't been started. The writer also has the sending half of the
// encryption, and closes the socket.
class PeerWriter : public system::Event, public std::enable_shared_from_this<PeerWriter> {
public:
  static constexpr uint32_t header_size = 13;

  // The chunk is to stay mapped until the block has been returned.
  struct Block {
    uint32_t            size() const;
    bool                is_sent() const;

    Piece                         piece;
    ChunkHandle                   chunk;
    std::array<char, header_size> header;
    std::vector<MemoryChunk>      data;

    // Includes the header.
    uint32_t                      position{};
  };

  using block_list = std::list<Block>;

  struct Input {
    bool                empty() const;

    std::vector<char>   messages;
    block_list          blocks;
    uint32_t            quota{};
  };

  // What has happened since the last report, and what is left.
  struct Report {
    block_list          returned_blocks;

    uint32_t            sent_block_bytes{};
    uint32_t            sent_other_bytes{};
    uint32_t            unused_quota{};

    uint32_t            queued_blocks{};
    uint32_t            queued_block_bytes{};
    uint32_t            queued_message_bytes{};
    uint32_t            quota{};

    // The error is zero if the peer closed the connection.
    bool                has_failed{};
    int                 error{};
  };

  // The slot is called in the main thread when there is something to report.
  PeerWriter(PeerWriteThread* thread, int fd, const EncryptionInfo& encryption, std::function<void()> slot_report);
  ~PeerWriter() override;

  const char*         type_name() const override;

  // Called by the main thread:

  void                add_input(Input&& input);
  Report              take_report();

  bool                has_unstarted_block(const Piece& piece);

  // Only blocks that haven't been started can be returned. Those being sent right now are returned
  // later, unless they got started.
  bool                cancel_block(const Piece& piece);
  void                withdraw_blocks();

  // True until the next report has the blocks that were taken back.
  bool                is_returning_blocks();

  // Waits for a write that is running and returns all blocks. Nothing is sent or reported after this.
  void                stop();

  // The socket now belongs to the stopped writer, close it.
  void                remove();

  // Called by the send thread:

  void                write_queued();

  void                event_read() override;
  void                event_write() override;
  void                event_error() override;

private:
  enum state_type {
    STATE_IDLE,
    STATE_ACTIVE,
    STATE_BLOCKED,
    STATE_FAILED,
    STATE_STOPPED
  };

  // The connections of a thread take turns.
  static constexpr uint32_t max_turn_length   = 1 << 20;
  static constexpr uint32_t max_write_length  = 256 << 10;
  static constexpr uint32_t crypt_buffer_size = 64 << 10;
  static constexpr size_t   max_iovec_count   = 64;

  // These require the lock.
  bool                 is_block_started() const;
  block_list::iterator first_unstarted_block();
  block_list::iterator find_unstarted_block(const Piece& piece);

  void                 gather();
  bool                 gather_range(const void* data, uint32_t length, uint32_t max_length);
  void                 gather_block(Block& block, uint32_t& quota, uint32_t max_length);
  void                 consume(uint32_t length);
  uint32_t             consume_block(uint32_t length);
  void                 return_block(block_list::iterator itr);
  void                 return_unstarted_blocks();
  bool                 has_report() const;

  void                 encrypt_gathered();
  ssize_t              write_socket();
  void                 close_socket();

  void                 report();

  PeerWriteThread*        m_thread;

  // Only used by the main thread.
  std::function<void()>   m_slot_report;

  system::callback_id     m_callback_report;

  // Only used by the send thread.
  EncryptionInfo          m_encryption;
  std::unique_ptr<char[]> m_crypt_buffer;
  uint32_t                m_crypt_position{};
  uint32_t                m_crypt_end{};

  std::vector<iovec>      m_iovecs;
  uint32_t                m_gathered{};

  std::vector<char>       m_sending_messages;
  uint32_t                m_sending_position{};

  align_cacheline

  std::mutex              m_mutex;
  std::condition_variable m_write_finished;

  // Guarded by m_mutex.
  state_type              m_state{STATE_IDLE};
  bool                    m_is_writing{};
  bool                    m_is_withdrawing{};
  int                     m_error{};

  // The first ones may be read without the lock while they are being written.
  block_list              m_blocks;
  size_t                  m_blocks_in_write{};
  uint32_t                m_block_bytes{};
  uint32_t                m_quota{};

  std::vector<char>       m_messages;
  uint32_t                m_message_bytes{};

  block_list              m_returned_blocks;
  uint32_t                m_sent_block_bytes{};
  uint32_t                m_sent_other_bytes{};
};

inline uint32_t    PeerWriter::Block::size() const    { return header_size + piece.length(); }
inline bool        PeerWriter::Block::is_sent() const { return position == size(); }

inline bool        PeerWriter::Input::empty() const   { return messages.empty() && blocks.empty() && quota == 0; }

inline const char* PeerWriter::type_name() const      { return "peer_writer"; }

} // namespace torrent

#endif // LIBTORRENT_PROTOCOL_PEER_WRITER_H
