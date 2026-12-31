#include "config.h"

#include "test/protocol/test_fast_extension.h"

#include <cstring>
#include <fcntl.h>
#include <string>
#include <sys/mman.h>
#include <sys/socket.h>
#include <unistd.h>
#include <vector>

#include "data/chunk_list.h"
#include "data/chunk_manager.h"
#include "download/chunk_selector.h"
#include "download/download_context.h"
#include "download/download_protocol.h"
#include "net/throttle_list.h"
#include "protocol/extensions.h"
#include "protocol/handshake.h"
#include "protocol/peer_chunks.h"
#include "protocol/peer_connection_leech.h"
#include "protocol/peer_write_thread.h"
#include "protocol/peer_writer.h"
#include "protocol/protocol_base.h"
#include "test/helpers/network.h"
#include "test/helpers/test_utils.h"
#include "torrent/data/block_list.h"
#include "torrent/data/file_list.h"
#include "torrent/download/choke_group.h"
#include "torrent/download/choke_queue.h"
#include "torrent/exceptions.h"
#include "torrent/peer/peer_info.h"
#include "torrent/runtime/socket_manager.h"

CPPUNIT_TEST_SUITE_REGISTRATION(test_fast_extension);

namespace {

using torrent::Piece;
using torrent::ProtocolBase;

// Handshake sets a peer's reserved bytes; a test reaches them through a subclass.
class remote_peer : public torrent::PeerInfo {
public:
  remote_peer() : PeerInfo(wrap_ai_get_first_sa("1.2.3.4", "5000").get()) {}

  explicit remote_peer(bool fast) : remote_peer() { set_options()[7] = fast ? 0x04 : 0x00; }

  using PeerInfo::set_options;
};

std::string
written_bytes(ProtocolBase& protocol) {
  return std::string(reinterpret_cast<const char*>(protocol.buffer()->position()), protocol.buffer()->remaining());
}

template <size_t Size>
std::string
bytes(const char (&literal)[Size]) {
  return std::string(literal, Size - 1);
}

constexpr uint32_t chunk_count = 12;
constexpr uint32_t block_size  = 1 << 14;
constexpr uint32_t chunk_size  = 4 * block_size;

const std::string have_all_message  = bytes("\0\0\0\x01\x0e");
const std::string have_none_message = bytes("\0\0\0\x01\x0f");
const std::string suggest_piece_message = bytes("\0\0\0\x05\x0d" "\0\0\0\x03");
const std::string keep_alive        = bytes("\0\0\0\0");
const std::string choke             = bytes("\0\0\0\x01\0");
const std::string unchoke           = bytes("\0\0\0\x01\x01");

// REQUEST, CANCEL and REJECT REQUEST differ in their id only.
std::string
piece_message(ProtocolBase::Protocol command, const Piece& piece) {
  ProtocolBase protocol;

  if (command == ProtocolBase::REQUEST)
    protocol.write_request(piece);
  else if (command == ProtocolBase::CANCEL)
    protocol.write_cancel(piece);
  else
    protocol.write_reject_request(piece);

  return written_bytes(protocol);
}

std::string
allowed_fast_message(uint8_t index) {
  return bytes("\0\0\0\x05\x11\0\0\0") + static_cast<char>(index);
}

// FileList::initialize() is only for the classes that load a torrent.
struct file_list_access : public torrent::FileList {
  using FileList::initialize;
  using FileList::mutable_data;
};

// A download with twelve chunks and one file, and the socket pair its one peer is connected with.
struct download_with_peer {
  download_with_peer() : download(&context, files.mutable_data(), &chunks) {
    (files.*&file_list_access::initialize)(uint64_t{chunk_count} * chunk_size, chunk_size);
    context.do_is_valid_piece    = [this](const Piece& piece) { return files.is_valid_piece(piece); };
    context.get_chunk_size       = [] { return chunk_size; };
    context.get_chunk_index_size = [](uint32_t) { return chunk_size; };
    context.get_size_bytes       = [] { return uint64_t{chunk_count} * chunk_size; };
    completed()->allocate();
    completed()->unset_all();

    download.delegator()->slot_chunk_find() = [](auto*) { return torrent::ChunkSelector::find_result{0, false}; };
    download.delegator()->slot_chunk_size() = [](uint32_t) { return chunk_size; };
    download.delegator()->slot_chunk_find_wanted() = [](uint32_t index) { return torrent::ChunkSelector::find_result{index, false}; };
    download.delegator()->slot_memory_short() = [] { return false; };

    download.delegator()->transfer_list()->slot_queued()   = [](uint32_t) {};
    download.delegator()->transfer_list()->slot_canceled() = [](uint32_t) {};

    download.set_choke_group(&choke_group);

    CPPUNIT_ASSERT(::socketpair(AF_UNIX, SOCK_STREAM, 0, fds) == 0);
    CPPUNIT_ASSERT(::fcntl(fds[0], F_SETFL, ::fcntl(fds[0], F_GETFL) | O_NONBLOCK) == 0);
  }

