#include "config.h"

#include "test_torrent.h"

#include <array>
#include <cstdio>
#include <cstdlib>
#include <fcntl.h>
#include <fstream>
#include <functional>
#include <limits>
#include <memory>
#include <set>
#include <utility>
#include <vector>
#include <netinet/in.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

#include "manager.h"
#include "data/chunk_list.h"
#include "data/hash_queue.h"
#include "data/hash_checker.h"
#include "download/available_list.h"
#include "download/download_core.h"
#include "download/download_protocol.h"
#include "download/layer_requests.h"
#include "download/piece_layers.h"
#include "helpers/test_main_thread.h"
#include "helpers/test_utils.h"
#include "net/address_list.h"
#include "net/throttle_list.h"
#include "protocol/extensions.h"
#include "protocol/handshake.h"
#include "protocol/handshake_manager.h"
#include "protocol/peer_connection_leech.h"
#include "torrent/common.h"
#include "torrent/data/file.h"
#include "torrent/data/file_list.h"
#include "torrent/download/download.h"
#include "torrent/download_info.h"
#include "torrent/exceptions.h"
#include "torrent/object.h"
#include "torrent/path.h"
#include "torrent/runtime/client_config.h"
#include "torrent/runtime/download_manager.h"
#include "torrent/runtime/network_config.h"
#include "torrent/runtime/runtime.h"
#include "torrent/runtime/socket_manager.h"
#include "torrent/system/poll.h"
#include "torrent/torrent.h"
#include "torrent/tracker/tracker.h"
#include "torrent/utils/functional.h"
#include "torrent/utils/resume.h"
#include "torrent/utils/string_manip.h"
#include "tracker/tracker_list.h"
#include "utils/merkle.h"

CPPUNIT_TEST_SUITE_NAMED_REGISTRATION(test_torrent, "torrent");

namespace {

torrent::runtime::DownloadManager*
downloads() {
  return torrent::runtime::download_manager();
}

std::unique_ptr<torrent::Object>
create_metafile(const std::string& name, int64_t length) {
  auto object = std::make_unique<torrent::Object>(torrent::Object::create_map());
  auto& info = object->insert_key("info", torrent::Object::create_map());
  info.insert_key("name", name);
  info.insert_key("length", length);
  info.insert_key("piece length", int64_t{16384});
  info.insert_key("pieces", std::string(20, '\x01'));
  return object;
}

std::unique_ptr<torrent::Object>
create_magnet(const std::string& uri) {
  auto object = std::make_unique<torrent::Object>(torrent::Object::create_map());
  object->insert_key("magnet-uri", uri);
  return object;
}

std::unique_ptr<torrent::Object>
create_meta_download(const std::string& name, const std::string& hash) {
  auto object = std::make_unique<torrent::Object>(torrent::Object::create_map());
  auto& info = object->insert_key("info", torrent::Object::create_map());
  info.insert_key("meta_download", int64_t{1});
  info.insert_key("name", name);
  info.insert_key("pieces", hash);
  return object;
}

std::string
from_hex(const std::string& hex) {
  std::string result;

  for (size_t i = 0; i < hex.size(); i += 2)
    result.push_back(static_cast<char>(std::stoi(hex.substr(i, 2), nullptr, 16)));

  return result;
}

// The hashes are from the reference creator of BEP 52. The files are filled with their own name:
//
// v2/a    empty
// v2/b/c  20000 bytes, a part of one piece
// v2/b/d  70000 bytes, three pieces
std::unique_ptr<torrent::Object>
create_v2_metafile() {
  auto create_file = [](int64_t length, const std::string& pieces_root) {
      auto  node       = torrent::Object::create_map();
      auto& properties = node.insert_key("", torrent::Object::create_map());
      properties.insert_key("length", length);

      if (length != 0)
        properties.insert_key("pieces root", from_hex(pieces_root));

      return node;
    };

  const std::string root_d = "3fd62380e0d374c1b4b391984eb6f539be020422a74991bc11ef51db1439e275";

  auto  object    = std::make_unique<torrent::Object>(torrent::Object::create_map());
  auto& info      = object->insert_key("info", torrent::Object::create_map());
  auto& file_tree = info.insert_key("file tree", torrent::Object::create_map());
  file_tree.insert_key("a", create_file(0, ""));

  auto& directory = file_tree.insert_key("b", torrent::Object::create_map());
  directory.insert_key("c", create_file(20000, "fab9886f2a960f8c0d5b00b0f5511dcd3ab91684e2e81d30eba845b00e9f4059"));
  directory.insert_key("d", create_file(70000, root_d));

  info.insert_key("meta version", int64_t{2});
  info.insert_key("name", std::string("v2"));
  info.insert_key("piece length", int64_t{32768});

  object->insert_key("piece layers", torrent::Object::create_map())
    .insert_key(from_hex(root_d), from_hex("ff415fe762d3aa88f9a7dc2552b9d33f13cc09cefaec182b5a8aad679f75f846"
                                           "ff415fe762d3aa88f9a7dc2552b9d33f13cc09cefaec182b5a8aad679f75f846"
                                           "efd18e38bffd74becadda84a04abe16d64ced8884f24214282a11ce0faf42c6b"));
  return object;
}

// The same files with the v1 keys, which have a padding file to align the last one.
std::unique_ptr<torrent::Object>
create_hybrid_metafile() {
  auto  object = create_v2_metafile();
  auto& info   = object->get_key("info");
  auto& files  = info.insert_key("files", torrent::Object::create_list());

  auto insert_file = [&files](int64_t length, const std::string& directory, const std::string& name) -> torrent::Object& {
      auto& file = files.insert_back(torrent::Object::create_map());
      file.insert_key("length", length);

      auto& path = file.insert_key("path", torrent::Object::create_list());

      if (!directory.empty())
        path.insert_back(directory);

      path.insert_back(name);
      return file;
    };

  insert_file(0, "", "a");
  insert_file(20000, "b", "c");
  insert_file(12768, ".pad", "12768").insert_key("attr", std::string("p"));
  insert_file(70000, "b", "d");

  info.insert_key("pieces", from_hex("62125951bed0e16e3635036b72402338cd82f759"
                                     "c7d500b3c0d249ad086541d3ab7461159a0f788e"
                                     "c7d500b3c0d249ad086541d3ab7461159a0f788e"
                                     "3f36b8022d909693b692c229d9f532c55fcb5b02"));
  return object;
}

// Removes the download when the scope ends, so a failed assertion does not leave it registered.
struct scoped_download {
  ~scoped_download() {
    if (download.is_valid())
      downloads()->remove(download);
  }

  torrent::download::Download download;
};

// The downloading end of a socket pair, with a peer that has all the chunks.
class leech_connection : public torrent::PeerConnection<torrent::download::Download::CONNECTION_LEECH> {
public:
  leech_connection(torrent::DownloadProtocol* download, int fd) {
    m_download   = download;
    m_extensions = new torrent::ProtocolExtension;

    m_peer_chunks.bitfield()->set_size_bits(download->size_chunks());
    m_peer_chunks.bitfield()->allocate();
    m_peer_chunks.bitfield()->set_all();

    set_file_descriptor(fd);
    m_down.protocol->set_throttle(&m_throttle);
    m_up.protocol->set_throttle(&m_throttle);

    torrent::this_thread::poll()->open(this);
  }

  ~leech_connection() override {
    torrent::this_thread::poll()->remove_and_close(this);
    reset_file_descriptor();
  }

  using PeerConnectionBase::read_hash_reject;
  using PeerConnectionBase::read_hashes;

  void clear_message() { m_down.protocol->buffer()->reset(); }

  void set_message(torrent::ProtocolBase::Protocol command, const torrent::HashRequest& request) {
    m_down.protocol->buffer()->reset();
    m_down.protocol->write_hash_message(command, request, 0);
    m_down.protocol->buffer()->consume(5);
  }

private:
  torrent::ThrottleList m_throttle;
};

std::string
create_hash_message(torrent::ProtocolBase::Protocol command, const torrent::HashRequest& request, const std::string& hashes = "") {
  torrent::ProtocolBase protocol;
  protocol.write_hash_message(command, request, hashes.size());

  return std::string(protocol.buffer()->begin(), protocol.buffer()->end()) + hashes;
}

} // namespace

void
test_torrent::setUp() {
  test_fixture::setUp();
  mock_redirect_defaults();

  // torrent::initialize() needs an open file limit of at least 512.
  rlimit limit{};
  if (getrlimit(RLIMIT_NOFILE, &limit) == 0 && limit.rlim_cur < 1024 && limit.rlim_max >= 1024) {
    limit.rlim_cur = 1024;
    setrlimit(RLIMIT_NOFILE, &limit);
  }

  torrent::initialize_main_thread();
  torrent::initialize();
}

void
test_torrent::tearDown() {
  torrent::cleanup();

  test_fixture::tearDown();
}

void
test_torrent::test_cleanup_removes_downloads() {
  char root_dir[] = "/tmp/libtorrent_test_torrent_XXXXXX";
  CPPUNIT_ASSERT(::mkdtemp(root_dir) != nullptr);

  const std::string data_path = std::string(root_dir) + "/data";
  std::ofstream(data_path) << "data";

  downloads()->add_new(create_magnet("magnet:?xt=urn:btih:" + std::string(40, '1')), 0);
  downloads()->add_new(create_metafile("closed", 1), 0);

  // An open download whose chunk is queued for hashing on the disk thread.
  auto download = downloads()->add_new(create_metafile("data", 4), 0);
  auto lifetime = download.lifetime();
  download.file_list()->set_root_dir(root_dir);
  download.open();

  auto* chunk_list = download.ptr()->chunk_list();
  auto  handle     = chunk_list->get(0, torrent::ChunkList::get_not_hashing);
  CPPUNIT_ASSERT(handle.is_valid());
  auto  release = torrent::utils::scope_guard([&] { chunk_list->release(&handle, torrent::ChunkList::release_default); });
  auto* address = handle.chunk()->front().chunk().begin() + 2;
  auto  result  = downloads()->find_with_chunk_address(address);
  CPPUNIT_ASSERT(result.download.ptr() == download.ptr());
  CPPUNIT_ASSERT_EQUAL(uint32_t(0), result.chunk_index);
  CPPUNIT_ASSERT_EQUAL(uint32_t(2), result.chunk_offset);
  CPPUNIT_ASSERT_EQUAL(uint64_t(2), result.file_offset);
  CPPUNIT_ASSERT_EQUAL(data_path, std::string(result.file_path));
  CPPUNIT_ASSERT(!downloads()->find_with_chunk_address(nullptr).download.is_valid());
  chunk_list->release(&handle, torrent::ChunkList::release_default);
  release.reset();

  download.hash_check(false);
  CPPUNIT_ASSERT(torrent::main_thread::hash_queue_size() == 1);

  // The downloads are still registered, so cleanup() has to remove them itself.
  CPPUNIT_ASSERT_NO_THROW(torrent::cleanup());
  CPPUNIT_ASSERT(lifetime.expired());

  std::remove(data_path.c_str());
  ::rmdir(root_dir);

  // Bring the library up again for tearDown().
  torrent::initialize_main_thread();
  torrent::initialize();
}

