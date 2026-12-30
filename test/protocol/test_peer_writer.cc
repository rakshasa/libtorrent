#include "config.h"

#include "test_peer_writer.h"

#include <algorithm>
#include <array>
#include <csignal>
#include <fcntl.h>
#include <string>
#include <sys/mman.h>
#include <sys/socket.h>
#include <unistd.h>
#include <vector>

#include "data/chunk.h"
#include "net/throttle_list.h"
#include "protocol/peer_connection_base.h"
#include "protocol/peer_write_thread.h"
#include "protocol/peer_writer.h"
#include "test/helpers/test_utils.h"
#include "torrent/runtime/socket_manager.h"
#include "utils/rc4.h"

CPPUNIT_TEST_SUITE_REGISTRATION(TestPeerWriter);

using torrent::PeerWriter;
using torrent::Piece;

namespace {

constexpr uint32_t block_size = 16 << 10;

// Any part of it tells where it is from.
char*
chunk_data() {
  static auto* data = [] {
      auto* result = static_cast<char*>(::mmap(nullptr, 64 * block_size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0));

      for (size_t i = 0; i < 64 * block_size; i++)
        result[i] = i * 31 + (i >> 8) * 7 + (i >> 14);

      return result;
    }();

  return data;
}

torrent::MemoryChunk
chunk_range(uint32_t offset, uint32_t length) {
  uint32_t page_offset = offset % torrent::MemoryChunk::page_size();
  auto*    begin       = chunk_data() + offset;

  return {begin - page_offset, begin, begin + length, torrent::MemoryChunk::prot_read};
}

PeerWriter::Block
create_block(uint32_t index, uint32_t length = block_size) {
  PeerWriter::Block block;

  block.piece = Piece(0, index * block_size, length);
  block.header.fill('A' + index % 26);
  block.data.push_back(chunk_range(index * block_size, length));

  return block;
}

std::string
sent_block(uint32_t index, uint32_t length = block_size) {
  return std::string(PeerWriter::header_size, 'A' + index % 26) + std::string(chunk_data() + index * block_size, length);
}

PeerWriter::Input
create_messages(const std::string& messages) {
  PeerWriter::Input input;
  input.messages.assign(messages.begin(), messages.end());

  return input;
}

PeerWriter::Input
create_blocks(uint32_t first, uint32_t last) {
  PeerWriter::Input input;

  for (; first != last; first++) {
    input.blocks.push_back(create_block(first));
    input.quota += block_size;
  }

  return input;
}

struct WriterRule : public torrent::PeerConnectionBase {
  using PeerConnectionBase::is_writer_worthwhile;
  using PeerConnectionBase::min_rate_for_writer;
};

} // namespace

// Stands in for the peer connection that owns the writer, and for the peer.
struct TestPeerWriter::Connection : public torrent::system::Event {
  ~Connection() override;

  const char*         type_name() const override { return "test_connection"; }

  void                event_read() override  {}
  void                event_write() override {}
  void                event_error() override {}

  void                open(int fd);
  void                take_report();
  void                close();

  void                read_all();
  void                close_peer();

  std::shared_ptr<PeerWriter> writer;

  int                         peer_fd{-1};
  std::string                 received;
  bool                        is_peer_at_end{};

  PeerWriter::Report          report;
  int                         report_count{};
  std::vector<Piece>          returned;
  uint64_t                    sent_block_bytes{};
  uint64_t                    sent_other_bytes{};
  uint64_t                    unused_quota{};
};

TestPeerWriter::Connection::~Connection() {
  close();
  close_peer();
}

void
TestPeerWriter::Connection::open(int fd) {
  set_file_descriptor(fd);
  torrent::runtime::socket_manager()->register_event_or_throw(this, torrent::runtime::category_generic, [] {});
}

void
TestPeerWriter::Connection::take_report() {
  report = writer->take_report();
  report_count++;

  sent_block_bytes += report.sent_block_bytes;
  sent_other_bytes += report.sent_other_bytes;
  unused_quota     += report.unused_quota;

  for (const auto& block : report.returned_blocks)
    returned.push_back(block.piece);
}