  ~download_with_peer() {
    ::close(fds[0]);
    ::close(fds[1]);
  }

  // The chunks have no data.
  void start_chunk_list() {
    auto* chunk_list = download.chunk_list();

    chunk_list->set_manager(&chunk_manager);
    chunk_list->set_chunk_size(chunk_size);
    chunk_list->resize(chunk_count);

    chunk_list->slot_create_chunk() = [](uint32_t, int) {
        auto* mapped = static_cast<char*>(::mmap(nullptr, 1, PROT_READ | PROT_WRITE, MAP_ANON | MAP_PRIVATE, -1, 0));
        auto* chunk  = new torrent::Chunk;

        chunk->push_back(torrent::ChunkPart::MAPPED_MMAP, torrent::MemoryChunk(mapped, mapped, mapped + 1, torrent::MemoryChunk::prot_read));
        return chunk;
      };
  }

  void peer_sends(const std::string& message) {
    CPPUNIT_ASSERT_EQUAL(ssize_t(message.size()), ::send(fds[1], message.data(), message.size(), 0));
  }

  std::string peer_receives() {
    char buffer[8192];
    auto length = ::recv(fds[1], buffer, sizeof(buffer), MSG_DONTWAIT);

    return length > 0 ? std::string(buffer, length) : std::string();
  }

  torrent::Bitfield* completed() { return const_cast<torrent::Bitfield*>(download.bitfield()); }

  torrent::ChunkManager              chunk_manager;
  torrent::download::DownloadContext context;
  file_list_access                   files;
  torrent::ChunkList                 chunks;
  torrent::DownloadProtocol          download;
  torrent::choke_group               choke_group;
  int                                fds[2];
};

// A handshake that has read the peer's reserved bytes and is still sending its own bitfield.
class handshake : public torrent::Handshake {
public:
  handshake(download_with_peer& rig, remote_peer& peer) {
    m_download          = &rig.download;
    m_peerInfo          = &peer;
    m_upload_throttle   = &m_throttle;
    m_download_throttle = &m_throttle;
    m_writePos          = 0;
    m_state             = READ_MESSAGE;

    set_file_descriptor(rig.fds[0]);
    torrent::this_thread::poll()->open(this);
    torrent::this_thread::poll()->insert_read(this);
  }

  ~handshake() override {
    torrent::this_thread::poll()->remove_and_close(this);
    reset_file_descriptor();
  }

  bool is_read_done() const { return m_readDone; }

  // The reserved bytes of the handshake written to the peer.
  std::string written_options() {
    prepare_handshake();
    return std::string(reinterpret_cast<const char*>(m_writeBuffer.position()) + 20, 8);
  }