void
test_torrent::test_download_lifetime() {
  auto download = downloads()->add_new(create_magnet("magnet:?xt=urn:btih:" + std::string(40, '1')), 0);
  auto retained = download;
  auto lifetime = retained.lifetime();

  CPPUNIT_ASSERT(!lifetime.expired());
  downloads()->remove(download);
  CPPUNIT_ASSERT(lifetime.expired());
}

void
test_torrent::test_download_lifecycle_callbacks() {
  scoped_download added{downloads()->add_new(create_metafile("lifecycle", 1), 0)};
  auto& download = added.download;
  std::vector<int> events;

  download.on_open([&] {
      CPPUNIT_ASSERT(download.info()->is_open());
      CPPUNIT_ASSERT(download.file_list()->front()->is_create_queued());
      events.push_back(1);
      download.close();
    });
  download.on_open([&] { events.push_back(3); });
  download.on_close([&] {
      CPPUNIT_ASSERT(!download.info()->is_open());
      events.push_back(2);
    });

  download.open();
  CPPUNIT_ASSERT(events == std::vector<int>({1, 2, 3}));
  CPPUNIT_ASSERT(!download.info()->is_open());
  download.close();
  CPPUNIT_ASSERT_EQUAL(size_t{3}, events.size());
}

void
test_torrent::test_download_tick_callbacks() {
  std::vector<uint32_t> ticks;
  scoped_download added{downloads()->add_new(create_metafile("tick_callbacks", 1), 0)};
  auto& download = added.download;
  auto* core     = download.ptr();
  auto* queue    = core->protocol()->have_queue();
  queue->emplace_back(torrent::this_thread::cached_time(), 0);
  queue->emplace_back(torrent::this_thread::cached_time() - std::chrono::seconds(601), 0);

  core->context()->do_tick.emplace_back([&](uint32_t tick) { ticks.push_back(tick); });
  core->receive_tick(0);
  CPPUNIT_ASSERT_EQUAL(size_t{1}, ticks.size());
  CPPUNIT_ASSERT_EQUAL(size_t{2}, queue->size());
  uint32_t offset = ticks.front();
  CPPUNIT_ASSERT(offset < 120);

  download.open();
  core->receive_tick(3);
  CPPUNIT_ASSERT_EQUAL(size_t{1}, queue->size());
  core->receive_tick(4);
  core->receive_tick(UINT32_MAX);
  CPPUNIT_ASSERT(ticks == std::vector<uint32_t>({offset, offset + 3, offset + 4, offset - 1}));

  download.close();
  core->receive_tick(8);
  CPPUNIT_ASSERT_EQUAL(size_t{5}, ticks.size());
  CPPUNIT_ASSERT_EQUAL(offset + 8, ticks.back());
}

void
test_torrent::test_download_tick_offsets() {
  std::vector<torrent::download::Download> added;
  std::vector<uint32_t> offsets(32);
  auto cleanup = torrent::utils::scope_guard([&] {
      for (auto& download : added)
        downloads()->remove(download);
    });

  for (size_t i = 0; i < offsets.size(); ++i) {
    added.push_back(downloads()->add_new(create_metafile("tick_offset_" + std::to_string(i), 1), 0));
    auto* core = added.back().ptr();
    core->context()->do_tick.emplace_back([&, i](uint32_t tick) { offsets[i] = tick; });
    core->receive_tick(0);
    CPPUNIT_ASSERT(offsets[i] < 120);
    uint32_t first_offset = offsets[i];
    core->receive_tick(120);
    CPPUNIT_ASSERT_EQUAL(first_offset + 120, offsets[i]);
    offsets[i] -= 120;
  }

  CPPUNIT_ASSERT(std::set<uint32_t>(offsets.begin(), offsets.end()).size() > 1);
}

void
test_torrent::test_download_open_hash_ranges() {
  char root_dir[] = "/tmp/libtorrent_hash_ranges_XXXXXX";
  CPPUNIT_ASSERT(::mkdtemp(root_dir) != nullptr);
  const std::string data_path = std::string(root_dir) + "/open_hash_ranges";
  auto cleanup = torrent::utils::scope_guard([&] {
      std::remove(data_path.c_str());
      ::rmdir(root_dir);
    });

  scoped_download added{downloads()->add_new(create_metafile("open_hash_ranges", 1), 0)};
  auto& download = added.download;
  auto& ranges   = download.ptr()->hash_checker()->hashing_ranges();
  bool observed{};

  download.file_list()->set_root_dir(root_dir);
  download.ptr()->context()->do_open.emplace_back([&](uint32_t) {
      CPPUNIT_ASSERT(ranges.has(0));
      observed = true;
    });
  download.open();
  CPPUNIT_ASSERT(observed);
  CPPUNIT_ASSERT(ranges.has(0));

  ranges.erase(0, 1);
  download.open();
  CPPUNIT_ASSERT(!ranges.has(0));

  download.close();
  download.open();
  CPPUNIT_ASSERT(ranges.has(0));
}

void
test_torrent::test_download_open_file_flags() {
  char root_dir[] = "/tmp/libtorrent_open_flags_XXXXXX";
  CPPUNIT_ASSERT(::mkdtemp(root_dir) != nullptr);
  const std::string data_path = std::string(root_dir) + "/open_flags";
  auto cleanup = torrent::utils::scope_guard([&] {
      std::remove(data_path.c_str());
      ::rmdir(root_dir);
    });

  scoped_download added{downloads()->add_new(create_metafile("open_flags", 1), 0)};
  auto& download = added.download;
  auto* file     = download.file_list()->front().get();
  std::vector<uint32_t> open_flags;

  download.file_list()->set_root_dir(root_dir);
  file->set_flags(torrent::File::flag_prioritize_first);
  download.file_list()->set_max_file_size(0);
  CPPUNIT_ASSERT_THROW(download.open(torrent::runtime::download_open_enable_fallocate), torrent::storage_error);
  CPPUNIT_ASSERT(!file->is_create_queued());
  CPPUNIT_ASSERT(!file->is_resize_queued());
  CPPUNIT_ASSERT(!file->has_flags(torrent::File::flag_fallocate));
  download.file_list()->set_max_file_size(~uint64_t{});

  download.ptr()->context()->do_open.emplace_back([&](uint32_t flags) {
      open_flags.push_back(flags);
      CPPUNIT_ASSERT(file->is_create_queued());
      CPPUNIT_ASSERT(file->is_resize_queued());
      CPPUNIT_ASSERT(file->has_flags(torrent::File::flag_prioritize_first));
      CPPUNIT_ASSERT(file->has_flags(torrent::File::flag_fallocate) ==
                     bool(flags & torrent::runtime::download_open_enable_fallocate));
    });

  download.open(torrent::runtime::download_open_enable_fallocate);
  CPPUNIT_ASSERT(::access(data_path.c_str(), F_OK) != 0);
  download.open();
  CPPUNIT_ASSERT_EQUAL(size_t{1}, open_flags.size());
  CPPUNIT_ASSERT(file->has_flags(torrent::File::flag_fallocate));

  download.close();
  download.open();
  CPPUNIT_ASSERT(open_flags == std::vector<uint32_t>({torrent::runtime::download_open_enable_fallocate, 0}));
  CPPUNIT_ASSERT(!file->has_flags(torrent::File::flag_fallocate));
}

void
test_torrent::test_download_internal_callbacks() {
  std::vector<int> events;
  scoped_download added{downloads()->add_new(create_metafile("internal_callbacks", 1), 0)};
  auto& download = added.download;
  auto* context  = download.ptr()->context();
  int open_flags{};

  context->do_open.emplace_back([&](int flags) {
      open_flags = flags;
      CPPUNIT_ASSERT(download.info()->is_open());
      events.push_back(1);
    });
  context->do_open.emplace_back([&](int flags) {
      CPPUNIT_ASSERT_EQUAL(open_flags, flags);
      events.push_back(2);
    });
  context->do_close.emplace_back([&] {
      CPPUNIT_ASSERT(!download.info()->is_open());
      events.push_back(4);
    });
  context->do_close.emplace_back([&] { events.push_back(5); });
  download.on_open([&] { events.push_back(3); });
  download.on_close([&] { events.push_back(6); });

  download.open();
  download.close();
  CPPUNIT_ASSERT(events == std::vector<int>({1, 2, 3, 4, 5, 6}));
}

void
test_torrent::test_download_close_cleanup() {
  char root_dir[] = "/tmp/libtorrent_close_cleanup_XXXXXX";
  CPPUNIT_ASSERT(::mkdtemp(root_dir) != nullptr);
  const std::string data_path = std::string(root_dir) + "/data";
  auto cleanup = torrent::utils::scope_guard([&] {
      std::remove(data_path.c_str());
      ::rmdir(root_dir);
    });
  std::ofstream(data_path) << "data";

  bool internal_called{};
  scoped_download added{downloads()->add_new(create_metafile("data", 4), 0)};
  auto& download = added.download;
  auto* core     = download.ptr();

  download.file_list()->set_root_dir(root_dir);
  download.open();
  download.hash_check(false);
  CPPUNIT_ASSERT(core->hash_checker()->is_checking());
  CPPUNIT_ASSERT(core->hash_queue()->has(core->data()));

  core->context()->do_close.emplace_back([&, core] {
      if (internal_called)
        return;

      internal_called = true;
      CPPUNIT_ASSERT(!core->hash_checker()->is_checking());
      CPPUNIT_ASSERT(!core->hash_queue()->has(core->data()));
      CPPUNIT_ASSERT(!core->info()->is_open());
      CPPUNIT_ASSERT(core->chunk_list()->empty());
    });
  torrent::download::DownloadContext::dispatch(core->context()->do_close);
  CPPUNIT_ASSERT(internal_called);
  torrent::download::DownloadContext::dispatch(core->context()->do_close_final);
  downloads()->remove(download);
  added.download = torrent::download::Download();
}

