#ifndef LIBTORRENT_PROTOCOL_UPLOAD_READER_H
#define LIBTORRENT_PROTOCOL_UPLOAD_READER_H

#include <chrono>
#include <deque>
#include <functional>
#include <memory>

#include "data/chunk_handle.h"
#include "data/chunk_read_task.h"
#include "protocol/peer_chunks.h"

namespace torrent {

class ChunkList;

// Group consecutive requests into reads of up to 1 MiB. Only the read covering the first
// queued block can wake the connection for writing.
class UploadReader {
public:
  using request_queue_type = PeerChunks::piece_list_type;
  using slot_block_type    = std::function<bool(const Piece&)>;

  // A hard disk spends about as long on finding a megabyte as on reading it.
  static constexpr uint32_t max_read_length = 1 << 20;

  static constexpr uint32_t max_requested_bytes_ahead = 2 << 20;
  static constexpr size_t   max_reads_ahead           = 8;

  // A slow peer may take minutes to be sent what was read for it. Check if the kernel has dropped
  // the block from memory when the read is older than this.
  static constexpr auto     max_unchecked_read_age    = 10s;

  UploadReader();
  ~UploadReader();

  void                initialize(ChunkList* chunk_list, system::ThreadPool* chunk_read_pool);

  // Read this much of a chunk even if the peer has requested less of it so far, it is likely to
  // request the rest. Peers ask for a block each time they receive one, and a hard disk that has to
  // find every few of them anew gets little else done.
  void                set_min_read_length(uint32_t length);

  // Call this before sending the first block in the queue. Returns false if the block is still on
  // its way from the disk, slot_next_block_ready is then called once it has arrived.
  //
  // Returns true for blocks that can't be read ahead, the usual way of sending them handles the
  // errors.
  bool                is_next_block_ready(const request_queue_type& requested_blocks);

  // Drop everything that is being read and release the chunks.
  void                clear();

  // True if the block is being, or has been, read ahead.
  bool                has_block(const Piece& block);

  size_t              read_count() const;

  slot_block_type&    slot_is_valid_block();
  auto&               slot_next_block_ready();

private:
  UploadReader(const UploadReader&) = delete;
  UploadReader& operator=(const UploadReader&) = delete;

  struct Read {
    bool contains(const Piece& block) const;
    bool can_append(const Piece& block) const;
    bool is_submitted() const;
    bool is_finished() const;

    ChunkHandle                    chunk;
    uint32_t                       first;
    uint32_t                       last;

    // The peer has no more use for the read once the last block it requested has left the queue.
    Piece                          last_requested;
    uint32_t                       requested_length;

    // Not set if there is nothing to wait for.
    std::shared_ptr<ChunkReadTask> task;

    std::chrono::microseconds      time_submitted{};
    uint64_t                       id{};
  };

  Read*               find_read(const Piece& block);

  void                read_ahead(const request_queue_type& requested_blocks);
  bool                add_block(const Piece& block);
  void                submit_read(Read& read);
  void                repeat_read_if_dropped(Read& read, const Piece& block);
  void                release_read(Read& read);

  bool                can_map_chunk_ahead(uint32_t chunk_index) const;

  void                receive_read_finished(uint64_t read_id);

  ChunkList*                        m_chunk_list{};
  system::ThreadPool*               m_chunk_read_pool{};
  uint32_t                          m_min_read_length{max_read_length};

  // In the order of the queue, whose blocks are looked at once, up to and including m_last_added.
  std::deque<Read>                  m_reads;
  Piece                             m_last_added;
  uint32_t                          m_requested_length{};

  // Each read submitted gets a new id, so the result of one that was dropped is not taken for another.
  uint64_t                          m_last_read_id{};
  uint64_t                          m_read_id_waited_for{};

  slot_block_type                   m_slot_is_valid_block;
  std::function<void()>             m_slot_next_block_ready;

  // Reads that finish after the reader is deleted have a weak_ptr to this.
  std::shared_ptr<void>             m_lifetime_keeper;
};

inline void   UploadReader::set_min_read_length(uint32_t length) { m_min_read_length = length; }

inline bool   UploadReader::has_block(const Piece& block)        { return find_read(block) != nullptr; }
inline size_t UploadReader::read_count() const                   { return m_reads.size(); }

inline UploadReader::slot_block_type& UploadReader::slot_is_valid_block()   { return m_slot_is_valid_block; }
inline auto&                          UploadReader::slot_next_block_ready() { return m_slot_next_block_ready; }

} // namespace torrent

#endif // LIBTORRENT_PROTOCOL_UPLOAD_READER_H
