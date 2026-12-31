#include "config.h"

#include "download/download_constructor.h"

#include <algorithm>
#include <bit>
#include <cstring>
#include <limits>
#include <map>
#include <ranges>

#include "manager.h"
#include "download/download_core.h"
#include "download/piece_layers.h"
#include "torrent/download_info.h"
#include "torrent/exceptions.h"
#include "torrent/data/file.h"
#include "torrent/data/file_list.h"
#include "torrent/runtime/client_config.h"
#include "torrent/utils/string_manip.h"
#include "tracker/tracker_list.h"
#include "utils/merkle.h"
#include "utils/sha256.h"

namespace torrent {

namespace {

constexpr uint64_t max_chunks_v2 = 1 << 21;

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

// A torrent with only the BEP 52 keys. A hybrid torrent also has the SHA-1 pieces, and is loaded using them.
bool
is_v2_only(const Object& info) {
  return info.has_key("file tree") && !info.has_key("pieces");
}

struct file_tree_entry {
  Path        path;
  uint64_t    length;
  sha256_hash pieces_root;
};

file_tree_entry
read_file_tree_entry(const Object& file, const Path& path) {
  file_tree_entry entry{path, 0, {}};
  int64_t length = file.get_key_value("length");

  if (length < 0)
    throw input_error("Bad torrent file, invalid length for file.");

  if (file.has_key_string("attr") && file.get_key_string("attr").find('p') != std::string::npos)
    throw input_error("Bad torrent file, dict-key \"file tree\" contains a padding file.");

  if (length != 0) {
    const auto& pieces_root = file.get_key_string("pieces root");

    if (pieces_root.size() != entry.pieces_root.size())
      throw input_error("Bad torrent file, invalid \"pieces root\" for file.");

    std::copy(pieces_root.begin(), pieces_root.end(), entry.pieces_root.begin());
  }

  entry.length = length;
  return entry;
}

// The depth of the tree is limited by the bencode parser.
void
read_file_tree(const Object& tree, const Path& parent, std::vector<file_tree_entry>& entries) {
  for (const auto& [name, node] : tree.as_map()) {
    auto sanitized_name = sanitize_file_name(name, "a path in dict-key \"file tree\"");

    if (!Path::is_valid_component(sanitized_name))
      throw input_error("Bad torrent file, a path in dict-key \"file tree\" contains invalid characters or is empty.");

    Path path = parent;
    path.push_back_component(sanitized_name);

    // An empty name marks the properties of a file.
    if (!node.has_key("")) {
      read_file_tree(node, path, entries);
      continue;
    }

    if (node.as_map().size() != 1)
      throw input_error("Bad torrent file, a path in dict-key \"file tree\" is both a file and a directory.");

    entries.push_back(read_file_tree_entry(node.get_key(""), path));
  }
}

std::vector<file_tree_entry>
read_info_v2(const Object& info, uint32_t chunk_size) {
  if (info.get_key_value("meta version") != 2)
    throw input_error("Torrent has an unsupported \"meta version\".");

  if (chunk_size < merkle_block_size || !std::has_single_bit(chunk_size))
    throw input_error("Torrent has an invalid \"piece length\".");

  std::vector<file_tree_entry> entries;
  read_file_tree(info.get_key("file tree"), Path(), entries);

  return entries;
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

  if (m_download->piece_layers() != nullptr)
    parse_piece_layers(b);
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
  FileList* fileList = m_download->file_list();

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

    // The hash of the metadata, which is SHA-256 when it is from a BEP 52 magnet link.
    const auto& hash = b.get_key_string("pieces");

    if (hash.size() != sha1_hash::size_data && hash.size() != sizeof(sha256_hash))
      throw input_error("Meta-download has invalid piece data.");

    if (m_download->info()->name_sanitized() != utils::transform_to_hex_str(hash.substr(0, sha1_hash::size_data)) + ".meta")
      throw input_error("Meta-download has invalid name.");

    chunkSize = 1;
    parse_single_file(b, chunkSize);

  } else {
    int64_t piece_length = b.get_key_value("piece length");

    if (piece_length <= (1 << 10) || piece_length > (512 << 20))
      throw input_error("Torrent has an invalid \"piece length\".");

    chunkSize = piece_length;
  }

  if (is_v2_only(b))
    return parse_info_v2(b, chunkSize);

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

  if (b.has_key("file tree"))
    parse_info_hybrid(b, chunkSize);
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
    m_download->protocol()->tracker_list()->insert_url(m_download->protocol()->tracker_list()->size_group(), "dht://");

  // Deprecating DHT nodes key in torrent files as this is no longer needed.
  // if (b.has_key_list("nodes")) {
  //   for (const auto& node : b.get_key_list("nodes"))
  //     add_dht_node(node);
  // }

