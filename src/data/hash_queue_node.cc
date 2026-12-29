#include "config.h"

#include "hash_queue_node.h"

#include "hash_chunk.h"

namespace torrent {

uint32_t
HashQueueNode::get_index() const {
  return m_chunk->chunk()->index();
}

void
HashQueueNode::clear() {
  delete m_chunk;
  m_chunk = NULL;
}

uint32_t
HashQueueNode::call_willneed() {
  if (!m_willneed) {
    m_willneed = true;
    m_chunk->advise_willneed(m_chunk->remaining());
  }

  return m_chunk->remaining();
}

} // namespace torrent
