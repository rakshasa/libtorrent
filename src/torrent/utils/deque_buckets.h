#ifndef LIBTORRENT_TORRENT_UTILS_DEQUE_BUCKETS_H
#define LIBTORRENT_TORRENT_UTILS_DEQUE_BUCKETS_H

#include <array>
#include <cassert>
#include <deque>
#include <limits>
#include <utility>

namespace torrent::utils {

template <typename T, unsigned int Size>
class deque_buckets {
public:
  static_assert(Size > 0 && Size <= std::numeric_limits<unsigned int>::digits);

  using deque_type      = std::deque<T>;
  using iterator       = typename deque_type::iterator;
  using const_iterator = typename deque_type::const_iterator;

  bool                empty(unsigned int index) const;
  bool                empty() const;
  unsigned int        size(unsigned int index) const;
  unsigned int        next_index() const;

  iterator            begin(unsigned int index);
  iterator            end(unsigned int index);
  const_iterator      begin(unsigned int index) const;
  const_iterator      end(unsigned int index) const;

  T&                  front(unsigned int index);
  const T&            front(unsigned int index) const;
  T&                  back(unsigned int index);
  const T&            back(unsigned int index) const;

  void                push_back(unsigned int index, const T& value);
  void                push_back(unsigned int index, T&& value);
  void                push_front(unsigned int index, const T& value);
  void                push_front(unsigned int index, T&& value);

  template <typename... Args>
  T&                  emplace_back(unsigned int index, Args&&... args);

  template <typename... Args>
  T&                  emplace_front(unsigned int index, Args&&... args);

  template <typename... Args>
  iterator            emplace(unsigned int index, const_iterator pos, Args&&... args);

