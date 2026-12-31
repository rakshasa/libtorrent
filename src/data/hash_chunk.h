#ifndef LIBTORRENT_HASH_CHUNK_H
#define LIBTORRENT_HASH_CHUNK_H

#include <memory>
#include <string>
#include <utility>
#include <variant>

#include "chunk.h"
#include "chunk_handle.h"
#include "torrent/exceptions.h"
#include "utils/merkle.h"
#include "utils/sha1.h"
#include "utils/sha256.h"

namespace torrent {

// This class interface assumes we're always going to check the whole
// chunk. All we need is control of the (non-)blocking nature, and other
// stuff related to performance and responsiveness.

class ChunkListNode;

// BEP 52 uses a merkle tree for file data and plain SHA-256 for metadata.
using ChunkHasher = std::variant<Sha1, Sha256, MerkleHash>;

class HashChunk {
public:
  HashChunk(ChunkHandle h, ChunkHasher hasher = Sha1());
  ~HashChunk() = default;

  ChunkHandle*        chunk()                                 { return &m_chunk; }
  ChunkHandle&        handle()                                { return m_chunk; }
  uint32_t            remaining() const;

  void                set_chunk(ChunkHandle h);

  // The 20 bytes of a SHA-1 hash, or the 32 bytes of the others.
  std::string         final();

  // If force is true, then the return value is always true.
  bool                perform(uint32_t length, bool force = true);

  void                advise_willneed(uint32_t length);

private:
  HashChunk(const HashChunk&) = delete;
  HashChunk& operator=(const HashChunk&) = delete;

  static uint32_t     remaining_part(Chunk::iterator itr, uint32_t pos);
  uint32_t            perform_part(Chunk::iterator itr, uint32_t length);

  uint32_t            m_position;

  ChunkHandle         m_chunk;
  ChunkHasher         m_hasher;
};

inline
HashChunk::HashChunk(ChunkHandle h, ChunkHasher hasher) : m_hasher(std::move(hasher)) {
  set_chunk(h);
}

inline uint32_t
HashChunk::remaining_part(Chunk::iterator itr, uint32_t pos) {
  return itr->size() - (pos - itr->position());
}

inline uint32_t
HashChunk::remaining() const {
  if (!m_chunk.is_loaded())
    throw internal_error("HashChunk::remaining(...) called on an invalid chunk");

  return m_chunk.chunk()->chunk_size() - m_position;
}

} // namespace torrent

#endif

