// Keeps the blocks a peer has requested coming from the disk ahead of the ones being sent to it.
//
// Looks at the requests in the peer's upload queue, reads the first few megabytes of them on the
// threads of a pool and tells the connection whether the next block is in memory.

#ifndef LIBTORRENT_PROTOCOL_UPLOAD_READER_H
#define LIBTORRENT_PROTOCOL_UPLOAD_READER_H

#include <chrono>
#include <functional>
#include <vector>

#include "data/chunk_handle.h"
#include "data/chunk_read_task.h"
#include "protocol/peer_chunks.h"

namespace torrent {

class ChunkList;

class UploadReader {
public:
  using request_queue_type = PeerChunks::piece_list_type;
  using slot_block_type    = std::function<bool(const Piece&)>;
  using slot_void          = std::function<void()>;

  // A hard disk spends about as long on finding a megabyte as on reading it.
  static constexpr uint32_t max_read_length = 1 << 20;

  static constexpr uint32_t max_requested_bytes_ahead = 2 << 20;
  static constexpr size_t   max_reads_ahead           = 8;

  // Enough for the sender to have the next blocks when this thread is late.
  static constexpr int      max_reads_handed_over     = 2;

  // A slow peer may take minutes to be sent what was read for it. Check if the kernel has dropped
  // the block from memory when the read is older than this.
  static constexpr auto     max_unchecked_read_age    = std::chrono::seconds(10);

  UploadReader() = default;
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

  // For a sender that waits for the reads by itself, which it does without the help of this thread.
  //
  // Returns false if it already waits for enough of them, slot_next_block_ready is then called once
  // one of those has arrived.
  bool                can_hand_over_next_block(const request_queue_type& requested_blocks);

  // Returns the read that the sender is to wait for, if any. It is kept until it has finished, even
  // if the block is no longer in the queue.
  std::shared_ptr<ChunkReadTask> hand_over_block(const Piece& block);

  // Drop everything that is being read and release the chunks.
  void                clear();

  // True if the block is being, or has been, read ahead.
  bool                has_block(const Piece& block);

  size_t              read_count() const;

  slot_block_type&    slot_is_valid_block();
  slot_void&          slot_next_block_ready();

private:
  UploadReader(const UploadReader&) = delete;
  UploadReader& operator=(const UploadReader&) = delete;

  struct Read {
    bool contains(const Piece& block) const;
    bool can_append(const Piece& block) const;
    bool is_submitted() const;
    bool is_finished() const;
    bool is_needed() const;
    bool is_waited_for() const;

    ChunkHandle                    chunk;
    uint32_t                       first;
    uint32_t                       last;

    // Not set if there was nothing to wait for.
    std::shared_ptr<ChunkReadTask> task;

    std::chrono::microseconds      time_submitted{};
    bool                           is_requested{true};
    bool                           is_handed_over{};
  };

  Read*               find_read(const Piece& block);
  Read*               find_unfinished_read_of_next_block(const request_queue_type& requested_blocks);

  void                read_ahead(const request_queue_type& requested_blocks);
  bool                add_block(const Piece& block, bool is_next_block);
  void                submit_read(Read& read);
  void                repeat_read_if_dropped(Read& read, const Piece& block);
  void                release_read(Read& read);

  bool                can_map_chunk_ahead(uint32_t chunk_index) const;

  void                receive_read_finished();

  ChunkList*                        m_chunk_list{};
  system::ThreadPool*               m_chunk_read_pool{};
  uint32_t                          m_min_read_length{max_read_length};

  std::vector<Read>                 m_reads;
  std::shared_ptr<ChunkReadTask>    m_task_waited_for;

  slot_block_type                   m_slot_is_valid_block;
  slot_void                         m_slot_next_block_ready;
};

inline void   UploadReader::set_min_read_length(uint32_t length) { m_min_read_length = length; }

inline bool   UploadReader::has_block(const Piece& block)        { return find_read(block) != nullptr; }
inline size_t UploadReader::read_count() const                   { return m_reads.size(); }

inline UploadReader::slot_block_type& UploadReader::slot_is_valid_block()   { return m_slot_is_valid_block; }
inline UploadReader::slot_void&       UploadReader::slot_next_block_ready() { return m_slot_next_block_ready; }

} // namespace torrent

#endif // LIBTORRENT_PROTOCOL_UPLOAD_READER_H