void
TestPeerWriter::Connection::close() {
  if (writer == nullptr)
    return;

  writer->stop();
  take_report();

  torrent::runtime::socket_manager()->transfer_event(this, [this] {
      reset_file_descriptor();
      return writer.get();
    });

  writer->remove();
  writer = nullptr;
}

void
TestPeerWriter::Connection::close_peer() {
  if (peer_fd != -1)
    ::close(peer_fd);

  peer_fd = -1;
}

void
TestPeerWriter::Connection::read_all() {
  std::array<char, 64 << 10> buffer;

  while (true) {
    auto result = ::read(peer_fd, buffer.data(), buffer.size());

    if (result == 0)
      is_peer_at_end = true;

    if (result <= 0)
      return;

    received.append(buffer.data(), result);
  }
}

void
TestPeerWriter::setUp() {
  TestFixtureWithMainThread::setUp();

  torrent::runtime::socket_manager()->set_max_size_and_adjust(1024);

  for (int i = 0; i < 4; i++) {
    m_threads.push_back(std::make_unique<torrent::PeerWriteThread>());
    m_threads.back()->init_thread();
    m_threads.back()->start_thread();
  }
}

void
TestPeerWriter::tearDown() {
  for (auto& thread : m_threads) {
    CPPUNIT_ASSERT_EQUAL(size_t{0}, thread->writer_count());
    thread->stop_thread_wait();
  }

  m_threads.clear();

  TestFixtureWithMainThread::tearDown();
}

std::unique_ptr<TestPeerWriter::Connection>
TestPeerWriter::connect(const torrent::EncryptionInfo& encryption) {
  auto connection = std::make_unique<Connection>();
  int  fds[2];

  CPPUNIT_ASSERT(::socketpair(AF_UNIX, SOCK_STREAM, 0, fds) == 0);
  // The default differs between systems.
  int buffer_size = 128 << 10;
  CPPUNIT_ASSERT(::setsockopt(fds[0], SOL_SOCKET, SO_SNDBUF, &buffer_size, sizeof(buffer_size)) == 0);

  CPPUNIT_ASSERT(::fcntl(fds[0], F_SETFL, O_NONBLOCK) == 0);
  CPPUNIT_ASSERT(::fcntl(fds[1], F_SETFL, O_NONBLOCK) == 0);

  connection->open(fds[0]);

  auto itr = std::min_element(m_threads.begin(), m_threads.end(), [](auto& a, auto& b) {
      return a->writer_count() < b->writer_count();
    });

  connection->peer_fd = fds[1];
  connection->writer  = std::make_shared<PeerWriter>(itr->get(), fds[0], encryption, [c = connection.get()] { c->take_report(); });

  return connection;
}

bool
TestPeerWriter::poll_until_true(const std::function<bool()>& test_function) {
  return wait_for_true([&] { m_main_thread->test_process_events_without_cached_time(); return test_function(); });
}

bool
TestPeerWriter::receive(Connection& connection, size_t size) {
  return poll_until_true([&] { connection.read_all(); return connection.received.size() >= size; });
}

void
TestPeerWriter::test_messages_and_blocks() {
  auto connection = connect();

  connection->writer->add_input(create_messages("first"));
  CPPUNIT_ASSERT(receive(*connection, 5));
  CPPUNIT_ASSERT(connection->received == "first");

  auto input = create_blocks(0, 2);
  input.messages = create_messages("second").messages;

  connection->writer->add_input(std::move(input));

  auto expected = "firstsecond" + sent_block(0) + sent_block(1);

  CPPUNIT_ASSERT(receive(*connection, expected.size()));
  CPPUNIT_ASSERT(connection->received == expected);

  CPPUNIT_ASSERT(poll_until_true([&] { return connection->returned.size() == 2; }));
  CPPUNIT_ASSERT(connection->returned[0] == Piece(0, 0, block_size));
  CPPUNIT_ASSERT(connection->returned[1] == Piece(0, block_size, block_size));

  CPPUNIT_ASSERT_EQUAL(uint64_t{2 * block_size}, connection->sent_block_bytes);
  CPPUNIT_ASSERT_EQUAL(uint64_t{11 + 2 * PeerWriter::header_size}, connection->sent_other_bytes);
  CPPUNIT_ASSERT_EQUAL(uint64_t{0}, connection->unused_quota);
  CPPUNIT_ASSERT_EQUAL(uint32_t{0}, connection->report.queued_blocks);
  CPPUNIT_ASSERT_EQUAL(uint32_t{0}, connection->report.queued_message_bytes);
}

