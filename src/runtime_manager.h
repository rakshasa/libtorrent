#ifndef LIBTORRENT_RUNTIME_MANAGER_H
#define LIBTORRENT_RUNTIME_MANAGER_H

#include <cassert>
#include <memory>

#include "torrent/runtime/runtime.h"

namespace torrent {

class LIBTORRENT_EXPORT RuntimeManager {
public:
  // Enough for a hard disk to order the reads of several peers, few enough to cost little.
  static constexpr size_t max_chunk_read_threads = 8;

  static void         initialize();
  static void         initialize_network();

  static void         shutdown();
  static void         quick_shutdown();

  static void         cleanup();
  static void         destroy();

  bool                is_initialized();
  bool                is_network_initialized();
  bool                is_shutdown_called();
  bool                is_quick_shutdown_called();

  auto*               client_config();
  auto*               network_config();

  auto*               download_manager();
  auto*               memory_manager();
  auto*               network_manager();
  auto*               socket_manager();
  auto*               proxy_manager();

  auto*               chunk_read_pool();

private:
  RuntimeManager();
  ~RuntimeManager();

  runtime::ClientConfig*    m_client_config;
  runtime::NetworkConfig*   m_network_config;

  runtime::DownloadManager* m_download_manager;
  runtime::MemoryManager*   m_memory_manager;
  runtime::NetworkManager*  m_network_manager;
  runtime::SocketManager*   m_socket_manager;
  runtime::ProxyManager*    m_proxy_manager;

  // For reading blocks that peers wait for. A hash check of a large chunk would delay them in the
  // disk thread.
  system::ThreadPool*       m_chunk_read_pool;

  align_cacheline

  std::atomic<bool>        m_initialized{};
  std::atomic<bool>        m_network_initialized{};
  std::atomic<bool>        m_shutdown_called{};
  std::atomic<bool>        m_quick_shutdown_called{};
};

inline bool RuntimeManager::is_initialized()           { return m_initialized.load(std::memory_order_acquire); }
inline bool RuntimeManager::is_network_initialized()   { return m_network_initialized.load(std::memory_order_acquire); }
inline bool RuntimeManager::is_shutdown_called()       { return m_shutdown_called.load(std::memory_order_acquire); }
inline bool RuntimeManager::is_quick_shutdown_called() { return m_quick_shutdown_called.load(std::memory_order_acquire); }

inline auto* RuntimeManager::client_config()           { return m_client_config; }
inline auto* RuntimeManager::network_config()          { return m_network_config; }

inline auto* RuntimeManager::download_manager() {
  assert(std::this_thread::get_id() == main_thread::thread_id());
  return m_download_manager;
}
inline auto* RuntimeManager::memory_manager()          { return m_memory_manager; }
inline auto* RuntimeManager::network_manager()         { return m_network_manager; }
inline auto* RuntimeManager::socket_manager()          { return m_socket_manager; }
inline auto* RuntimeManager::proxy_manager()           { return m_proxy_manager; }

inline auto* RuntimeManager::chunk_read_pool()         { return m_chunk_read_pool; }

} // namespace torrent

#endif