void
test_torrent::test_download_initial_hash_results() {
  char root_dir[] = "/tmp/libtorrent_hash_results_XXXXXX";
  CPPUNIT_ASSERT(::mkdtemp(root_dir) != nullptr);
  auto cleanup = torrent::utils::scope_guard([&] {
      std::remove((std::string(root_dir) + "/matching").c_str());
      std::remove((std::string(root_dir) + "/mismatching").c_str());
      ::rmdir(root_dir);
    });

  for (bool matches : {true, false}) {
    std::string name = matches ? "matching" : "mismatching";
    std::ofstream(std::string(root_dir) + "/" + name) << "data";
    auto object = create_metafile(name, 4);

    if (matches)
      object->get_key("info").get_key("pieces") = std::string("\xa1\x7c\x9a\xaa\x61\xe8\x0a\x1b\xf7\x1d\x0d\x85\x0a\xf4\xe5\xba\xa9\x80\x0b\xbd", 20);

    scoped_download added{downloads()->add_new(std::move(object), 0)};
    auto& download = added.download;
    int notifications{};

    download.ptr()->data()->slot_initial_hash() = [&] {
        CPPUNIT_ASSERT(download.is_hash_checked());
        CPPUNIT_ASSERT_EQUAL(uint32_t(matches), download.file_list()->completed_chunks());
        ++notifications;
      };
    download.file_list()->set_root_dir(root_dir);
    download.open();
    download.hash_check(false);

    CPPUNIT_ASSERT(wait_for_true([&] {
        TestMainThread::process_main_events();
        return notifications != 0;
      }));
    CPPUNIT_ASSERT_EQUAL(1, notifications);
  }
}

void
test_torrent::test_download_protocol_callbacks() {
  char root_dir[] = "/tmp/libtorrent_partial_callbacks_XXXXXX";
  CPPUNIT_ASSERT(::mkdtemp(root_dir) != nullptr);
  const std::string data_path = std::string(root_dir) + "/main_callbacks";
  auto cleanup = torrent::utils::scope_guard([&] {
      std::remove(data_path.c_str());
      ::rmdir(root_dir);
    });

  int partially_done{};
  int partially_restarted{};
  scoped_download added{downloads()->add_new(create_metafile("main_callbacks", 1), 0)};
  auto& download = added.download;
  auto* core     = download.ptr();

  CPPUNIT_ASSERT(core->data() == core->file_list()->data());

  core->data()->slot_partially_done()      = [&] { ++partially_done; };
  core->data()->slot_partially_restarted() = [&] { ++partially_restarted; };
  download.file_list()->set_root_dir(root_dir);
  download.open();
  download.set_bitfield(false);
  CPPUNIT_ASSERT(download.hash_check(true));
  TestMainThread::process_main_events();
  download.start();

  auto* file = download.file_list()->front().get();
  file->set_priority(torrent::PRIORITY_OFF);
  download.update_priorities();
  CPPUNIT_ASSERT_EQUAL(0, partially_done);
  file->set_priority(torrent::PRIORITY_NORMAL);
  download.update_priorities();
  file->set_priority(torrent::PRIORITY_OFF);
  download.update_priorities();
  TestMainThread::process_main_events();
  CPPUNIT_ASSERT_EQUAL(1, partially_done);
  CPPUNIT_ASSERT_EQUAL(0, partially_restarted);

  file->set_priority(torrent::PRIORITY_NORMAL);
  download.update_priorities();
  TestMainThread::process_main_events();
  CPPUNIT_ASSERT_EQUAL(1, partially_restarted);

  file->set_priority(torrent::PRIORITY_OFF);
  download.update_priorities();
  download.close();
  TestMainThread::process_main_events();
  CPPUNIT_ASSERT_EQUAL(1, partially_done);
  CPPUNIT_ASSERT_EQUAL(1, partially_restarted);

  download.open();
  bool close_final_called{};
  bool storage_error_called{};
  core->context()->do_close_final.emplace_back([&] { close_final_called = true; });
  core->context()->do_storage_error.emplace_back([&] {
      CPPUNIT_ASSERT(close_final_called);
      CPPUNIT_ASSERT(!download.info()->is_open());
      CPPUNIT_ASSERT(!download.c_tracker_controller().is_active());
      storage_error_called = true;
    });
  core->chunk_list()->slot_storage_error()("test storage error");
  CPPUNIT_ASSERT(storage_error_called);
  CPPUNIT_ASSERT(!download.info()->is_active());
  CPPUNIT_ASSERT(!download.info()->is_open());
  CPPUNIT_ASSERT(!download.c_tracker_controller().is_active());
  downloads()->remove(download);
  added.download = torrent::download::Download();
  TestMainThread::process_main_events();
  CPPUNIT_ASSERT_EQUAL(1, partially_done);
}

void
test_torrent::test_download_tracker_callbacks_cleanup() {
  char root_dir[] = "/tmp/libtorrent_tracker_cleanup_XXXXXX";
  CPPUNIT_ASSERT(::mkdtemp(root_dir) != nullptr);
  const std::string data_path = std::string(root_dir) + "/data";
  auto cleanup = torrent::utils::scope_guard([&] {
      std::remove(data_path.c_str());
      ::rmdir(root_dir);
    });

  scoped_download added{downloads()->add_new(create_metafile("data", 1), 0)};
  auto& download = added.download;
  auto* protocol = download.ptr()->protocol();
  auto* trackers = protocol->tracker_list();
  int successes{};
  std::string failure;

  download.info()->signal_tracker_success().emplace_back([&] { ++successes; });
  download.info()->signal_tracker_failed().emplace_back([&](const std::string& msg) { failure = msg; });
  download.tracker_controller().add_extra_tracker(0, "http://example.invalid/announce");
  auto tracker = download.c_tracker_controller().at(0);
  torrent::AddressList addresses;
  addresses.parse_address_compact(std::string("\x01\x02\x03\x04\x1a\xe1", 6));

  trackers->receive_success(tracker, &addresses);
  torrent::AddressList empty_addresses;
  trackers->receive_new_peers(&empty_addresses);
  CPPUNIT_ASSERT_EQUAL(2, successes);
  trackers->receive_failed(tracker, "test failure");
  CPPUNIT_ASSERT_EQUAL(std::string("test failure"), failure);
  CPPUNIT_ASSERT_EQUAL(uint32_t{1}, download.peer_list()->available_list_size());
  download.peer_list()->available_list()->pop_random();

  download.file_list()->set_root_dir(root_dir);
  download.open();
  download.set_bitfield(true);
  CPPUNIT_ASSERT(download.hash_check(true));
  download.ptr()->hash_checker()->confirm_checked();
  download.start(torrent::runtime::download_start_skip_tracker);
  CPPUNIT_ASSERT(download.c_tracker_controller().is_active());

  bool cleanup_called{};
  bool trackers_cleared{};
  bool controller_removed{};
  download.ptr()->context()->do_cleanup.emplace_back([&] {
      cleanup_called     = true;
      trackers_cleared   = trackers->empty();
      controller_removed = !protocol->tracker_controller().is_valid();
    });

  downloads()->remove(download);
  added.download = torrent::download::Download();
  CPPUNIT_ASSERT(cleanup_called);
  CPPUNIT_ASSERT(trackers_cleared);
  CPPUNIT_ASSERT(controller_removed);

  scoped_download replacement{downloads()->add_new(create_metafile("data", 1), 0)};
  CPPUNIT_ASSERT(replacement.download.c_tracker_controller().is_valid());
}

void
test_torrent::test_download_lifecycle_removal() {
  auto download = downloads()->add_new(create_metafile("lifecycle_remove", 1), 0);
  auto lifetime = download.lifetime();
  auto captured = std::make_shared<int>();
  std::weak_ptr<int> captured_lifetime = captured;
  bool called{};

  download.on_close([captured] {});
  captured.reset();
  download.on_open([&] { downloads()->remove(download); });
  download.on_open([&] { called = true; });
  download.open();

  CPPUNIT_ASSERT(lifetime.expired());
  CPPUNIT_ASSERT(captured_lifetime.expired());
  CPPUNIT_ASSERT(!called);

  auto closing = downloads()->add_new(create_metafile("lifecycle_close_remove", 1), 0);
  auto close_lifetime = closing.lifetime();
  closing.open();
  closing.on_close([&] { downloads()->remove(closing); });
  closing.on_close([&] { called = true; });
  closing.close();

  CPPUNIT_ASSERT(close_lifetime.expired());
  CPPUNIT_ASSERT(!called);
}

void
test_torrent::test_download_start_stop_callbacks() {
  std::vector<int> events;
  scoped_download added{downloads()->add_new(create_metafile("start_stop", 1), 0)};
  auto& download = added.download;
  auto* context  = download.ptr()->context();

  download.open();
  download.set_bitfield(true);
  CPPUNIT_ASSERT(download.hash_check(true));
  download.ptr()->hash_checker()->confirm_checked();

  context->do_start.emplace_back([&](int flags) {
      CPPUNIT_ASSERT_EQUAL(0, flags);
      CPPUNIT_ASSERT(download.info()->is_active());
      CPPUNIT_ASSERT(download.c_tracker_controller().is_active());
      events.push_back(1);
    });
  context->do_stop.emplace_back([&](uint32_t) {
      CPPUNIT_ASSERT(!download.info()->is_active());
      CPPUNIT_ASSERT(!download.c_tracker_controller().is_active());
      events.push_back(3);
    });
  download.on_start([&] {
      CPPUNIT_ASSERT(download.info()->is_active());
      events.push_back(2);
    });
  download.on_stop([&] {
      CPPUNIT_ASSERT(!download.info()->is_active());
      events.push_back(4);
    });
  download.on_close([&] {
      CPPUNIT_ASSERT(!download.info()->is_open());
      events.push_back(5);
    });

  download.start();
  download.start();
  download.stop();
  download.stop();
  download.start();
  download.close();
  download.close();

  CPPUNIT_ASSERT(events == std::vector<int>({1, 2, 3, 4, 1, 2, 3, 4, 5}));
  downloads()->remove(download);
  added.download = torrent::download::Download();
  CPPUNIT_ASSERT(events == std::vector<int>({1, 2, 3, 4, 1, 2, 3, 4, 5}));
}

