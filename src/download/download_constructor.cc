#include "config.h"

#include "download/download_constructor.h"

#include <algorithm>
#include <cstring>
#include <limits>
#include <map>
#include <ranges>

#include "manager.h"
#include "download/download_core.h"
#include "torrent/download_info.h"
#include "torrent/exceptions.h"
#include "torrent/data/file.h"
#include "torrent/data/file_list.h"
#include "torrent/runtime/client_config.h"
#include "torrent/utils/magnet_uri.h"
#include "torrent/utils/string_manip.h"
#include "tracker/tracker_list.h"

namespace torrent {

namespace {

std::string
sanitize_file_name(std::string name, const char* context) {
  auto count = std::count(name.begin(), name.end(), '/');

  if (count == 0)
    return name;

  auto replace_slash = runtime::client_config()->file_name_replace_slash();

  if (replace_slash.empty())
    throw input_error("Invalid torrent file, " + std::string(context) + " contains '/' but 'system.file_name.replace_slash' is empty.");

  std::string result;
  result.reserve(name.size() + count * (replace_slash.size() - 1));

  for (char c : name) {
    if (c == '/')
      result += replace_slash;
    else
      result += c;
  }

  return result;
}

bool
any_of_shared_prefix(const std::vector<FileList::split_type>& split_list) {
  std::vector<const Path*> sorted_paths;
  sorted_paths.reserve(split_list.size());

  for (const auto& split : split_list)
    sorted_paths.push_back(&std::get<1>(split));

  std::sort(sorted_paths.begin(), sorted_paths.end(), &Path::compare_less);

  return std::adjacent_find(sorted_paths.begin(), sorted_paths.end(), &Path::is_prefix) != sorted_paths.end();
}

} // namespace

void
DownloadConstructor::initialize(Object& b, bool is_session) {
  if (!b.has_key_map("info") && b.has_key_string("magnet-uri")) {
    parse_magnet_uri(b, b.get_key_string("magnet-uri"));
  } else if (!is_session && b.get_key("info").has_key("meta_download")) {
    throw input_error("External torrent has an internal meta-download marker.");
  }

  if (b.has_key_value("creation date"))
    m_download->info()->set_creation_date(b.get_key_value("creation date"));

  if (b.get_key("info").has_key_value("private") &&
      b.get_key("info").get_key_value("private") == 1)
    m_download->info()->set_private();

  parse_name(b.get_key("info"));
  parse_info(b.get_key("info"));
}

void
DownloadConstructor::parse_name(const Object& b) {
  auto [original_name, sanitized_name] = [b]() {
      if (runtime::client_config()->file_name_allow_legacy_utf8() && b.has_key_string("name.utf-8")) {
        auto original_name  = b.get_key_string("name.utf-8");
        auto sanitized_name = sanitize_file_name(original_name, "dict-key \"name.utf-8\"");
        return std::make_pair(original_name, sanitized_name);

      } else {
        auto original_name  = b.get_key_string("name");
        auto sanitized_name = sanitize_file_name(original_name, "dict-key \"name\"");
        return std::make_pair(original_name, sanitized_name);
      }
  }();

  if (!Path::is_valid_component(sanitized_name))
    throw input_error("Bad torrent file, dict-key \"name\" contains invalid characters or is empty.");

  if (runtime::client_config()->torrent_name_use_sanitized())
    m_download->info()->set_name(sanitized_name);
  else
    m_download->info()->set_name(original_name);

  m_download->info()->set_name_sanitized(sanitized_name);
}

void
DownloadConstructor::parse_info(const Object& b) {
  FileList* fileList = m_download->main()->file_list();

  if (!fileList->empty())
    throw internal_error("parse_info received an already initialized Content object.");

  if (b.flags() & Object::flag_unordered)
    throw input_error("Download has unordered info dictionary.");

  uint32_t chunkSize;

  if (b.has_key_value("meta_download") && b.get_key_value("meta_download"))
    m_download->info()->set_flags(DownloadInfo::flag_meta_download);

  if (m_download->info()->is_meta_download()) {
    if (b.has_key("length") || b.has_key("files"))
      throw input_error("Meta-download has file entries.");

    if (b.get_key_string("pieces").length() != HashString::size_data)
      throw input_error("Meta-download has invalid piece data.");

    if (m_download->info()->name_sanitized() != utils::transform_to_hex_str(b.get_key_string("pieces")) + ".meta")
      throw input_error("Meta-download has invalid name.");

    chunkSize = 1;
    parse_single_file(b, chunkSize);

  } else {
    int64_t piece_length = b.get_key_value("piece length");

    if (piece_length <= (1 << 10) || piece_length > (512 << 20))
      throw input_error("Torrent has an invalid \"piece length\".");

    chunkSize = piece_length;
  }

  if (b.has_key("length")) {
    parse_single_file(b, chunkSize);

  } else if (b.has_key("files")) {
    parse_multi_files(b.get_key("files"), chunkSize);

    fileList->set_root_dir("./" + sanitize_file_name(m_download->info()->name().str(), "dict-key \"name\" or \"name.utf-8\""));

  } else if (!m_download->info()->is_meta_download()) {
    throw input_error("Torrent must have either length or files entry.");
  }

  if (fileList->size_bytes() == 0 && !m_download->info()->is_meta_download())
    throw input_error("Torrent has zero length.");

  // Set chunksize before adding files to make sure the index range is
  // correct.
  m_download->set_complete_hash(b.get_key_string("pieces"));

  if (m_download->complete_hash().size() / 20 < fileList->size_chunks())
    throw bencode_error("Torrent size and 'info:pieces' length does not match.");
}

void
DownloadConstructor::parse_tracker(const Object& b) {
  const Object::list_type* announce_list = NULL;

  if (b.has_key_list("announce-list") &&

      // Some torrent makers create empty/invalid 'announce-list'
      // entries while still having valid 'announce'.
      !(announce_list = &b.get_key_list("announce-list"))->empty() &&
      std::any_of(announce_list->begin(), announce_list->end(), std::mem_fn(&Object::is_list))) {

    for (const auto& group : *announce_list) {
      add_tracker_group(group);
    }
  } else if (b.has_key("announce")) {
    add_tracker_single(b.get_key("announce"), 0);
  }

  if (!m_download->info()->is_private())
    m_download->main()->tracker_list()->insert_url(m_download->main()->tracker_list()->size_group(), "dht://");

  // Deprecating DHT nodes key in torrent files as this is no longer needed.
  // if (b.has_key_list("nodes")) {
  //   for (const auto& node : b.get_key_list("nodes"))
  //     add_dht_node(node);
  // }

  m_download->main()->tracker_list()->randomize_group_entries();
}

void
DownloadConstructor::add_tracker_group(const Object& b) {
  if (!b.is_list())
    throw bencode_error("Tracker group list not a list");

  auto group = m_download->main()->tracker_list()->size_group();

  for (const auto& tracker : b.as_list()) {
    add_tracker_single(tracker, group);
  }
}

void
DownloadConstructor::add_tracker_single(const Object& b, int group) {
  if (!b.is_string())
    throw bencode_error("Tracker entry not a string");

  m_download->main()->tracker_list()->insert_url(group, utils::trim_spaces_str(b.as_string()));
}

void
DownloadConstructor::parse_single_file(const Object& b, uint32_t chunkSize) {
  int64_t length = chunkSize == 1 ? 1 : b.get_key_value("length");

  if (length < 0)
    throw input_error("Bad torrent file, invalid length for file.");

  FileList* fileList = m_download->main()->file_list();
  fileList->initialize(length, chunkSize);
  fileList->set_multi_file(false);

  Path path;
  path.push_back_component(m_download->info()->name_sanitized());

  *fileList->front()->mutable_path() = path;
  fileList->update_paths(fileList->begin(), fileList->end());
}

void
DownloadConstructor::parse_multi_files(const Object& b, uint32_t chunk_size) {
  const Object::list_type& object_list = b.as_list();

  // Multi file torrent
  if (object_list.empty())
    throw input_error("Bad torrent file, entry has no files.");

  int64_t torrent_size = 0;

  std::vector<FileList::split_type> split_list;
  split_list.reserve(object_list.size());

  std::map<std::string, int> padding_paths;

  for (const auto& object : object_list) {
    Path path;

    if (runtime::client_config()->file_name_allow_legacy_utf8() && object.has_key_list("path.utf-8"))
      path = create_path(object.get_key_list("path.utf-8"));
    else if (object.has_key_list("path"))
      path = create_path(object.get_key_list("path"));

    if (path.empty())
      throw input_error("Bad torrent file, an entry has no valid filename.");

    int64_t length = object.get_key_value("length");

    if (length < 0 || length > std::numeric_limits<int64_t>::max() - torrent_size)
      throw input_error("Bad torrent file, invalid length for file.");

    torrent_size += length;

    int attr_flags = 0;

    if (object.has_key_string("attr")) {
      if (object.get_key_string("attr").find('p') != std::string::npos)
        attr_flags |= File::flag_attr_padding;
    }

    // Padding files are named by their length, so several can have the same path. They are never created, so any unused
    // name will do.
    if (attr_flags & File::flag_attr_padding) {
      int count = ++padding_paths[path.as_string()];

      if (count != 1)
        path.back().reset(path.back().str() + "." + std::to_string(count));
    }

    split_list.emplace_back(length, path, attr_flags);
  }

  if (any_of_shared_prefix(split_list))
    throw input_error("Bad torrent file, a file path is a duplicate or the prefix of another.");

  FileList* file_list = m_download->main()->file_list();
  file_list->set_multi_file(true);

  file_list->initialize(torrent_size, chunk_size);
  file_list->split(file_list->begin(), &*split_list.begin(), &*split_list.end());
  file_list->update_paths(file_list->begin(), file_list->end());
}

Path
DownloadConstructor::create_path(const Object::list_type& plist) {
  auto view = [&plist]() {
      if (!plist.empty() && plist.front().as_string().empty())
        return plist | std::views::drop(1);

      return plist | std::views::drop(0);
    }();

  if (view.empty())
    throw input_error("Bad torrent file, \"path\" has zero entries or only an empty entry.");

  Path p;

  for (const auto& path : view) {
    auto sanitized_name = sanitize_file_name(path.as_string(), "a value in dict-key \"path\"");

    if (!Path::is_valid_component(sanitized_name))
      throw input_error("Bad torrent file, a value in dict-key \"path\" contains invalid characters or is empty.");

    p.push_back(sanitized_name);
  }

  return p;
}

void
DownloadConstructor::parse_magnet_uri(Object& b, const std::string& uri) {
  auto magnet = utils::parse_magnet_uri(uri);

  Object& info = b.insert_key("info", Object::create_map());

  info.insert_key("pieces", magnet.hash.str());
  info.insert_key("name", utils::transform_to_hex_str(magnet.hash) + ".meta");
  info.insert_key("meta_download", static_cast<int64_t>(1));

  if (!magnet.trackers.empty()) {
    Object trackers(Object::create_list());

    for (const auto& tracker : magnet.trackers)
      trackers.insert_back(Object::create_list()).insert_back(tracker);

    b.insert_preserve_copy("announce", magnet.trackers.front());
    b.insert_preserve_type("announce-list", trackers);
  }
}

} // namespace torrent