  // Everything after the handshake, up to where the bitfield itself follows.
  std::string written_after_peer_id() {
    std::memcpy(m_options, m_peerInfo->options(), sizeof(m_options));

    m_state               = READ_PEER;
    m_task_timeout.slot() = [] {};
    m_writeBuffer.reset();
    m_readBuffer.write_range(m_remote_id.begin(), m_remote_id.end());

    CPPUNIT_ASSERT(read_peer());
    torrent::this_thread::scheduler()->erase(&m_task_timeout);

    return std::string(reinterpret_cast<const char*>(m_writeBuffer.position()), m_writeBuffer.remaining());
  }

  bool is_bitfield_written() const { return m_writePos == m_download->bitfield()->size_bytes(); }

  void read_have_message(const std::string& message) {
    m_readBuffer.write_range(message.begin(), message.end());
    read_have_all_or_none();
  }

private:
  const std::string     m_remote_id{"-XX0001-abcdefghijkl"};
  torrent::ThrottleList m_throttle;
};

class leech_connection : public torrent::PeerConnection<torrent::download::Download::CONNECTION_LEECH> {
public:
  leech_connection(download_with_peer& rig, remote_peer& peer) {
    m_download   = &rig.download;
    m_peerInfo   = &peer;
    m_extensions = new torrent::ProtocolExtension;

    m_up.protocol->set_throttle(&m_throttle);
    m_down.protocol->set_throttle(&m_throttle);
    m_peer_chunks.upload_throttle()->set_list_iterator(m_throttle.end());
    m_peer_chunks.download_throttle()->set_list_iterator(m_throttle.end());

    m_peer_chunks.set_peer_info(&peer);
    m_peer_chunks.bitfield()->set_size_bits(chunk_count);
    m_peer_chunks.bitfield()->allocate();
    m_peer_chunks.bitfield()->unset_all();

    request_list()->set_delegator(m_download->delegator());
    request_list()->set_peer_chunks(&m_peer_chunks);

    set_file_descriptor(rig.fds[0]);
    torrent::this_thread::poll()->open(this);
  }

  ~leech_connection() override {
    request_list()->clear();
    m_download->delegator()->transfer_list()->clear();

    torrent::this_thread::poll()->remove_and_close(this);
    reset_file_descriptor();
  }

  using PeerConnectionBase::read_request_piece;

  // Closing a connection that is in no connection list throws.
  bool is_closed_by_read() {
    try {
      event_read();
      return false;

    } catch (const torrent::internal_error& e) {
      return std::string(e.what()).find("ConnectionList::erase") != std::string::npos;
    }
  }

  // What receive_upload_choke() does, without the choke queue.
  void choke_upload(bool choke) {
    m_up.schedule_choke();
    m_up.choke.set_unchoked(!choke);
  }

  // As above, with the message already sent.
  void start_unchoked() { m_up.choke.set_unchoked(true); }

  // The peer has these chunks and we told it that we want them.
  void start_interested(std::initializer_list<uint32_t> chunks) {
    for (auto index : chunks)
      m_peer_chunks.bitfield()->set(index);

    m_down.mark_interested();
  }

  // The writer has a descriptor of its own, as the connection here is never cleaned up.
  std::shared_ptr<torrent::PeerWriter> start_writer(torrent::PeerWriteThread* thread, std::initializer_list<Piece> pieces) {
    auto                       writer = std::make_shared<torrent::PeerWriter>(thread, ::dup(file_descriptor()), m_encryption, [] {});
    torrent::PeerWriter::Input input;

    torrent::runtime::socket_manager()->register_event_or_throw(writer.get(), torrent::runtime::category_generic, [] {});

    for (const auto& piece : pieces) {
      input.blocks.emplace_back();
      input.blocks.back().piece = piece;
      input.blocks.back().chunk = m_download->chunk_list()->get(piece.index(), torrent::ChunkList::get_not_hashing);
    }

    writer->add_input(std::move(input));
    m_writer = writer;

    return writer;
  }

  ProtocolBase* down_protocol() { return m_down.protocol.get(); }

private:
  torrent::ThrottleList m_throttle;
};

} // namespace

