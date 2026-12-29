#include "config.h"

#include "download/piece_layers.h"

#include <algorithm>
#include <bit>
#include <cstring>
#include <iterator>

#include "protocol/hash_request.h"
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
PieceLayers::insert(const Sha256Digest& root, uint32_t first_chunk, uint64_t size_bytes) {
  if (size_bytes == 0)
    throw internal_error("PieceLayers::insert() received an empty file.");

  File file{};
  file.root         = root;
  file.first_chunk  = first_chunk;
  file.size_chunks  = divide_up(size_bytes, m_chunk_size);
  file.chunk_height = merkle_height(divide_up(std::min<uint64_t>(size_bytes, m_chunk_size), merkle_block_size));

  if (file.size_chunks == 1)
    file.layers.push_back({root});

  m_roots.emplace(root, m_files.size());
  m_files.push_back(std::move(file));
}

bool
PieceLayers::set_layer(size_t file_index, const std::string& layer) {
  auto& file = m_files.at(file_index);

  if (layer.size() != file.size_chunks * sizeof(Sha256Digest))
    return false;

  std::vector<std::vector<Sha256Digest>> layers(1);
  layers.front().resize(file.size_chunks);
  std::memcpy(layers.front().data(), layer.data(), layer.size());

  while (layers.back().size() != 1) {
    const auto& children = layers.back();
    const auto& padding  = merkle_padding(file.chunk_height + layers.size() - 1);

    std::vector<Sha256Digest> parents;
    parents.reserve(divide_up(children.size(), 2));

    for (size_t i = 0; i < children.size(); i += 2)
      parents.push_back(merkle_parent(children[i], i + 1 != children.size() ? children[i + 1] : padding));

    layers.push_back(std::move(parents));
  }

  if (layers.back().front() != file.root)
    return false;

  file.layers = std::move(layers);
  return true;
}

const char*
PieceLayers::chunk_hash(uint32_t index) const {
  const auto& file = find(index);

  if (!file.has_layer())
    return nullptr;

  return file.layers.front()[index - file.first_chunk].data();
}

std::vector<Sha256Digest>
PieceLayers::hashes(const HashRequest& request) const {
  auto itr = m_roots.find(request.root);

  if (itr == m_roots.end())
    return {};

  const auto& file = m_files[itr->second];

  if (!file.has_layer() || file.size_chunks == 1 || request.base_layer != file.chunk_height)
    return {};

  uint32_t height = file.layers.size() - 1;
  uint64_t width  = uint64_t{1} << height;

  if (!std::has_single_bit(request.length) ||
      request.length > std::min<uint64_t>(width, HashRequest::max_length) ||
      request.index > width - request.length ||
      request.index % request.length != 0 ||
      request.proof_layers >= height)
    return {};

  std::vector<Sha256Digest> hashes;

  for (uint64_t i = 0; i < request.length; i++)
    hashes.push_back(file.node(0, request.index + i));

  // The requested nodes are enough to calculate the layers below their common ancestor.
  for (uint32_t layer = merkle_height(request.length); layer <= request.proof_layers; layer++)
    hashes.push_back(file.node(layer, (request.index >> layer) ^ 1));

  return hashes;
}

const Sha256Digest&
PieceLayers::File::node(uint32_t layer, uint64_t index) const {
  const auto& nodes = layers.at(layer);

  if (index >= nodes.size())
    return merkle_padding(chunk_height + layer);

  return nodes[index];
}

const PieceLayers::File&
PieceLayers::find(uint32_t index) const {
  auto itr = std::partition_point(m_files.begin(), m_files.end(), [index](const auto& file) { return file.first_chunk <= index; });

  if (itr == m_files.begin() || index - std::prev(itr)->first_chunk >= std::prev(itr)->size_chunks)
    throw internal_error("PieceLayers::find() no file has the chunk.");

  return *std::prev(itr);
}

} // namespace torrent::download
