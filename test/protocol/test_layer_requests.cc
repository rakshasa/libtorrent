#include "config.h"

#include "test/protocol/test_layer_requests.h"

#include <cstring>

#include "download/layer_requests.h"
#include "download/piece_layers.h"
#include "torrent/bitfield.h"
#include "torrent/exceptions.h"
#include "utils/merkle.h"

CPPUNIT_TEST_SUITE_REGISTRATION(test_layer_requests);

using namespace std::chrono_literals;

using torrent::Bitfield;
using torrent::download::LayerRequests;
using torrent::download::PieceLayers;
using torrent::Sha256Digest;

namespace {

constexpr uint32_t chunk_size   = 1 << 15;
constexpr uint32_t chunk_height = 1;

// A file where every chunk has another hash, on a peer with its layer and on one without.
struct test_file {
  std::string  layer;
  Sha256Digest root;

  explicit test_file(uint32_t size_chunks) {
    torrent::MerkleRoot tree(chunk_height);

    for (uint32_t i = 0; i < size_chunks; i++) {
      Sha256Digest hash{};
      std::memcpy(hash.data(), &i, sizeof(i));

      tree.insert(hash);
      layer.append(hash.begin(), hash.end());
    }

    root = tree.root(torrent::merkle_height(size_chunks));
  }

  uint32_t size_chunks() const { return layer.size() / sizeof(Sha256Digest); }

  void insert(PieceLayers& piece_layers, uint32_t first_chunk) const {
    piece_layers.insert(root, first_chunk, uint64_t{size_chunks()} * chunk_size);
  }
};

struct all_chunks : public Bitfield {
  explicit all_chunks(uint32_t size) {
    set_size_bits(size);
    allocate();
    set_all();
  }
};

} // namespace

void
test_layer_requests::test_all_received() {
  // Three requests of 512 hashes, the last one with padding.
  for (uint32_t size_chunks : {2, 3, 5, 512, 513, 1300}) {
    test_file   file(size_chunks);
    PieceLayers seed(chunk_size);
    PieceLayers leech(chunk_size);

    file.insert(seed, 0);
    file.insert(leech, 0);
    CPPUNIT_ASSERT(seed.set_layer(0, file.layer));

    uint32_t      layers_done{};
    LayerRequests requests(&leech, [&](const auto& f) { layers_done++; CPPUNIT_ASSERT(f.root == file.root); });

    uint32_t requests_sent{};

    while (auto request = requests.next(all_chunks(size_chunks))) {
      CPPUNIT_ASSERT(!requests.empty());
      CPPUNIT_ASSERT_EQUAL(uint32_t{0}, layers_done);
      CPPUNIT_ASSERT(leech.chunk_hash(0) == nullptr);

      auto hashes = seed.hashes(*request);
      CPPUNIT_ASSERT_EQUAL(size_t{LayerRequests::answer_size(*request)}, hashes.size());

      requests.received(*request, hashes);
      requests_sent++;
    }

    CPPUNIT_ASSERT_EQUAL((size_chunks + 511) / 512, requests_sent);
    CPPUNIT_ASSERT_EQUAL(uint32_t{1}, layers_done);
    CPPUNIT_ASSERT(requests.empty());
    CPPUNIT_ASSERT(leech.is_complete());

    for (uint32_t i = 0; i < size_chunks; i++)
      CPPUNIT_ASSERT(std::memcmp(leech.chunk_hash(i), file.layer.data() + i * sizeof(Sha256Digest), sizeof(Sha256Digest)) == 0);
  }
}

void
test_layer_requests::test_same_root() {
  test_file   file(5);
  test_file   other(3);
  PieceLayers seed(chunk_size);
  PieceLayers leech(chunk_size);

  file.insert(seed, 0);
  CPPUNIT_ASSERT(seed.set_layer(0, file.layer));

  file.insert(leech, 0);
  other.insert(leech, 5);
  file.insert(leech, 8);
  CPPUNIT_ASSERT(leech.set_layer(1, other.layer));

  std::vector<uint32_t> layers_done;
  LayerRequests         requests(&leech, [&](const auto& f) { layers_done.push_back(f.first_chunk); });

  auto request = requests.next(all_chunks(13));
  CPPUNIT_ASSERT(request);
  CPPUNIT_ASSERT(!requests.next(all_chunks(13)));

  requests.received(*request, seed.hashes(*request));

  CPPUNIT_ASSERT((layers_done == std::vector<uint32_t>{0, 8}));
  CPPUNIT_ASSERT(leech.is_complete());
}

