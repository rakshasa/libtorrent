#include "config.h"

#include "torrent/torrent.h"

#include <curl/curl.h>

#include "manager.h"
#include "runtime_manager.h"
#include "thread_main.h"
#include "data/thread_disk.h"
#include "net/thread_net.h"
#include "torrent/exceptions.h"
#include "torrent/runtime/download_manager.h"
#include "torrent/runtime/network_manager.h"
#include "torrent/runtime/socket_manager.h"
#include "torrent/system/poll.h"
#include "torrent/throttle.h"
#include "tracker/thread_tracker.h"
#include "utils/instrumentation.h"

namespace torrent {

void
initialize_main_thread() {
  ThreadMain::create_thread();

  RuntimeManager::initialize();
  ThreadMain::thread_main()->init_thread();
}

void
initialize() {
  if (manager != nullptr)
    throw internal_error("torrent::initialize(...) called but the library has already been initialized");

  instrumentation_initialize();
  curl_global_init(CURL_GLOBAL_ALL);

  manager = new Manager;

  ThreadDisk::create_thread();
  ThreadNet::create_thread();
  ThreadTracker::create_thread();

  runtime::socket_manager()->set_max_size_and_adjust(this_thread::poll()->open_max());

  ThreadMain::thread_main()->init_after_setup();

  disk_thread::thread()->init_thread();
  net_thread::thread()->init_thread();
  tracker_thread::thread()->init_thread();

  disk_thread::thread()->start_thread();
  net_thread::thread()->start_thread();
  tracker_thread::thread()->start_thread();
}

// Clean up and close stuff. Stopping all torrents and waiting for
// them to finish is not required, but recommended.
void
cleanup() {
  if (manager == nullptr)
    throw internal_error("torrent::cleanup() called but the library is not initialized.");

  // ~DownloadWrapper() unregisters from the tracker and disk threads destroyed below, so first
  // remove the downloads the client left behind, the same way download_remove() does.
  manager->cleanup_downloads();

  // Might need to wait for the threads to finish?
  runtime::network_manager()->cleanup();

  tracker_thread::thread()->stop_thread_wait();
  disk_thread::thread()->stop_thread_wait();
  net_thread::thread()->stop_thread_wait();

  ThreadTracker::destroy_thread();
  ThreadDisk::destroy_thread();
  ThreadNet::destroy_thread();

  RuntimeManager::cleanup();
  manager->cleanup();

  RuntimeManager::destroy();

  delete manager;
  manager = nullptr;

  curl_global_cleanup();
}

ClientList*        client_list()         { return manager->client_list(); }
FileManager*       file_manager()        { return manager->file_manager(); }
ResourceManager*   resource_manager()    { return manager->resource_manager(); }

Throttle* down_throttle_global() { return manager->download_throttle(); }
Throttle* up_throttle_global()   { return manager->upload_throttle(); }

const Rate* down_rate()          { return manager->download_throttle()->rate(); }
const Rate* up_rate()            { return manager->upload_throttle()->rate(); }

Download download_add(Object* object, uint32_t tracker_key)         { return runtime::download_manager()->add_impl(object, tracker_key, false); }
Download download_add_session(Object* object, uint32_t tracker_key) { return runtime::download_manager()->add_impl(object, tracker_key, true); }
void     download_remove(Download download)                          { runtime::download_manager()->remove(download); }
void     download_list(DList& downloads)                            { runtime::download_manager()->list(downloads); }
Download download_find(const std::string& infohash)                 { return runtime::download_manager()->find(infohash); }
uint32_t download_priority(Download download)                      { return runtime::download_manager()->priority(download); }
void     download_set_priority(Download download, uint32_t priority) { runtime::download_manager()->set_priority(download, priority); }

} // namespace torrent
