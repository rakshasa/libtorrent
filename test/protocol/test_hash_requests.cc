#include "config.h"

#include "test/protocol/test_hash_requests.h"

#include <array>
#include <fcntl.h>
#include <string>
#include <sys/socket.h>
#include <unistd.h>

#include "data/chunk_list.h"
#include "download/download_context.h"
#include "download/download_protocol.h"
#include "download/piece_layers.h"
#include "net/throttle_list.h"
#include "protocol/extensions.h"
#include "protocol/hash_request.h"
#include "protocol/peer_connection_leech.h"
#include "torrent/common.h"
#include "torrent/data/download_data.h"
#include "torrent/exceptions.h"
#include "torrent/system/poll.h"
#include "utils/merkle.h"

CPPUNIT_TEST_SUITE_REGISTRATION(test_hash_requests);

using torrent::HashRequest;
using torrent::download::PieceLayers;
using torrent::ProtocolBase;
using torrent::Sha256Digest;
using torrent::merkle_padding;
using torrent::merkle_parent;

namespace {

constexpr uint32_t chunk_size   = 1 << 15;
constexpr uint32_t chunk_height = 1;

// The five chunks of a file, with a tree of three layers above them.
struct file_tree {
  std::array<Sha256Digest, 5> chunks;

  Sha256Digest left;       // chunks 0-3
  Sha256Digest right;      // chunk 4 and padding
  Sha256Digest root;

  file_tree() {
    for (size_t i = 0; i < chunks.size(); i++)
      chunks[i].fill('a' + i);

    left  = merkle_parent(merkle_parent(chunks[0], chunks[1]), merkle_parent(chunks[2], chunks[3]));
    right = merkle_parent(merkle_parent(chunks[4], merkle_padding(chunk_height)), merkle_padding(chunk_height + 1));
    root  = merkle_parent(left, right);
  }

  std::string layer() const {
    std::string result;

    for (const auto& chunk : chunks)
      result.append(chunk.begin(), chunk.end());

    return result;
  }
};

const Sha256Digest single_chunk_root = [] { Sha256Digest root; root.fill('z'); return root; }();

std::unique_ptr<PieceLayers>
create_piece_layers(const file_tree& tree) {
  auto piece_layers = std::make_unique<PieceLayers>(chunk_size);

  piece_layers->insert(single_chunk_root, 0, chunk_size);
  piece_layers->insert(tree.root, 1, 4 * chunk_size + 1);

  CPPUNIT_ASSERT(piece_layers->set_layer(1, tree.layer()));
  return piece_layers;
}

struct seed_download {
  torrent::download::DownloadContext context;
  torrent::DownloadData              data;
  torrent::ChunkList                 chunks;
  torrent::DownloadProtocol          protocol{&context, &data, &chunks};
};

// The seeding end of a socket pair.
class seed_connection : public torrent::PeerConnection<torrent::download::Download::CONNECTION_SEED> {
public:
  seed_connection(torrent::DownloadProtocol* download, int fd) {
    m_download   = download;
    m_extensions = new torrent::ProtocolExtension;

    set_file_descriptor(fd);
    m_down.protocol->set_throttle(&m_throttle);
    m_up.protocol->set_throttle(&m_throttle);

    torrent::this_thread::poll()->open(this);
  }

  ~seed_connection() override {
    torrent::this_thread::poll()->remove_and_close(this);
    reset_file_descriptor();
  }

  ProtocolBase* down_protocol() { return m_down.protocol.get(); }

  using PeerConnectionBase::read_hash_request;

private:
  torrent::ThrottleList m_throttle;
};

std::string
create_message(ProtocolBase::Protocol command, const HashRequest& request, const std::string& hashes = "") {
  ProtocolBase protocol;
  protocol.write_hash_message(command, request, hashes.size());

  return std::string(protocol.buffer()->begin(), protocol.buffer()->end()) + hashes;
}

void
send(int fd, const std::string& data) {
  CPPUNIT_ASSERT_EQUAL(static_cast<ssize_t>(data.size()), ::write(fd, data.data(), data.size()));
}

std::string
receive(int fd) {
  std::array<char, 4096> buffer;
  auto length = ::read(fd, buffer.data(), buffer.size());

  if (length <= 0)
    return {};

  return std::string(buffer.data(), length);
}

} // namespace

void
test_hash_requests::setUp() {
  TestFixtureWithMainThread::setUp();
  CPPUNIT_ASSERT(::socketpair(AF_UNIX, SOCK_STREAM, 0, m_fds) == 0);

  for (int fd : m_fds)
    CPPUNIT_ASSERT(::fcntl(fd, F_SETFL, ::fcntl(fd, F_GETFL) | O_NONBLOCK) == 0);
}

