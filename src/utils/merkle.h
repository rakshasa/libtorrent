#ifndef LIBTORRENT_UTILS_MERKLE_H
#define LIBTORRENT_UTILS_MERKLE_H

#include <array>
#include <cstdint>

#include "utils/sha256.h"

namespace torrent {

// The SHA-256 merkle trees of BEP 52. Layer 0 holds the hash of each 16 KiB block of a file, padded with zero hashes to
// a power of two, and each node above is the hash of its two children.

constexpr uint32_t merkle_block_size = 1 << 14;
constexpr uint32_t merkle_max_layers = 50;

// The height of the smallest tree that holds 'count' nodes in its lowest layer.
uint32_t            merkle_height(uint64_t count);

Sha256Digest        merkle_parent(const Sha256Digest& left, const Sha256Digest& right);

// The value of a node at 'layer' with only padding below it.
const Sha256Digest& merkle_padding(uint32_t layer);

// Calculates a root from the nodes of one layer, added from left to right, without keeping the whole tree.
class MerkleRoot {
public:
  explicit MerkleRoot(uint32_t layer = 0);

  void                clear();
  uint64_t            size() const;

  void                insert(Sha256Digest node);

  // The root of the tree 'height' layers above the added nodes.
  Sha256Digest        root(uint32_t height) const;

private:
  uint32_t            m_layer;
  uint64_t            m_size{};

  // One finished subtree for each bit set in 'm_size'.
  std::array<Sha256Digest, merkle_max_layers> m_subtrees;
};

// Calculates a root from the data of a file, or of a part of it that starts at a multiple of the tree's size.
class MerkleHash {
public:
  explicit MerkleHash(uint32_t height);

  void                init();
  void                update(const void* data, uint32_t length);
  Sha256Digest        final();

private:
  uint32_t            m_height;

  Sha256              m_block;
  uint32_t            m_block_position{};
  MerkleRoot          m_root;
};

inline MerkleRoot::MerkleRoot(uint32_t layer) : m_layer(layer) {}

inline void     MerkleRoot::clear()      { m_size = 0; }
inline uint64_t MerkleRoot::size() const { return m_size; }

inline MerkleHash::MerkleHash(uint32_t height) : m_height(height) {}

} // namespace torrent

#endif
