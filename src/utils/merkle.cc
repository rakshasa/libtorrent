#include "config.h"

#include "utils/merkle.h"

#include <algorithm>
#include <bit>

namespace torrent {

uint32_t
merkle_height(uint64_t count) {
  if (count <= 1)
    return 0;

  return std::bit_width(count - 1);
}

Sha256Digest
merkle_parent(const Sha256Digest& left, const Sha256Digest& right) {
  thread_local Sha256 sha256;

  sha256.init();
  sha256.update(left.data(), left.size());
  sha256.update(right.data(), right.size());

  return sha256.final();
}

const Sha256Digest&
merkle_padding(uint32_t layer) {
  static const auto padding = [] {
      std::array<Sha256Digest, merkle_max_layers> layers{};

      for (uint32_t i = 1; i < layers.size(); i++)
        layers[i] = merkle_parent(layers[i - 1], layers[i - 1]);

      return layers;
    }();

  return padding.at(layer);
}

void
MerkleRoot::insert(Sha256Digest node) {
  uint32_t height{};

  for (; (m_size >> height) & 1; height++)
    node = merkle_parent(m_subtrees.at(height), node);

  m_subtrees.at(height) = node;
  m_size++;
}

Sha256Digest
MerkleRoot::root(uint32_t height) const {
  if (height >= merkle_max_layers || m_size > (uint64_t{1} << height))
    throw internal_error("MerkleRoot::root() the tree is too small for its nodes.");

  if (m_size == (uint64_t{1} << height))
    return m_subtrees[height];

  // Walk up from the first missing node, which is where the padding starts.
  Sha256Digest node = merkle_padding(m_layer);

  for (uint32_t i = 0; i < height; i++) {
    if ((m_size >> i) & 1)
      node = merkle_parent(m_subtrees[i], node);
    else
      node = merkle_parent(node, merkle_padding(m_layer + i));
  }

  return node;
}

void
MerkleHash::init() {
  m_block.init();
  m_block_position = 0;
  m_root.clear();
}

void
MerkleHash::update(const void* data, uint32_t length) {
  auto* position = static_cast<const char*>(data);

  while (length != 0) {
    uint32_t size = std::min(length, merkle_block_size - m_block_position);

    m_block.update(position, size);
    m_block_position += size;

    position += size;
    length   -= size;

    if (m_block_position == merkle_block_size) {
      m_root.insert(m_block.final());
      m_block.init();
      m_block_position = 0;
    }
  }
}

Sha256Digest
MerkleHash::final() {
  if (m_block_position != 0) {
    m_root.insert(m_block.final());
    m_block_position = 0;
  }

  return m_root.root(m_height);
}

} // namespace torrent