void
test_fast_extension::test_peer_support() {
  remote_peer peer;

  CPPUNIT_ASSERT(!peer.supports_fast());

  peer.set_options()[7] = 0x01; // DHT only
  CPPUNIT_ASSERT(!peer.supports_fast());

  peer.set_options()[7] = 0x05;
  CPPUNIT_ASSERT(peer.supports_fast());
  CPPUNIT_ASSERT(peer.supports_dht());
}

void
test_fast_extension::test_write_and_read_reject_request() {
  ProtocolBase protocol;
  protocol.write_reject_request(Piece(0x01020304, 0x4000, 0x2000));

  CPPUNIT_ASSERT(protocol.last_command() == ProtocolBase::REJECT_REQUEST);
  CPPUNIT_ASSERT(written_bytes(protocol) == bytes("\0\0\0\x0d\x10" "\x01\x02\x03\x04" "\0\0\x40\0" "\0\0\x20\0"));

  CPPUNIT_ASSERT(protocol.buffer()->read_32() == 13);
  CPPUNIT_ASSERT(protocol.buffer()->read_8() == ProtocolBase::REJECT_REQUEST);
  CPPUNIT_ASSERT(protocol.can_read_reject_request_body());
  CPPUNIT_ASSERT(protocol.read_request() == Piece(0x01020304, 0x4000, 0x2000));
  CPPUNIT_ASSERT(!protocol.can_read_reject_request_body());
}

void
test_fast_extension::test_handshake_reads_have_all() {
  download_with_peer rig;
  remote_peer        peer(true);
  handshake          incoming(rig, peer);

  rig.peer_sends(have_all_message);
  incoming.event_read();

  CPPUNIT_ASSERT(incoming.is_read_done());
  CPPUNIT_ASSERT_EQUAL(chunk_count, uint32_t(incoming.bitfield()->size_bits()));
  CPPUNIT_ASSERT(incoming.bitfield()->is_all_set());
  CPPUNIT_ASSERT_EQUAL(uint32_t{0}, incoming.unread_size());
}

void
test_fast_extension::test_handshake_reads_have_none() {
  download_with_peer rig;
  remote_peer        peer(true);
  handshake          incoming(rig, peer);

  rig.peer_sends(have_none_message);
  incoming.event_read();

  CPPUNIT_ASSERT(incoming.is_read_done());
  CPPUNIT_ASSERT_EQUAL(chunk_count, uint32_t(incoming.bitfield()->size_bits()));
  CPPUNIT_ASSERT(incoming.bitfield()->is_all_unset());
  CPPUNIT_ASSERT_EQUAL(uint32_t{0}, incoming.unread_size());
}

void
test_fast_extension::test_handshake_refuses_wrong_length_and_second_bitfield() {
  download_with_peer rig;
  remote_peer        peer(true);

  {
    handshake incoming(rig, peer);
    CPPUNIT_ASSERT_THROW(incoming.read_have_message(bytes("\0\0\0\x02\x0e")), torrent::network_error);
  }

  handshake incoming(rig, peer);
  incoming.read_have_message(have_none_message);
  CPPUNIT_ASSERT_THROW(incoming.read_have_message(have_all_message), torrent::network_error);
}

void
test_fast_extension::test_handshake_leaves_have_all_without_support() {
  download_with_peer rig;
  remote_peer        peer(false);
  handshake          incoming(rig, peer);

  // Left in the buffer for the connection, which closes on it.
  rig.peer_sends(have_all_message);
  incoming.event_read();

  CPPUNIT_ASSERT(incoming.is_read_done());
  CPPUNIT_ASSERT(incoming.bitfield()->is_all_unset());
  CPPUNIT_ASSERT_EQUAL(uint32_t{5}, incoming.unread_size());
}