void
test_torrent::test_download_start_stop_removal() {
  bool start_called{};
  bool stopped_during_removal{};
  int start_stop_count{};
  scoped_download starting{downloads()->add_new(create_metafile("start_remove", 1), 0)};
  auto start_lifetime = starting.download.lifetime();

  starting.download.open();
  starting.download.set_bitfield(true);
  CPPUNIT_ASSERT(starting.download.hash_check(true));
  starting.download.ptr()->hash_checker()->confirm_checked();
  starting.download.ptr()->context()->do_stop.emplace_back([&](uint32_t) { ++start_stop_count; });
  starting.download.on_stop([&] { stopped_during_removal = true; });
  starting.download.on_start([&] { downloads()->remove(starting.download); });
  starting.download.on_start([&] { start_called = true; });
  starting.download.start();
  starting.download = torrent::download::Download();

  CPPUNIT_ASSERT(start_lifetime.expired());
  CPPUNIT_ASSERT(!start_called);
  CPPUNIT_ASSERT(!stopped_during_removal);
  CPPUNIT_ASSERT_EQUAL(1, start_stop_count);

  bool stop_called{};
  int stop_stop_count{};
  scoped_download stopping{downloads()->add_new(create_metafile("stop_remove", 1), 0)};
  auto stop_lifetime = stopping.download.lifetime();

  stopping.download.open();
  stopping.download.set_bitfield(true);
  CPPUNIT_ASSERT(stopping.download.hash_check(true));
  stopping.download.ptr()->hash_checker()->confirm_checked();
  stopping.download.start();
  stopping.download.ptr()->context()->do_stop.emplace_back([&](uint32_t) { ++stop_stop_count; });
  stopping.download.on_stop([&] { downloads()->remove(stopping.download); });
  stopping.download.on_stop([&] { stop_called = true; });
  stopping.download.stop();
  stopping.download = torrent::download::Download();

  CPPUNIT_ASSERT(stop_lifetime.expired());
  CPPUNIT_ASSERT(!stop_called);
  CPPUNIT_ASSERT_EQUAL(1, stop_stop_count);
}

void
test_torrent::test_download_initial_seeding() {
  char root_dir[] = "/tmp/libtorrent_initial_seed_XXXXXX";
  CPPUNIT_ASSERT(::mkdtemp(root_dir) != nullptr);
  const std::string complete_path   = std::string(root_dir) + "/complete";
  const std::string incomplete_path = std::string(root_dir) + "/incomplete";
  auto cleanup = torrent::utils::scope_guard([&] {
      std::remove(complete_path.c_str());
      std::remove(incomplete_path.c_str());
      ::rmdir(root_dir);
    });

  using download_type = torrent::download::Download;
  scoped_download complete{downloads()->add_new(create_metafile("complete", 1), 0)};
  auto& seeded = complete.download;
  seeded.file_list()->set_root_dir(root_dir);
  seeded.open();
  seeded.set_bitfield(true);
  CPPUNIT_ASSERT(seeded.hash_check(true));
  seeded.ptr()->hash_checker()->confirm_checked();
  seeded.set_connection_type(download_type::CONNECTION_INITIAL_SEED);
  seeded.start();
  CPPUNIT_ASSERT(seeded.connection_type() == download_type::CONNECTION_INITIAL_SEED);
  CPPUNIT_ASSERT(seeded.ptr()->protocol()->initial_seeding() != nullptr);
  seeded.info()->mutable_up_rate()->insert(120);
  torrent::download::DownloadContext::dispatch(seeded.ptr()->context()->do_tick, 1);
  CPPUNIT_ASSERT(seeded.info()->seeding_duration() == torrent::Manager::tick_interval);
  CPPUNIT_ASSERT(seeded.info()->downloading_duration() == std::chrono::seconds{});
  CPPUNIT_ASSERT(seeded.info()->last_active_time() == torrent::this_thread::cached_seconds());
  seeded.stop();
  CPPUNIT_ASSERT(seeded.ptr()->protocol()->initial_seeding() == nullptr);
  torrent::download::DownloadContext::dispatch(seeded.ptr()->context()->do_tick, 1);
  CPPUNIT_ASSERT(seeded.info()->seeding_duration() == torrent::Manager::tick_interval);
  seeded.start();
  CPPUNIT_ASSERT(seeded.ptr()->protocol()->initial_seeding() != nullptr);
  seeded.stop();

  scoped_download incomplete{downloads()->add_new(create_metafile("incomplete", 1), 0)};
  auto& missing = incomplete.download;
  missing.file_list()->set_root_dir(root_dir);
  missing.open();
  missing.set_bitfield(false);
  CPPUNIT_ASSERT(missing.hash_check(true));
  missing.ptr()->hash_checker()->confirm_checked();
  missing.set_connection_type(download_type::CONNECTION_INITIAL_SEED);
  missing.start();
  CPPUNIT_ASSERT(missing.connection_type() == download_type::CONNECTION_SEED);
  CPPUNIT_ASSERT(missing.ptr()->protocol()->initial_seeding() == nullptr);
  torrent::download::DownloadContext::dispatch(missing.ptr()->context()->do_tick, 1);
  CPPUNIT_ASSERT(missing.info()->downloading_duration() == torrent::Manager::tick_interval);
  CPPUNIT_ASSERT(missing.info()->seeding_duration() == std::chrono::seconds{});
  CPPUNIT_ASSERT(missing.info()->last_active_time() == std::chrono::seconds{});
  CPPUNIT_ASSERT_THROW(missing.set_connection_type(download_type::CONNECTION_INITIAL_SEED), torrent::input_error);
}

void
test_torrent::test_download_start_wanted_chunks() {
  char root_dir[] = "/tmp/libtorrent_start_wanted_XXXXXX";
  CPPUNIT_ASSERT(::mkdtemp(root_dir) != nullptr);
  const std::string data_path = std::string(root_dir) + "/wanted";
  auto cleanup = torrent::utils::scope_guard([&] {
      std::remove(data_path.c_str());
      ::rmdir(root_dir);
    });

  scoped_download added{downloads()->add_new(create_metafile("wanted", 1), 0)};
  auto& download = added.download;
  download.file_list()->set_root_dir(root_dir);
  download.open();
  download.set_bitfield(true);
  CPPUNIT_ASSERT(download.hash_check(true));
  download.ptr()->hash_checker()->confirm_checked();
  download.set_connection_type(torrent::download::Download::CONNECTION_INITIAL_SEED);

  auto* bitfield = const_cast<torrent::Bitfield*>(download.data()->completed_bitfield());
  bitfield->unset_all();
  CPPUNIT_ASSERT_THROW(download.start(), torrent::internal_error);
  CPPUNIT_ASSERT(!download.info()->is_active());
  CPPUNIT_ASSERT(!download.c_tracker_controller().is_active());
  CPPUNIT_ASSERT(download.connection_type() == torrent::download::Download::CONNECTION_INITIAL_SEED);
  CPPUNIT_ASSERT(download.ptr()->protocol()->initial_seeding() == nullptr);
  bitfield->set_all();
  download.start();
  CPPUNIT_ASSERT(download.ptr()->protocol()->initial_seeding() != nullptr);
}

void
test_torrent::test_meta_download_trust_and_name() {
  auto config = torrent::runtime::client_config();
  const bool previous_utf8 = config->file_name_allow_legacy_utf8();
  auto restore = torrent::utils::scope_guard([=]() {
      config->set_file_name_allow_legacy_utf8(previous_utf8);
    });

  const std::string hash(20, '\x55');
  const std::string name = std::string(40, '5') + ".meta";

  {
    auto object = create_meta_download(name, hash);
    object->insert_key("magnet-uri", "magnet:?xt=urn:btih:" + std::string(40, '5'));
    CPPUNIT_ASSERT_THROW(downloads()->add_new(std::move(object), 0), torrent::input_error);
  }

  {
    auto object = create_metafile("ordinary", 1);
    object->get_key("info").insert_key("meta_download", int64_t{0});
    CPPUNIT_ASSERT_THROW(downloads()->add_new(std::move(object), 0), torrent::input_error);
  }

  for (const auto& invalid : {std::string(40, '5') + ".torrent", std::string(40, '6') + ".meta",
                              std::string(40, '5'), std::string("5.meta"), name + ".torrent"}) {
    auto object = create_meta_download(invalid, hash);
    CPPUNIT_ASSERT_THROW_MESSAGE(invalid, downloads()->add_session(std::move(object), 0), torrent::input_error);
  }

  for (bool allow_utf8 : {false, true}) {
    config->set_file_name_allow_legacy_utf8(allow_utf8);
    auto object = create_meta_download(name, hash);
    object->get_key("info").insert_key("name.utf-8", std::string(40, '5') + ".torrent");

    if (allow_utf8) {
      CPPUNIT_ASSERT_THROW(downloads()->add_session(std::move(object), 0), torrent::input_error);
    } else {
      scoped_download added{downloads()->add_session(std::move(object), 0)};
      CPPUNIT_ASSERT_EQUAL(name, added.download.file_list()->front()->path()->front().str());
    }
  }

  scoped_download added{downloads()->add_new(create_magnet("magnet:?xt=urn:btih:" + std::string(40, '5')), 0)};
  auto reloaded = std::make_unique<torrent::Object>(*added.download.bencode());
  downloads()->remove(added.download);
  added.download = torrent::download::Download();

  CPPUNIT_ASSERT_THROW(downloads()->add_new(std::make_unique<torrent::Object>(*reloaded), 0), torrent::input_error);
  added.download = downloads()->add_session(std::move(reloaded), 0);
  CPPUNIT_ASSERT(added.download.info()->is_meta_download());
  CPPUNIT_ASSERT_EQUAL(hash, added.download.info()->hash().str());

  added.download.ptr()->set_metadata_size(1024);
  CPPUNIT_ASSERT_EQUAL(uint64_t{1024}, added.download.file_list()->size_bytes());
  CPPUNIT_ASSERT_EQUAL(size_t{1024}, added.download.info()->metadata_size());
  CPPUNIT_ASSERT_THROW(added.download.ptr()->set_metadata_size(1025), torrent::communication_error);
}

