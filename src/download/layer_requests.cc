#include "config.h"

#include "download/layer_requests.h"

#include <algorithm>
#include <cstring>

#include "torrent/bitfield.h"
#include "torrent/common.h"
#include "torrent/exceptions.h"
#include "utils/merkle.h"

namespace torrent::download {

namespace {

bool
is_valid(const HashRequest& request, const std::vector<Sha256Digest>& hashes, uint32_t size_chunks) {
  if (hashes.size() != LayerRequests::answer_size(request))
    return false;

  // The root of a made up torrent can lead to other hashes than padding past the end of the file.
  auto is_valid_node = [&](const Sha256Digest& node, uint32_t layer, uint64_t index) {
      return (index << layer) < size_chunks || node == merkle_padding(request.base_layer + layer);
    };

  MerkleRoot run(request.base_layer);

  for (uint32_t i = 0; i < request.length; i++) {
    if (!is_valid_node(hashes[i], 0, request.index + i))
      return false;

    run.insert(hashes[i]);
  }

  uint32_t layer = merkle_height(request.length);
  uint32_t index = request.index >> layer;
  auto     node  = run.root(layer);

  for (auto itr = hashes.begin() + request.length; itr != hashes.end(); ++itr, layer++, index >>= 1) {
    if (!is_valid_node(*itr, layer, index ^ 1))
      return false;

    node = index & 1 ? merkle_parent(*itr, node) : merkle_parent(node, *itr);
  }

  return node == request.root;
}

} // namespace

LayerRequests::LayerRequests(PieceLayers* piece_layers, slot_layer_done slot)
  : m_piece_layers(piece_layers),
    m_slot_layer_done(std::move(slot)) {

  const auto& files = m_piece_layers->files();

  for (size_t i = 0; i < files.size(); i++) {
    const auto& file = files[i];

    // Files with the same root have the same layer.
    if (file.has_layer() || m_layers.contains(file.root))
      continue;

    auto& layer = m_layers[file.root];
    layer.hashes.resize(file.size_chunks * sizeof(Sha256Digest));

    uint32_t height = merkle_height(file.size_chunks);
    uint32_t length = std::min<uint64_t>(uint64_t{1} << height, HashRequest::max_length);

    // The root is known, so the proof ends at the layer below it.
    for (uint32_t index = 0; index < file.size_chunks; index += length, layer.missing_runs++)
      m_runs.push_back({{file.root, file.chunk_height, index, length, height - 1}, i, {}});
  }
}

std::optional<HashRequest>
LayerRequests::next(const Bitfield& chunks) {
  auto now = this_thread::cached_time();

  for (auto& run : m_runs) {
    if (run.time_requested != std::chrono::microseconds{} && now - run.time_requested < request_timeout)
      continue;

    // Peers must be able to answer for the chunks they have.
    const auto& file  = m_piece_layers->files()[run.file_index];
    uint32_t    first = file.first_chunk + run.request.index;
    uint32_t    last  = file.first_chunk + std::min(run.request.index + run.request.length, file.size_chunks);

    if (chunks.find_first_set(first, last) == last)
      continue;

    run.time_requested = now;
    return run.request;
  }

  return {};
}

void
LayerRequests::received(const HashRequest& request, const std::vector<Sha256Digest>& hashes) {
  auto run = find(request);

  // Another peer was faster.
  if (run == m_runs.end())
    return;

  if (!is_valid(request, hashes, m_piece_layers->files()[run->file_index].size_chunks)) {
    run->time_requested = {};
    throw communication_error("Received hashes that do not belong to the file.");
  }

  auto  itr   = m_layers.find(request.root);
  auto& layer = itr->second;

  // The hashes past the end of the file are padding.
  size_t offset = request.index * sizeof(Sha256Digest);
  std::memcpy(layer.hashes.data() + offset, hashes.data(), std::min(request.length * sizeof(Sha256Digest), layer.hashes.size() - offset));

  m_runs.erase(run);

  if (--layer.missing_runs != 0)
    return;

  const auto& files = m_piece_layers->files();

  for (size_t i = 0; i < files.size(); i++) {
    if (files[i].root != request.root || files[i].has_layer())
      continue;

    if (!m_piece_layers->set_layer(i, layer.hashes))
      throw internal_error("LayerRequests::received() the layer does not belong to the file.");

    m_slot_layer_done(files[i]);
  }

  m_layers.erase(itr);
}

void
LayerRequests::cancel(const HashRequest& request) {
  auto run = find(request);

  if (run != m_runs.end())
    run->time_requested = {};
}

uint32_t
LayerRequests::answer_size(const HashRequest& request) {
  uint32_t height = merkle_height(request.length);

  if (request.proof_layers < height)
    return request.length;

  return request.length + request.proof_layers - height + 1;
}

std::vector<LayerRequests::Run>::iterator
LayerRequests::find(const HashRequest& request) {
  return std::find_if(m_runs.begin(), m_runs.end(), [&request](const auto& run) { return run.request == request; });
}

} // namespace torrent::download
