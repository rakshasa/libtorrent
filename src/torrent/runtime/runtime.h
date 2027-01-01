#ifndef LIBTORRENT_TORRENT_RUNTIME_RUNTIME_H
#define LIBTORRENT_TORRENT_RUNTIME_RUNTIME_H

#include <torrent/common.h>

namespace torrent::runtime {

class ProxyManager;

inline constexpr int download_open_enable_fallocate = 1 << 0;
inline constexpr int download_start_no_create       = 1 << 1;
inline constexpr int download_start_keep_baseline   = 1 << 2;
inline constexpr int download_start_skip_tracker    = 1 << 3;
inline constexpr int download_stop_skip_tracker     = 1 << 0;

bool                is_initialized() LIBTORRENT_EXPORT;
bool                is_network_initialized() LIBTORRENT_EXPORT;
bool                is_shutting_down() LIBTORRENT_EXPORT;
bool                is_quick_shutting_down() LIBTORRENT_EXPORT;

void                initialize_network() LIBTORRENT_EXPORT;
void                shutdown() LIBTORRENT_EXPORT;
void                quick_shutdown() LIBTORRENT_EXPORT;

NetworkConfig*      network_config() LIBTORRENT_EXPORT;

DownloadManager*    download_manager() LIBTORRENT_EXPORT;
NetworkManager*     network_manager() LIBTORRENT_EXPORT;
SocketManager*      socket_manager() LIBTORRENT_EXPORT;
ProxyManager*       proxy_manager() LIBTORRENT_EXPORT;

system::ThreadPool* chunk_read_pool() LIBTORRENT_EXPORT;

const char*         version() LIBTORRENT_EXPORT;

uint16_t            listen_port() LIBTORRENT_EXPORT;


// Must be called from main thread:

// TODO: Move
void                dht_add_peer_node(const sockaddr* sa, uint16_t port) LIBTORRENT_EXPORT;

// TODO: Move to network/socket_manager?
uint32_t            total_handshakes() LIBTORRENT_EXPORT;

} // namespace torrent::runtime

#endif
