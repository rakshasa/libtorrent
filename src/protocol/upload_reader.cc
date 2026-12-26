#include "config.h"

#include "protocol/upload_reader.h"

#include <algorithm>

#include "data/chunk_list.h"
#include "torrent/exceptions.h"
#include "torrent/runtime/memory_manager.h"
#include "torrent/system/thread.h"

namespace torrent {

// The peer may have sent any offset and length, so don't add them up before they are checked. A block
// that is in a read is a valid one.
bool
UploadReader::Read::contains(const Piece& block) const {
  return
    block.index() == chunk.index() &&
    block.offset() >= first &&
    block.offset() < last &&
    block.length() != 0 &&
    block.length() <= last - block.offset();
}

bool
UploadReader::Read::can_append(const Piece& block) const {
  return
    !is_submitted() &&
    block.index() == chunk.index() &&
    block.offset() == last &&
    block.offset() + block.length() - first <= max_read_length;
}

bool
UploadReader::Read::is_submitted() const {
  return time_submitted != 0us;
}

bool
UploadReader::Read::is_finished() const {
  return task == nullptr || task->is_finished();
}

bool
UploadReader::Read::is_needed() const {
  return is_requested || (is_handed_over && !is_finished());
}

bool
UploadReader::Read::is_waited_for() const {
  return is_handed_over && task != nullptr && !task->is_read();
}

UploadReader::~UploadReader() {
  clear();
}

void
UploadReader::initialize(ChunkList* chunk_list, system::ThreadPool* chunk_read_pool) {
  if (!m_reads.empty())
    throw internal_error("UploadReader::initialize(...) called with reads in progress.");

  m_chunk_list      = chunk_list;
  m_chunk_read_pool = chunk_read_pool;
}

bool
UploadReader::is_next_block_ready(const request_queue_type& requested_blocks) {
  auto* read = find_unfinished_read_of_next_block(requested_blocks);

  if (read == nullptr) {
    m_task_waited_for = nullptr;
    return true;
  }

  m_task_waited_for = read->task;
  return false;
}

bool
UploadReader::can_hand_over_next_block(const request_queue_type& requested_blocks) {
  auto* read = find_unfinished_read_of_next_block(requested_blocks);

  m_task_waited_for = nullptr;

  if (read == nullptr || read->is_handed_over)
    return true;

  auto is_waited_for = [](const auto& read) { return read.is_waited_for(); };

  if (std::count_if(m_reads.begin(), m_reads.end(), is_waited_for) < max_reads_handed_over)
    return true;

  // One of them may have been read since they were counted.
  auto itr = std::find_if(m_reads.begin(), m_reads.end(), is_waited_for);

  if (itr == m_reads.end())
    return true;

  m_task_waited_for = itr->task;
  return false;
}

std::shared_ptr<ChunkReadTask>
UploadReader::hand_over_block(const Piece& block) {
  auto* read = find_read(block);

  if (read == nullptr || read->is_finished())
    return nullptr;

  read->is_handed_over = true;
  return read->task;
}

// Returns null if the block can be sent.
UploadReader::Read*
UploadReader::find_unfinished_read_of_next_block(const request_queue_type& requested_blocks) {
  const auto& next_block = requested_blocks.front();

  // As long as the peer is being sent the first of several reads, the ones after it keep the disk
  // busy and there is no need to go through the queue again.
  if (m_reads.size() < 2 || !m_reads.front().contains(next_block))
    read_ahead(requested_blocks);

  auto* read = find_read(next_block);

  if (read != nullptr && read->is_finished())
    repeat_read_if_dropped(*read, next_block);

  if (read == nullptr || read->is_finished())
    return nullptr;

  return read;
}

void
UploadReader::clear() {
  for (auto& read : m_reads)
    release_read(read);

  m_reads.clear();
  m_task_waited_for = nullptr;
}

UploadReader::Read*
UploadReader::find_read(const Piece& block) {
  auto itr = std::find_if(m_reads.begin(), m_reads.end(), [&block](const auto& read) { return read.contains(block); });

  if (itr == m_reads.end())
    return nullptr;

  return &*itr;
}

void
UploadReader::read_ahead(const request_queue_type& requested_blocks) {
  for (auto& read : m_reads)
    read.is_requested = false;

  uint32_t requested_bytes{};

  for (const auto& block : requested_blocks) {
    if (requested_bytes >= max_requested_bytes_ahead || !add_block(block, requested_bytes == 0))
      break;

    requested_bytes += block.length();
  }

  // Release these last, the new reads are often in the same chunk.
  auto first_unused = std::stable_partition(m_reads.begin(), m_reads.end(), [](const auto& read) { return read.is_needed(); });

  std::for_each(first_unused, m_reads.end(), [this](auto& read) { release_read(read); });
  m_reads.erase(first_unused, m_reads.end());

  for (auto& read : m_reads) {
    if (!read.is_submitted())
      submit_read(read);
  }
}

// Returns false if neither this block nor the ones after it should be read yet.
bool
UploadReader::add_block(const Piece& block, bool is_next_block) {
  if (auto* read = find_read(block); read != nullptr) {
    read->is_requested = true;
    return true;
  }

  if (!m_slot_is_valid_block(block))
    return false;

  auto itr = std::find_if(m_reads.begin(), m_reads.end(), [&block](const auto& read) { return read.can_append(block); });

  if (itr != m_reads.end()) {
    itr->last += block.length();
    return true;
  }

  size_t requested_read_count = std::count_if(m_reads.begin(), m_reads.end(), [](const auto& read) { return read.is_requested; });

  if (requested_read_count >= max_reads_ahead)
    return false;

  if (!is_next_block && !can_map_chunk_ahead(block.index()))
    return false;

  auto chunk = m_chunk_list->get(block.index(), ChunkList::get_not_hashing);

  if (!chunk.is_valid())
    return false;

  m_reads.push_back(Read{chunk, block.offset(), block.offset() + block.length(), nullptr});
  return true;
}

void
UploadReader::submit_read(Read& read) {
  auto* chunk = read.chunk.chunk();

  read.is_handed_over = false;
  read.time_submitted = this_thread::cached_time();
  read.task           = nullptr;

  if (chunk->is_incore(read.first, read.last - read.first))
    return;

  read.last = std::max(read.last, std::min(read.first + m_min_read_length, chunk->chunk_size()));

  auto task = std::make_shared<ChunkReadTask>(chunk, read.first, read.last - read.first, [this]() {
      receive_read_finished();
    });

  if (m_chunk_read_pool->add_task(task))
    read.task = std::move(task);
}

void
UploadReader::repeat_read_if_dropped(Read& read, const Piece& block) {
  if (this_thread::cached_time() - read.time_submitted < max_unchecked_read_age)
    return;

  if (read.chunk.chunk()->is_incore(block.offset(), block.length()))
    return;

  read.first = block.offset();
  submit_read(read);
}

void
UploadReader::release_read(Read& read) {
  if (read.task != nullptr)
    m_chunk_read_pool->cancel_task(read.task);

  m_chunk_list->release(&read.chunk, ChunkList::release_default);
}

// Reading ahead must not use up the memory that downloads need for their chunks.
bool
UploadReader::can_map_chunk_ahead(uint32_t chunk_index) const {
  auto* memory_manager = runtime::memory_manager();

  return
    (*m_chunk_list)[chunk_index].is_valid() ||
    memory_manager->memory_usage() + m_chunk_list->chunk_size() <= memory_manager->max_memory_usage() / 2;
}

void
UploadReader::receive_read_finished() {
  if (m_task_waited_for == nullptr || !m_task_waited_for->is_finished())
    return;

  m_task_waited_for = nullptr;

  // Writing the block may close the connection, which deletes this and the slot.
  auto slot = m_slot_next_block_ready;
  slot();
}

} // namespace torrent
