#ifndef LIBTORRENT_DOWNLOAD_PIECE_LAYERS_H
#define LIBTORRENT_DOWNLOAD_PIECE_LAYERS_H

#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "utils/sha256.h"

namespace torrent {

struct HashRequest;
class Object;

namespace download {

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

    // The nodes from the piece layer to the root, without padding.
    std::vector<std::vector<Sha256Digest>> layers;

    // The 'layer' is counted from the piece layer.
    const Sha256Digest& node(uint32_t layer, uint64_t index) const;
  };

  explicit PieceLayers(uint32_t chunk_size);

  auto&               files() const;

  // Files must be inserted in the order of their chunks, without the empty ones. Returns false if a file of another size has
  // the same root, as files with the same root have the same content.
  bool                insert(const Sha256Digest& root, uint32_t first_chunk, uint64_t size_bytes);

  // Returns false if the hashes do not belong to the root of the file.
  bool                set_layer(size_t file_index, const std::string& layer);

  // Uses the "piece layers" dictionary of a torrent for the files without a layer. Returns false if any entry is invalid.
  bool                load(const Object& layers);
  void                save(Object& layers) const;

  bool                is_complete() const;

  auto                chunk_height(uint32_t index) const;

  // The 32 byte hash of the chunk, or nullptr if the layer of its file is missing.
  const char*         chunk_hash(uint32_t index) const;

  // The requested nodes followed by their proof, or empty if the request can't be answered. Only the piece layer is kept,
  // so there is no answer for the blocks inside a chunk.
  std::vector<Sha256Digest> hashes(const HashRequest& request) const;

private:
  PieceLayers(const PieceLayers&) = delete;
  PieceLayers& operator=(const PieceLayers&) = delete;

  const File&         find(uint32_t index) const;

  uint32_t            m_chunk_size;
  std::vector<File>   m_files;

  // Any of the files with the same root will do.
  std::map<Sha256Digest, size_t> m_roots;
};

inline auto  PieceLayers::File::has_layer() const { return !layers.empty(); }

inline       PieceLayers::PieceLayers(uint32_t chunk_size) : m_chunk_size(chunk_size) {}

inline auto& PieceLayers::files() const                      { return m_files; }
inline auto  PieceLayers::chunk_height(uint32_t index) const { return find(index).chunk_height; }

} // namespace download
} // namespace torrent

#endif
