#ifndef LIBTORRENT_TORRENT_THROTTLE_H
#define LIBTORRENT_TORRENT_THROTTLE_H

#include <torrent/common.h>

namespace torrent {

class ThrottleList;
class ThrottleInternal;

class LIBTORRENT_EXPORT Throttle {
public:
  static Throttle*    create_throttle();
  static void         destroy_throttle(Throttle* throttle);

  Throttle*           create_slave();

  bool                is_throttled() const;

  // 0 == UNLIMITED.
  uint64_t            max_rate() const { return m_maxRate; }
  void                set_max_rate(uint64_t v);

  const Rate*         rate() const;

  ThrottleList*       throttle_list()  { return m_throttleList; }

protected:
  Throttle()  = default;
  ~Throttle() = default;

  ThrottleInternal*       m_ptr()       { return reinterpret_cast<ThrottleInternal*>(this); }
  const ThrottleInternal* c_ptr() const { return reinterpret_cast<const ThrottleInternal*>(this); }

  uint32_t            calculate_min_chunk_size() const LIBTORRENT_NO_EXPORT;
  uint32_t            calculate_max_chunk_size() const LIBTORRENT_NO_EXPORT;
  uint32_t            calculate_interval() const LIBTORRENT_NO_EXPORT;

  // In microseconds. A share leaves at once and waits in the router's queue: a tenth of a second's worth on a line that is
  // a little faster than the limit is a wait of 80 ms, 20 ms' worth one of 16 ms.
  static constexpr uint32_t shortest_interval = 20'000;
  static constexpr uint32_t longest_interval  = 1'000'000;

  uint64_t            m_maxRate;

  ThrottleList*       m_throttleList;
};

} // namespace torrent

#endif