  m_download->protocol()->tracker_list()->randomize_group_entries();
}

void
DownloadConstructor::add_tracker_group(const Object& b) {
  if (!b.is_list())
    throw bencode_error("Tracker group list not a list");

  auto group = m_download->protocol()->tracker_list()->size_group();

  for (const auto& tracker : b.as_list()) {
    add_tracker_single(tracker, group);
  }
}

void
DownloadConstructor::add_tracker_single(const Object& b, int group) {
  if (!b.is_string())
    throw bencode_error("Tracker entry not a string");

  m_download->protocol()->tracker_list()->insert_url(group, utils::trim_spaces_str(b.as_string()));
}

void
DownloadConstructor::parse_single_file(const Object& b, uint32_t chunkSize) {
  int64_t length = chunkSize == 1 ? 1 : b.get_key_value("length");

  if (length < 0)
    throw input_error("Bad torrent file, invalid length for file.");

  FileList* fileList = m_download->file_list();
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

  FileList* file_list = m_download->file_list();
  file_list->set_multi_file(true);

  file_list->initialize(torrent_size, chunk_size);
  file_list->split(file_list->begin(), &*split_list.begin(), &*split_list.end());
  file_list->update_paths(file_list->begin(), file_list->end());
}

void
DownloadConstructor::parse_info_v2(const Object& b, uint32_t chunk_size) {
  auto entries = read_info_v2(b, chunk_size);

  uint64_t torrent_size{};

  std::vector<FileList::split_type> split_list;
  split_list.reserve(entries.size());

  for (const auto& entry : entries) {
    int flags{};

    // No chunk has data from more than one file.
    if (entry.length != 0) {
      torrent_size = (torrent_size + chunk_size - 1) / chunk_size * chunk_size;
      flags        = File::flag_chunk_aligned;
    }

    if (entry.length > std::numeric_limits<int64_t>::max() - chunk_size - torrent_size)
      throw input_error("Bad torrent file, invalid length for file.");

    torrent_size += entry.length;
    split_list.emplace_back(entry.length, entry.path, flags);
  }

  if (torrent_size == 0)
    throw input_error("Torrent has zero length.");

  // Unlike in v1 torrents the info dictionary does not grow with the number of chunks.
  if (torrent_size / chunk_size >= max_chunks_v2)
    throw input_error("Torrent has too many chunks.");

  if (any_of_shared_prefix(split_list))
    throw input_error("Bad torrent file, a file path is a duplicate or the prefix of another.");

  FileList* file_list = m_download->file_list();
  file_list->set_multi_file(entries.size() != 1 || entries.front().path.size() != 1);

  file_list->initialize(torrent_size, chunk_size);
  file_list->split(file_list->begin(), &*split_list.begin(), &*split_list.end());
  file_list->update_paths(file_list->begin(), file_list->end());

  if (file_list->is_multi_file())
    file_list->set_root_dir("./" + sanitize_file_name(m_download->info()->name().str(), "dict-key \"name\" or \"name.utf-8\""));

  auto piece_layers = std::make_unique<download::PieceLayers>(chunk_size);

  for (size_t i = 0; i < entries.size(); i++) {
    if (entries[i].length != 0 && !piece_layers->insert(entries[i].pieces_root, file_list->at(i)->range_first(), entries[i].length))
      throw input_error("Bad torrent file, files of different sizes have the same \"pieces root\".");
  }

  m_download->set_piece_layers(std::move(piece_layers));
}

// The files and chunks of a hybrid torrent are those of its v1 keys. The merkle trees are only used to answer peers that
// know it by the BEP 52 info hash, so it remains a v1 torrent if they do not describe the same files.
void
DownloadConstructor::parse_info_hybrid(const Object& b, uint32_t chunk_size) {
  std::vector<file_tree_entry> entries;

  try {
    entries = read_info_v2(b, chunk_size);
  } catch (const input_error&) {
    return;
  }

  auto piece_layers = std::make_unique<download::PieceLayers>(chunk_size);
  auto entry        = entries.begin();

  for (const auto& file : *m_download->file_list()) {
    if (file->is_padding())
      continue;

    if (entry == entries.end() || file->size_bytes() != entry->length || file->path()->as_string() != entry->path.as_string())
      return;

    if (entry->length != 0) {
      if (file->offset() % chunk_size != 0 || !piece_layers->insert(entry->pieces_root, file->offset() / chunk_size, entry->length))
        return;
    }

    entry++;
  }

  if (entry == entries.end())
    m_download->set_piece_layers(std::move(piece_layers));
}

// The layers are not a part of the info dictionary, so they are verified against the roots of the files. Those that are
// missing, as they are for a magnet link, are requested from peers.
void
DownloadConstructor::parse_piece_layers(const Object& b) {
  if (!b.has_key("piece layers") || (b.has_key_map("piece layers") && m_download->piece_layers()->load(b.get_key("piece layers"))))
    return;

  if (is_v2_only(b.get_key("info")))
    throw input_error("Torrent has an invalid \"piece layers\" entry.");

  m_download->set_piece_layers(nullptr);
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

static const char*
parse_base32_sha1(const char* pos, const char* end, sha1_hash& hash) {
  sha1_hash::iterator hashItr = hash.begin();

  static constexpr int base_shift = 8+8-5;
  int shift = base_shift;
  uint16_t decoded = 0;

  while (pos != end) {
    char c = *pos++;
    uint16_t value;

    if (c >= 'A' && c <= 'Z')
      value = c - 'A';
    else if (c >= 'a' && c <= 'z')
      value = c - 'a';
    else if (c >= '2' && c <= '7')
      value = 26 + c - '2';
    else if (c == '&')
      break;
    else
      return NULL;

    decoded |= (value << shift);
    if (shift <= 8) {
      // Too many characters for a base32 SHA1.
      if (hashItr == hash.end())
        return NULL;

      *hashItr++ = (decoded >> 8);
      decoded <<= 8;
      shift += 3;
    } else {
      shift -= 5;
    }
  }

  return hashItr != hash.end() || shift != base_shift ? NULL : pos;
}

// The only multihash used by BEP 52 is SHA-256, with the id 0x12 and the length 0x20. Returns an empty string for others.
static std::string
parse_multihash(const std::string& str) {
  std::string hash(sizeof(sha256_hash), '\0');

  if (!str.starts_with("1220") || str.size() != 4 + 2 * hash.size() ||
      utils::transform_from_hex(str.begin() + 4, str.end(), hash) != hash.end())
    return {};

  return hash;
}

void
DownloadConstructor::parse_magnet_uri(Object& b, const std::string& uri) {
  if (uri.compare(0, 8, "magnet:?") != 0)
    throw input_error("Invalid magnet URI.");

  const char* pos = uri.c_str() + 8;
  const char* end = uri.c_str() + uri.size();

  Object trackers(Object::create_list());
  sha1_hash hash;
  bool hashValid = false;
  std::string hash_v2;

  while (pos != end) {
    const char* tagStart = pos;

    while (pos != end && *pos != '=')
      pos++;

    if (pos == end)
      throw input_error("Invalid magnet URI.");

    raw_string tag(tagStart, pos - tagStart);
    pos++;

    // the urn:btmh topic of BEP 52 is only used without an urn:btih, as a hybrid torrent is loaded using SHA-1
    bool is_btih = raw_bencode_equal_c_str(tag, "xt") &&
                   end - pos >= 9 && std::memcmp(pos, "urn:btih:", 9) == 0;

    // hash may be base32 encoded (optional in BEP 0009 and common practice)
    if (is_btih) {
      pos += 9;

      const char* nextPos = parse_base32_sha1(pos, end, hash);

      if (nextPos != NULL) {
        pos       = nextPos;
        hashValid = true;
        continue;
      }
    }

    // everything else, including sometimes the hash, is url encoded.
    std::string decoded;

    while (pos != end) {
      char c = *pos++;
      if (c == '%') {
        if (end - pos < 2)
          throw input_error("Invalid magnet URI.");

        char high = utils::hex_to_value_or_error(pos[0]);
        char low  = utils::hex_to_value_or_error(pos[1]);

        if (high == static_cast<char>(-1) || low == static_cast<char>(-1))
          throw input_error("Invalid magnet URI.");

        c = (high << 4) | low;
        pos += 2;

      } else if (c == '&') {
        break;
      }

      decoded.push_back(c);
    }

    if (is_btih) {
      if (decoded.length() == torrent::sha1_hash::size_data) {
        // url-encoded hash as per magnet URN specs

        hash      = *sha1_hash::cast_from_view_no_check(decoded);
        hashValid = true;

      } else if (decoded.length() == torrent::sha1_hash::size_data * 2) {
        // hex-encoded hash as per BEP 0009

        if (utils::transform_from_hex(decoded, hash) != hash.end())
          throw input_error("Invalid magnet URI.");

        hashValid = true;

      } else {
        throw input_error("Invalid magnet URI.");
      }

    } else if (raw_bencode_equal_c_str(tag, "xt") && decoded.starts_with("urn:btmh:")) {
      hash_v2 = parse_multihash(decoded.substr(9));

    } else if (raw_bencode_equal_c_str(tag, "tr")) {
      trackers.insert_back(Object::create_list()).insert_back(decoded);
    }
    // could also handle "dn" = display name (torrent name), but we can't really use that
  }

  std::string metadata_hash = hashValid ? hash.str() : hash_v2;

  if (metadata_hash.empty())
    throw input_error("Invalid magnet URI.");

  Object& info = b.insert_key("info", Object::create_map());

  info.insert_key("pieces", metadata_hash);
  info.insert_key("name", utils::transform_to_hex_str(metadata_hash.substr(0, sha1_hash::size_data)) + ".meta");
  info.insert_key("meta_download", static_cast<int64_t>(1));

  if (!trackers.as_list().empty()) {
    b.insert_preserve_copy("announce", trackers.as_list().begin()->as_list().begin()->as_string());
    b.insert_preserve_type("announce-list", trackers);
  }
}

} // namespace torrent