void
TestPeerWriter::test_messages_go_ahead_of_unstarted_blocks() {
  auto connection = connect();

  // More than the socket has room for.
  connection->writer->add_input(create_blocks(0, 64));
  CPPUNIT_ASSERT(poll_until_true([&] { return connection->report.sent_block_bytes != 0; }));

  connection->writer->add_input(create_messages("message"));

  CPPUNIT_ASSERT(receive(*connection, 64 * (PeerWriter::header_size + block_size) + 7));

  uint32_t    messages_at{};
  std::string expected;

  for (uint32_t i = 0; i < 64; i++) {
    if (connection->received.compare(expected.size(), 7, "message") == 0) {
      messages_at  = i;
      expected    += "message";
    }

    expected += sent_block(i);
  }

  CPPUNIT_ASSERT(messages_at != 0);
  CPPUNIT_ASSERT(connection->received == expected);
}

void
TestPeerWriter::test_full_socket() {
  auto        connection = connect();
  std::string expected;

  for (uint32_t i = 0; i < 8; i++) {
    connection->writer->add_input(create_blocks(0, 64));

    for (uint32_t block = 0; block < 64; block++)
      expected += sent_block(block);
  }

  // It isn't to spin while the socket is full.
  usleep(50 * 1000);
  m_main_thread->test_process_events_without_cached_time();

  int report_count = connection->report_count;

  usleep(50 * 1000);
  m_main_thread->test_process_events_without_cached_time();

  CPPUNIT_ASSERT_EQUAL(report_count, connection->report_count);

  CPPUNIT_ASSERT(receive(*connection, expected.size()));
  CPPUNIT_ASSERT(connection->received == expected);
  CPPUNIT_ASSERT(poll_until_true([&] { return connection->returned.size() == 8 * 64; }));
}

void
TestPeerWriter::test_quota() {
  auto connection = connect();
  auto input      = create_blocks(0, 2);

  input.quota = 0;
  connection->writer->add_input(std::move(input));

  // A block that can't be started doesn't hold up the messages.
  connection->writer->add_input(create_messages("first"));

  CPPUNIT_ASSERT(receive(*connection, 5));
  CPPUNIT_ASSERT(connection->received == "first");

  PeerWriter::Input quota;
  quota.quota = 1000;

  connection->writer->add_input(std::move(quota));

  auto expected = "first" + sent_block(0).substr(0, PeerWriter::header_size + 1000);

  CPPUNIT_ASSERT(receive(*connection, expected.size()));

  // But one that has been started does.
  connection->writer->add_input(create_messages("second"));

  usleep(20 * 1000);
  connection->read_all();
  CPPUNIT_ASSERT(connection->received == expected);

  quota.quota = 2 * block_size - 1000;
  connection->writer->add_input(std::move(quota));

  expected = "first" + sent_block(0) + "second" + sent_block(1);

  CPPUNIT_ASSERT(receive(*connection, expected.size()));
  CPPUNIT_ASSERT(connection->received == expected);
}

void
TestPeerWriter::test_block_of_several_ranges() {
  auto              connection = connect();
  PeerWriter::Input input;

  auto block = create_block(3);

  block.data.clear();

  // More of them than fit in one write.
  for (uint32_t position = 0; position < block_size; position += 128)
    block.data.push_back(chunk_range(3 * block_size + position, 128));

  input.blocks.push_back(std::move(block));
  input.blocks.push_back(create_block(4));
  input.quota = 2 * block_size;

  connection->writer->add_input(std::move(input));

  auto expected = sent_block(3) + sent_block(4);

  CPPUNIT_ASSERT(receive(*connection, expected.size()));
  CPPUNIT_ASSERT(connection->received == expected);
}