void
test_fast_extension::test_rejected_request_frees_block() {
  download_with_peer rig;
  remote_peer        peer(true);
  leech_connection   connection(rig, peer);

  auto requested = connection.request_list()->delegate(2);
  CPPUNIT_ASSERT_EQUAL(size_t{2}, requested.size());
  CPPUNIT_ASSERT_EQUAL(size_t{2}, connection.request_list()->queued_size());

  torrent::BlockList& blocks = **rig.download.delegator()->transfer_list()->find(0);
  CPPUNIT_ASSERT(!blocks[0].is_stalled() && !blocks[1].is_stalled());

  rig.peer_sends(bytes("\0\0\0\x0d\x10" "\0\0\0\0" "\0\0\0\0" "\0\0\x40\0"));
  connection.event_read();

  CPPUNIT_ASSERT_EQUAL(size_t{1}, connection.request_list()->queued_size());
  CPPUNIT_ASSERT(blocks[0].is_stalled() && !blocks[1].is_stalled());

  // The peer had already answered this one: nothing to do.
  rig.peer_sends(bytes("\0\0\0\x0d\x10" "\0\0\0\0" "\0\0\0\0" "\0\0\x40\0"));
  connection.event_read();

  CPPUNIT_ASSERT_EQUAL(size_t{1}, connection.request_list()->queued_size());
}

void
test_fast_extension::test_suggest_and_allowed_fast_are_read() {
  download_with_peer rig;
  remote_peer        peer(true);
  leech_connection   connection(rig, peer);

  // The second message comes in two parts.
  rig.peer_sends(bytes("\0\0\0\x05\x0d" "\0\0\0\x03" "\0\0\0\x05\x11" "\0\0"));
  connection.event_read();
  CPPUNIT_ASSERT(connection.down_protocol()->buffer()->remaining() != 0);

  rig.peer_sends(bytes("\0\x04"));
  connection.event_read();
  CPPUNIT_ASSERT(connection.down_protocol()->last_command() == ProtocolBase::ALLOWED_FAST);
  CPPUNIT_ASSERT(connection.down_protocol()->buffer()->remaining() == 0);
}

void
test_fast_extension::test_late_have_none() {
  download_with_peer rig;
  remote_peer        peer(true);
  leech_connection   connection(rig, peer);

  // Sent by a peer that just got the metadata of a magnet link.
  rig.peer_sends(have_none_message);
  CPPUNIT_ASSERT(!connection.is_closed_by_read());
  CPPUNIT_ASSERT(connection.down_protocol()->last_command() == ProtocolBase::HAVE_NONE);

  connection.peer_chunks()->bitfield()->set(3);
  rig.peer_sends(have_none_message);
  CPPUNIT_ASSERT(connection.is_closed_by_read());
}

void
test_fast_extension::test_late_have_all_closes() {
  download_with_peer rig;
  remote_peer        peer(true);
  leech_connection   connection(rig, peer);

  rig.peer_sends(have_all_message);
  CPPUNIT_ASSERT(connection.is_closed_by_read());
}

void
test_fast_extension::test_message_without_support_closes() {
  const Piece piece(3, 0, block_size);

  for (const auto& message : {suggest_piece_message, have_all_message, have_none_message,
                              piece_message(ProtocolBase::REJECT_REQUEST, piece), allowed_fast_message(3)}) {
    download_with_peer rig;
    remote_peer        peer(false);
    leech_connection   connection(rig, peer);

    rig.peer_sends(message);
    CPPUNIT_ASSERT(connection.is_closed_by_read());
  }
}

void
test_fast_extension::test_handshake_sets_reserved_bit() {
  download_with_peer rig;
  remote_peer        peer(true);
  handshake          outgoing(rig, peer);

  CPPUNIT_ASSERT(outgoing.written_options()[7] & 0x04);
}