void
test_layer_requests::test_invalid_hashes() {
  test_file   file(1300);
  PieceLayers seed(chunk_size);
  PieceLayers leech(chunk_size);

  file.insert(seed, 0);
  file.insert(leech, 0);
  CPPUNIT_ASSERT(seed.set_layer(0, file.layer));

  LayerRequests requests(&leech, [](const auto&) {});

  auto request = requests.next(all_chunks(1300));
  auto hashes  = seed.hashes(*request);

  // Two layers of proof, up to the root of the file.
  CPPUNIT_ASSERT_EQUAL(size_t{514}, hashes.size());

  for (size_t i : {0, 511, 512, 513}) {
    auto invalid = hashes;
    invalid[i].back() ^= 1;

    CPPUNIT_ASSERT_THROW(requests.received(*request, invalid), torrent::communication_error);

    // Another peer can be asked at once.
    CPPUNIT_ASSERT(requests.next(all_chunks(1300)) == request);
  }

  hashes.pop_back();
  CPPUNIT_ASSERT_THROW(requests.received(*request, hashes), torrent::communication_error);

  requests.received(*request, seed.hashes(*request));
  CPPUNIT_ASSERT(requests.next(all_chunks(1300)) != request);

  // A second answer, from a peer that was slower.
  requests.received(*request, seed.hashes(*request));
}

// The root of a made up torrent can have more hashes below it than the file has chunks.
void
test_layer_requests::test_invalid_padding() {
  // The extra hashes are in the last run, or in its proof.
  for (const auto& [size_chunks, size_hashes] : std::vector<std::pair<uint32_t, uint32_t>>{{3, 4}, {1025, 1026}, {1536, 2048}}) {
    test_file   file(size_hashes);
    PieceLayers seed(chunk_size);
    PieceLayers leech(chunk_size);

    file.insert(seed, 0);
    leech.insert(file.root, 0, uint64_t{size_chunks} * chunk_size);
    CPPUNIT_ASSERT(seed.set_layer(0, file.layer));

    LayerRequests requests(&leech, [](const auto&) { CPPUNIT_FAIL("the layer is not valid"); });

    auto request = requests.next(all_chunks(size_chunks));

    for (; request->index + request->length < size_chunks; request = requests.next(all_chunks(size_chunks)))
      requests.received(*request, seed.hashes(*request));

    CPPUNIT_ASSERT_THROW(requests.received(*request, seed.hashes(*request)), torrent::communication_error);
    CPPUNIT_ASSERT(requests.next(all_chunks(size_chunks)) == request);
    CPPUNIT_ASSERT(!leech.is_complete());
  }
}

void
test_layer_requests::test_peer_chunks() {
  test_file   file(1300);
  PieceLayers leech(chunk_size);
  file.insert(leech, 2);

  LayerRequests requests(&leech, [](const auto&) {});

  Bitfield chunks;
  chunks.set_size_bits(1302);
  chunks.allocate();
  chunks.unset_all();
  CPPUNIT_ASSERT(!requests.next(chunks));

  // Only the chunks of other files.
  chunks.set(0);
  chunks.set(1);
  CPPUNIT_ASSERT(!requests.next(chunks));

  chunks.set(2 + 1299);
  auto request = requests.next(chunks);
  CPPUNIT_ASSERT(request);
  CPPUNIT_ASSERT_EQUAL(uint32_t{1024}, request->index);
  CPPUNIT_ASSERT(!requests.next(chunks));

  chunks.set(2 + 512);
  request = requests.next(chunks);
  CPPUNIT_ASSERT(request);
  CPPUNIT_ASSERT_EQUAL(uint32_t{512}, request->index);
}

void
test_layer_requests::test_no_answer() {
  test_file   file(5);
  PieceLayers leech(chunk_size);
  file.insert(leech, 0);

  LayerRequests requests(&leech, [](const auto&) {});

  auto request = requests.next(all_chunks(5));
  CPPUNIT_ASSERT(request);

  m_main_thread->test_add_cached_time(LayerRequests::request_timeout - 1s);
  CPPUNIT_ASSERT(!requests.next(all_chunks(5)));

  m_main_thread->test_add_cached_time(1s);
  CPPUNIT_ASSERT(requests.next(all_chunks(5)) == request);
  CPPUNIT_ASSERT(!requests.next(all_chunks(5)));

  requests.cancel(*request);
  CPPUNIT_ASSERT(requests.next(all_chunks(5)) == request);
}
