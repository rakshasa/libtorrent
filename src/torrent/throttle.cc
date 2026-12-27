#include "config.h"

#include "throttle.h"

#include <algorithm>
#include <climits>

#include "torrent/exceptions.h"
#include "net/throttle_internal.h"
#include "net/throttle_list.h"

namespace torrent {

// Plans:
//
// Make ThrottleList do a callback when it needs more? This would
// allow us to remove us from the task scheduler when we're full. Also
// this would let us be abit more flexible with the interval.

Throttle*
Throttle::create_throttle() {
  auto throttle = new ThrottleInternal(ThrottleInternal::flag_root);

  throttle->m_maxRate = 0;
  throttle->m_throttleList = new ThrottleList();

  return throttle;
}

void
Throttle::destroy_throttle(Throttle* throttle) {
  delete throttle->m_ptr()->m_throttleList;
  delete throttle->m_ptr();
}

Throttle*
Throttle::create_slave() {
  return m_ptr()->create_slave();
}

bool
Throttle::is_throttled() const {
  return m_maxRate != 0 && m_maxRate < UINT_MAX;
}

void
Throttle::set_max_rate(uint64_t v) {
  if (v == m_maxRate)
    return;

  if (v > (UINT_MAX - 1))
    throw input_error("Throttle rate must be between 0 and 4294967295.");

  uint64_t oldRate = m_maxRate;
  m_maxRate = v;

  m_throttleList->set_min_chunk_size(calculate_min_chunk_size());
  m_throttleList->set_max_chunk_size(calculate_max_chunk_size());

  if (!m_ptr()->is_root())
    return;

  if (oldRate == 0)
    m_ptr()->enable();
  else if (m_maxRate == 0)
    m_ptr()->disable();
}

const Rate*
Throttle::rate() const {
  return m_throttleList->rate_slow();
}

uint32_t
Throttle::calculate_min_chunk_size() const {
  // Just for each modification, make this into a function, rather
  // than if-else chain.
  if (m_maxRate <= (8 << 10))
    return (1 << 9);

  else if (m_maxRate <= (32 << 10))
    return (2 << 9);

  else if (m_maxRate <= (64 << 10))
    return (3 << 9);

  else if (m_maxRate <= (128 << 10))
    return (4 << 9);

  else if (m_maxRate <= (512 << 10))
    return (8 << 9);

  else if (m_maxRate <= (2048 << 10))
    return (16 << 9);

  else
    return (32 << 9);
}

uint32_t
Throttle::calculate_max_chunk_size() const {
  // Make this return a lower value for very low throttle settings.
  return calculate_min_chunk_size() * 4;
}

// The time until the next share of the quota, in microseconds: long enough for two of the smallest chunks.
//
// Follows the limit, not the measured rate: that one is zero after a quiet time, and the first upload would then get a
// whole second of quota in one burst.
uint32_t
Throttle::calculate_interval() const {
  uint64_t share    = m_throttleList->max_chunk_size() / 2;
  uint64_t interval = share * 1000000 / std::max<uint64_t>(m_maxRate, 1);

  return std::clamp<uint64_t>(interval, shortest_interval, longest_interval);
}

} // namespace torrent
