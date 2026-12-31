#ifndef LIBTORRENT_DATA_CHUNK_WRITE_TASK_H
#define LIBTORRENT_DATA_CHUNK_WRITE_TASK_H

#include <memory>
#include <mutex>
#include <vector>

#include "torrent/system/thread_pool.h"

namespace torrent {

class ChunkListNode;
class ChunkWriteQueue;

// The file manager may close the file at any time, so keep a descriptor of our own.
class ChunkWriteFile {
public:
  explicit ChunkWriteFile(int fd);
  ~ChunkWriteFile();

  int                 file_descriptor() const;

private:
  ChunkWriteFile(const ChunkWriteFile&) = delete;
  ChunkWriteFile& operator=(const ChunkWriteFile&) = delete;

  int                 m_fd;
};

// The part of a block that lies in one file.
struct ChunkWritePart {
  std::shared_ptr<ChunkWriteFile> file;
  uint64_t                        file_offset;
  uint32_t                        data_offset;
  uint32_t                        length;
};

// Writes one block, from memory that belongs to the task.
class ChunkWriteTask : public system::PoolTask {
public:
  using data_ptr  = std::unique_ptr<char[]>;
  using part_list = std::vector<ChunkWritePart>;

  ChunkWriteTask(ChunkWriteQueue* queue, const ChunkListNode* node, part_list parts, data_ptr data, uint32_t length);

  const ChunkListNode* node() const;
  uint32_t             length() const;

  // Only valid once the task is finished.
  int                  error() const;

  // For a task that was never added to the pool.
  data_ptr             take_data();

  // Nothing is written after this returns, and the files are let go.
  void                 cancel_and_wait();

protected:
  void                 run_task() override;
  void                 event_finished() override;

private:
  int                  write_parts() const;

  ChunkWriteQueue*     m_queue;
  const ChunkListNode* m_node;
  const uint32_t       m_length;

  // Held while the block is written.
  std::mutex           m_mutex;

  part_list            m_parts;
  data_ptr             m_data;
  int                  m_error{};
};

inline int                      ChunkWriteFile::file_descriptor() const { return m_fd; }

inline const ChunkListNode*     ChunkWriteTask::node() const            { return m_node; }
inline uint32_t                 ChunkWriteTask::length() const          { return m_length; }
inline int                      ChunkWriteTask::error() const           { return m_error; }
inline ChunkWriteTask::data_ptr ChunkWriteTask::take_data()             { return std::move(m_data); }

} // namespace torrent

#endif // LIBTORRENT_DATA_CHUNK_WRITE_TASK_H