void
test_hash_requests::tearDown() {
  ::close(m_fds[0]);
  ::close(m_fds[1]);
  TestFixtureWithMainThread::tearDown();
}

void
test_hash_requests::test_hashes() {
  file_tree tree;
  auto      piece_layers = create_piece_layers(tree);

  auto hashes = piece_layers->hashes({tree.root, chunk_height, 2, 2, 2});

  // The two nodes, then the siblings of their parent and of its parent.
  CPPUNIT_ASSERT_EQUAL(size_t{4}, hashes.size());
  CPPUNIT_ASSERT(hashes[0] == tree.chunks[2]);
  CPPUNIT_ASSERT(hashes[1] == tree.chunks[3]);
  CPPUNIT_ASSERT(hashes[2] == merkle_parent(tree.chunks[0], tree.chunks[1]));
  CPPUNIT_ASSERT(hashes[3] == tree.right);
  CPPUNIT_ASSERT(merkle_parent(merkle_parent(hashes[2], merkle_parent(hashes[0], hashes[1])), hashes[3]) == tree.root);

  // The proof stops where the requester already knows the tree.
  CPPUNIT_ASSERT_EQUAL(size_t{3}, piece_layers->hashes({tree.root, chunk_height, 2, 2, 1}).size());
  CPPUNIT_ASSERT_EQUAL(size_t{2}, piece_layers->hashes({tree.root, chunk_height, 2, 2, 0}).size());

  // One layer of proof is not enough to get past the four nodes.
  CPPUNIT_ASSERT_EQUAL(size_t{4}, piece_layers->hashes({tree.root, chunk_height, 0, 4, 1}).size());

  // Not allowed by BEP 52, but libtorrent-rasterbar asks for the last chunk of a file with 513 chunks like this.
  hashes = piece_layers->hashes({tree.root, chunk_height, 3, 1, 0});
  CPPUNIT_ASSERT_EQUAL(size_t{2}, hashes.size());
  CPPUNIT_ASSERT(hashes[0] == tree.chunks[3]);
  CPPUNIT_ASSERT(hashes[1] == tree.chunks[2]);
}

void
test_hash_requests::test_hashes_with_padding() {
  file_tree tree;
  auto      piece_layers = create_piece_layers(tree);

  auto hashes = piece_layers->hashes({tree.root, chunk_height, 0, 8, 0});

  CPPUNIT_ASSERT_EQUAL(size_t{8}, hashes.size());
  CPPUNIT_ASSERT(std::equal(tree.chunks.begin(), tree.chunks.end(), hashes.begin()));
  CPPUNIT_ASSERT(std::all_of(hashes.begin() + 5, hashes.end(), [](const auto& hash) { return hash == merkle_padding(chunk_height); }));

  hashes = piece_layers->hashes({tree.root, chunk_height, 4, 2, 2});

  CPPUNIT_ASSERT_EQUAL(size_t{4}, hashes.size());
  CPPUNIT_ASSERT(hashes[2] == merkle_padding(chunk_height + 1));
  CPPUNIT_ASSERT(hashes[3] == tree.left);
}

void
test_hash_requests::test_hashes_not_available() {
  file_tree tree;
  auto      piece_layers = create_piece_layers(tree);

  auto is_rejected = [&](const HashRequest& request) { return piece_layers->hashes(request).empty(); };

  CPPUNIT_ASSERT(!is_rejected({tree.root, chunk_height, 0, 8, 2}));

  CPPUNIT_ASSERT(is_rejected({tree.left, chunk_height, 0, 8, 2}));          // unknown file
  CPPUNIT_ASSERT(is_rejected({single_chunk_root, chunk_height, 0, 2, 0}));  // no piece layer
  CPPUNIT_ASSERT(is_rejected({tree.root, 0, 0, 2, 0}));                     // blocks
  CPPUNIT_ASSERT(is_rejected({tree.root, chunk_height + 1, 0, 2, 0}));
  CPPUNIT_ASSERT(is_rejected({tree.root, chunk_height, 0, 0, 0}));
  CPPUNIT_ASSERT(is_rejected({tree.root, chunk_height, 0, 3, 0}));
  CPPUNIT_ASSERT(is_rejected({tree.root, chunk_height, 0, 16, 0}));
  CPPUNIT_ASSERT(is_rejected({tree.root, chunk_height, 0, uint32_t{1} << 31, 0}));
  CPPUNIT_ASSERT(is_rejected({tree.root, chunk_height, 1, 2, 0}));
  CPPUNIT_ASSERT(is_rejected({tree.root, chunk_height, 8, 2, 0}));
  CPPUNIT_ASSERT(is_rejected({tree.root, chunk_height, ~uint32_t{1}, 2, 0}));
  CPPUNIT_ASSERT(is_rejected({tree.root, chunk_height, 0, 2, 3}));
  CPPUNIT_ASSERT(is_rejected({tree.root, chunk_height, 0, 2, ~uint32_t{0}}));

  // The layer has not been set.
  PieceLayers no_layers(chunk_size);
  no_layers.insert(tree.root, 0, 4 * chunk_size + 1);

  CPPUNIT_ASSERT(no_layers.hashes({tree.root, chunk_height, 0, 2, 0}).empty());
}