  iterator            insert(unsigned int index, const_iterator pos, const T& value);
  iterator            insert(unsigned int index, const_iterator pos, T&& value);
  void                pop_front(unsigned int index);
  void                pop_front();
  void                pop_back(unsigned int index);
  iterator            erase(unsigned int index, const_iterator pos);
  iterator            erase(unsigned int index, const_iterator first, const_iterator last);
  void                clear(unsigned int index);
  void                clear();

private:
  std::array<deque_type, Size> m_deques;
  unsigned int m_counter{};
};

template <typename T, unsigned int Size>
inline bool
deque_buckets<T, Size>::empty(unsigned int index) const {
  return m_deques[index].empty();
}

template <typename T, unsigned int Size>
inline bool
deque_buckets<T, Size>::empty() const {
  for (const auto& deque : m_deques)
    if (!deque.empty())
      return false;

  return true;
}

template <typename T, unsigned int Size>
inline unsigned int
deque_buckets<T, Size>::size(unsigned int index) const {
  return m_deques[index].size();
}

template <typename T, unsigned int Size>
inline unsigned int
deque_buckets<T, Size>::next_index() const {
  assert(!empty());

  if constexpr (Size == 1) {
    return 0;
  } else {
    auto sequence = m_counter + 1;
    unsigned int index = 0;

    while (index + 1 < Size && (sequence & 1) == 0) {
      sequence >>= 1;
      ++index;
    }

    if (!empty(index))
      return index;

    for (index = 0; index < Size; ++index)
      if (!empty(index))
        return index;

    return Size;
  }
}

template <typename T, unsigned int Size>
inline typename deque_buckets<T, Size>::iterator
deque_buckets<T, Size>::begin(unsigned int index) {
  return m_deques[index].begin();
}

template <typename T, unsigned int Size>
inline typename deque_buckets<T, Size>::iterator
deque_buckets<T, Size>::end(unsigned int index) {
  return m_deques[index].end();
}

template <typename T, unsigned int Size>
inline typename deque_buckets<T, Size>::const_iterator
deque_buckets<T, Size>::begin(unsigned int index) const {
  return m_deques[index].begin();
}

template <typename T, unsigned int Size>
inline typename deque_buckets<T, Size>::const_iterator
deque_buckets<T, Size>::end(unsigned int index) const {
  return m_deques[index].end();
}

template <typename T, unsigned int Size>
inline T&
deque_buckets<T, Size>::front(unsigned int index) {
  return m_deques[index].front();
}

template <typename T, unsigned int Size>
inline const T&
deque_buckets<T, Size>::front(unsigned int index) const {
  return m_deques[index].front();
}

template <typename T, unsigned int Size>
inline T&
deque_buckets<T, Size>::back(unsigned int index) {
  return m_deques[index].back();
}

template <typename T, unsigned int Size>
inline const T&
deque_buckets<T, Size>::back(unsigned int index) const {
  return m_deques[index].back();
}

template <typename T, unsigned int Size>
inline void
deque_buckets<T, Size>::push_back(unsigned int index, const T& value) {
  m_deques[index].push_back(value);
}

template <typename T, unsigned int Size>
inline void
deque_buckets<T, Size>::push_back(unsigned int index, T&& value) {
  m_deques[index].push_back(std::move(value));
}

template <typename T, unsigned int Size>
inline void
deque_buckets<T, Size>::push_front(unsigned int index, const T& value) {
  m_deques[index].push_front(value);
}

template <typename T, unsigned int Size>
inline void
deque_buckets<T, Size>::push_front(unsigned int index, T&& value) {
  m_deques[index].push_front(std::move(value));
}

template <typename T, unsigned int Size>
template <typename... Args>
inline T&
deque_buckets<T, Size>::emplace_back(unsigned int index, Args&&... args) {
  return m_deques[index].emplace_back(std::forward<Args>(args)...);
}

template <typename T, unsigned int Size>
template <typename... Args>
inline T&
deque_buckets<T, Size>::emplace_front(unsigned int index, Args&&... args) {
  return m_deques[index].emplace_front(std::forward<Args>(args)...);
}

template <typename T, unsigned int Size>
template <typename... Args>
inline typename deque_buckets<T, Size>::iterator
deque_buckets<T, Size>::emplace(unsigned int index, const_iterator pos, Args&&... args) {
  return m_deques[index].emplace(pos, std::forward<Args>(args)...);
}

template <typename T, unsigned int Size>
inline typename deque_buckets<T, Size>::iterator
deque_buckets<T, Size>::insert(unsigned int index, const_iterator pos, const T& value) {
  return m_deques[index].insert(pos, value);
}

template <typename T, unsigned int Size>
inline typename deque_buckets<T, Size>::iterator
deque_buckets<T, Size>::insert(unsigned int index, const_iterator pos, T&& value) {
  return m_deques[index].insert(pos, std::move(value));
}

template <typename T, unsigned int Size>
inline void
deque_buckets<T, Size>::pop_front(unsigned int index) {
  m_deques[index].pop_front();
  if constexpr (Size > 1)
    ++m_counter;
}

template <typename T, unsigned int Size>
inline void
deque_buckets<T, Size>::pop_front() {
  pop_front(next_index());
}

template <typename T, unsigned int Size>
inline void
deque_buckets<T, Size>::pop_back(unsigned int index) {
  m_deques[index].pop_back();
}

template <typename T, unsigned int Size>
inline typename deque_buckets<T, Size>::iterator
deque_buckets<T, Size>::erase(unsigned int index, const_iterator pos) {
  return m_deques[index].erase(pos);
}

template <typename T, unsigned int Size>
inline typename deque_buckets<T, Size>::iterator
deque_buckets<T, Size>::erase(unsigned int index, const_iterator first, const_iterator last) {
  return m_deques[index].erase(first, last);
}

template <typename T, unsigned int Size>
inline void
deque_buckets<T, Size>::clear(unsigned int index) {
  m_deques[index].clear();
}

template <typename T, unsigned int Size>
inline void
deque_buckets<T, Size>::clear() {
  for (auto& deque : m_deques)
    deque.clear();

  if constexpr (Size > 1)
    m_counter = 0;
}

} // namespace torrent::utils

#endif
