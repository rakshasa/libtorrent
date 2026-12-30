#include "config.h"

#include "download/piece_layers.h"

#include <algorithm>
#include <iterator>

#include "torrent/exceptions.h"
#include "utils/merkle.h"

namespace torrent::download {

namespace {

constexpr uint64_t
divide_up(uint64_t value, uint64_t divisor) {
  return value / divisor + (value % divisor != 0);
}

} // namespace

void
PieceLayers::insert(const sha256_hash& root, uint32_t first_chunk, uint64_t size_bytes) {
  if (size_bytes == 0)
    throw internal_error("PieceLayers::insert() received an empty file.");

  File file{};
  file.root         = root;
  file.first_chunk  = first_chunk;
  file.size_chunks  = divide_up(size_bytes, m_chunk_size);
  file.chunk_height = merkle_height(divide_up(std::min<uint64_t>(size_bytes, m_chunk_size), merkle_block_size));

  if (file.size_chunks == 1)
    file.layer.assign(root.data(), root.size());

  m_files.push_back(std::move(file));
}

bool
PieceLayers::set_layer(size_t file_index, const std::string& layer) {
  auto& file = m_files.at(file_index);

  if (layer.size() != file.size_chunks * sizeof(sha256_hash))
    return false;

  MerkleRoot root(file.chunk_height);

  for (size_t position = 0; position < layer.size(); position += sizeof(sha256_hash)) {
    sha256_hash hash;
    std::copy_n(layer.data() + position, hash.size(), hash.data());
    root.insert(hash);
  }

  if (root.root(merkle_height(file.size_chunks)) != file.root)
    return false;

  file.layer = layer;
  return true;
}

const char*
PieceLayers::chunk_hash(uint32_t index) const {
  const auto& file = find(index);

  return file.layer.data() + (index - file.first_chunk) * sizeof(sha256_hash);
}

const PieceLayers::File&
PieceLayers::find(uint32_t index) const {
  auto itr = std::partition_point(m_files.begin(), m_files.end(), [index](const auto& file) { return file.first_chunk <= index; });

  if (itr == m_files.begin() || index - std::prev(itr)->first_chunk >= std::prev(itr)->size_chunks)
    throw internal_error("PieceLayers::find() no file has the chunk.");

  return *std::prev(itr);
}

} // namespace torrent::download