void
test_fast_extension::test_handshake_sends_have_all_or_none() {
  download_with_peer rig;
  remote_peer        fast_peer(true);
  remote_peer        plain_peer(false);

  {
    handshake outgoing(rig, fast_peer);
    CPPUNIT_ASSERT(outgoing.written_after_peer_id() == have_none_message);
    CPPUNIT_ASSERT(outgoing.is_bitfield_written());
  }
  {
    handshake outgoing(rig, plain_peer);
    CPPUNIT_ASSERT(outgoing.written_after_peer_id() == keep_alive);
    CPPUNIT_ASSERT(outgoing.is_bitfield_written());
  }

  rig.completed()->set_all();

  {
    handshake outgoing(rig, fast_peer);
    CPPUNIT_ASSERT(outgoing.written_after_peer_id() == have_all_message);
    CPPUNIT_ASSERT(outgoing.is_bitfield_written());
  }

  handshake outgoing(rig, plain_peer);
  CPPUNIT_ASSERT(outgoing.written_after_peer_id() == bytes("\0\0\0\x03\x05"));
  CPPUNIT_ASSERT(!outgoing.is_bitfield_written());
}

void
test_fast_extension::test_handshake_sends_bitfield() {
  download_with_peer rig;
  remote_peer        peer(true);

  rig.completed()->set(2);

  handshake outgoing(rig, peer);
  CPPUNIT_ASSERT(outgoing.written_after_peer_id() == bytes("\0\0\0\x03\x05"));
  CPPUNIT_ASSERT(!outgoing.is_bitfield_written());
}

void
test_fast_extension::test_choke_rejects_upload_queue() {
  download_with_peer rig;
  remote_peer        peer(true);
  leech_connection   connection(rig, peer);

  connection.start_unchoked();

  // More rejects than fit in the write buffer.
  std::string rejects;

  for (uint32_t i = 0; i < 40; i++) {
    Piece piece(i / 4, (i % 4) * block_size, block_size);

    rig.peer_sends(piece_message(ProtocolBase::REQUEST, piece));
    rejects += piece_message(ProtocolBase::REJECT_REQUEST, piece);
  }

  connection.event_read();
  CPPUNIT_ASSERT_EQUAL(size_t{40}, connection.peer_chunks()->upload_queue()->size());

  connection.choke_upload(true);
  connection.event_write();

  CPPUNIT_ASSERT(connection.peer_chunks()->upload_queue()->empty());
  CPPUNIT_ASSERT(connection.peer_chunks()->reject_queue()->empty());
  CPPUNIT_ASSERT(rig.peer_receives() == choke + rejects);
}

void
test_fast_extension::test_refused_requests_are_rejected() {
  download_with_peer rig;
  remote_peer        peer(true);
  leech_connection   connection(rig, peer);

  const Piece piece(3, 0, block_size);
  const Piece too_long(3, 0, (1 << 17) + 1);

  // While choked.
  rig.peer_sends(piece_message(ProtocolBase::REQUEST, piece));
  connection.event_read();
  connection.event_write();
  CPPUNIT_ASSERT(rig.peer_receives() == piece_message(ProtocolBase::REJECT_REQUEST, piece));

  connection.start_unchoked();
  connection.read_request_piece(too_long);
  CPPUNIT_ASSERT_EQUAL(size_t{1}, connection.peer_chunks()->reject_queue()->size());
  CPPUNIT_ASSERT(connection.peer_chunks()->reject_queue()->front() == too_long);

  // The second of two equal requests has the piece of the first one for its answer.
  connection.read_request_piece(piece);
  connection.read_request_piece(piece);
  CPPUNIT_ASSERT_EQUAL(size_t{1}, connection.peer_chunks()->upload_queue()->size());
  CPPUNIT_ASSERT_EQUAL(size_t{1}, connection.peer_chunks()->reject_queue()->size());
}

void
test_fast_extension::test_canceled_request_is_rejected() {
  download_with_peer rig;
  remote_peer        peer(true);
  leech_connection   connection(rig, peer);

  const Piece piece(3, 0, block_size);

  connection.start_unchoked();
  rig.peer_sends(piece_message(ProtocolBase::REQUEST, piece) + piece_message(ProtocolBase::CANCEL, piece));

  // Answered already.
  rig.peer_sends(piece_message(ProtocolBase::CANCEL, Piece(2, 0, block_size)));

  connection.event_read();
  connection.event_write();

  CPPUNIT_ASSERT(connection.peer_chunks()->upload_queue()->empty());
  CPPUNIT_ASSERT(rig.peer_receives() == piece_message(ProtocolBase::REJECT_REQUEST, piece));
}

