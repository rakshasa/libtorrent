#include "config.h"

#include "protocol/peer_connection_leech.h"

#include <cstring>
#include <sstream>

#include "download/chunk_selector.h"
#include "download/chunk_statistics.h"
#include "download/download_protocol.h"
#include "download/peer_exchange.h"
#include "net/thread_net.h"
#include "protocol/extensions.h"
#include "protocol/initial_seed.h"
#include "torrent/download/choke_group.h"
#include "torrent/download_info.h"
#include "torrent/net/socket_address.h"
#include "torrent/peer/connection_list.h"
#include "torrent/utils/log.h"
#include "torrent/utils/uri_parser.h"

#include "torrent/runtime/runtime.h"

#define LT_LOG_NETWORK_ERRORS(log_fmt, ...)                              \
  lt_log_print_info(LOG_PROTOCOL_NETWORK_ERRORS, this->download()->info(), "%40.40s : network_errors : " log_fmt, this->peer_info()->id_hex(), __VA_ARGS__);
#define LT_LOG_STORAGE_ERRORS(log_fmt, ...)                              \
  lt_log_print_hash(LOG_PROTOCOL_STORAGE_ERRORS, this->download()->info()->hash(), "storage_errors : peer:%40.40s : " log_fmt, this->peer_info()->id_hex(), __VA_ARGS__);