void
test_torrent::test_download_add_zero_info_hash() {
  const std::string zero_magnets[] = {
    "magnet:?xt=urn:btih:" + std::string(40, '0'),
    "magnet:?xt=urn:btih:" + std::string(32, 'A'),
    // A tag runs to the next '=', so "&xt" is not an exact topic and the zero hash is kept.
    "magnet:?xt=urn:btih:" + std::string(40, '0') + "&&xt=urn:btih:" + std::string(40, '1'),
  };

  for (const auto& uri : zero_magnets) {
    auto object = create_magnet(uri);
    CPPUNIT_ASSERT_THROW_MESSAGE(uri, downloads()->add_new(std::move(object), 0), torrent::input_error);
  }

  auto meta_download = create_meta_download(std::string(40, '0') + ".meta", std::string(20, '\0'));

  CPPUNIT_ASSERT_THROW(downloads()->add_session(std::move(meta_download), 0), torrent::input_error);

  // Only an all-zero hash is refused.
  const std::pair<std::string, std::string> valid_magnets[] = {
    { "magnet:?xt=urn:btih:" + std::string(38, '0') + "01", std::string(19, '\0') + '\x01' },
    { "magnet:?xt=urn:btih:" + std::string(40, '1'), std::string(20, '\x11') },
  };

  for (const auto& [uri, hash] : valid_magnets) {
    torrent::download::Download download;

    CPPUNIT_ASSERT_NO_THROW_MESSAGE(uri, download = downloads()->add_new(create_magnet(uri), 0));
    CPPUNIT_ASSERT_MESSAGE(uri, download.info()->hash().str() == hash);
    downloads()->remove(download);
  }
}

void
test_torrent::test_download_find_unknown_hash() {
  auto hash = std::string(20, '\x33');

  scoped_download added{downloads()->add_new(create_magnet("magnet:?xt=urn:btih:" + std::string(40, '3')), 0)};
  CPPUNIT_ASSERT(downloads()->find(hash) != downloads()->end());
  CPPUNIT_ASSERT(downloads()->find(hash)->get() == added.download.ptr());

  downloads()->remove(added.download);
  added.download = torrent::download::Download();

  CPPUNIT_ASSERT(downloads()->find(hash) == downloads()->end());
  CPPUNIT_ASSERT(downloads()->find(std::string(20, '\x44')) == downloads()->end());
}

void
test_torrent::test_download_find_wrong_size() {
  scoped_download added{downloads()->add_new(create_magnet("magnet:?xt=urn:btih:" + std::string(38, '3') + "00"), 0)};

  // The terminating null of a 19 byte string would complete this hash.
  CPPUNIT_ASSERT(downloads()->find(std::string(19, '\x33')) == downloads()->end());
  CPPUNIT_ASSERT(downloads()->find(std::string(38, '3') + "00") == downloads()->end());
  CPPUNIT_ASSERT(downloads()->find(std::string()) == downloads()->end());
  // A longer string that starts with the registered hash.
  CPPUNIT_ASSERT(downloads()->find(std::string(19, '\x33') + std::string(1, '\0') + "x") == downloads()->end());
}

void
test_torrent::test_scope_guard() {
  std::string calls;

  {
    auto guard = torrent::utils::scope_guard([&] { calls += 'a'; });
    guard.append([&] { calls += 'b'; });
  }
  CPPUNIT_ASSERT_EQUAL(std::string("ba"), calls);

  {
    auto guard = torrent::utils::scope_guard([&] { calls += 'c'; });
    guard.append([&] { calls += 'd'; });
    guard.reset();
    guard.append([&] { calls += 'e'; });
  }
  CPPUNIT_ASSERT_EQUAL(std::string("bae"), calls);
}

void
test_torrent::test_download_manager_order() {
  auto* download_manager = torrent::runtime::download_manager();
  scoped_download first {download_manager->add_new(create_magnet("magnet:?xt=urn:btih:" + std::string(40, '1')), 0)};
  scoped_download second{download_manager->add_new(create_magnet("magnet:?xt=urn:btih:" + std::string(40, '2')), 0)};
  scoped_download third {download_manager->add_new(create_magnet("magnet:?xt=urn:btih:" + std::string(40, '3')), 0)};
  scoped_download binary{download_manager->add_new(create_magnet("magnet:?xt=urn:btih:" + std::string(38, '0') + "01"), 0)};

  CPPUNIT_ASSERT_THROW(download_manager->add_new(create_magnet("magnet:?xt=urn:btih:" + std::string(40, '2')), 0), torrent::input_error);
  CPPUNIT_ASSERT(download_manager->find(std::string(20, '\x22')) != download_manager->end());
  CPPUNIT_ASSERT(download_manager->find(std::string(20, '\x22'))->get() == second.download.ptr());
  CPPUNIT_ASSERT(download_manager->find(std::string(19, '\0') + '\x01') != download_manager->end());
  CPPUNIT_ASSERT(download_manager->find(std::string(19, '\0') + '\x01')->get() == binary.download.ptr());

  download_manager->remove(second.download);
  second.download = torrent::download::Download();
  CPPUNIT_ASSERT(download_manager->find(std::string(20, '\x22')) == download_manager->end());
  second.download = download_manager->add_new(create_magnet("magnet:?xt=urn:btih:" + std::string(40, '2')), 0);

  CPPUNIT_ASSERT_EQUAL(size_t(4), download_manager->size());
  auto itr = download_manager->begin();
  CPPUNIT_ASSERT((itr++)->get() == first.download.ptr());
  CPPUNIT_ASSERT((itr++)->get() == third.download.ptr());
  CPPUNIT_ASSERT((itr++)->get() == binary.download.ptr());
  CPPUNIT_ASSERT(itr->get() == second.download.ptr());
}

void
test_torrent::test_runtime_download_manager() {
  auto* download_manager = torrent::runtime::download_manager();
  auto  object           = create_magnet("magnet:?xt=urn:btih:" + std::string(40, '7'));
  auto  download         = download_manager->add_new(std::move(object), 0);
  scoped_download guard{download};
  const std::string hash(20, '\x77');

  CPPUNIT_ASSERT(download.is_valid());
  CPPUNIT_ASSERT(download_manager->find(hash) != download_manager->end());
  CPPUNIT_ASSERT(download_manager->find(hash)->get() == download.ptr());
  CPPUNIT_ASSERT(download_manager->find_or_throw(download.info()->hash())->get() == download.ptr());
  CPPUNIT_ASSERT(download_manager->find(std::string(19, '\x77')) == download_manager->end());
  CPPUNIT_ASSERT_THROW(download_manager->add_new(create_magnet("magnet:?xt=urn:btih:" + std::string(40, '7')), 0), torrent::input_error);
  CPPUNIT_ASSERT_THROW(download_manager->add_new(nullptr, 0), torrent::input_error);

  CPPUNIT_ASSERT_EQUAL(size_t(1), download_manager->size());
  CPPUNIT_ASSERT(download_manager->begin()->get() == download.ptr());
  download_manager->set_priority(download, 2);
  CPPUNIT_ASSERT_EQUAL(uint32_t(2), download_manager->priority(download));

  auto session = std::make_unique<torrent::Object>(*download.bencode());
  download_manager->remove(download);
  guard.download = torrent::download::Download();
  CPPUNIT_ASSERT(download_manager->find(hash) == download_manager->end());
  CPPUNIT_ASSERT_THROW(download_manager->find_or_throw(*torrent::sha1_hash::cast_from_view_or_throw(hash)), torrent::internal_error);

  guard.download = download_manager->add_session(std::move(session), 0);
  CPPUNIT_ASSERT(download_manager->find(hash) != download_manager->end());
  CPPUNIT_ASSERT(download_manager->find(hash)->get() == guard.download.ptr());
}

void
test_torrent::test_download_handshake_lookup() {
  scoped_download guard{downloads()->add_new(create_magnet("magnet:?xt=urn:btih:" + std::string(38, '0') + "01"), 0)};
  auto* handshake_manager = torrent::manager->handshake_manager();
  auto* protocol          = guard.download.ptr()->protocol();
  auto  hash              = guard.download.info()->hash().str();
  auto  obfuscated        = guard.download.info()->hash_obfuscated().str();
  auto  missing           = std::string(20, '\x44');

  CPPUNIT_ASSERT(handshake_manager->download_info(hash.data()) == protocol);
  CPPUNIT_ASSERT(handshake_manager->download_info_obfuscated(obfuscated.data()) == protocol);
  CPPUNIT_ASSERT(handshake_manager->download_info(missing.data()) == nullptr);
  CPPUNIT_ASSERT(handshake_manager->download_info_obfuscated(missing.data()) == nullptr);

  downloads()->remove(guard.download);
  guard.download = torrent::download::Download();

  CPPUNIT_ASSERT(handshake_manager->download_info(hash.data()) == nullptr);
  CPPUNIT_ASSERT(handshake_manager->download_info_obfuscated(obfuscated.data()) == nullptr);
}

void
test_torrent::test_download_handshake_count() {
  mock_redirect(torrent::fd__connect, std::function<int(int, const sockaddr*, socklen_t)>(
      [](int, const sockaddr*, socklen_t) { return 0; }));

  scoped_download first{downloads()->add_new(create_magnet("magnet:?xt=urn:btih:" + std::string(40, '1')), 0)};
  scoped_download second{downloads()->add_new(create_magnet("magnet:?xt=urn:btih:" + std::string(40, '2')), 0)};
  auto* handshake_manager = torrent::manager->handshake_manager();

  sockaddr_in address{};
  address.sin_family      = AF_INET;
  address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  address.sin_port        = htons(40101);

  handshake_manager->add_outgoing(reinterpret_cast<sockaddr*>(&address), first.download.ptr()->protocol());
  address.sin_port = htons(40102);
  handshake_manager->add_outgoing(reinterpret_cast<sockaddr*>(&address), first.download.ptr()->protocol());
  address.sin_port = htons(40103);
  handshake_manager->add_outgoing(reinterpret_cast<sockaddr*>(&address), second.download.ptr()->protocol());

  CPPUNIT_ASSERT_EQUAL(uint32_t{2}, first.download.info()->size_handshakes());
  CPPUNIT_ASSERT_EQUAL(uint32_t{1}, second.download.info()->size_handshakes());

  handshake_manager->erase_download(first.download.ptr()->protocol());
  CPPUNIT_ASSERT_EQUAL(uint32_t{}, first.download.info()->size_handshakes());
  CPPUNIT_ASSERT_EQUAL(uint32_t{1}, second.download.info()->size_handshakes());

  handshake_manager->clear();
  CPPUNIT_ASSERT_EQUAL(uint32_t{}, second.download.info()->size_handshakes());
}