void
test_fast_extension::test_unchoke_waits_for_rejects() {
  download_with_peer rig;
  remote_peer        peer(true);
  leech_connection   connection(rig, peer);

  const Piece piece(3, 0, block_size);

  connection.read_request_piece(piece);
  connection.choke_upload(false);
  connection.event_write();

  CPPUNIT_ASSERT(rig.peer_receives() == piece_message(ProtocolBase::REJECT_REQUEST, piece) + unchoke);
}

void
test_fast_extension::test_blocks_of_writer_are_rejected() {
  download_with_peer rig;
  remote_peer        peer(true);
  leech_connection   connection(rig, peer);

  const Piece first(3, 0, block_size);
  const Piece second(3, block_size, block_size);
  const Piece queued(4, 0, block_size);

  torrent::runtime::socket_manager()->set_max_size_and_adjust(1024);

  rig.start_chunk_list();
  connection.start_unchoked();

  // Nothing is sent before the thread is started.
  torrent::PeerWriteThread thread;

  auto writer = connection.start_writer(&thread, {first, second});

  // Answered by the block the writer has.
  connection.read_request_piece(first);
  connection.read_request_piece(queued);
  CPPUNIT_ASSERT_EQUAL(size_t{1}, connection.peer_chunks()->upload_queue()->size());

  connection.choke_upload(true);
  connection.event_write();

  // The unchoke waits for the blocks to come back.
  connection.choke_upload(false);
  connection.event_write();
  connection.event_write();

  auto rejects =
    piece_message(ProtocolBase::REJECT_REQUEST, queued) +
    piece_message(ProtocolBase::REJECT_REQUEST, first) +
    piece_message(ProtocolBase::REJECT_REQUEST, second);

  auto expected = choke + rejects + unchoke;
  auto received = std::string();

  thread.init_thread();
  thread.start_thread();

  auto is_received = wait_for_true([&] { received += rig.peer_receives(); return received.size() >= expected.size(); });

  writer->stop();
  writer->remove();
  thread.stop_thread_wait();

  CPPUNIT_ASSERT(is_received);
  CPPUNIT_ASSERT(received == expected);
  CPPUNIT_ASSERT(connection.peer_chunks()->reject_queue()->empty());
}

void
test_fast_extension::test_no_rejects_without_support() {
  download_with_peer rig;
  remote_peer        peer(false);
  leech_connection   connection(rig, peer);

  const Piece piece(3, 0, block_size);

  connection.read_request_piece(piece);
  connection.start_unchoked();
  connection.read_request_piece(piece);
  connection.choke_upload(true);
  connection.event_write();

  CPPUNIT_ASSERT(connection.peer_chunks()->upload_queue()->empty());
  CPPUNIT_ASSERT(rig.peer_receives() == choke);
}

void
test_fast_extension::test_too_many_unread_rejects_close() {
  download_with_peer rig;
  remote_peer        peer(true);
  leech_connection   connection(rig, peer);

  const Piece piece(3, 0, block_size);

  for (uint32_t i = 0; i < 2 * torrent::ProtocolExtension::max_request_queue_size; i++)
    connection.read_request_piece(piece);

  CPPUNIT_ASSERT_THROW(connection.read_request_piece(piece), torrent::communication_error);
}