void
TestPeerWriter::test_encrypted() {
  const unsigned char     key[] = "0123456789abcdefghi";
  torrent::RC4            decrypt(key, 20);
  torrent::EncryptionInfo encryption;

  encryption.set_encrypt(torrent::RC4(key, 20));

  auto        connection = connect(encryption);
  std::string expected;

  for (uint32_t i = 0; i < 4; i++) {
    auto input = create_blocks(0, 64);
    input.messages = create_messages("message").messages;

    // Wait, or the messages would go ahead of blocks that were added before them.
    connection->writer->add_input(std::move(input));
    expected += "message";

    for (uint32_t block = 0; block < 64; block++)
      expected += sent_block(block);

    CPPUNIT_ASSERT(receive(*connection, expected.size()));
  }

  CPPUNIT_ASSERT(connection->received != expected);

  decrypt.crypt(connection->received.data(), connection->received.size());

  CPPUNIT_ASSERT(connection->received == expected);
  CPPUNIT_ASSERT(poll_until_true([&] { return connection->returned.size() == 4 * 64; }));
  CPPUNIT_ASSERT_EQUAL(uint64_t{4 * 64 * block_size}, connection->sent_block_bytes);
}

void
TestPeerWriter::test_cancel_block() {
  auto connection = connect();
  auto input      = create_blocks(0, 3);

  // Enough to start the first.
  input.quota = 100;
  connection->writer->add_input(std::move(input));

  CPPUNIT_ASSERT(receive(*connection, PeerWriter::header_size + 100));
  CPPUNIT_ASSERT(poll_until_true([&] { return connection->sent_block_bytes == 100; }));

  CPPUNIT_ASSERT(!connection->writer->cancel_block(Piece(0, 0, block_size)));
  CPPUNIT_ASSERT(!connection->writer->cancel_block(Piece(0, 5 * block_size, block_size)));
  CPPUNIT_ASSERT(connection->writer->cancel_block(Piece(0, block_size, block_size)));

  connection->take_report();

  CPPUNIT_ASSERT_EQUAL(size_t{1}, connection->returned.size());
  CPPUNIT_ASSERT(connection->returned[0] == Piece(0, block_size, block_size));
  CPPUNIT_ASSERT_EQUAL(uint32_t{2}, connection->report.queued_blocks);
  CPPUNIT_ASSERT_EQUAL(2 * block_size - 100, connection->report.queued_block_bytes);

  PeerWriter::Input quota;
  quota.quota = 3 * block_size;

  connection->writer->add_input(std::move(quota));

  auto expected = sent_block(0) + sent_block(2);

  CPPUNIT_ASSERT(receive(*connection, expected.size()));
  CPPUNIT_ASSERT(connection->received == expected);
  CPPUNIT_ASSERT(poll_until_true([&] { return connection->sent_block_bytes == 2 * block_size; }));
  CPPUNIT_ASSERT_EQUAL(uint64_t{block_size + 100}, connection->unused_quota);
}

void
TestPeerWriter::test_withdraw_blocks() {
  auto connection = connect();

  connection->writer->add_input(create_blocks(0, 64));
  connection->writer->withdraw_blocks();

  // What was started is sent, however far the thread had come.
  CPPUNIT_ASSERT(poll_until_true([&] {
      connection->read_all();
      connection->take_report();
      return connection->returned.size() == 64;
    }));

  auto sent_count = connection->sent_block_bytes / block_size;

  CPPUNIT_ASSERT_EQUAL(uint64_t{0}, connection->sent_block_bytes % block_size);
  CPPUNIT_ASSERT_EQUAL(uint64_t{64 - sent_count} * block_size, connection->unused_quota);

  connection->writer->add_input(create_messages("message"));

  std::string expected;

  for (uint32_t i = 0; i < sent_count; i++)
    expected += sent_block(i);

  expected += "message";

  CPPUNIT_ASSERT(receive(*connection, expected.size()));
  CPPUNIT_ASSERT(connection->received == expected);
}

