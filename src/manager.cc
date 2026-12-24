#include "config.h"

#include "manager.h"

#include <algorithm>

#include "data/chunk_list.h"
#include "data/chunk_manager.h"
#include "data/hash_checker.h"
#include "download/download_core.h"
#include "download/download_protocol.h"
#include "net/listen.h"
#include "protocol/handshake_manager.h"
#include "torrent/throttle.h"
#include "torrent/data/file_manager.h"
#include "torrent/download/choke_group.h"
#include "torrent/download/choke_queue.h"
#include "torrent/download/resource_manager.h"
#include "torrent/download_info.h"
#include "torrent/peer/client_list.h"
#include "torrent/runtime/download_manager.h"
#include "torrent/runtime/network_manager.h"
#include "torrent/runtime/socket_manager.h"
#include "torrent/utils/functional.h"
#include "utils/instrumentation.h"
#include "utils/thread_internal.h"

namespace torrent {

Manager* manager = nullptr;

Manager::Manager()
  : m_chunk_manager(new ChunkManager),
    m_file_manager(new FileManager),
    m_handshake_manager(new HandshakeManager),
    m_resource_manager(new ResourceManager),

    m_client_list(new ClientList),

    m_uploadThrottle(Throttle::create_throttle()),
    m_downloadThrottle(Throttle::create_throttle()) {

  m_task_tick.slot() = [this] { receive_tick(); };
  torrent::this_thread::scheduler()->wait_for_ceil_seconds(&m_task_tick, 1s);

  m_handshake_manager->slot_download_id() = [](auto hash) -> DownloadProtocol* {
    auto itr = runtime::download_manager()->find(*HashString::cast_from(hash));

    if (itr == runtime::download_manager()->end())
      itr = std::find_if(runtime::download_manager()->begin(), runtime::download_manager()->end(),
                         [hash](const auto& wrapper) { return wrapper->info()->is_hybrid() && *HashString::cast_from(hash) == wrapper->info()->hash_v2(); });

    if (itr == runtime::download_manager()->end())
      return nullptr;

    return (*itr)->main();
  };
  m_handshake_manager->slot_download_obfuscated() = [](auto hash) -> DownloadProtocol* {
    auto itr = std::find_if(runtime::download_manager()->begin(), runtime::download_manager()->end(),
                            [hash](const auto& wrapper) {
                              const auto* info = wrapper->info();

                              return *HashString::cast_from(hash) == info->hash_obfuscated() ||
                                (info->is_hybrid() && *HashString::cast_from(hash) == info->hash_v2_obfuscated());
                            });

    if (itr == runtime::download_manager()->end())
      return nullptr;

    return (*itr)->main();
  };

  runtime::network_manager()->listen_inet_unsafe()->slot_accepted()  = [this](auto& handshake, auto fd, auto sa) { return m_handshake_manager->add_incoming(handshake, fd, sa); };
  runtime::network_manager()->listen_inet6_unsafe()->slot_accepted() = [this](auto& handshake, auto fd, auto sa) { return m_handshake_manager->add_incoming(handshake, fd, sa); };

  m_resource_manager->push_group("default");
  m_resource_manager->group_back()->up_queue()->set_heuristics(HEURISTICS_UPLOAD_LEECH);
  m_resource_manager->group_back()->down_queue()->set_heuristics(HEURISTICS_DOWNLOAD_LEECH);
}

Manager::~Manager() = default;

void
Manager::cleanup() {
  torrent::this_thread::scheduler()->erase(&m_task_tick);

  m_handshake_manager->clear();
  runtime::download_manager()->clear();

  Throttle::destroy_throttle(m_uploadThrottle);
  Throttle::destroy_throttle(m_downloadThrottle);

  instrumentation_tick();
}

void
Manager::initialize_download(std::shared_ptr<download::DownloadCore> download) {
  auto* d = download.get();
  d->context()->do_start_handshake = [this](const sockaddr* sa, DownloadProtocol* download) {
      return m_handshake_manager->add_outgoing(sa, download);
    };
  d->context()->do_stop_handshakes = [this](DownloadProtocol* download) {
      return m_handshake_manager->erase_download(download);
    };

  m_resource_manager->insert(d->main(), 1);
  auto rollback = utils::scope_guard([&] { m_resource_manager->erase(d->main()); });
  m_chunk_manager->insert(d->main()->chunk_list());
  auto chunk_rollback = utils::scope_guard([&] { m_chunk_manager->erase(d->main()->chunk_list()); });
  rollback.append([&] { m_chunk_manager->erase(d->main()->chunk_list()); });
  chunk_rollback.reset();

  d->main()->chunk_list()->set_chunk_size(d->main()->file_list()->chunk_size());

  d->main()->set_upload_throttle(m_uploadThrottle->throttle_list());
  d->main()->set_download_throttle(m_downloadThrottle->throttle_list());
  runtime::download_manager()->insert(download);
  rollback.reset();
}

void
Manager::cleanup_downloads() {
  auto* download_manager = runtime::download_manager();

  while (!download_manager->empty())
    download_manager->remove(download::Download(download_manager->back()));
}

void
Manager::receive_tick() {
  m_ticks++;

  if (m_ticks % 2 == 0)
    instrumentation_tick();

  m_resource_manager->receive_tick();
  m_chunk_manager->periodic_sync();
  m_file_manager->periodic_close_idle();

  auto* download_manager = runtime::download_manager();
  auto  itr              = download_manager->next_tick_start();

  if (itr == download_manager->end() && !download_manager->empty())
    itr = download_manager->begin();

  if (itr != download_manager->end()) {
    auto count = download_manager->size();

    for (size_t i{}; i < count; ++i) {
      (*itr)->receive_tick(m_ticks);

      if (++itr == download_manager->end())
        itr = download_manager->begin();
    }
  }

  // If you change the interval, make sure the keepalives gets
  // triggered every 120 seconds.
  torrent::this_thread::scheduler()->wait_for_ceil_seconds(&m_task_tick, tick_interval);
}

} // namespace torrent
