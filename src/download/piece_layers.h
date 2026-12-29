#ifndef LIBTORRENT_DOWNLOAD_PIECE_LAYERS_H
#define LIBTORRENT_DOWNLOAD_PIECE_LAYERS_H

#include <cstdint>
#include <string>
#include <vector>

#include "utils/sha256.h"

namespace torrent::download {

// The hashes of a BEP 52 torrent.
//
// Each file has the root of its own merkle tree, and a piece layer with the hash of each of its
// chunks. A file that fits in one chunk has no layer, as the root is also the hash of the chunk.

class PieceLayers {
public:
  struct File {
    auto                has_layer() const;

    Sha256Digest        root;
    uint32_t            first_chunk;
    uint32_t            size_chunks;
    uint32_t            chunk_height; // The height of the merkle tree of each chunk.

    std::string         layer;
  };

  explicit PieceLayers(uint32_t chunk_size);

  auto&               files() const;

  // Files must be inserted in the order of their chunks, without the empty ones.
  void                insert(const Sha256Digest& root, uint32_t first_chunk, uint64_t size_bytes);

  // Returns false if the hashes do not belong to the root of the file.
  bool                set_layer(size_t file_index, const std::string& layer);

  auto                chunk_height(uint32_t index) const;

  // The 32 byte hash of the chunk, or nullptr if the layer of its file is missing.
  const char*         chunk_hash(uint32_t index) const;

private:
  PieceLayers(const PieceLayers&) = delete;
  PieceLayers& operator=(const PieceLayers&) = delete;

  const File&         find(uint32_t index) const;

  uint32_t            m_chunk_size;
  std::vector<File>   m_files;
};

inline auto  PieceLayers::File::has_layer() const { return !layer.empty(); }

inline       PieceLayers::PieceLayers(uint32_t chunk_size) : m_chunk_size(chunk_size) {}

inline auto& PieceLayers::files() const                      { return m_files; }
inline auto  PieceLayers::chunk_height(uint32_t index) const { return find(index).chunk_height; }

} // namespace torrent::download

#endif
