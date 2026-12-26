#include "config.h"

#include "protocol/peer_writer.h"

#include <algorithm>
#include <cerrno>
#include <sys/socket.h>

#include "torrent/exceptions.h"
#include "torrent/net/fd.h"
#include "torrent/runtime/socket_manager.h"
#include "torrent/system/poll.h"

namespace torrent {

PeerWriter::PeerWriter(int fd, const EncryptionInfo& encryption, slot_void slot_reported)
  : m_slot_reported(std::move(slot_reported)),
    m_encryption(encryption) {

  set_file_descriptor(fd);
  m_iovecs.reserve(max_iovec_count);
}

PeerWriter::~PeerWriter() = default;

bool
PeerWriter::add_input(Input&& input) {
  auto lock = std::scoped_lock(m_mutex);

  if (m_state == STATE_STOPPED)
    throw internal_error("PeerWriter::add_input() called after the writer was stopped.");

  for (const auto& block : input.blocks)
    m_block_bytes += block.piece.length();

  m_message_bytes += input.messages.size();
  m_quota         += input.quota;

  if (m_messages.empty())
    m_messages.swap(input.messages);
  else
    m_messages.insert(m_messages.end(), input.messages.begin(), input.messages.end());

  m_blocks.splice(m_blocks.end(), input.blocks);

  if (m_state != STATE_IDLE)
    return false;

  m_state = STATE_ACTIVE;
  return true;
}

PeerWriter::Report
PeerWriter::take_report() {
  Report report;

  auto lock = std::scoped_lock(m_mutex);

  report.returned_blocks.swap(m_returned_blocks);
  std::swap(report.sent_block_bytes, m_sent_block_bytes);
  std::swap(report.sent_other_bytes, m_sent_other_bytes);

  // Quota is left over when blocks are returned without having been sent.
  if (m_quota > m_block_bytes) {
    report.unused_quota = m_quota - m_block_bytes;
    m_quota             = m_block_bytes;
  }

  report.queued_blocks        = m_blocks.size();
  report.queued_block_bytes   = m_block_bytes;
  report.queued_message_bytes = m_message_bytes;
  report.quota                = m_quota;
  report.has_failed           = m_state == STATE_FAILED;
  report.error                = m_error;

  return report;
}

bool
PeerWriter::has_unstarted_block(const Piece& piece) {
  auto lock = std::scoped_lock(m_mutex);

  return find_unstarted_block(piece) != m_blocks.end();
}

bool
PeerWriter::cancel_block(const Piece& piece) {
  auto lock = std::scoped_lock(m_mutex);
  auto itr  = find_unstarted_block(piece);

  if (itr == m_blocks.end())
    return false;

  return_block(itr);
  return true;
}

void
PeerWriter::withdraw_blocks() {
  auto lock = std::scoped_lock(m_mutex);

  return_unstarted_blocks();
  m_is_withdrawing = m_blocks_in_write != 0;
}

bool
PeerWriter::is_returning_blocks() {
  auto lock = std::scoped_lock(m_mutex);

  return m_is_withdrawing || !m_returned_blocks.empty();
}

void
PeerWriter::stop() {
  auto lock = std::unique_lock(m_mutex);

  m_state = STATE_STOPPED;
  m_write_finished.wait(lock, [this] { return !m_is_writing; });

  while (!m_blocks.empty())
    return_block(m_blocks.begin());
}

void
PeerWriter::event_woken() {
  if (!is_polling()) {
    auto lock = std::unique_lock(m_mutex);

    if (m_state == STATE_FAILED)
      return;

    lock.unlock();

    this_thread::poll()->open(this);
    this_thread::poll()->insert_write_edge(this);
  }

  write_queued();
}

void
PeerWriter::event_removed() {
  runtime::socket_manager()->close_event_or_throw(this, [this] {
      if (is_polling())
        this_thread::poll()->remove_and_close(this);

      fd_close_and_clear(file_descriptor_ref());
    });
}

void
PeerWriter::event_reported() {
  m_slot_reported();
}

void
PeerWriter::event_read() {
  throw internal_error("PeerWriter::event_read() called, but it only writes.");
}

void
PeerWriter::event_write() {
  {
    auto lock = std::scoped_lock(m_mutex);

    // The first event comes without the socket having been full.
    if (m_state != STATE_BLOCKED)
      return;
  }

  write_queued();
}

void
PeerWriter::event_error() {
  {
    auto lock = std::scoped_lock(m_mutex);

    if (m_state != STATE_STOPPED) {
      m_state = STATE_FAILED;
      m_error = ECONNRESET;
    }
  }

  leave_poll();
  report();
}

void
PeerWriter::leave_poll() {
  this_thread::poll()->remove_and_close(this);
}

void
PeerWriter::write_queued() {
  uint32_t written{};

  auto lock = std::unique_lock(m_mutex);

  if (m_state == STATE_FAILED || m_state == STATE_STOPPED)
    return;

  m_state      = STATE_ACTIVE;
  m_is_writing = true;

  while (m_state == STATE_ACTIVE && written < max_turn_length) {
    if (m_crypt_position == m_crypt_end) {
      gather();

      if (m_gathered == 0) {
        consume(0);

        if (!wait_for_read())
          continue;

        m_crypt_buffer.reset();
        m_state = STATE_IDLE;
        break;
      }

      // What has been encrypted has to be sent, so it counts as such.
      if (m_encryption.is_encrypted()) {
        lock.unlock();
        encrypt_gathered();
        lock.lock();

        consume(m_gathered);
      }
    }

    lock.unlock();

    auto result = write_socket();
    auto error  = errno;

    lock.lock();

    if (result > 0) {
      written += result;

      if (m_encryption.is_encrypted())
        m_crypt_position += result;
      else
        consume(result);

      continue;
    }

    if (result < 0 && error == EINTR)
      continue;

    if (!m_encryption.is_encrypted())
      consume(0);

    if (m_state == STATE_STOPPED)
      break;

    if (result < 0 && (error == EAGAIN || error == EWOULDBLOCK)) {
      m_state = STATE_BLOCKED;
      break;
    }

    m_state = STATE_FAILED;
    m_error = result < 0 ? error : 0;
  }

  auto state         = m_state;
  bool should_report = has_report();

  m_is_writing = false;
  m_write_finished.notify_all();

  lock.unlock();

  if (state == STATE_STOPPED)
    return;

  if (state == STATE_FAILED)
    leave_poll();

  if (state == STATE_ACTIVE)
    wake();

  if (should_report)
    report();
}

// The order is that of consume(): the block that has been started, the messages, and then the rest
// of the blocks.
void
PeerWriter::gather() {
  uint32_t max_length = m_encryption.is_encrypted() ? crypt_buffer_size : max_write_length;
  uint32_t quota      = m_quota;
  auto     itr        = m_blocks.begin();

  m_iovecs.clear();
  m_gathered        = 0;
  m_blocks_in_write = 0;

  if (is_block_started()) {
    gather_block(*itr, quota, max_length);
    m_blocks_in_write = 1;

    if (m_gathered != itr->size() - itr->position)
      return;

    itr++;
  }

  if (m_sending_position == m_sending_messages.size()) {
    m_sending_messages.clear();
    m_sending_messages.swap(m_messages);
    m_sending_position = 0;
  }

  if (!gather_range(m_sending_messages.data() + m_sending_position, m_sending_messages.size() - m_sending_position, max_length))
    return;

  while (itr != m_blocks.end() && quota != 0 && m_gathered < max_length && m_iovecs.size() < max_iovec_count) {
    if (!is_block_read(*itr))
      return;

    gather_block(*itr++, quota, max_length);
    m_blocks_in_write++;
  }
}

bool
PeerWriter::is_block_read(Block& block) {
  if (block.read != nullptr && block.read->is_read())
    block.read = nullptr;

  return block.read == nullptr;
}

// Called when there was nothing to send. Returns false if the next block has been read since.
bool
PeerWriter::wait_for_read() {
  if (m_quota == 0 || m_blocks.empty() || m_blocks.front().read == nullptr)
    return true;

  auto writer = std::static_pointer_cast<PeerWriter>(shared_from_this());

  return m_blocks.front().read->call_when_read([writer]() {
      writer->wake();
    });
}

// Returns false if there wasn't room for all of it.
bool
PeerWriter::gather_range(const void* data, uint32_t length, uint32_t max_length) {
  if (length == 0)
    return true;

  if (m_iovecs.size() == max_iovec_count)
    return false;

  uint32_t gathered = std::min(length, max_length - m_gathered);

  if (gathered == 0)
    return false;

  m_iovecs.push_back(iovec{const_cast<void*>(data), gathered});
  m_gathered += gathered;

  return gathered == length;
}

void
PeerWriter::gather_block(Block& block, uint32_t& quota, uint32_t max_length) {
  uint32_t position = block.position;

  if (position < header_size) {
    if (!gather_range(block.header.data() + position, header_size - position, max_length))
      return;

    position = header_size;
  }

  position -= header_size;

  for (const auto& range : block.data) {
    if (position >= range.second) {
      position -= range.second;
      continue;
    }

    uint32_t length   = std::min(range.second - position, quota);
    uint32_t gathered = m_gathered;
    bool     is_whole = gather_range(static_cast<const char*>(range.first) + position, length, max_length);

    quota    -= m_gathered - gathered;
    position  = 0;

    if (!is_whole || quota == 0)
      return;
  }
}

void
PeerWriter::consume(uint32_t length) {
  if (length != 0 && is_block_started())
    length = consume_block(length);

  uint32_t messages = std::min<uint32_t>(length, m_sending_messages.size() - m_sending_position);

  m_sending_position += messages;
  m_message_bytes    -= messages;
  m_sent_other_bytes += messages;
  length             -= messages;

  while (length != 0)
    length = consume_block(length);

  m_blocks_in_write = 0;

  if (!m_is_withdrawing)
    return;

  m_is_withdrawing = false;
  return_unstarted_blocks();
}

// Returns the length that belongs to what comes after the block.
uint32_t
PeerWriter::consume_block(uint32_t length) {
  auto&    block    = m_blocks.front();
  uint32_t consumed = std::min(length, block.size() - block.position);
  uint32_t header   = std::min(consumed, header_size - std::min(header_size, block.position));

  block.position += consumed;

  m_sent_other_bytes += header;
  m_sent_block_bytes += consumed - header;
  m_block_bytes      -= consumed - header;
  m_quota            -= consumed - header;

  if (block.is_sent())
    m_returned_blocks.splice(m_returned_blocks.end(), m_blocks, m_blocks.begin());

  return length - consumed;
}

void
PeerWriter::return_block(block_list::iterator itr) {
  m_block_bytes -= itr->size() - std::max(itr->position, header_size);
  m_returned_blocks.splice(m_returned_blocks.end(), m_blocks, itr);
}

void
PeerWriter::return_unstarted_blocks() {
  auto first = first_unstarted_block();

  while (first != m_blocks.end())
    return_block(first++);
}

bool
PeerWriter::is_block_started() const {
  return !m_blocks.empty() && m_blocks.front().position != 0;
}

// Blocks that are being sent might be started.
PeerWriter::block_list::iterator
PeerWriter::first_unstarted_block() {
  return std::next(m_blocks.begin(), std::max<size_t>(m_blocks_in_write, is_block_started()));
}

PeerWriter::block_list::iterator
PeerWriter::find_unstarted_block(const Piece& piece) {
  return std::find_if(first_unstarted_block(), m_blocks.end(), [&piece](const auto& block) { return block.piece == piece; });
}

bool
PeerWriter::has_report() const {
  return
    m_state == STATE_FAILED ||
    m_sent_block_bytes != 0 ||
    m_sent_other_bytes != 0 ||
    !m_returned_blocks.empty();
}

void
PeerWriter::encrypt_gathered() {
  if (m_crypt_buffer == nullptr)
    m_crypt_buffer.reset(new char[crypt_buffer_size]);

  m_crypt_position = 0;
  m_crypt_end      = 0;

  for (const auto& range : m_iovecs) {
    m_encryption.encrypt(range.iov_base, m_crypt_buffer.get() + m_crypt_end, range.iov_len);
    m_crypt_end += range.iov_len;
  }
}

ssize_t
PeerWriter::write_socket() {
  if (m_encryption.is_encrypted())
    return ::send(file_descriptor(), m_crypt_buffer.get() + m_crypt_position, m_crypt_end - m_crypt_position, 0);

  msghdr message{};
  message.msg_iov    = m_iovecs.data();
  message.msg_iovlen = m_iovecs.size();

  return ::sendmsg(file_descriptor(), &message, 0);
}

} // namespace torrent
