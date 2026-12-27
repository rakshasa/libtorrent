#include "config.h"

#include "test/protocol/test_handshake.h"

#include <fcntl.h>
#include <netinet/in.h>
#include <string>
#include <sys/socket.h>
#include <unistd.h>

#include "data/chunk_list.h"
#include "download/download_context.h"
#include "download/download_protocol.h"
#include "net/throttle_list.h"
#include "protocol/handshake.h"
#include "torrent/data/file_list.h"
#include "torrent/system/poll.h"

CPPUNIT_TEST_SUITE_REGISTRATION(test_handshake);

namespace {

constexpr uint32_t chunk_count   = 512 << 10;
constexpr uint32_t bitfield_size = chunk_count / 8;
constexpr int      socket_buffer = 4096;

const torrent::RC4 stream_key(reinterpret_cast<const unsigned char*>("0123456789abcdefghij"), 20);

// FileList::initialize() is only for the classes that load a torrent.
struct file_list_access : public torrent::FileList {
  using FileList::initialize;
  using FileList::mutable_data;
};

// A download with every third chunk, and a connection with small buffers to its one peer.
struct download_with_peer {
  download_with_peer() : download(&context, files.mutable_data(), &chunks) {
    (files.*&file_list_access::initialize)(uint64_t{chunk_count} << 14, 1 << 14);

    auto* completed = const_cast<torrent::Bitfield*>(download.bitfield());
    completed->allocate();
    completed->unset_all();

    for (uint32_t index = 0; index < chunk_count; index += 3)
      completed->set(index);

    int  listener = ::socket(AF_INET, SOCK_STREAM, 0);
    auto address  = sockaddr_in{};
    auto length   = socklen_t{sizeof(address)};

    address.sin_family      = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

    CPPUNIT_ASSERT(::setsockopt(listener, SOL_SOCKET, SO_RCVBUF, &socket_buffer, sizeof(socket_buffer)) == 0);
    CPPUNIT_ASSERT(::bind(listener, reinterpret_cast<sockaddr*>(&address), length) == 0);
    CPPUNIT_ASSERT(::listen(listener, 1) == 0);
    CPPUNIT_ASSERT(::getsockname(listener, reinterpret_cast<sockaddr*>(&address), &length) == 0);

    local = ::socket(AF_INET, SOCK_STREAM, 0);
    CPPUNIT_ASSERT(::setsockopt(local, SOL_SOCKET, SO_SNDBUF, &socket_buffer, sizeof(socket_buffer)) == 0);
    CPPUNIT_ASSERT(::connect(local, reinterpret_cast<sockaddr*>(&address), length) == 0);
    CPPUNIT_ASSERT(::fcntl(local, F_SETFL, O_NONBLOCK) == 0);

    remote = ::accept(listener, nullptr, nullptr);
    CPPUNIT_ASSERT(remote != -1);
    ::close(listener);
  }

  ~download_with_peer() {
    ::close(local);
    ::close(remote);
  }

  std::string peer_receives(size_t size) {
    std::string received(size, '\0');
    auto        length = ::recv(remote, received.data(), size, MSG_DONTWAIT);

    received.resize(std::max<ssize_t>(length, 0));
    return received;
  }

  // The message as the peer decrypts it: length, type and the bitfield.
  std::string bitfield_message() {
    auto* bitfield = download.bitfield();
    auto  size     = htonl(bitfield_size + 1);

    return std::string(reinterpret_cast<const char*>(&size), 4) + '\x05' +
           std::string(reinterpret_cast<const char*>(bitfield->begin()), bitfield_size);
  }

  torrent::download::DownloadContext context;
  file_list_access                   files;
  torrent::ChunkList                 chunks;
  torrent::DownloadProtocol          download;
  int                                local;
  int                                remote;
};

// An encrypted handshake that is about to send its bitfield.
class encrypted_handshake : public torrent::Handshake {
public:
  explicit encrypted_handshake(download_with_peer& rig) {
    m_download        = &rig.download;
    m_upload_throttle = &m_throttle;
    m_state           = READ_MESSAGE;

    m_encryption.info()->set_encrypt(stream_key);
    prepare_bitfield();

    set_file_descriptor(rig.local);
    torrent::this_thread::poll()->open(this);
    torrent::this_thread::poll()->insert_write(this);
  }

  ~encrypted_handshake() override {
    torrent::this_thread::poll()->remove_and_close(this);
    reset_file_descriptor();
  }

  bool is_bitfield_written() const { return m_writePos == bitfield_size; }

  using Handshake::write_bitfield;

private:
  torrent::ThrottleList m_throttle;
};

} // namespace

// The peer reads less than the handshake has to send, so the socket takes the bitfield in parts.
void
test_handshake::test_encrypted_bitfield_in_parts() {
  download_with_peer  rig;
  encrypted_handshake outgoing(rig);
  std::string         received;

  while (!outgoing.is_bitfield_written()) {
    outgoing.write_bitfield();
    received += rig.peer_receives(300);

    CPPUNIT_ASSERT(received.size() <= bitfield_size + 5);
  }

  ::shutdown(rig.local, SHUT_WR);
  ::fcntl(rig.remote, F_SETFL, 0);

  char buffer[4096];

  while (auto length = ::recv(rig.remote, buffer, sizeof(buffer), 0)) {
    CPPUNIT_ASSERT(length > 0);
    received.append(buffer, length);
  }

  auto decrypt = stream_key;
  decrypt.crypt(received.data(), received.size());

  CPPUNIT_ASSERT_EQUAL(size_t{bitfield_size + 5}, received.size());
  CPPUNIT_ASSERT(received == rig.bitfield_message());
}
