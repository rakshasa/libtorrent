#include "config.h"

#include "torrent/runtime/download_manager.h"

#include <algorithm>
#include <climits>
#include <random>

#include "manager.h"
#include "thread_main.h"
#include "download/download_constructor.h"
#include "download/download_main.h"
#include "download/download_wrapper.h"
#include "protocol/peer_factory.h"
#include "torrent/download/resource_manager.h"
#include "torrent/download_info.h"
#include "torrent/exceptions.h"
#include "torrent/object.h"
#include "torrent/object_stream.h"
#include "torrent/peer/connection_list.h"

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

DownloadManager::DownloadManager() = default;
DownloadManager::~DownloadManager() = default;

Download
DownloadManager::add(std::unique_ptr<Object> object, uint32_t tracker_key) {
  auto download = add_impl(object.get(), tracker_key, false);
  object.release();
  return download;
}

Download
DownloadManager::add_session(std::unique_ptr<Object> object, uint32_t tracker_key) {
  auto download = add_impl(object.get(), tracker_key, true);
  object.release();
  return download;
}

Download
DownloadManager::add_impl(Object* object, uint32_t tracker_key, bool is_session) {
  if (object == nullptr)
    throw input_error("Cannot add a null torrent object.");

  auto download = std::make_unique<DownloadWrapper>();
  DownloadConstructor ctor;
  ctor.set_download(download.get());
  ctor.initialize(*object, is_session);

  std::string info_hash;
  if (download->info()->is_meta_download())
    info_hash = object->get_key("info").get_key("pieces").as_string();
  else
    info_hash = object_sha1(&object->get_key("info"));

  if (info_hash == std::string(HashString::size_data, '\0'))
    throw input_error("Info hash is zero.");

  if (find_hash(*HashString::cast_from(info_hash)) != end())
    throw input_error("Info hash already used by another torrent.");

  if (!download->info()->is_meta_download()) {
    char buffer[1024];
    uint64_t metadata_size = 0;
    object_write_bencode_c(&object_write_to_size, &metadata_size, object_buffer_t(buffer, buffer + sizeof(buffer)), &object->get_key("info"));
    download->main()->set_metadata_size(metadata_size);
  }

  std::string local_id = PEER_NAME + generate_random(20 - std::string(PEER_NAME).size());

  download->set_hash_queue(ThreadMain::thread_main()->hash_queue());
  download->initialize(info_hash, local_id, tracker_key);
  ctor.parse_tracker(*object);
  download->main()->connection_list()->slot_new_connection(&createPeerConnectionDefault);

  auto* result = download.get();
  manager->initialize_download(std::move(download));
  result->set_bencode(object);
  return Download(result);
}

void
DownloadManager::remove(Download download) {
  manager->cleanup_download(download.ptr());
}

void
DownloadManager::list(std::list<Download>& downloads) const {
  for (const auto& download : m_downloads)
    downloads.emplace_back(download.get());
}

Download
DownloadManager::find(const std::string& infohash) const {
  if (infohash.size() != HashString::size_data)
    return Download();

  auto hash = *HashString::cast_from(infohash);
  auto itr = std::find_if(m_downloads.begin(), m_downloads.end(),
                          [&hash](const auto& download) { return hash == download->info()->hash(); });
  return itr == m_downloads.end() ? Download() : Download(itr->get());
}

uint32_t
DownloadManager::priority(Download download) const {
  auto* resource_manager = manager->resource_manager();
  auto itr = resource_manager->find(download.ptr()->main());

  if (itr == resource_manager->end())
    throw internal_error("DownloadManager::priority could not find the download in the resource manager.");

  return itr->priority();
}

void
DownloadManager::set_priority(Download download, uint32_t priority) {
  auto* resource_manager = manager->resource_manager();
  auto itr = resource_manager->find(download.ptr()->main());

  if (itr == resource_manager->end())
    throw internal_error("DownloadManager::set_priority could not find the download in the resource manager.");

  if (priority > 1024)
    throw internal_error("DownloadManager::set_priority received an invalid priority.");

  ResourceManager::set_priority(itr, priority);
}

bool DownloadManager::empty() const { return m_downloads.empty(); }
size_t DownloadManager::size() const { return m_downloads.size(); }
DownloadManager::iterator DownloadManager::begin() { return m_downloads.begin(); }
DownloadManager::iterator DownloadManager::end() { return m_downloads.end(); }
DownloadWrapper* DownloadManager::back() { return m_downloads.back().get(); }

void
DownloadManager::insert(std::unique_ptr<DownloadWrapper>& download) {
  if (find_hash(download->info()->hash()) != end())
    throw internal_error("Could not add torrent as it already exists.");
  m_downloads.push_back(std::move(download));
}

void
DownloadManager::erase(DownloadWrapper* download) {
  auto itr = std::find_if(begin(), end(), [download](const auto& entry) { return entry.get() == download; });
  if (itr == end())
    throw internal_error("Tried to remove a torrent that doesn't exist");
  m_downloads.erase(itr);
}

void DownloadManager::clear() { m_downloads.clear(); }

DownloadManager::iterator
DownloadManager::find_hash(const HashString& hash) {
  return std::find_if(begin(), end(), [&hash](const auto& wrapper) { return hash == wrapper->info()->hash(); });
}

DownloadManager::iterator
DownloadManager::find_info(DownloadInfo* info) {
  return std::find_if(begin(), end(), [info](const auto& wrapper) { return info == wrapper->info(); });
}

DownloadManager::iterator
DownloadManager::find_chunk_list(ChunkList* chunk_list) {
  return std::find_if(begin(), end(), [chunk_list](const auto& wrapper) { return chunk_list == wrapper->chunk_list(); });
}

DownloadMain*
DownloadManager::find_main(const char* hash) {
  auto hash_str = *HashString::cast_from(hash);
  auto itr = std::find_if(begin(), end(), [&hash_str](const auto& wrapper) { return hash_str == wrapper->info()->hash(); });
  return itr == end() ? nullptr : (*itr)->main();
}

DownloadMain*
DownloadManager::find_main_obfuscated(const char* hash) {
  auto hash_str = *HashString::cast_from(hash);
  auto itr = std::find_if(begin(), end(), [&hash_str](const auto& wrapper) { return hash_str == wrapper->info()->hash_obfuscated(); });
  return itr == end() ? nullptr : (*itr)->main();
}

} // namespace torrent::runtime