void
test_torrent::test_download_incoming_handshake_count() {
  mock_redirect(torrent::fd__setsockopt_int, std::function<int(int, int, int, int)>(
      [](int, int, int, int) { return 0; }));

  scoped_download added{downloads()->add_new(create_metafile("incoming", 1), 0)};
  auto* handshake_manager = torrent::manager->handshake_manager();
  auto* info              = added.download.ptr()->info();
  auto cleanup = torrent::utils::scope_guard([&] {
      handshake_manager->clear();
      info->unset_flags(torrent::DownloadInfo::flag_active);
    });

  info->set_flags(torrent::DownloadInfo::flag_active);
  torrent::runtime::network_config()->set_encryption_modes(torrent::ENCRYPTION_MODE_DENY, torrent::ENCRYPTION_MODE_DENY);

  int sockets[2];
  CPPUNIT_ASSERT_EQUAL(0, ::socketpair(AF_UNIX, SOCK_STREAM, 0, sockets));
  auto close_sockets = torrent::utils::scope_guard([&] {
      if (sockets[0] != -1)
        ::close(sockets[0]);
      ::close(sockets[1]);
    });

  sockaddr_in address{};
  address.sin_family      = AF_INET;
  address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  address.sin_port        = htons(40104);

  auto handshake = std::make_unique<torrent::Handshake>();
  auto* ptr      = handshake.get();
  bool opened = torrent::runtime::socket_manager()->open_event_or_cleanup(ptr, torrent::runtime::category_generic, [&] {
      handshake_manager->add_incoming(handshake, sockets[0], reinterpret_cast<sockaddr*>(&address));
    }, {});
  CPPUNIT_ASSERT(opened);
  sockets[0] = -1;
  CPPUNIT_ASSERT_EQUAL(uint32_t{}, info->size_handshakes());

  std::string message(1, char{19});
  message += "BitTorrent protocol";
  message += std::string(8, '\0');
  message += info->hash().str();
  CPPUNIT_ASSERT_EQUAL(static_cast<ssize_t>(message.size()), ::write(sockets[1], message.data(), message.size()));
  ptr->event_read();
  CPPUNIT_ASSERT_EQUAL(uint32_t{1}, info->size_handshakes());

  handshake_manager->receive_failed(ptr, torrent::Handshake::handshake_failed, torrent::Handshake::e_handshake_network_read_error);
  CPPUNIT_ASSERT_EQUAL(uint32_t{}, info->size_handshakes());
}

void
test_torrent::test_resume_extra_tracker() {
  const std::string url = "http://example.com/announce";

  auto              first_save  = torrent::Object::create_map();
  auto              second_save = torrent::Object::create_map();

  {
    scoped_download added{downloads()->add_new(create_metafile("resume", 1), 0)};
    added.download.tracker_controller().add_extra_tracker(1, url);
    torrent::resume_save_tracker_settings(added.download, first_save);
  }

  {
    scoped_download added{downloads()->add_new(create_metafile("resume", 1), 0)};
    torrent::resume_load_tracker_settings(added.download, first_save);
    torrent::resume_save_tracker_settings(added.download, second_save);
  }

  scoped_download added{downloads()->add_new(create_metafile("resume", 1), 0)};
  torrent::resume_load_tracker_settings(added.download, second_save);

  auto tracker = added.download.tracker_controller().c_find_if([&url](const auto& t) { return t.url() == url; });

  CPPUNIT_ASSERT(tracker.is_valid());
  CPPUNIT_ASSERT(tracker.is_extra_tracker());
  CPPUNIT_ASSERT(tracker.group() == 1);
}

void
test_torrent::test_resume_extra_tracker_unavailable() {
  auto  resume = torrent::Object::create_map();
  auto& entry  = resume.insert_key("trackers", torrent::Object::create_map()).insert_key("dht://", torrent::Object::create_map());

  entry.insert_key("extra_tracker", int64_t{1});
  entry.insert_key("group", int64_t{0});

  scoped_download added{downloads()->add_new(create_metafile("resume", 1), 0)};

  CPPUNIT_ASSERT_THROW(added.download.tracker_controller().add_extra_tracker(0, "dht://"), torrent::input_error);
  CPPUNIT_ASSERT_NO_THROW(torrent::resume_load_tracker_settings(added.download, resume));
  CPPUNIT_ASSERT(added.download.tracker_controller().size() == 0);
}

void
test_torrent::test_single_file_name_utf8() {
  auto config = torrent::runtime::client_config();
  const bool previous_utf8 = config->file_name_allow_legacy_utf8();
  const bool previous_sanitized = config->torrent_name_use_sanitized();
  const auto previous_replace = config->file_name_replace_slash();
  auto restore = torrent::utils::scope_guard([=]() {
      config->set_file_name_allow_legacy_utf8(previous_utf8);
      config->set_torrent_name_use_sanitized(previous_sanitized);
      config->set_file_name_replace_slash(previous_replace);
    });

  const std::string legacy = "episode-\xF1\xE5\xF0\xE8\xFF.mkv";
  const std::string utf8 = "episode-\xD1\x81\xD0\xB5\xD1\x80\xD0\xB8\xD1\x8F.mkv";
  struct name_case {
    std::string name;
    std::string alias;
    std::string raw_path;
    std::string alias_path;
  };
  const name_case cases[] = {
    { legacy, utf8, legacy, utf8 },
    { "raw/episode.mkv", "utf8/episode.mkv", "raw_episode.mkv", "utf8_episode.mkv" },
    { "raw/episode.mkv", "", "raw_episode.mkv", "raw_episode.mkv" },
  };

  config->set_file_name_replace_slash("_");
  for (bool allow_utf8 : {false, true}) {
    config->set_file_name_allow_legacy_utf8(allow_utf8);
    for (bool use_sanitized : {false, true}) {
      config->set_torrent_name_use_sanitized(use_sanitized);
      for (const auto& entry : cases) {
        auto object = create_metafile(entry.name, 1);
        if (!entry.alias.empty())
          object->get_key("info").insert_key("name.utf-8", entry.alias);
        scoped_download added{downloads()->add_new(std::move(object), 0)};

        const auto path = added.download.file_list()->front()->path();
        const auto& expected = allow_utf8 && !entry.alias.empty() ? entry.alias_path : entry.raw_path;
        CPPUNIT_ASSERT(path->size() == 1);
        CPPUNIT_ASSERT_EQUAL(expected, path->front().str());
      }
    }
  }
}

void
test_torrent::test_padding_files_with_same_path() {
  // Three files padded to 4 bytes, by torrent makers that name the padding files by their length.
  auto create_padded = [](const std::string& last_directory, const std::string& last_name) {
      auto  object = create_metafile("padding", 12);
      auto& info   = object->get_key("info");
      auto& files  = info.insert_key("files", torrent::Object::create_list());

      auto insert_file = [&files](int64_t length, const std::string& directory, const std::string& name, const std::string& attr) {
          auto& file = files.insert_back(torrent::Object::create_map());
          file.insert_key("length", length);
          file.insert_key("attr", attr);

          auto& path = file.insert_key("path", torrent::Object::create_list());
          path.insert_back(directory);
          path.insert_back(name);
        };

      insert_file(3, "data", "a", "");
      insert_file(1, ".pad", "1", "p");
      insert_file(3, "data", "b", "");
      insert_file(1, ".pad", "1", "p");
      insert_file(4, last_directory, last_name, "");

      info.erase_key("length");
      return object;
    };

  scoped_download added;
  CPPUNIT_ASSERT_NO_THROW(added.download = downloads()->add_new(create_padded("data", "c"), 0));

  const auto* file_list = added.download.file_list();

  CPPUNIT_ASSERT_EQUAL(size_t{5}, file_list->size_files());
  CPPUNIT_ASSERT_EQUAL(std::string("/.pad/1"), (*file_list)[1]->path()->as_string());
  CPPUNIT_ASSERT_EQUAL(std::string("/.pad/1.2"), (*file_list)[3]->path()->as_string());
  CPPUNIT_ASSERT((*file_list)[3]->is_padding());

  // Those of other files are still refused.
  CPPUNIT_ASSERT_THROW(downloads()->add_new(create_padded("data", "a"), 0), torrent::input_error);
  CPPUNIT_ASSERT_THROW(downloads()->add_new(create_padded(".pad", "1"), 0), torrent::input_error);
}

void
test_torrent::test_v2_download_files() {
  scoped_download added{downloads()->add_new(create_v2_metafile(), 0)};
  const auto* file_list = added.download.file_list();

  // The SHA-256 info hash, truncated to 20 bytes.
  CPPUNIT_ASSERT_EQUAL(std::string("B9332536455F59C7B7DF78433FFD234FD81CA6C9"),
                       torrent::utils::transform_to_hex_str(added.download.info()->hash().str()));

  CPPUNIT_ASSERT(file_list->is_multi_file());
  CPPUNIT_ASSERT_EQUAL(std::string("./v2"), file_list->root_dir());
  CPPUNIT_ASSERT_EQUAL(size_t{3}, file_list->size_files());
  CPPUNIT_ASSERT_EQUAL(uint32_t{4}, file_list->size_chunks());

  CPPUNIT_ASSERT_EQUAL(std::string("/a"), file_list->at(0)->path()->as_string());
  CPPUNIT_ASSERT_EQUAL(std::string("/b/c"), file_list->at(1)->path()->as_string());
  CPPUNIT_ASSERT_EQUAL(std::string("/b/d"), file_list->at(2)->path()->as_string());

  // Each file starts at a chunk boundary.
  CPPUNIT_ASSERT_EQUAL(uint64_t{0}, file_list->at(1)->offset());
  CPPUNIT_ASSERT_EQUAL(uint64_t{32768}, file_list->at(2)->offset());

  CPPUNIT_ASSERT_EQUAL(uint32_t{20000}, file_list->chunk_index_size(0));
  CPPUNIT_ASSERT_EQUAL(uint32_t{32768}, file_list->chunk_index_size(1));
  CPPUNIT_ASSERT_EQUAL(uint32_t{32768}, file_list->chunk_index_size(2));
  CPPUNIT_ASSERT_EQUAL(uint32_t{4464}, file_list->chunk_index_size(3));
}

