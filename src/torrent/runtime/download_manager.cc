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
#include "download/download_constructor.h"
#include "download/download_main.h"
#include "download/download_wrapper.h"
#include "protocol/peer_factory.h"
#include "torrent/data/file.h"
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

size_t
download_hash::operator()(const std::unique_ptr<DownloadWrapper>& download) const noexcept {
  return (*this)(download.get());
}

size_t
download_hash::operator()(DownloadWrapper* download) const noexcept {
  return (*this)(*download);
}

size_t
download_hash::operator()(DownloadWrapper& download) const noexcept {
  return (*this)(download.info()->hash());
}

size_t
download_hash::operator()(const HashString& hash) const noexcept {
  return std::hash<std::string_view>{}(std::string_view(hash.data(), hash.size()));
}

size_t
download_hash::operator()(const std::string& hash) const noexcept {
  return std::hash<std::string_view>{}(hash);
}

bool
download_equal::operator()(const std::unique_ptr<DownloadWrapper>& lhs, const std::unique_ptr<DownloadWrapper>& rhs) const noexcept {
  return lhs->info()->hash() == rhs->info()->hash();
}

bool
download_equal::operator()(const std::unique_ptr<DownloadWrapper>& lhs, DownloadWrapper* rhs) const noexcept {
  return (*this)(lhs, *rhs);
}

bool
download_equal::operator()(DownloadWrapper* lhs, const std::unique_ptr<DownloadWrapper>& rhs) const noexcept {
  return (*this)(rhs, lhs);
}

bool
download_equal::operator()(const std::unique_ptr<DownloadWrapper>& lhs, DownloadWrapper& rhs) const noexcept {
  return lhs->info()->hash() == rhs.info()->hash();
}

bool
download_equal::operator()(DownloadWrapper& lhs, const std::unique_ptr<DownloadWrapper>& rhs) const noexcept {
  return (*this)(rhs, lhs);
}

bool
download_equal::operator()(const std::unique_ptr<DownloadWrapper>& lhs, const HashString& rhs) const noexcept {
  return lhs->info()->hash() == rhs;
}

bool
download_equal::operator()(const HashString& lhs, const std::unique_ptr<DownloadWrapper>& rhs) const noexcept {
  return (*this)(rhs, lhs);
}

bool
download_equal::operator()(const std::unique_ptr<DownloadWrapper>& lhs, const std::string& rhs) const noexcept {
  return std::string_view(lhs->info()->hash().data(), HashString::size_data) == rhs;
}

bool
download_equal::operator()(const std::string& lhs, const std::unique_ptr<DownloadWrapper>& rhs) const noexcept {
  return (*this)(rhs, lhs);
}

DownloadManager::DownloadManager() = default;
DownloadManager::~DownloadManager() = default;

Download
DownloadManager::add_new(std::unique_ptr<Object> object, uint32_t tracker_key) {
  auto download = add_internal(object.get(), tracker_key, false);
  object.release();
  return download;
}

Download
DownloadManager::add_session(std::unique_ptr<Object> object, uint32_t tracker_key) {
  auto download = add_internal(object.get(), tracker_key, true);
  object.release();
  return download;
}

Download
DownloadManager::add_internal(Object* object, uint32_t tracker_key, bool is_session) {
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
    char     buffer[1024];
    uint64_t metadata_size{};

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
  auto* d = download.ptr();

  d->main()->stop();
  d->close();

  manager->resource_manager()->erase(d->main());
  manager->chunk_manager()->erase(d->main()->chunk_list());

  erase(d);
}

void
DownloadManager::list(std::list<Download>& downloads) const {
  for (const auto& download : *this)
    downloads.emplace_back(download.get());
}

Download
DownloadManager::find(const std::string& infohash) const {
  if (infohash.size() != HashString::size_data)
    return Download();

  auto itr = base_type::find(infohash);

  if (itr == end())
    return Download();

  return Download(itr->get());
}

chunk_info_result
DownloadManager::find_with_chunk_address(void* address) const {
  for (const auto& download : *this) {
    auto* chunk_list = download->chunk_list();
    auto  result     = chunk_list->find_address(address);

    if (result.first == chunk_list->end())
      continue;

    chunk_info_result ci;

    ci.download     = Download(download.get());
    ci.chunk_index  = result.first->index();
    ci.chunk_offset = result.second->position() + std::distance(result.second->chunk().begin(), static_cast<char*>(address));
    ci.file_path    = result.second->file()->frozen_path().c_str();
    ci.file_offset  = result.second->file_offset() + std::distance(result.second->chunk().begin(), static_cast<char*>(address));

    return ci;
  }

  return chunk_info_result();
}

uint32_t
DownloadManager::priority(Download download) const {
  auto itr = manager->resource_manager()->find(download.ptr()->main());

  if (itr == manager->resource_manager()->end())
    throw internal_error("DownloadManager::priority could not find the download in the resource manager.");

  return itr->priority();
}

void
DownloadManager::set_priority(Download download, uint32_t priority) {
  auto itr = manager->resource_manager()->find(download.ptr()->main());

  if (itr == manager->resource_manager()->end())
    throw internal_error("DownloadManager::set_priority could not find the download in the resource manager.");

  if (priority > 1024)
    throw internal_error("DownloadManager::set_priority received an invalid priority.");

  ResourceManager::set_priority(itr, priority);
}

void
DownloadManager::insert(std::unique_ptr<DownloadWrapper>& download) {
  if (!base_type::insert_back(std::move(download)))
    throw internal_error("Could not add torrent as it already exists.");
}

void
DownloadManager::erase(DownloadWrapper* download) {
  auto itr = base_type::find(download);

  if (itr == end() || itr->get() != download)
    throw internal_error("Tried to remove a torrent that doesn't exist");

  base_type::erase(itr);
}

void DownloadManager::clear() { base_type::clear(); }

DownloadManager::iterator
DownloadManager::find_hash(const HashString& hash) {
  return base_type::find(hash);
}

DownloadMain*
DownloadManager::find_main(const char* hash) {
  auto itr = base_type::find(*HashString::cast_from(hash));

  if (itr == end())
    return nullptr;

  return (*itr)->main();
}

DownloadMain*
DownloadManager::find_main_obfuscated(const char* hash) {
  auto itr = std::find_if(begin(), end(), [hash](const auto& wrapper) { return *HashString::cast_from(hash) == wrapper->info()->hash_obfuscated(); });

  if (itr == end())
    return nullptr;

  return (*itr)->main();
}

} // namespace torrent::runtime
