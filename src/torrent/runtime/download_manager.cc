#include "config.h"

#include "torrent/runtime/download_manager.h"

#include <algorithm>
#include <climits>
#include <random>
#include <string_view>

#include "manager.h"
#include "thread_main.h"
#include "data/chunk_list.h"
#include "data/chunk_manager.h"
#include "download/download_context.h"
#include "download/download_constructor.h"
#include "download/download_protocol.h"
#include "download/download_core.h"
#include "protocol/peer_factory.h"
#include "torrent/data/file.h"
#include "torrent/download/resource_manager.h"
#include "torrent/download_info.h"
#include "torrent/exceptions.h"
#include "torrent/object.h"
#include "torrent/object_stream.h"
#include "torrent/peer/connection_list.h"
#include "torrent/utils/functional.h"

namespace torrent::runtime {

namespace {

std::string
generate_random(size_t length) {
  std::random_device rd;
  std::mt19937 mt(rd());

  using bytes_randomizer = std::independent_bits_engine<std::mt19937, CHAR_BIT, uint8_t>;
  bytes_randomizer bytes(mt);

  std::string result;
  result.reserve(length);
  std::generate_n(std::back_inserter(result), length, std::ref(bytes));
  return result;
}

} // namespace

size_t
download_hash::operator()(download::DownloadCore* download) const noexcept {
  return (*this)(download->info()->hash());
}

std::string_view
download_equal::key(download::DownloadCore* download) noexcept {
  return key(download->info()->hash());
}

DownloadManager::DownloadManager() = default;
DownloadManager::~DownloadManager() = default;

DownloadManager::iterator
DownloadManager::find_or_throw(const HashString& hash) const {
  auto itr = find(hash);

  if (itr == end())
    throw internal_error("DownloadManager::find_or_throw could not find the download.");

  return itr;
}

download::Download
DownloadManager::add_new(std::unique_ptr<Object> object, uint32_t tracker_key) {
  auto download = add_internal(object.get(), tracker_key, false);
  object.release();
  return download;
}

download::Download
DownloadManager::add_session(std::unique_ptr<Object> object, uint32_t tracker_key) {
  auto download = add_internal(object.get(), tracker_key, true);
  object.release();
  return download;
}

download::Download
DownloadManager::add_internal(Object* object, uint32_t tracker_key, bool is_session) {
  if (object == nullptr)
    throw input_error("Cannot add a null torrent object.");

  auto download = std::make_shared<download::DownloadCore>();

  auto rollback = utils::scope_guard([&] { download->cleanup(); });

  DownloadConstructor ctor;

  ctor.set_download(download.get());
  ctor.initialize(*object, is_session);

  std::string info_hash;
  std::string info_hash_v2;

  // BEP 52: trackers, the DHT and peers use the first 20 bytes of the SHA-256 hash.
  if (download->piece_layers() != nullptr)
    info_hash_v2 = object_sha256(&object->get_key("info")).substr(0, HashString::size_data);

  if (download->info()->is_meta_download())
    info_hash = object->get_key("info").get_key("pieces").as_string().substr(0, HashString::size_data);
  else if (download->complete_hash().empty())
    info_hash = info_hash_v2;
  else
    info_hash = object_sha1(&object->get_key("info"));

  if (!info_hash_v2.empty() && info_hash != info_hash_v2)
    download->set_hash_v2(info_hash_v2);

  if (info_hash == std::string(HashString::size_data, '\0'))
    throw input_error("Info hash is zero.");

  if (find(info_hash) != end())
    throw input_error("Info hash already used by another torrent.");

  if (!download->info()->is_meta_download()) {
    char     buffer[1024];
    uint64_t metadata_size{};

    object_write_bencode_c(&object_write_to_size, &metadata_size, object_buffer_t(buffer, buffer + sizeof(buffer)), &object->get_key("info"));
    download->set_metadata_size(metadata_size);
  }

  std::string local_id = PEER_NAME + generate_random(20 - std::string(PEER_NAME).size());

  download->set_hash_queue(ThreadMain::thread_main()->hash_queue());
  download->initialize(info_hash, local_id, tracker_key);

  ctor.parse_tracker(*object);

  download->protocol()->connection_list()->slot_new_connection(&createPeerConnectionDefault);

  manager->initialize_download(download);
  download->set_bencode(object);
  rollback.reset();

  return download::Download(download);
}

void
DownloadManager::remove(download::Download download) {
  auto* d = download.ptr();

  if (d == nullptr)
    throw internal_error("Tried to remove an invalid download.");

  auto itr = find(d);

  if (itr == end() || itr->get() != d)
    throw internal_error("Tried to remove a torrent that doesn't exist");

  if (d->context()->lifetime().expired())
    throw internal_error("Tried to remove a torrent that is already being removed.");

  d->context()->release_lifetime();

  if (d->info()->is_active())
    download::DownloadContext::dispatch(d->context()->do_stop, 0);

  d->close();

  manager->resource_manager()->erase(d->protocol());
  manager->chunk_manager()->erase(d->chunk_list());
  d->cleanup();

  erase(d);
}

chunk_info_result
DownloadManager::find_with_chunk_address(void* address) const {
  for (const auto& download : *this) {
    auto* chunk_list = download->chunk_list();
    auto  result     = chunk_list->find_address(address);

    if (result.first == chunk_list->end())
      continue;

    chunk_info_result ci;

    ci.download     = download::Download(download);
    ci.chunk_index  = result.first->index();
    ci.chunk_offset = result.second->position() + std::distance(result.second->chunk().begin(), static_cast<char*>(address));
    ci.file_path    = result.second->file()->frozen_path().c_str();
    ci.file_offset  = result.second->file_offset() + std::distance(result.second->chunk().begin(), static_cast<char*>(address));

    return ci;
  }

  return chunk_info_result();
}

uint32_t
DownloadManager::priority(download::Download download) const {
  auto itr = manager->resource_manager()->find(download.ptr()->protocol());

  if (itr == manager->resource_manager()->end())
    throw internal_error("DownloadManager::priority could not find the download in the resource manager.");

  return itr->priority();
}

void
DownloadManager::set_priority(download::Download download, uint32_t priority) {
  auto itr = manager->resource_manager()->find(download.ptr()->protocol());

  if (itr == manager->resource_manager()->end())
    throw internal_error("DownloadManager::set_priority could not find the download in the resource manager.");

  if (priority > 1024)
    throw internal_error("DownloadManager::set_priority received an invalid priority.");

  ResourceManager::set_priority(itr, priority);
}

void
DownloadManager::insert(const std::shared_ptr<download::DownloadCore>& download) {
  if (!base_type::insert_back(download))
    throw internal_error("Could not add torrent as it already exists.");
}

void
DownloadManager::erase(download::DownloadCore* download) {
  auto itr = base_type::find(download);

  if (itr == end() || itr->get() != download)
    throw internal_error("Tried to remove a torrent that doesn't exist");

  if (itr == m_tick_start) {
    m_tick_start = base_type::erase(itr);
    return;
  }

  base_type::erase(itr);
}

void
DownloadManager::clear() {
  if (!empty())
    throw internal_error("Tried to clear downloads without cleanup.");

  m_tick_start = end();
}

DownloadManager::iterator
DownloadManager::next_tick_start() {
  if (m_tick_start == end())
    m_tick_start = begin();

  if (m_tick_start != end() && size() != 1)
    ++m_tick_start;

  return m_tick_start;
}

} // namespace torrent::runtime
