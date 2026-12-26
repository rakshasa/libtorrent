#ifndef LIBTORRENT_DOWNLOAD_CHUNK_SELECTOR_H
#define LIBTORRENT_DOWNLOAD_CHUNK_SELECTOR_H

#include <cinttypes>

#include "torrent/bitfield.h"
#include "torrent/data/download_data.h"
#include "torrent/ext/ranges.h"
#include "utils/partial_queue.h"

namespace torrent {

// This class is responsible for deciding on which chunk index to
// download next based on the peer's bitfield. It keeps its own
// bitfield which starts out as a copy of Content::bitfield but sets
// chunks that are being downloaded.
//
// When updating Content::bitfield, make sure you update this bitfield
// and unmark any chunks in Delegator.

class ChunkStatistics;
class PeerChunks;

class ChunkSelector {
public:
  struct find_result {
    uint32_t index;
    bool     high;
  };

  static constexpr auto invalid_chunk = ~uint32_t{0};

  ChunkSelector(DownloadData* data) : m_data(data) {}

  bool                empty() const                 { return size() == 0; }
  uint32_t            size() const                  { return m_data->untouched_bitfield()->size_bits(); }

  //  const Bitfield*     bitfield()                    { return m_data->untouched_bitfield(); }

  // priority_ranges*    high_priority()               { return &m_highPriority; }
  // priority_ranges*    normal_priority()             { return &m_normalPriority; }

  // Initialize doesn't update the priority cache, so it is as if it
  // has empty priority ranges.
  void                initialize(ChunkStatistics* cs);
  void                cleanup();

  // Call this once you've modified the bitfield or priorities to
  // update cached information. This must be called once before using
  // find.
  void                update_priorities();

  find_result         find(PeerChunks* pc);

  // The chunk with its priority if it is wanted and not requested yet, else 'invalid_chunk'.
  find_result         find_wanted(uint32_t index) const;

  // The longest range of wanted and untouched chunks in the bitfield, among those of high priority
  // if there are any. An empty range is returned if there are none.
  std::pair<uint32_t, uint32_t> find_longest_gap(const Bitfield& available) const;

  // Call this to set the index as being downloaded, finished etc,
  // thus ignored. Propably should find a better name for this.
  void                using_index(uint32_t index);
  void                not_using_index(uint32_t index);

  // The caller must ensure that the chunk index is valid and has not
  // been set already.
  //
  // The user only needs to call this when it needs to know whetever
  // it should become interested, or if it is in the process of
  // downloading.
  //
  // Returns whetever we're interested in that piece.
  bool                received_have_chunk(PeerChunks* pc, uint32_t index);

private:
  bool                search_linear(const Bitfield* bf, utils::PartialQueue* pq, const DownloadData::priority_ranges* ranges, bool high_priority, uint32_t first, uint32_t last);
  inline bool         search_linear_range(const Bitfield* bf, utils::PartialQueue* pq, bool high_priority, uint32_t first, uint32_t last);
  inline bool         search_linear_byte(utils::PartialQueue* pq, bool high_priority, uint32_t index, Bitfield::value_type wanted);

//   inline uint32_t     search_rarest(const Bitfield* bf, priority_ranges* ranges, uint32_t first, uint32_t last);
//   inline uint32_t     search_rarest_range(const Bitfield* bf, uint32_t first, uint32_t last);
//   inline uint32_t     search_rarest_byte(uint8_t wanted);

  void                advance_position();

  DownloadData*      m_data;

  ChunkStatistics*    m_statistics;

  utils::PartialQueue m_shared_queue;

  uint32_t            m_position;
  int64_t             m_high_selection_balance{};
};

} // namespace torrent

#endif // LIBTORRENT_DOWNLOAD_CHUNK_SELECTOR_H