void
TestPeerWriter::test_stop_returns_blocks() {
  auto connection = connect();

  connection->writer->add_input(create_blocks(0, 64));
  connection->close();

  CPPUNIT_ASSERT_EQUAL(size_t{64}, connection->returned.size());
  CPPUNIT_ASSERT_EQUAL(uint32_t{0}, connection->report.queued_blocks);
  CPPUNIT_ASSERT_EQUAL(uint64_t{64 * block_size}, connection->sent_block_bytes + connection->unused_quota);

  int report_count = connection->report_count;

  // The thread closes the socket.
  CPPUNIT_ASSERT(poll_until_true([&] { connection->read_all(); return connection->is_peer_at_end; }));
  CPPUNIT_ASSERT_EQUAL(report_count, connection->report_count);
}

// A connection closes its writer while the thread sends, and then it is gone.
void
TestPeerWriter::test_no_report_after_stop() {
  for (int i = 0; i < 200; i++) {
    auto connection = connect();

    connection->writer->add_input(create_blocks(0, 4));

    if (i % 2 == 0)
      CPPUNIT_ASSERT(receive(*connection, 1));

    connection.reset();
    m_main_thread->test_process_events_without_cached_time();
  }
}

// One that never fills its socket doesn't keep the thread from the others.
void
TestPeerWriter::test_writers_take_turns() {
  std::vector<std::unique_ptr<Connection>> connections;

  for (int i = 0; i < 8; i++)
    connections.push_back(connect());

  // The peers of the first four, one in each thread, never read.
  for (int i = 0; i < 4; i++)
    connections[i]->writer->add_input(create_blocks(0, 64));

  for (int i = 4; i < 8; i++) {
    connections[i]->writer->add_input(create_blocks(0, 64));
    CPPUNIT_ASSERT(receive(*connections[i], 64 * (PeerWriter::header_size + block_size)));
  }

  for (int i = 0; i < 4; i++)
    CPPUNIT_ASSERT(receive(*connections[i], 64 * (PeerWriter::header_size + block_size)));
}

void
TestPeerWriter::test_peer_closes() {
  auto connection = connect();

  ::signal(SIGPIPE, SIG_IGN);

  connection->writer->add_input(create_blocks(0, 64));
  connection->close_peer();

  CPPUNIT_ASSERT(poll_until_true([&] { return connection->report.has_failed; }));
  CPPUNIT_ASSERT(connection->report.error == EPIPE || connection->report.error == ECONNRESET);

  // Nothing more is sent.
  connection->writer->add_input(create_messages("message"));
  connection->close();

  CPPUNIT_ASSERT_EQUAL(size_t{64}, connection->returned.size());
}

void
TestPeerWriter::test_many_writers() {
  constexpr uint32_t rounds = 20;

  std::vector<std::unique_ptr<Connection>> connections;

  for (uint32_t i = 0; i < 24; i++)
    connections.push_back(connect());

  std::string expected;

  for (uint32_t i = 0; i < 64; i++)
    expected += sent_block(i);

  for (uint32_t i = 0; i < rounds; i++) {
    for (auto& connection : connections)
      connection->writer->add_input(create_blocks(0, 64));

    // Some are closed in the middle of it.
    if (i % 5 == 4)
      connections.pop_back();

    for (auto& connection : connections) {
      CPPUNIT_ASSERT(receive(*connection, expected.size()));
      CPPUNIT_ASSERT(connection->received == expected);

      connection->received.clear();
    }
  }
}

void
TestPeerWriter::test_worthwhile() {
  torrent::ThrottleList throttle;

  CPPUNIT_ASSERT(!WriterRule::is_writer_worthwhile(&throttle));

  throttle.enable();
  CPPUNIT_ASSERT(WriterRule::is_writer_worthwhile(&throttle));

  throttle.disable();
  CPPUNIT_ASSERT(!WriterRule::is_writer_worthwhile(&throttle));

  while (throttle.rate_slow()->rate() < WriterRule::min_rate_for_writer) {
    CPPUNIT_ASSERT(!WriterRule::is_writer_worthwhile(&throttle));
    throttle.add_rate(32 << 20);
  }

  CPPUNIT_ASSERT(WriterRule::is_writer_worthwhile(&throttle));
}
