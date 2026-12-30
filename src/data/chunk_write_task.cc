#include "config.h"

#include "data/chunk_write_task.h"

#include <cerrno>
#include <unistd.h>

#include "data/chunk_write_queue.h"

namespace torrent {

ChunkWriteFile::ChunkWriteFile(int fd)
  : m_fd(fd) {
}

ChunkWriteFile::~ChunkWriteFile() {
  ::close(m_fd);
}

ChunkWriteTask::ChunkWriteTask(ChunkWriteQueue* queue, const ChunkListNode* node, part_list parts, data_ptr data, uint32_t length)
  : m_queue(queue),
    m_node(node),
    m_length(length),
    m_parts(std::move(parts)),
    m_data(std::move(data)) {
}

void
ChunkWriteTask::cancel_and_wait() {
  auto lock = std::scoped_lock(m_mutex);

  m_parts.clear();
}

void
ChunkWriteTask::run_task() {
  auto lock = std::scoped_lock(m_mutex);

  m_error = write_parts();
  m_data.reset();
}

void
ChunkWriteTask::event_finished() {
  m_queue->receive_written(this);
}

int
ChunkWriteTask::write_parts() const {
  for (const auto& part : m_parts) {
    uint32_t written{};

    while (written != part.length) {
      auto result = ::pwrite(part.file->file_descriptor(),
                             m_data.get() + part.data_offset + written,
                             part.length - written,
                             part.file_offset + written);

      if (result == -1 && errno == EINTR)
        continue;

      if (result == -1)
        return errno;

      if (result == 0)
        return ENOSPC;

      written += result;
    }
  }

  return 0;
}

} // namespace torrent