void
test_torrent::test_v2_download_invalid() {
  using torrent::Object;

  auto file_c = [](Object& object) -> Object& {
      return object.get_key("info").get_key("file tree").get_key("b").get_key("c").get_key("");
    };
  auto file_d = [](Object& object) -> Object& {
      return object.get_key("info").get_key("file tree").get_key("b").get_key("d").get_key("");
    };

  std::vector<std::function<void(Object&)>> changes{
    [](Object& object) { object.get_key("info").get_key("meta version") = int64_t{3}; },
    [](Object& object) { object.get_key("info").get_key("piece length") = int64_t{8192}; },
    [](Object& object) { object.get_key("info").get_key("piece length") = int64_t{40000}; },
    [](Object& object) { object.get_key("info").get_key("file tree") = Object::create_map(); },
    [](Object& object) { object.get_key("info").get_key("file tree").insert_key("..", Object::create_map()).insert_key("", Object::create_map()).insert_key("length", int64_t{0}); },
    [](Object& object) { object.get_key("info").get_key("file tree").get_key("a").insert_key("e", Object::create_map()); },
    [&](Object& object) { file_d(object).get_key("length") = int64_t{-1}; },
    [&](Object& object) { file_d(object).get_key("length") = std::numeric_limits<int64_t>::max(); },
    [&](Object& object) { file_d(object).get_key("length") = int64_t{70000 + 32768}; },
    [&](Object& object) { file_d(object).get_key("length") = int64_t{32768} << 21; object.erase_key("piece layers"); },
    [&](Object& object) { file_d(object).get_key("pieces root") = std::string(20, '\x01'); },
    [&](Object& object) { file_d(object).insert_key("attr", std::string("p")); },
    [&](Object& object) {
      // The same root for files of two and three chunks.
      file_c(object).get_key("length")      = int64_t{40000};
      file_c(object).get_key("pieces root") = file_d(object).get_key("pieces root");
      object.erase_key("piece layers");
    },
    [](Object& object) { object.get_key("piece layers").as_map().begin()->second.as_string().back() ^= 1; },
  };

  for (size_t i = 0; i < changes.size(); i++) {
    auto object = create_v2_metafile();
    changes[i](*object);
    CPPUNIT_ASSERT_THROW_MESSAGE("change " + std::to_string(i), downloads()->add_new(std::move(object), 0), torrent::input_error);
  }
}

void
test_torrent::test_v2_download_initial_hash_results() {
  char root_dir[] = "/tmp/libtorrent_v2_hash_results_XXXXXX";
  CPPUNIT_ASSERT(::mkdtemp(root_dir) != nullptr);
  const std::string root = root_dir;
  auto cleanup = torrent::utils::scope_guard([&] {
      for (const auto* name : {"/a", "/b/c", "/b/d"})
        std::remove((root + name).c_str());

      ::rmdir((root + "/b").c_str());
      ::rmdir(root_dir);
    });

  CPPUNIT_ASSERT(::mkdir((root + "/b").c_str(), 0700) == 0);
  std::ofstream(root + "/a");

  for (bool matches : {true, false}) {
    std::ofstream(root + "/b/c") << std::string(20000, 'c');
    std::ofstream(root + "/b/d") << std::string(69999, 'd') << (matches ? 'd' : 'x');

    scoped_download added{downloads()->add_new(create_v2_metafile(), 0)};
    auto& download = added.download;
    bool  is_checked{};

    download.ptr()->data()->slot_initial_hash() = [&] { is_checked = true; };
    download.file_list()->set_root_dir(root);
    download.open();
    download.hash_check(false);

    CPPUNIT_ASSERT(wait_for_true([&] {
        TestMainThread::process_main_events();
        return is_checked;
      }));

    const auto* bitfield = download.file_list()->bitfield();
    CPPUNIT_ASSERT_EQUAL(uint32_t(matches ? 4 : 3), download.file_list()->completed_chunks());
    CPPUNIT_ASSERT_EQUAL(matches, bitfield->get(3));
    CPPUNIT_ASSERT_EQUAL(matches, download.file_list()->is_done());
  }
}

void
test_torrent::test_v2_magnet() {
  const std::string hash_v1 = std::string(40, '1');
  const std::string hash_v2 = std::string(40, '2') + std::string(24, '3');
  const std::string btih    = "xt=urn:btih:" + hash_v1;
  const std::string btmh    = "xt=urn:btmh:1220" + hash_v2;

  // The v1 hash of a hybrid torrent is used if there is one.
  const std::pair<std::string, std::string> valid_magnets[] = {
    { "magnet:?" + btmh, hash_v2 },
    { "magnet:?" + btmh + "&dn=name", hash_v2 },
    { "magnet:?" + btih + "&" + btmh, hash_v1 },
    { "magnet:?" + btmh + "&" + btih, hash_v1 },
    { "magnet:?" + btih + "&xt=urn:btmh:1220", hash_v1 },
  };

  for (const auto& [uri, hash] : valid_magnets) {
    scoped_download added;
    CPPUNIT_ASSERT_NO_THROW_MESSAGE(uri, added.download = downloads()->add_new(create_magnet(uri), 0));

    CPPUNIT_ASSERT(added.download.info()->is_meta_download());
    CPPUNIT_ASSERT_EQUAL_MESSAGE(uri, from_hex(hash.substr(0, 40)), added.download.info()->hash().str());
    CPPUNIT_ASSERT_EQUAL(hash.substr(0, 40) + ".meta", added.download.info()->name().str());
    CPPUNIT_ASSERT_EQUAL(from_hex(hash), added.download.bencode()->get_key("info").get_key_string("pieces"));
  }

  for (const auto& topic : {"1220" + hash_v2.substr(2), "1220" + hash_v2 + "33", "1120" + hash_v2, "1220z" + hash_v2.substr(1), std::string()})
    CPPUNIT_ASSERT_THROW_MESSAGE(topic, downloads()->add_new(create_magnet("magnet:?xt=urn:btmh:" + topic), 0), torrent::input_error);

  scoped_download added{downloads()->add_new(create_magnet("magnet:?" + btmh), 0)};
  auto reloaded = std::make_unique<torrent::Object>(*added.download.bencode());
  downloads()->remove(added.download);
  added.download = torrent::download::Download();

  added.download = downloads()->add_session(std::move(reloaded), 0);
  CPPUNIT_ASSERT_EQUAL(from_hex(hash_v2.substr(0, 40)), added.download.info()->hash().str());
}

void
test_torrent::test_v2_magnet_metadata_hash() {
  char root_dir[] = "/tmp/libtorrent_v2_magnet_XXXXXX";
  CPPUNIT_ASSERT(::mkdtemp(root_dir) != nullptr);

  // The metadata is 20000 times the letter 'm', so it has more than one block.
  const std::string hash = "EE32DBB3A9F2CFB978D5ADFA356ADD04179725F4F1935B24788E3533003CD126";
  const std::string path = std::string(root_dir) + "/" + hash.substr(0, 40) + ".meta";

  auto cleanup = torrent::utils::scope_guard([&] {
      std::remove(path.c_str());
      ::rmdir(root_dir);
    });

  for (bool matches : {true, false}) {
    std::ofstream(path) << std::string(19999, 'm') << (matches ? 'm' : 'x');

    scoped_download added{downloads()->add_new(create_magnet("magnet:?xt=urn:btmh:1220" + hash), 0)};
    auto& download = added.download;
    bool  is_checked{};

    download.ptr()->data()->slot_initial_hash() = [&] { is_checked = true; };
    download.file_list()->set_root_dir(root_dir);
    download.open();
    download.ptr()->set_metadata_size(20000);
    download.hash_check(false);

    CPPUNIT_ASSERT(wait_for_true([&] {
        TestMainThread::process_main_events();
        return is_checked;
      }));

    CPPUNIT_ASSERT_EQUAL(matches, download.file_list()->is_done());
  }
}