void
test_fast_extension::test_allowed_fast_is_ordered() {
  torrent::PeerChunks peer_chunks;
  peer_chunks.bitfield()->set_size_bits(chunk_count);

  for (uint32_t index : {7, 2, 9, 2, 7, 4})
    peer_chunks.insert_allowed_fast(index);

  peer_chunks.insert_allowed_fast(chunk_count);

  CPPUNIT_ASSERT(*peer_chunks.allowed_fast() == (std::vector<uint32_t>{2, 4, 7, 9}));
  CPPUNIT_ASSERT(peer_chunks.is_allowed_fast(2) && peer_chunks.is_allowed_fast(9));
  CPPUNIT_ASSERT(!peer_chunks.is_allowed_fast(3) && !peer_chunks.is_allowed_fast(10));

  peer_chunks.erase_allowed_fast(3);
  peer_chunks.erase_allowed_fast(10);
  peer_chunks.erase_allowed_fast(7);

  CPPUNIT_ASSERT(*peer_chunks.allowed_fast() == (std::vector<uint32_t>{2, 4, 9}));
}

void
test_fast_extension::test_allowed_fast_is_requested_while_choked() {
  download_with_peer rig;
  remote_peer        peer(true);
  leech_connection   connection(rig, peer);

  connection.start_interested({4});

  // Allowed, but the peer doesn't have it yet.
  rig.peer_sends(allowed_fast_message(7));
  connection.event_read();
  connection.event_write();
  CPPUNIT_ASSERT(rig.peer_receives().empty());

  // Out of range, ignored.
  rig.peer_sends(allowed_fast_message(chunk_count));
  rig.peer_sends(allowed_fast_message(4));
  connection.event_read();
  connection.event_write();

  CPPUNIT_ASSERT_EQUAL(size_t{2}, connection.peer_chunks()->allowed_fast()->size());
  CPPUNIT_ASSERT(rig.peer_receives() == piece_message(ProtocolBase::REQUEST, Piece(4, 0, block_size)) +
                                        piece_message(ProtocolBase::REQUEST, Piece(4, block_size, block_size)));
}

void
test_fast_extension::test_allowed_fast_waits_for_interest_and_slot() {
  download_with_peer rig;
  remote_peer        peer(true);
  leech_connection   connection(rig, peer);

  connection.peer_chunks()->bitfield()->set(4);
  rig.peer_sends(allowed_fast_message(4));
  connection.event_read();
  connection.event_write();
  CPPUNIT_ASSERT(rig.peer_receives().empty());

  rig.choke_group.down_queue()->set_max_unchoked(0);
  connection.start_interested({4, 5});
  rig.peer_sends(allowed_fast_message(5));
  connection.event_read();
  connection.event_write();
  CPPUNIT_ASSERT(rig.peer_receives().empty());
}

void
test_fast_extension::test_allowed_fast_stays_requested_after_choke() {
  download_with_peer rig;
  remote_peer        peer(true);
  leech_connection   connection(rig, peer);

  connection.peer_chunks()->bitfield()->set_all();
  connection.peer_chunks()->insert_allowed_fast(4);

  // Four blocks of the chunk that is allowed and two of another.
  CPPUNIT_ASSERT_EQUAL(size_t{4}, connection.request_list()->delegate_allowed_fast(6).size());
  CPPUNIT_ASSERT_EQUAL(size_t{2}, connection.request_list()->delegate(2).size());

  connection.request_list()->choked();

  CPPUNIT_ASSERT_EQUAL(size_t{4}, connection.request_list()->queued_size());
  CPPUNIT_ASSERT_EQUAL(size_t{2}, connection.request_list()->choked_size());
  CPPUNIT_ASSERT_EQUAL(uint32_t{4}, connection.request_list()->next_queued_piece().index());
}

void
test_fast_extension::test_rejected_allowed_fast_is_not_asked_again() {
  download_with_peer rig;
  remote_peer        peer(true);
  leech_connection   connection(rig, peer);

  connection.start_interested({4});
  rig.peer_sends(allowed_fast_message(4));
  connection.event_read();
  connection.event_write();

  rig.peer_sends(piece_message(ProtocolBase::REJECT_REQUEST, Piece(4, 0, block_size)));
  connection.event_read();

  CPPUNIT_ASSERT(connection.peer_chunks()->allowed_fast()->empty());
  CPPUNIT_ASSERT_EQUAL(size_t{1}, connection.request_list()->queued_size());
}