void
test_hash_requests::test_answer() {
  file_tree     tree;
  auto          layers = create_piece_layers(tree);
  seed_download download;
  download.context.piece_layers = layers.get();

  seed_connection connection(&download.protocol, m_fds[0]);

  HashRequest first{tree.root, chunk_height, 2, 2, 0};
  HashRequest second{tree.root, chunk_height, 0, 2, 0};

  send(m_fds[1], create_message(ProtocolBase::HASH_REQUEST, first) + create_message(ProtocolBase::HASH_REQUEST, second));

  // The peer is choked, which makes no difference.
  connection.event_read();
  connection.event_write();

  auto layer = tree.layer();

  CPPUNIT_ASSERT(create_message(ProtocolBase::HASHES, first, layer.substr(64, 64)) + create_message(ProtocolBase::HASHES, second, layer.substr(0, 64)) ==
                 receive(m_fds[1]));
}

void
test_hash_requests::test_reject() {
  file_tree     tree;
  auto          layers = create_piece_layers(tree);
  seed_download download;
  download.context.piece_layers = layers.get();

  seed_connection connection(&download.protocol, m_fds[0]);

  HashRequest blocks{tree.root, 0, 0, 2, 0};
  HashRequest chunks{tree.root, chunk_height, 0, 2, 0};

  send(m_fds[1], create_message(ProtocolBase::HASH_REQUEST, blocks) + create_message(ProtocolBase::HASH_REQUEST, chunks));

  connection.event_read();
  connection.event_write();

  CPPUNIT_ASSERT(create_message(ProtocolBase::HASH_REJECT, blocks) + create_message(ProtocolBase::HASHES, chunks, tree.layer().substr(0, 64)) ==
                 receive(m_fds[1]));
}

void
test_hash_requests::test_partial_message() {
  file_tree     tree;
  auto          layers = create_piece_layers(tree);
  seed_download download;
  download.context.piece_layers = layers.get();

  seed_connection connection(&download.protocol, m_fds[0]);

  HashRequest request{tree.root, chunk_height, 0, 2, 0};
  auto        message = create_message(ProtocolBase::HASH_REQUEST, request);

  send(m_fds[1], message.substr(0, 40));
  connection.event_read();
  connection.event_write();
  CPPUNIT_ASSERT(receive(m_fds[1]).empty());

  send(m_fds[1], message.substr(40));
  connection.event_read();
  connection.event_write();
  CPPUNIT_ASSERT(create_message(ProtocolBase::HASHES, request, tree.layer().substr(0, 64)) == receive(m_fds[1]));
}

void
test_hash_requests::test_invalid_messages() {
  file_tree     tree;
  auto          layers = create_piece_layers(tree);
  seed_download download;

  seed_connection connection(&download.protocol, m_fds[0]);

  CPPUNIT_ASSERT_THROW(connection.read_hash_request(49), torrent::communication_error);

  download.context.piece_layers = layers.get();
  CPPUNIT_ASSERT_THROW(connection.read_hash_request(48), torrent::communication_error);
  CPPUNIT_ASSERT_THROW(connection.read_hash_request(50), torrent::communication_error);

  // Nothing is buffered.
  CPPUNIT_ASSERT(!connection.read_hash_request(49));
}

void
test_hash_requests::test_too_many_requests() {
  file_tree     tree;
  auto          layers = create_piece_layers(tree);
  seed_download download;
  download.context.piece_layers = layers.get();

  seed_connection connection(&download.protocol, m_fds[0]);

  auto read_request = [&] {
    connection.down_protocol()->buffer()->reset();
    connection.down_protocol()->write_hash_message(ProtocolBase::HASH_REQUEST, {tree.root, chunk_height, 0, 2, 0}, 0);
    connection.down_protocol()->buffer()->consume(5);

    return connection.read_hash_request(49);
  };

  for (int i = 0; i < 64; i++)
    CPPUNIT_ASSERT(read_request());

  CPPUNIT_ASSERT_THROW(read_request(), torrent::communication_error);
}