void
test_torrent::test_v2_download_missing_layer() {
  using torrent::ProtocolBase;

  char root_dir[] = "/tmp/libtorrent_v2_missing_layer_XXXXXX";
  CPPUNIT_ASSERT(::mkdtemp(root_dir) != nullptr);
  auto cleanup = torrent::utils::scope_guard([&] { ::rmdir(root_dir); });

  // As built from the metadata of a magnet link.
  auto        metafile = create_v2_metafile();
  std::string root     = metafile->get_key("piece layers").as_map().begin()->first;
  std::string layer    = metafile->get_key("piece layers").as_map().begin()->second.as_string();
  metafile->erase_key("piece layers");

  scoped_download added{downloads()->add_new(std::make_unique<torrent::Object>(*metafile), 0)};
  auto&           download = added.download;
  auto*           protocol = download.main();
  bool            is_checked{};

  download.ptr()->data()->slot_initial_hash() = [&] { is_checked = true; };
  download.file_list()->set_root_dir(root_dir);
  download.open();
  download.hash_check(false);

  CPPUNIT_ASSERT(wait_for_true([&] {
      TestMainThread::process_main_events();
      return is_checked;
    }));

  // The chunks can't be verified yet, except for that of the file with a single one.
  const auto* untouched = download.ptr()->data()->untouched_bitfield();

  CPPUNIT_ASSERT(!download.ptr()->piece_layers()->is_complete());
  CPPUNIT_ASSERT(untouched->get(0));
  CPPUNIT_ASSERT_EQUAL(uint32_t{1}, untouched->size_set());
  CPPUNIT_ASSERT_EQUAL(uint32_t{4}, download.ptr()->data()->wanted_chunks());

  std::array<int, 2> fds;
  CPPUNIT_ASSERT(::socketpair(AF_UNIX, SOCK_STREAM, 0, fds.data()) == 0);
  auto close_fds = torrent::utils::scope_guard([&] { ::close(fds[0]); ::close(fds[1]); });

  for (int fd : fds)
    CPPUNIT_ASSERT(::fcntl(fd, F_SETFL, ::fcntl(fd, F_GETFL) | O_NONBLOCK) == 0);

  auto receive = [&] {
      std::array<char, 1024> buffer;
      auto length = ::read(fds[1], buffer.data(), buffer.size());

      if (length <= 0)
        return std::string();

      return std::string(buffer.data(), length);
    };
  auto send = [&](const std::string& data) {
      CPPUNIT_ASSERT_EQUAL(static_cast<ssize_t>(data.size()), ::write(fds[1], data.data(), data.size()));
    };

  torrent::HashRequest request{{}, 1, 0, 4, 1};
  std::copy(root.begin(), root.end(), request.root.begin());

  auto padding = torrent::merkle_padding(1);
  auto hashes  = layer + std::string(padding.begin(), padding.end());

  {
    leech_connection connection(protocol, fds[0]);

    // Not requested.
    connection.set_message(ProtocolBase::HASHES, request);
    CPPUNIT_ASSERT_THROW(connection.read_hashes(49 + hashes.size()), torrent::communication_error);
    connection.set_message(ProtocolBase::HASH_REJECT, request);
    CPPUNIT_ASSERT_THROW(connection.read_hash_reject(49), torrent::communication_error);
    connection.set_message(ProtocolBase::HASHES, request);

    connection.event_write();
    CPPUNIT_ASSERT(create_hash_message(ProtocolBase::HASH_REQUEST, request) == receive());

    CPPUNIT_ASSERT_THROW(connection.read_hashes(48 + hashes.size()), torrent::communication_error);
    connection.set_message(ProtocolBase::HASH_REJECT, request);
    CPPUNIT_ASSERT_THROW(connection.read_hash_reject(50), torrent::communication_error);
    connection.clear_message();

    // A peer that rejected a request is left alone for a while.
    send(create_hash_message(ProtocolBase::HASH_REJECT, request));
    connection.event_read();
    connection.event_write();
    CPPUNIT_ASSERT(receive().empty());
  }

  leech_connection connection(protocol, fds[0]);
  connection.event_write();
  CPPUNIT_ASSERT(create_hash_message(ProtocolBase::HASH_REQUEST, request) == receive());

  auto answer = create_hash_message(ProtocolBase::HASHES, request, hashes);

  send(answer.substr(0, 100));
  connection.event_read();
  CPPUNIT_ASSERT(!download.ptr()->piece_layers()->is_complete());

  send(answer.substr(100));
  connection.event_read();
  CPPUNIT_ASSERT(download.ptr()->piece_layers()->is_complete());
  CPPUNIT_ASSERT(protocol->context()->layer_requests->empty());
  CPPUNIT_ASSERT_EQUAL(uint32_t{4}, untouched->size_set());

  // The layer is a part of the resume data.
  auto resume = torrent::Object::create_map();
  torrent::resume_save_progress(download, resume);
  CPPUNIT_ASSERT_EQUAL(layer, resume.get_key("piece layers").get_key_string(root));

  downloads()->remove(download);
  download = downloads()->add_new(std::make_unique<torrent::Object>(*metafile), 0);
  CPPUNIT_ASSERT(!download.ptr()->piece_layers()->is_complete());

  torrent::resume_load_progress(download, resume);
  CPPUNIT_ASSERT(download.ptr()->piece_layers()->is_complete());
}

void
test_torrent::test_hybrid_download() {
  char root_dir[] = "/tmp/libtorrent_hybrid_XXXXXX";
  CPPUNIT_ASSERT(::mkdtemp(root_dir) != nullptr);
  const std::string root = root_dir;
  auto cleanup = torrent::utils::scope_guard([&] {
      for (const auto* name : {"/a", "/b/c", "/b/d"})
        std::remove((root + name).c_str());

      ::rmdir((root + "/b").c_str());
      ::rmdir(root_dir);
    });

  CPPUNIT_ASSERT(::mkdir((root + "/b").c_str(), 0700) == 0);
  std::ofstream(root + "/a");
  std::ofstream(root + "/b/c") << std::string(20000, 'c');
  std::ofstream(root + "/b/d") << std::string(70000, 'd');

  // The metadata from a magnet link has no piece layers.
  for (bool has_layers : {true, false}) {
    auto metafile = create_hybrid_metafile();

    if (!has_layers)
      metafile->erase_key("piece layers");

    scoped_download added{downloads()->add_new(std::move(metafile), 0)};
    auto&       download     = added.download;
    const auto* info         = download.info();
    auto*       protocol     = download.main();
    bool        is_checked{};

    CPPUNIT_ASSERT(info->is_hybrid());
    CPPUNIT_ASSERT_EQUAL(from_hex("445114afddd805ecd285dbcdd48b036edf0ef51e"), info->hash().str());
    CPPUNIT_ASSERT_EQUAL(from_hex("a95b2caf919bc16e3d7e10a81ffaabe205ed0398"), info->hash_v2().str());
    CPPUNIT_ASSERT_EQUAL(from_hex("6782b6e6fa3b2d42a2ca411883eec7b971450cea"), info->hash_v2_obfuscated().str());

    CPPUNIT_ASSERT_EQUAL(size_t{4}, download.file_list()->size_files());
    CPPUNIT_ASSERT_EQUAL(size_t{2}, download.ptr()->piece_layers()->files().size());
    CPPUNIT_ASSERT_EQUAL(uint32_t{0}, download.ptr()->piece_layers()->files()[0].first_chunk);
    CPPUNIT_ASSERT_EQUAL(uint32_t{1}, download.ptr()->piece_layers()->files()[1].first_chunk);
    CPPUNIT_ASSERT_EQUAL(has_layers, download.ptr()->piece_layers()->is_complete());

    auto* handshake_manager = torrent::manager->handshake_manager();

    for (const auto& hash : {info->hash(), info->hash_v2()})
      CPPUNIT_ASSERT(handshake_manager->download_info(hash.c_str()) == protocol);

    for (const auto& hash : {info->hash_obfuscated(), info->hash_v2_obfuscated()})
      CPPUNIT_ASSERT(handshake_manager->download_info_obfuscated(hash.c_str()) == protocol);

    // The chunks are verified with SHA-1.
    download.ptr()->data()->slot_initial_hash() = [&] { is_checked = true; };
    download.file_list()->set_root_dir(root);
    download.open();
    download.hash_check(false);

    CPPUNIT_ASSERT(wait_for_true([&] {
        TestMainThread::process_main_events();
        return is_checked;
      }));

    CPPUNIT_ASSERT(download.file_list()->is_done());
    CPPUNIT_ASSERT(protocol->context()->layer_requests == nullptr);
  }
}

void
test_torrent::test_hybrid_download_different_files() {
  using torrent::Object;

  auto file_c = [](Object& object) -> Object& {
      return object.get_key("info").get_key("file tree").get_key("b").get_key("c").get_key("");
    };

  std::vector<std::function<void(Object&)>> changes{
    [](Object& object) { object.get_key("info").get_key("meta version") = int64_t{3}; },
    [](Object& object) { object.get_key("info").get_key("file tree") = std::string("a"); },
    [](Object& object) { object.get_key("info").get_key("file tree").erase_key("a"); },
    [&](Object& object) { object.get_key("info").get_key("file tree").insert_key("e", object.get_key("info").get_key("file tree").get_key("a")); },
    [&](Object& object) { file_c(object).get_key("length") = int64_t{20001}; },
    [&](Object& object) { file_c(object).get_key("pieces root") = std::string(20, '\x01'); },
    [&](Object& object) { file_c(object).get_key("pieces root") = object.get_key("info").get_key("file tree").get_key("b").get_key("d").get_key("").get_key("pieces root"); },
    [](Object& object) { object.get_key("info").get_key("files").as_list().begin()->get_key("length") = int64_t{32}; },
    [](Object& object) { object.get_key("piece layers").as_map().begin()->second.as_string().back() ^= 1; },
  };

  for (const auto& change : changes) {
    auto object = create_hybrid_metafile();
    change(*object);

    scoped_download added{downloads()->add_new(std::move(object), 0)};

    CPPUNIT_ASSERT(!added.download.info()->is_hybrid());
    CPPUNIT_ASSERT(added.download.ptr()->piece_layers() == nullptr);
    CPPUNIT_ASSERT_EQUAL(size_t{4}, added.download.file_list()->size_files());
  }
}

void
test_torrent::test_hybrid_incoming_handshake() {
  mock_redirect(torrent::fd__setsockopt_int, std::function<int(int, int, int, int)>(
      [](int, int, int, int) { return 0; }));

  scoped_download added{downloads()->add_new(create_hybrid_metafile(), 0)};
  auto* handshake_manager = torrent::manager->handshake_manager();
  auto* info              = added.download.ptr()->info();
  auto cleanup = torrent::utils::scope_guard([&] {
      handshake_manager->clear();
      info->unset_flags(torrent::DownloadInfo::flag_active);
    });

  info->set_flags(torrent::DownloadInfo::flag_active);
  torrent::runtime::network_config()->set_encryption_modes(torrent::ENCRYPTION_MODE_DENY, torrent::ENCRYPTION_MODE_DENY);

  for (const auto& hash : {info->hash(), info->hash_v2()}) {
    int sockets[2];
    CPPUNIT_ASSERT_EQUAL(0, ::socketpair(AF_UNIX, SOCK_STREAM, 0, sockets));
    auto close_sockets = torrent::utils::scope_guard([&] {
        if (sockets[0] != -1)
          ::close(sockets[0]);
        ::close(sockets[1]);
      });

    sockaddr_in address{};
    address.sin_family      = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    address.sin_port        = htons(40105);

    auto handshake = std::make_unique<torrent::Handshake>();
    auto* ptr      = handshake.get();
    bool opened = torrent::runtime::socket_manager()->open_event_or_cleanup(ptr, torrent::runtime::category_generic, [&] {
        handshake_manager->add_incoming(handshake, sockets[0], reinterpret_cast<sockaddr*>(&address));
      }, {});
    CPPUNIT_ASSERT(opened);
    sockets[0] = -1;

    auto message = std::string(1, char{19}) + "BitTorrent protocol" + std::string(8, '\0') + hash.str();
    CPPUNIT_ASSERT_EQUAL(static_cast<ssize_t>(message.size()), ::write(sockets[1], message.data(), message.size()));
    ptr->event_read();
    CPPUNIT_ASSERT(ptr->download() == added.download.main());

    // The reply has the info hash used by the peer.
    std::array<char, 68> reply{};
    CPPUNIT_ASSERT_EQUAL(static_cast<ssize_t>(reply.size()), ::read(sockets[1], reply.data(), reply.size()));
    CPPUNIT_ASSERT_EQUAL(hash.str(), std::string(reply.data() + 28, 20));

    handshake_manager->receive_failed(ptr, torrent::Handshake::handshake_failed, torrent::Handshake::e_handshake_network_read_error);
  }
}