namespace torrent {

#if 0
template<download::Download::ConnectionType type>
PeerConnection<type>::~PeerConnection() {
//   if (m_download != NULL && m_down.protocol->get_state() != ProtocolRead::READ_BITFIELD)
//     m_download->bitfield_counter().dec(m_peer_chunks.bitfield()->bitfield());

//   priority_queue_erase(&taskScheduler, &m_taskSendChoke);
}
#else
template<download::Download::ConnectionType type>
PeerConnection<type>::~PeerConnection() = default;
#endif

template<download::Download::ConnectionType type>
void
PeerConnection<type>::initialize_custom() {
  if (type == download::Download::CONNECTION_INITIAL_SEED) {
    if (m_download->initial_seeding() == NULL)
      throw close_connection();

    m_download->initial_seeding()->new_peer(this);
  }

//   if (m_download->content()->chunks_completed() != 0) {
//     m_up.protocol->write_bitfield(m_download->file_list()->bitfield()->size_bytes());

//     m_up.protocol->buffer()->prepare_end();
//     m_up.protocol->set_position(0);
//     m_up.protocol->set_state(ProtocolWrite::WRITE_BITFIELD_HEADER);
//   }
}

template<download::Download::ConnectionType type>
void
PeerConnection<type>::update_interested() {
  if (type != download::Download::CONNECTION_LEECH)
    return;

  m_peer_chunks.download_cache()->clear();

  if (m_down.is_interested())
    return;

  // Consider just setting to interested without checking the
  // bitfield. The status might change by the time we get unchoked
  // anyway.

  m_down.mark_interested_and_schedule();

  // Hmm... does this belong here, or should we insert ourselves into
  // the queue when we receive the unchoke?
//   m_download->choke_group()->down_queue()->set_queued(this, &m_down.choke);
}

template<download::Download::ConnectionType type>
int
PeerConnection<type>::receive_keepalive() {
  if (this_thread::cached_time() - m_time_last_read > 240s)
    return ConnectionList::disconnect_available;

  if (type == download::Download::CONNECTION_LEECH) {
    m_down.update_idle_time(m_up, m_peer_chunks.download_throttle()->rate()->total(), m_peer_chunks.upload_throttle()->rate()->total());

    auto timeout = m_download->info()->peer_idle_timeout();

    if (timeout != std::chrono::seconds{} && m_down.idle_time() >= timeout) {
      lt_log_print_info(LOG_PEER_LIST_EVENTS, m_download->info(), "peer_list : closed idle peer : %s : idle:%llds incoming:%i stalled:%i",
                        sa_pretty_str(m_peerInfo->socket_address()).c_str(), static_cast<long long>(m_down.idle_time().count()),
                        static_cast<int>(m_peerInfo->is_incoming()), static_cast<int>(m_download->info()->is_stalled()));
      return ConnectionList::disconnect_idle;
    }
  }

  // There's no point in adding ourselves to the write poll if the
  // buffer is full, as that will already have been taken care of.
  if (m_up.protocol->get_state() == ProtocolWrite::IDLE &&
      m_up.protocol->can_write_keepalive()) {

    write_insert_poll_safe();

    ProtocolBuffer<512>::iterator old_end = m_up.protocol->buffer()->end();
    m_up.protocol->write_keepalive();

    if (is_encrypted() && m_writer == nullptr)
      m_encryption.encrypt(old_end, m_up.protocol->buffer()->end() - old_end);
  }

  if (type != download::Download::CONNECTION_LEECH)
    return 0;

  m_down.schedule_request();

  // Stall pieces when more than one receive_keepalive() has been
  // called while a single piece is downloading.
  //
  // m_down.stall is decremented for every successfull download, so it
  // should stay at zero or one when downloading at an acceptable
  // speed. Thus only when m_down.stall >= 2 is the download actually
  // stalling.
  //
  // If more than 6 ticks have gone by, assume the peer forgot about
  // our requests or tried to cheat with empty piece messages, and try
  // again.

  // TODO: Do we need to remove from download throttle here?
  //
  // Do we also need to remove from download throttle? Check how it
  // worked again.

  // if (request_list()->empty())
  //   return true;

  if (m_down.stall >= 2)
    request_list()->stall_prolonged();
  else if (m_down.stall++ != 0)
    request_list()->stall_initial();

  return 0;
}

// We keep the message in the buffer if it is incomplete instead of
// keeping the state and remembering the read information. This
// shouldn't happen very often compared to full reads.
template<download::Download::ConnectionType type>
inline bool
PeerConnection<type>::read_message() {
  ProtocolBuffer<512>* buf = m_down.protocol->buffer();

  if (buf->remaining() < 4)
    return false;

  // Remember the start of the message so we may reset it if we don't
  // have the whole message.
  ProtocolBuffer<512>::iterator beginning = buf->position();

  uint32_t length = buf->read_32();

  if (length == 0) {
    // Keepalive message.
    m_down.protocol->set_last_command(ProtocolBase::KEEP_ALIVE);

    return true;

  } else if (buf->remaining() < 1) {
    buf->set_position_itr(beginning);
    return false;

  } else if (length > (1 << 20)) {
    throw communication_error("PeerConnection::read_message() got an invalid message length.");
  }

  // We do not verify the message length of those with static
  // length. A bug in the remote client causing the message start to
  // be unsyncronized would in practically all cases be caught with
  // the above test.
  //
  // Those that do in some weird way manage to produce a valid
  // command, will not be able to do any more damage than a malicious
  // peer. Those cases should be caught elsewhere in the code.

  // Temporary.
  m_down.protocol->set_last_command(static_cast<ProtocolBase::Protocol>(buf->peek_8()));

  switch (buf->read_8()) {
  case ProtocolBase::CHOKE:
    if (type != download::Download::CONNECTION_LEECH)
      return true;

    // Cancel before dequeueing so receive_download_choke knows if it
    // should remove us from throttle.
    //
    // Hmm... that won't work, as we arn't necessarily unchoked when
    // in throttle.

    // Which needs to be done before, and which after calling choke
    // manager?
    m_down.mark_choked();

    if (m_down.restore_interest(m_download->file_list()->is_done()))
      write_insert_poll_safe();

    down_chunk_release();

    request_list()->choked();
    m_download->choke_group()->down_queue()->set_not_queued(this, &m_down.choke);
    m_down.protocol->throttle()->erase(m_peer_chunks.download_throttle());

    if (should_request_allowed_fast()) {
      m_down.schedule_request();
      write_insert_poll_safe();
    }

    return true;

  case ProtocolBase::UNCHOKE:
    if (type != download::Download::CONNECTION_LEECH)
      return true;

    m_down.mark_unchoked();

    // Some peers unchoke us even though we're not interested, so we
    // need to ensure it doesn't get added to the queue.
    if (m_down.is_uninterested())
      return true;

    request_list()->unchoked();
    m_download->choke_group()->down_queue()->set_queued(this, &m_down.choke);
    return true;

  case ProtocolBase::INTERESTED:
    if (type == download::Download::CONNECTION_LEECH && m_peer_chunks.bitfield()->is_all_set())
      return true;

    m_download->choke_group()->up_queue()->set_queued(this, &m_up.choke);
    return true;

  case ProtocolBase::NOT_INTERESTED:
    m_download->choke_group()->up_queue()->set_not_queued(this, &m_up.choke);
    return true;

  case ProtocolBase::HAVE:
    if (!m_down.protocol->can_read_have_body())
      break;

    read_have_chunk(buf->read_32());
    return true;

  case ProtocolBase::REQUEST:
    if (!m_down.protocol->can_read_request_body())
      break;

    read_request_piece(m_down.protocol->read_request());
    return true;

  case ProtocolBase::PIECE:
    if (type != download::Download::CONNECTION_LEECH)
      throw communication_error("Received a piece but the connection is strictly for seeding.");

    if (length < 9)
      throw communication_error("Received a piece message that was too short.");

    if (!m_down.protocol->can_read_piece_body())
      break;

    if (!down_chunk_start(m_down.protocol->read_piece(length - 9))) {

      // We don't want this chunk.
      if (down_chunk_skip_from_buffer()) {
        down_chunk_finished();
        return true;

      } else {
        m_down.protocol->set_state(ProtocolRead::READ_SKIP_PIECE);
        m_down.protocol->throttle()->insert(m_peer_chunks.download_throttle());
        return false;
      }

    } else {

      if (down_chunk_from_buffer()) {
        down_chunk_finished();
        return true;

      } else {
        m_down.protocol->set_state(ProtocolRead::READ_PIECE);
        m_down.protocol->throttle()->insert(m_peer_chunks.download_throttle());
        return false;
      }
    }

  case ProtocolBase::CANCEL:
    if (!m_down.protocol->can_read_cancel_body())
      break;

    read_cancel_piece(m_down.protocol->read_request());
    return true;

  case ProtocolBase::PORT:
    if (!m_down.protocol->can_read_port_body())
      break;

    runtime::dht_add_peer_node(m_peerInfo->socket_address(), m_down.protocol->buffer()->read_16());
    return true;

  case ProtocolBase::EXTENSION_PROTOCOL:
    if (!m_down.protocol->can_read_extension_body())
      break;

    if (m_extensions->is_default()) {
      m_extensions = new ProtocolExtension();
      m_extensions->set_info(m_peerInfo, m_download);
    }

    {
      int extension = m_down.protocol->buffer()->read_8();
      m_extensions->read_start(extension, length - 2, (extension == ProtocolExtension::UT_PEX) && !m_download->peer_exchange()->want_message());
      m_down.protocol->set_state(ProtocolRead::READ_EXTENSION);
    }

    if (!down_extension())
      return false;

    if (m_extensions->has_pending_message())
      write_insert_poll_safe();

    m_down.protocol->set_state(ProtocolRead::IDLE);
    return true;

  case ProtocolBase::SUGGEST_PIECE:
    require_fast_support();

    if (!m_down.protocol->can_read_suggest_piece_body())
      break;

    // The chunk selector already picks the pieces the swarm needs the most.
    buf->read_32();
    return true;

  case ProtocolBase::HAVE_NONE:
    require_fast_support();

    // A peer that got the metadata of a magnet link while connected sends this late.
    if (!m_peer_chunks.bitfield()->is_all_unset())
      throw communication_error("Received HAVE_NONE from a peer that has pieces.");

    return true;

  case ProtocolBase::REJECT_REQUEST:
    require_fast_support();

    if (!m_down.protocol->can_read_reject_request_body())
      break;

    read_rejected_request(m_down.protocol->read_request());
    return true;

  case ProtocolBase::ALLOWED_FAST:
    require_fast_support();

    if (!m_down.protocol->can_read_allowed_fast_body())
      break;

    read_allowed_fast(buf->read_32());
    return true;

  default:
    throw communication_error("Received unsupported message type.");
  }

  // We were unsuccessfull in reading the message, need more data.
  buf->set_position_itr(beginning);
  return false;
}

template<download::Download::ConnectionType type>
void
PeerConnection<type>::event_read() {
  m_time_last_read = this_thread::cached_time();

  // Need to make sure ProtocolBuffer::end() is pointing to the end of
  // the unread data, and that the unread data starts from the
  // beginning of the buffer. Or do we use position? Propably best,
  // therefor ProtocolBuffer::position() points to the beginning of
  // the unused data.

  try {

    // Normal read.
    //
    // Leech clean IDLE fills sizeof_piece so PIECE payload stays on
    // READ_PIECE → mmap; incomplete messages top up to buffer_size.
    // Seed / initial-seed never receive PIECE; fill the full protocol
    // buffer to reduce syscalls on REQUEST/HAVE control traffic.
    //
    // Loop when the fill budget is met (socket may still have data) or
    // an incomplete message still needs more bytes.

    do {

      switch (m_down.protocol->get_state()) {
      case ProtocolRead::IDLE: {
        const uint32_t target = [&] {
          // Leech clean with in-flight requests: piece header only; else full buffer.
          if (type != download::Download::CONNECTION_LEECH)
            return ProtocolRead::buffer_size;

          if (m_down.protocol->buffer()->remaining() == 0 && request_list()->pipe_size() != 0)
            return ProtocolRead::sizeof_piece;

          return ProtocolRead::buffer_size;
        }();

        bool socket_empty = false;

        if (m_down.protocol->buffer()->size_end() < target) {
          unsigned int length = read_stream_throws(m_down.protocol->buffer()->end(), target - m_down.protocol->buffer()->size_end());
          m_down.protocol->throttle()->node_used_unthrottled(length);

          if (length == 0) {
            // The buffer can still hold whole messages, e.g. what the
            // handshake read past the bitfield and passed on with
            // StateDown::push_unread(). Parse them now rather than wait
            // for the peer's next message.
            if (m_down.protocol->buffer()->remaining() == 0) {
              m_down.protocol->buffer()->move_unused();
              return;
            }

            socket_empty = true;

          } else {
            if (is_encrypted())
              m_encryption.decrypt(m_down.protocol->buffer()->end(), length);

            m_down.protocol->buffer()->move_end(length);
          }
        } else {
          // At fill target with no room left but still an incomplete message
          // (corrupt length / hostile peer). Without this, remaining > 0 would
          // loop forever with no further reads.
          if (m_down.protocol->buffer()->remaining() > 0)
            throw communication_error("PeerConnection::event_read() download buffer full with incomplete message.");
        }

        while (read_message())
          ; // Do nothing.

        // An incomplete message waits for the next read event. A new
        // state, e.g. a piece, takes what is buffered and then reads the
        // socket itself.
        if (socket_empty) {
          m_down.protocol->buffer()->move_unused();

          if (m_down.protocol->get_state() == ProtocolRead::IDLE)
            return;

          break;
        }

        // Continue for another fill when we hit the budget, or when an
        // incomplete message still needs more bytes (poll-churn fix).
        if (m_down.protocol->buffer()->remaining() > 0 || m_down.protocol->buffer()->size_end() == target) {
          m_down.protocol->buffer()->move_unused();
          break;
        } else {
          m_down.protocol->buffer()->move_unused();
          return;
        }
      }

      case ProtocolRead::READ_PIECE:
        if (type != download::Download::CONNECTION_LEECH)
          return;

        if (!request_list()->is_downloading())
          throw internal_error("ProtocolRead::READ_PIECE state but RequestList is not downloading.");

        if (!m_request_list.transfer()->is_valid() || !m_request_list.transfer()->is_leader()) {
          m_down.protocol->set_state(ProtocolRead::READ_SKIP_PIECE);
          break;
        }

        if (!down_chunk())
          return;

        m_down.protocol->set_state(ProtocolRead::IDLE);
        down_chunk_finished();
        break;

      case ProtocolRead::READ_SKIP_PIECE:
        if (type != download::Download::CONNECTION_LEECH)
          return;

        if (request_list()->transfer()->is_leader()) {
          m_down.protocol->set_state(ProtocolRead::READ_PIECE);
          break;
        }

        if (!down_chunk_skip())
          return;

        m_down.protocol->set_state(ProtocolRead::IDLE);
        down_chunk_finished();
        break;

      case ProtocolRead::READ_EXTENSION:
        if (!down_extension())
          return;

        if (m_extensions->has_pending_message())
          write_insert_poll_safe();

        m_down.protocol->set_state(ProtocolRead::IDLE);
        break;

      default:
        throw internal_error("PeerConnection::event_read() wrong state.");
      }

      // Figure out how to get rid of the shouldLoop boolean.
    } while (true);

  // Exception handlers:

  } catch (const close_connection&) {
    // The peer closed the connection (or reset it): its address can be dialled again.
    m_download->connection_list()->erase(this, ConnectionList::disconnect_available);

  } catch (const blocked_connection&) {
    m_download->connection_list()->erase(this, 0);

  } catch (const connection_error& e) {
    LT_LOG_NETWORK_ERRORS("network read error: %s : %s", sa_pretty_str(m_peerInfo->socket_address()).c_str(), e.what());
    m_download->connection_list()->erase(this, ConnectionList::disconnect_available);

  } catch (const network_error& e) {
    LT_LOG_NETWORK_ERRORS("network read error: %s : %s", sa_pretty_str(m_peerInfo->socket_address()).c_str(), e.what());
    m_download->connection_list()->erase(this, 0);

  } catch (const storage_error& e) {
    LT_LOG_STORAGE_ERRORS("storage read error: %s", e.what());
    m_download->connection_list()->erase(this, 0);

  } catch (const base_error& e) {
    std::stringstream s;
    s << "Connection read fd(" << file_descriptor() << ',' << m_down.protocol->get_state() << ',' << m_down.protocol->last_command() << ") \"" << e.what() << '"';
    s << " '" << utils::uri_escape_html(reinterpret_cast<char*>(m_down.protocol->buffer()->begin()), reinterpret_cast<char*>(m_down.protocol->buffer()->position())) << "'";

    throw internal_error(s.str());
  }
}

template<download::Download::ConnectionType type>
void
PeerConnection<type>::request_pieces_if_pending() {
  if (!m_down.has_pending_request())
    return;

  if (should_request_allowed_fast()) {
    m_down.clear_pending_request();
    m_down.set_pending_request(try_request_pieces());
    return;
  }

  if (!should_request())
    return;

  m_down.clear_pending_request();
  bool requested = try_request_pieces();
  m_down.set_pending_request(requested);

  if (!requested && !request_list()->is_interested_in_active()) {
    m_download->choke_group()->down_queue()->set_not_queued(this, &m_down.choke);
    m_down.clear_interest_withheld();
    m_down.mark_not_interested_and_schedule();
  }
}

template<download::Download::ConnectionType type>
inline void
PeerConnection<type>::fill_write_buffer() {
  auto old_end = m_up.protocol->buffer()->end();

  write_messages();

  if (!send_pending_extension() && should_write_piece())
    write_prepare_piece();

  if (is_encrypted())
    m_encryption.encrypt(old_end, m_up.protocol->buffer()->end() - old_end);
}

template<download::Download::ConnectionType type>
void
PeerConnection<type>::write_messages() {
  // No need to use delayed choke ever.
  //
  // An unchoke waits for the rejects of the requests before it, else the peer could take one of them
  // for the answer to a request it makes after the unchoke.
  if (m_up.has_pending_choke() && m_up.protocol->can_write_choke() &&
      (m_up.is_choked() || !has_unwritten_rejects())) {
    m_up.clear_pending_choke();
    m_up.protocol->write_choke(m_up.is_choked());

    if (m_up.is_choked()) {
      // The writer still needs quota for a block that it has started, it sends the choke after that.
      if (m_writer != nullptr) {
        m_writer->withdraw_blocks();
        insert_write();

      } else {
        m_up.protocol->throttle()->erase(m_peer_chunks.upload_throttle());
      }

      m_upload_reader.clear();
      up_chunk_release();

      reject_upload_queue();

      if (m_encrypt_buffer != nullptr) {
        if (m_encrypt_buffer->remaining())
          throw internal_error("Deleting encryptBuffer with encrypted data remaining.");

        m_encrypt_buffer = nullptr;
      }

    } else {
      m_up.protocol->throttle()->insert(m_peer_chunks.upload_throttle());
    }
  }

  if (type == download::Download::CONNECTION_LEECH) {
    // Send the interested state before any requests as some clients,
    // e.g. BitTornado 0.7.14 and uTorrent 0.3.0, disconnect if a
    // request has been received while uninterested. The problem arises
    // as they send unchoke before receiving interested.
    if (m_down.has_pending_interest() && m_up.protocol->can_write_interested()) {
      m_up.protocol->write_interested(m_down.is_interested());
      m_down.clear_pending_interest();
    }

    request_pieces_if_pending();

    if (m_down.has_pending_interest() && m_up.protocol->can_write_interested()) {
      m_up.protocol->write_interested(m_down.is_interested());
      m_down.clear_pending_interest();
    }

    auto* haveQueue = m_download->have_queue();

    if (!haveQueue->empty() &&
        m_peer_chunks.have_timer() <= haveQueue->front().first &&
        m_up.protocol->can_write_have()) {

      auto last = std::find_if(haveQueue->begin(), haveQueue->end(), [this](auto v) {
        return m_peer_chunks.have_timer() > v.first;
      });

      do {
        m_up.protocol->write_have((--last)->second);
      } while (last != haveQueue->begin() && m_up.protocol->can_write_have());

      m_peer_chunks.set_have_timer(last->first + 1us);
    }

    while (!m_peer_chunks.cancel_queue()->empty() && m_up.protocol->can_write_cancel())
      m_up.protocol->write_cancel(m_peer_chunks.cancel_queue()->pop_front());
  }

  write_rejected_requests();

  if (type == download::Download::CONNECTION_INITIAL_SEED) {
    if (m_up.protocol->can_write_have())
      offer_chunk();
  }
}

template<download::Download::ConnectionType type>
bool
PeerConnection<type>::should_write_piece() {
  if (m_up.is_choked() || m_peer_chunks.upload_queue()->empty() || !m_up.protocol->can_write_piece())
    return false;

  if (type == download::Download::CONNECTION_INITIAL_SEED && !should_upload())
    return false;

  if (m_writer != nullptr) {
    if (!m_upload_reader.can_hand_over_next_block(*m_peer_chunks.upload_queue()))
      return false;

  } else if (!m_upload_reader.is_next_block_ready(*m_peer_chunks.upload_queue())) {
    return false;
  }

  if (type == download::Download::CONNECTION_INITIAL_SEED && m_writer == nullptr)
    adjust_offered_chunk(m_peer_chunks.upload_queue()->front());

  return true;
}

template<download::Download::ConnectionType type>
void
PeerConnection<type>::feed_writer() {
  auto report = take_writer_report();

  if (type == download::Download::CONNECTION_INITIAL_SEED) {
    for (const auto& block : report.returned_blocks) {
      if (block.is_sent())
        adjust_offered_chunk(block.piece);
    }
  }

  release_writer_blocks(report.returned_blocks);

  if (report.has_failed)
    throw_stream_error(report.error);

  reject_unsent_blocks(report.returned_blocks);

  PeerWriter::Input input;

  try {
    add_writer_input(input, report);

  } catch (...) {
    release_writer_blocks(input.blocks);
    throw;
  }

  if (!input.empty() && m_writer->add_input(std::move(input)))
    ThreadNet::thread_net()->peer_write_pool()->wake_event(m_writer);
}

template<download::Download::ConnectionType type>
void
PeerConnection<type>::add_writer_input(PeerWriter::Input& input, const PeerWriter::Report& report) {
  // A keepalive is written to the buffer directly.
  move_messages_to_writer(input);

  // A choke does not wait for the messages before it to be sent, as blocks might follow those.
  while (m_up.has_pending_choke() || report.queued_message_bytes + input.messages.size() < max_message_bytes_ahead) {
    write_messages();

    bool has_extension = send_pending_extension();

    if (m_up.protocol->buffer()->remaining() == 0)
      break;

    move_messages_to_writer(input);

    if (has_extension)
      move_extension_to_writer(input);
  }

  uint32_t block_bytes     = report.queued_block_bytes;
  uint32_t max_block_bytes = max_block_bytes_ahead;

  // What is sent and offered next is decided block by block, after the messages were written.
  if (type == download::Download::CONNECTION_INITIAL_SEED)
    max_block_bytes = report.queued_message_bytes < max_message_bytes_ahead ? 1 : 0;

  if (m_up.is_choked() && block_bytes == 0)
    m_up.protocol->throttle()->erase(m_peer_chunks.upload_throttle());

  // The unchoke goes first.
  while (block_bytes < max_block_bytes && !m_up.has_pending_choke() && should_write_piece()) {
    write_prepare_piece();
    move_piece_to_writer(input);

    block_bytes += m_up.piece.length();
  }

  input.quota = take_writer_quota(report, block_bytes);
}

template<download::Download::ConnectionType type>
void
PeerConnection<type>::event_write() {
  try {

    if (m_writer != nullptr) {
      feed_writer();
      return;
    }

    do {

      switch (m_up.protocol->get_state()) {
      case ProtocolWrite::IDLE:

        if (should_create_writer()) {
          create_writer();

          if (m_writer != nullptr)
            return;
        }

        fill_write_buffer();

        if (m_up.protocol->buffer()->remaining() == 0) {
          this_thread::poll()->remove_write(this);
          return;
        }

        m_up.protocol->set_state(ProtocolWrite::MSG);

	[[fallthrough]];
      case ProtocolWrite::MSG:
        if (!m_up.protocol->buffer()->consume(m_up.protocol->throttle()->node_used_unthrottled(write_stream_throws(m_up.protocol->buffer()->position(), m_up.protocol->buffer()->remaining()))))
          return;

        m_up.protocol->buffer()->reset();

        if (m_up.protocol->last_command() == ProtocolBase::PIECE) {
          // We're uploading a piece.
          load_up_chunk();
          m_up.protocol->set_state(ProtocolWrite::WRITE_PIECE);

          // fall through to WRITE_PIECE case below

        } else if (m_up.protocol->last_command() == ProtocolBase::EXTENSION_PROTOCOL) {
          m_up.protocol->set_state(ProtocolWrite::WRITE_EXTENSION);
          break;

        } else {
          // Break or loop? Might do an ifelse based on size of the
          // write buffer. Also the write buffer is relatively large.
          m_up.protocol->set_state(ProtocolWrite::IDLE);
          break;
        }

	[[fallthrough]];
      case ProtocolWrite::WRITE_PIECE:
        if (!up_chunk())
          return;

        m_up.protocol->set_state(ProtocolWrite::IDLE);
        break;

      case ProtocolWrite::WRITE_EXTENSION:
        if (!up_extension())
          return;

        m_up.protocol->set_state(ProtocolWrite::IDLE);
        break;

      default:
        throw internal_error("PeerConnection::event_write() wrong state.");
      }

    } while (true);

  } catch (const close_connection&) {
    // The peer closed the connection (or reset it): its address can be dialled again.
    m_download->connection_list()->erase(this, ConnectionList::disconnect_available);

  } catch (const blocked_connection&) {
    m_download->connection_list()->erase(this, 0);

  } catch (const connection_error& e) {
    LT_LOG_NETWORK_ERRORS("network write error: %s : %s", sa_pretty_str(m_peerInfo->socket_address()).c_str(), e.what());
    m_download->connection_list()->erase(this, ConnectionList::disconnect_available);

  } catch (const network_error& e) {
    LT_LOG_NETWORK_ERRORS("network write error: %s : %s", sa_pretty_str(m_peerInfo->socket_address()).c_str(), e.what());
    m_download->connection_list()->erase(this, 0);

  } catch (const storage_error& e) {
    LT_LOG_STORAGE_ERRORS("write error: %s", e.what());
    m_download->connection_list()->erase(this, 0);

  } catch (const base_error& e) {
    std::stringstream s;
    s << "Connection write fd(" << file_descriptor() << ',' << m_up.protocol->get_state() << ',' << m_up.protocol->last_command() << ") \"" << e.what() << '"';

    throw internal_error(s.str());
  }
}

template<download::Download::ConnectionType type>
void
PeerConnection<type>::read_have_chunk(uint32_t index) {
  if (index >= m_peer_chunks.bitfield()->size_bits())
    throw communication_error("Peer sent HAVE message with out-of-range index.");

  if (m_peer_chunks.bitfield()->get(index))
    return;

  m_download->chunk_statistics()->received_have_chunk(&m_peer_chunks, index, m_download->file_list()->chunk_size());

  if (type == download::Download::CONNECTION_INITIAL_SEED)
    m_download->initial_seeding()->chunk_seen(index, this);

  // Disconnect seeds when we are seeding (but not for initial seeding
  // so that we keep accurate chunk statistics until that is done).
  if (m_peer_chunks.bitfield()->is_all_set()) {
    if (type == download::Download::CONNECTION_SEED ||
        (type != download::Download::CONNECTION_INITIAL_SEED && m_download->file_list()->is_done()))
      throw close_connection();

    m_download->choke_group()->up_queue()->set_not_queued(this, &m_up.choke);
  }

  if (type != download::Download::CONNECTION_LEECH || m_download->file_list()->is_done())
    return;

  if (m_down.is_interested() && m_down.has_pending_request())
    return;

  if (!m_download->chunk_selector()->received_have_chunk(&m_peer_chunks, index))
    return;

  if (m_down.is_uninterested()) {
    m_down.mark_interested_and_schedule_if_changed();

    // Keep an unchoked peer in the choke manager queue.
    if (m_down.is_unchoked())
      m_download->choke_group()->down_queue()->set_queued(this, &m_down.choke);
  }

  m_down.schedule_request();
  write_insert_poll_safe();
}

template<>
void
PeerConnection<download::Download::CONNECTION_INITIAL_SEED>::offer_chunk() {
  // If bytes left to send in this chunk minus bytes about to be sent is zero,
  // assume the peer will have got the chunk completely. In that case we may
  // get another one to offer if not enough other peers are interested even
  // if the peer would otherwise still be blocked.
  uint32_t bytesLeft = m_data.bytesLeft;

  if (!m_peer_chunks.upload_queue()->empty() && m_peer_chunks.upload_queue()->front().index() == m_data.lastIndex)
    bytesLeft -= m_peer_chunks.upload_queue()->front().length();

  uint32_t index = m_download->initial_seeding()->chunk_offer(this, bytesLeft == 0 ? m_data.lastIndex : InitialSeeding::no_offer);

  if (index == InitialSeeding::no_offer || index == m_data.lastIndex)
    return;

  m_up.protocol->write_have(index);
  m_data.lastIndex = index;
  m_data.bytesLeft = m_download->file_list()->chunk_index_size(index);
}

template<>
bool
PeerConnection<download::Download::CONNECTION_INITIAL_SEED>::should_upload() {
  // For initial seeding, check if chunk is well seeded now, and if so
  // remove it from the queue to better use our bandwidth on rare chunks.
  while (!m_peer_chunks.upload_queue()->empty() &&
         !m_download->initial_seeding()->should_upload(m_peer_chunks.upload_queue()->front().index()))
    reject_request(m_peer_chunks.upload_queue()->pop_front());

  // If queue ends up empty, choke peer to let it know that it
  // shouldn't wait for the cancelled pieces to be sent.
  if (m_peer_chunks.upload_queue()->empty()) {
    m_download->choke_group()->up_queue()->set_not_queued(this, &m_up.choke);
    m_download->choke_group()->up_queue()->set_queued(this, &m_up.choke);

    // These can be all there is to write in this turn.
    write_rejected_requests();
  }

  return !m_peer_chunks.upload_queue()->empty();
}

template<>
void
PeerConnection<download::Download::CONNECTION_INITIAL_SEED>::adjust_offered_chunk(const Piece& piece) {
  // If we're sending the chunk we last offered, adjust bytes left in it.
  if (piece.index() != m_data.lastIndex)
    return;

  m_data.bytesLeft -= piece.length();

  if (!m_data.bytesLeft)
    m_data.lastIndex = InitialSeeding::no_offer;
}

// Explicit instantiation of the member functions and vtable.
template class PeerConnection<download::Download::CONNECTION_LEECH>;
template class PeerConnection<download::Download::CONNECTION_SEED>;
template class PeerConnection<download::Download::CONNECTION_INITIAL_SEED>;

} // namespace torrent
