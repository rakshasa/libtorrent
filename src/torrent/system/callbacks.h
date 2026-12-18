#ifndef LIBTORRENT_TORRENT_SYSTEM_CALLBACKS_H
#define LIBTORRENT_TORRENT_SYSTEM_CALLBACKS_H

#include <atomic>
#include <functional>
#include <initializer_list>
#include <memory>
#include <torrent/system/common.h>

namespace torrent {

namespace system {

// Only two threads can share a callback id and safely use cancel_callback_and_wait().
// using callback_id = std::shared_ptr<std::atomic<uint32_t>>;

inline callback_id  make_callback_id() { return std::make_shared<std::atomic<uint32_t>>(0); }

void                cancel_callback_and_wait(callback_id& id, Thread* thread1, Thread* thread2) LIBTORRENT_EXPORT;

} // namespace system

namespace main_thread {

void                callback(std::function<void ()>&& fn) LIBTORRENT_EXPORT;
void                callback(system::callback_id& id, std::function<void ()>&& fn) LIBTORRENT_EXPORT;
// Keep the first ensured callback for an ID until it starts or is cancelled.
void                ensure_callback(system::callback_id& id, std::function<void ()>&& fn) LIBTORRENT_EXPORT;
void                callback_interrupt(std::function<void ()>&& fn) LIBTORRENT_EXPORT;
void                callback_interrupt(system::callback_id& id, std::function<void ()>&& fn) LIBTORRENT_EXPORT;

void                replace_callback(system::callback_id& id, std::function<void ()>&& fn) LIBTORRENT_EXPORT;
void                replace_callback_interrupt(system::callback_id& id, std::function<void ()>&& fn) LIBTORRENT_EXPORT;
void                cancel_callback(system::callback_id& id) LIBTORRENT_EXPORT;
void                cancel_callbacks(std::initializer_list<std::reference_wrapper<system::callback_id>> ids) LIBTORRENT_EXPORT;
void                cancel_callback_and_wait(system::callback_id& id) LIBTORRENT_EXPORT;

} // namespace main_thread

namespace disk_thread {

void                callback(std::function<void ()>&& fn) LIBTORRENT_EXPORT;
void                callback(system::callback_id& id, std::function<void ()>&& fn) LIBTORRENT_EXPORT;
void                ensure_callback(system::callback_id& id, std::function<void ()>&& fn) LIBTORRENT_EXPORT;
void                callback_interrupt(std::function<void ()>&& fn) LIBTORRENT_EXPORT;
void                callback_interrupt(system::callback_id& id, std::function<void ()>&& fn) LIBTORRENT_EXPORT;

void                replace_callback(system::callback_id& id, std::function<void ()>&& fn) LIBTORRENT_EXPORT;
void                replace_callback_interrupt(system::callback_id& id, std::function<void ()>&& fn) LIBTORRENT_EXPORT;
void                cancel_callback(system::callback_id& id) LIBTORRENT_EXPORT;
void                cancel_callbacks(std::initializer_list<std::reference_wrapper<system::callback_id>> ids) LIBTORRENT_EXPORT;
void                cancel_callback_and_wait(system::callback_id& id) LIBTORRENT_EXPORT;

} // namespace disk_thread

namespace net_thread {

void                callback(std::function<void ()>&& fn) LIBTORRENT_EXPORT;
void                callback(system::callback_id& id, std::function<void ()>&& fn) LIBTORRENT_EXPORT;
void                ensure_callback(system::callback_id& id, std::function<void ()>&& fn) LIBTORRENT_EXPORT;
void                callback_interrupt(std::function<void ()>&& fn) LIBTORRENT_EXPORT;
void                callback_interrupt(system::callback_id& id, std::function<void ()>&& fn) LIBTORRENT_EXPORT;

void                replace_callback(system::callback_id& id, std::function<void ()>&& fn) LIBTORRENT_EXPORT;
void                replace_callback_interrupt(system::callback_id& id, std::function<void ()>&& fn) LIBTORRENT_EXPORT;
void                cancel_callback(system::callback_id& id) LIBTORRENT_EXPORT;
void                cancel_callbacks(std::initializer_list<std::reference_wrapper<system::callback_id>> ids) LIBTORRENT_EXPORT;
void                cancel_callback_and_wait(system::callback_id& id) LIBTORRENT_EXPORT;

} // namespace tracker_thread

namespace tracker_thread {

void                callback(std::function<void ()>&& fn) LIBTORRENT_EXPORT;
void                callback(system::callback_id& id, std::function<void ()>&& fn) LIBTORRENT_EXPORT;
void                ensure_callback(system::callback_id& id, std::function<void ()>&& fn) LIBTORRENT_EXPORT;

void                replace_callback(system::callback_id& id, std::function<void ()>&& fn) LIBTORRENT_EXPORT;
void                cancel_callback(system::callback_id& id) LIBTORRENT_EXPORT;
void                cancel_callbacks(std::initializer_list<std::reference_wrapper<system::callback_id>> ids) LIBTORRENT_EXPORT;
void                cancel_callback_and_wait(system::callback_id& id) LIBTORRENT_EXPORT;

} // namespace tracker_thread

} // namespace torrent

#endif
