#include "config.h"

#include "test/protocol/test_web_seed_list.h"

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <vector>
#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>

#include "data/chunk.h"
#include "data/chunk_handle.h"
#include "data/chunk_list.h"
#include "data/chunk_manager.h"
#include "download/chunk_selector.h"
#include "download/delegator.h"
#include "download/download_core.h"
#include "download/download_context.h"
#include "download/download_protocol.h"
#include "protocol/web_seed/web_seed.h"
#include "protocol/web_seed/web_seed_list.h"
#include "net/throttle_list.h"
#include "test/helpers/loopback_http_server.h"
#include "test/helpers/test_main_thread.h"
#include "torrent/data/block.h"
#include "torrent/data/block_list.h"
#include "torrent/data/block_transfer.h"
#include "torrent/data/download_data.h"
#include "torrent/data/file.h"
#include "torrent/data/file_list.h"
#include "torrent/data/transfer_list.h"
#include "torrent/download/download.h"
#include "torrent/download_info.h"
#include "torrent/net/socket_address.h"
#include "torrent/object.h"
#include "torrent/path.h"
#include "torrent/peer/peer_info.h"
#include "torrent/runtime/download_manager.h"
#include "torrent/system/thread.h"
#include "torrent/torrent.h"

CPPUNIT_TEST_SUITE_REGISTRATION(test_web_seed_list);

using namespace std::chrono_literals;

namespace {

constexpr uint32_t chunk_size = 1 << 16;

struct test_file {
  std::string name;
  uint32_t    size;
  bool        is_padding{};
};

// The second and third pieces hold parts of several files, and the padding ends inside a block.
const std::vector<test_file> many_files{
  {"first file", 100000},
  {"second", 50000},
  {".pad", 46608, true},
  {"empty", 0},
  {"third#1", 1000001},
};

std::string
random_content(const std::vector<test_file>& files) {
  std::string content;

  for (auto& file : files) {
    for (uint32_t i = 0; i < file.size; i++)
      content += file.is_padding ? '\0' : static_cast<char>(std::rand());
  }

  return content;
}

class accessible_file_list : public torrent::FileList {
public:
  using torrent::FileList::initialize;
};

class accessible_download_data : public torrent::DownloadData {
public:
  using torrent::DownloadData::mutable_completed_bitfield;
};

class accessible_thread : public torrent::system::Thread {
public:
  using torrent::system::Thread::set_cached_time;
};

// A download with web seeds in its url list. The test compares the pieces, in place of the hashing.
class web_seed_download {
public:
  using Request     = LoopbackHttpServer::Request;
  using answer_type = std::function<std::string(const web_seed_download&, const Request&)>;

  explicit web_seed_download(const std::vector<test_file>& files);
  ~web_seed_download();

  // Starts a server and returns its url.
  std::string                      serve(answer_type answer);
  void                             set_urls(std::vector<std::string> urls);

  // The answer of a server with all of the files.
  std::string                      answer(const Request& request) const;

  void                             process();
  void                             process_until(std::function<bool()> done);
  void                             add_time(std::chrono::microseconds time) { m_time_offset += time; }

  bool                             is_done() const       { return m_core.protocol()->is_done(); }
  void                             assert_files_on_disk() const;

  auto*                             protocol() const     { return m_core.protocol(); }
  auto*                             file_list()          { return m_core.file_list(); }
  torrent::download::WebSeedList*   web_seeds();
  void                              start();
  void                              stop();
  void                              update_priorities()  { protocol()->receive_update_priorities(*file_list()); }
  auto*                             transfer_list()      { return protocol()->delegator()->transfer_list(); }
  const torrent::download::WebSeed& seed(size_t index)   { return *web_seeds()->seeds().at(index); }
  std::vector<Request>              requests(size_t server_index) const { return m_servers.at(server_index)->requests(); }

  std::string                      content;
  torrent::ThrottleList            throttle;
  uint32_t                         throttle_quota{};

private:
  void                             hash_chunks();

  std::string                      file_content(size_t index) const;
  std::string                      escaped_path(size_t index) const;

  std::chrono::steady_clock::time_point     m_start_time{std::chrono::steady_clock::now()};
  std::chrono::microseconds                 m_start_cached_time{torrent::this_thread::cached_time()};
  std::chrono::microseconds                 m_time_offset{};

  std::string                               m_directory{"/tmp/lt_test_web_seed_list_XXXXXX"};
  std::vector<test_file>                    m_files;
  std::vector<torrent::ChunkHandle>         m_hashing;

  torrent::ChunkManager                        m_chunk_manager;
  torrent::download::DownloadCore              m_core;

  std::vector<std::unique_ptr<LoopbackHttpServer>> m_servers;
};

web_seed_download::web_seed_download(const std::vector<test_file>& files)
  : content(random_content(files)),
    m_files(files) {

  CPPUNIT_ASSERT(::mkdtemp(m_directory.data()) != nullptr);

  m_core.context()->do_stop_handshakes = [](auto) {};
  m_core.context()->do_hash_check_add  = [this](auto& handle) { m_hashing.push_back(handle); };

  protocol()->register_events(*m_core.file_list());
  protocol()->set_download_throttle(&throttle);

  std::vector<torrent::FileList::split_type> splits;

  for (auto& file : files) {
    torrent::Path path;
    path.push_back_component(file.name);
    splits.emplace_back(file.size, path, file.is_padding ? torrent::File::flag_attr_padding : 0);
  }

  auto* file_list = m_core.file_list();

  file_list->set_multi_file(true);
  (file_list->*&accessible_file_list::initialize)(content.size(), chunk_size);
  file_list->split(file_list->begin(), &*splits.begin(), &*splits.begin() + splits.size());
  file_list->update_paths(file_list->begin(), file_list->end());
  file_list->set_root_dir(m_directory + "/files");

  for (auto& file : *file_list)
    file->set_flags(torrent::File::flag_create_queued | torrent::File::flag_resize_queued);

  protocol()->chunk_list()->set_manager(&m_chunk_manager);
  protocol()->chunk_list()->set_chunk_size(chunk_size);

  auto* data      = m_core.data();
  auto* completed = (data->*&accessible_download_data::mutable_completed_bitfield)();

  completed->allocate();
  completed->unset_all();

  protocol()->open(0, *file_list);
  protocol()->chunk_selector()->initialize(protocol()->chunk_statistics());
  update_priorities();
}

web_seed_download::~web_seed_download() {
  if (protocol()->info()->is_active())
    stop();

  for (auto& handle : m_hashing)
    protocol()->chunk_list()->release(&handle, torrent::ChunkList::release_default);

  m_core.cleanup();

  std::filesystem::remove_all(m_directory);
}

std::string
web_seed_download::serve(answer_type answer) {
  auto& server = m_servers.emplace_back(std::make_unique<LoopbackHttpServer>([this, answer](auto& request) {
      return answer(*this, request);
    }));

  return server->url();
}

void
web_seed_download::start() {
  torrent::download::DownloadContext::dispatch(m_core.context()->do_start, 0);
}

void
web_seed_download::stop() {
  torrent::download::DownloadContext::dispatch(m_core.context()->do_stop, 0);
}

torrent::download::WebSeedList*
web_seed_download::web_seeds() {
  return m_core.web_seeds();
}

void
web_seed_download::set_urls(std::vector<std::string> urls) {
  std::vector<std::string> paths;

  for (size_t i = 0; i < m_files.size(); i++)
    paths.push_back(escaped_path(i));

  m_core.set_web_seeds(std::move(urls), std::move(paths));
  web_seeds()->register_events(m_core.context());
}

std::string
web_seed_download::file_content(size_t index) const {
  size_t position{};

  for (size_t i = 0; i < index; i++)
    position += m_files[i].size;

  return content.substr(position, m_files[index].size);
}

std::string
web_seed_download::escaped_path(size_t index) const {
  return "my%20torrent/" + torrent::download::WebSeedList::escape_path_component(m_files[index].name);
}

std::string
web_seed_download::answer(const Request& request) const {
  for (size_t i = 0; i < m_files.size(); i++) {
    if (request.path == "/" + escaped_path(i) && !m_files[i].is_padding)
      return LoopbackHttpServer::range_answer(request, file_content(i));
  }

  return LoopbackHttpServer::status_answer("404 Not Found");
}

void
web_seed_download::hash_chunks() {
  for (auto& handle : std::exchange(m_hashing, {})) {
    auto position = uint64_t{handle.index()} * chunk_size;
    auto matches  = handle.chunk()->compare_buffer(content.data() + position, 0, handle.chunk()->chunk_size());

    protocol()->receive_chunk_hash_done(handle, matches, *file_list());
    protocol()->chunk_list()->release(&handle, torrent::ChunkList::release_default);
  }
}

void
web_seed_download::process() {
  auto time = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - m_start_time);

  (torrent::main_thread::thread()->*&accessible_thread::set_cached_time)(m_start_cached_time + time + m_time_offset);
  TestMainThread::process_main_events();

  if (throttle_quota != 0)
    throttle.update_quota(throttle_quota);

  hash_chunks();
}

void
web_seed_download::process_until(std::function<bool()> done) {
  for (int i = 0; i < 10000 && !done(); i++) {
    process();
    std::this_thread::sleep_for(1ms);
  }

  CPPUNIT_ASSERT(done());
}

void
web_seed_download::assert_files_on_disk() const {
  for (size_t i = 0; i < m_files.size(); i++) {
    if (m_files[i].is_padding)
      continue;

    // OpenBSD's read() does not see what was written through a mapping until it is synced.
    int fd = ::open((m_directory + "/files/" + m_files[i].name).c_str(), O_RDONLY);
    CPPUNIT_ASSERT(fd != -1);

    auto  expected = file_content(i);
    auto  size     = ::lseek(fd, 0, SEEK_END);
    void* data     = size > 0 ? ::mmap(nullptr, size, PROT_READ, MAP_SHARED, fd, 0) : nullptr;
    ::close(fd);

    CPPUNIT_ASSERT(data != MAP_FAILED);
    CPPUNIT_ASSERT(size == static_cast<off_t>(expected.size()));
    CPPUNIT_ASSERT(size == 0 || std::memcmp(data, expected.data(), size) == 0);

    if (size > 0)
      ::munmap(data, size);
  }
}

} // namespace

void
test_web_seed_list::setUp() {
  test_fixture::setUp();
  mock_redirect_defaults();

  torrent::initialize_main_thread();
  torrent::initialize();
}

void
test_web_seed_list::tearDown() {
  torrent::cleanup();

  test_fixture::tearDown();
}

void
test_web_seed_list::test_url_list_of_torrent() {
  auto request_urls = [](const std::string& name, torrent::Object url_list) {
      auto  object = std::make_unique<torrent::Object>(torrent::Object::create_map());
      auto& info   = object->insert_key("info", torrent::Object::create_map());

      info.insert_key("name", name);
      info.insert_key("length", int64_t{4});
      info.insert_key("piece length", int64_t{16384});
      info.insert_key("pieces", std::string(20, '\x01'));
      object->insert_key("url-list", std::move(url_list));

      auto  download  = torrent::runtime::download_manager()->add_new(std::move(object), 0);
      auto* web_seeds = download.ptr()->web_seeds();

      std::vector<std::string> urls;

      if (web_seeds != nullptr) {
        for (auto& seed : web_seeds->seeds())
          urls.push_back(web_seeds->request_url(*seed, 0));
      }

      torrent::runtime::download_manager()->remove(download);
      return urls;
    };

  auto list = torrent::Object::create_list();
  list.insert_back("http://a/dir/");
  list.insert_back("ftp://b/dir/");
  list.insert_back(int64_t{1});
  list.insert_back("https://c/a%20file");
  list.insert_back("http://a/dir/");

  CPPUNIT_ASSERT(request_urls("a file", std::string("http://a/a%20file")) == std::vector<std::string>({"http://a/a%20file"}));
  CPPUNIT_ASSERT(request_urls("a file", std::move(list)) == std::vector<std::string>({"http://a/dir/a%20file", "https://c/a%20file"}));

  // Many torrents have an empty one.
  CPPUNIT_ASSERT(request_urls("a file", std::string()).empty());
  CPPUNIT_ASSERT(request_urls("a file", torrent::Object::create_list()).empty());
}

void
test_web_seed_list::test_request_url() {
  using torrent::download::WebSeedList;

  CPPUNIT_ASSERT(WebSeedList::is_supported_url("http://example.com/file"));
  CPPUNIT_ASSERT(WebSeedList::is_supported_url("HTTPS://example.com/"));
  CPPUNIT_ASSERT(!WebSeedList::is_supported_url("ftp://example.com/file"));
  CPPUNIT_ASSERT(!WebSeedList::is_supported_url("file:///etc/passwd"));

  CPPUNIT_ASSERT_EQUAL(std::string("a-b_c.d~e%20%23%3F%25%2F%C5%BC"), WebSeedList::escape_path_component("a-b_c.d~e #?%/\xc5\xbc"));

  web_seed_download many(many_files);
  many.set_urls({"http://127.0.0.1:1/dir/", "http://127.0.0.1:1/dir"});

  auto* many_seeds = many.web_seeds();

  CPPUNIT_ASSERT_EQUAL(std::string("http://127.0.0.1:1/dir/my%20torrent/first%20file"), many_seeds->request_url(many.seed(0), 0));
  CPPUNIT_ASSERT_EQUAL(std::string("http://127.0.0.1:1/dir/my%20torrent/third%231"), many_seeds->request_url(many.seed(1), 4));

  web_seed_download single({{"file", 1000}});
  single.set_urls({"http://127.0.0.1:1/dir/", "http://127.0.0.1:1/get?id=1"});
  single.file_list()->set_multi_file(false);

  auto* single_seeds = single.web_seeds();

  CPPUNIT_ASSERT_EQUAL(std::string("http://127.0.0.1:1/dir/my%20torrent/file"), single_seeds->request_url(single.seed(0), 0));
  CPPUNIT_ASSERT_EQUAL(std::string("http://127.0.0.1:1/get?id=1"), single_seeds->request_url(single.seed(1), 0));
}

void
test_web_seed_list::test_find_longest_gap() {
  using gap_type = std::pair<uint32_t, uint32_t>;

  web_seed_download download({{"first", 9 * chunk_size}, {"second", 2 * chunk_size}, {"third", 9 * chunk_size}});

  torrent::Bitfield available;
  available.set_size_bits(20);
  available.allocate();
  available.set_all();

  download.set_urls({"http://example.com/"});
  auto* seeds    = download.web_seeds();
  auto* selector = download.protocol()->chunk_selector();

  CPPUNIT_ASSERT((seeds->find_longest_gap(available) == gap_type{0, 20}));

  selector->using_index(8);
  CPPUNIT_ASSERT((seeds->find_longest_gap(available) == gap_type{9, 20}));

  available.unset(12);
  CPPUNIT_ASSERT((seeds->find_longest_gap(available) == gap_type{0, 8}));

  selector->using_index(0);
  selector->using_index(16);
  CPPUNIT_ASSERT((seeds->find_longest_gap(available) == gap_type{1, 8}));

  download.file_list()->at(1)->set_priority(torrent::PRIORITY_HIGH);
  download.update_priorities();
  CPPUNIT_ASSERT((seeds->find_longest_gap(available) == gap_type{9, 11}));

  available.unset_all();
  CPPUNIT_ASSERT((seeds->find_longest_gap(available) == gap_type{}));
}

void
test_web_seed_list::test_downloads_all_files() {
  web_seed_download download(many_files);

  download.set_urls({download.serve(&web_seed_download::answer)});
  download.start();
  download.process_until([&] { return download.is_done(); });
  download.assert_files_on_disk();

  CPPUNIT_ASSERT(!download.seed(0).is_active);
  CPPUNIT_ASSERT(download.transfer_list()->empty());
  CPPUNIT_ASSERT_EQUAL(uint64_t{download.content.size()}, download.protocol()->info()->down_rate()->total());

  // Nothing is asked for twice, so a request ends only where a file or a gap does.
  CPPUNIT_ASSERT(download.requests(0).size() < 20);
}

void
test_web_seed_list::test_downloads_through_throttle() {
  web_seed_download download(many_files);

  download.throttle.enable();
  download.throttle_quota = 10000;

  download.set_urls({download.serve(&web_seed_download::answer)});
  download.start();

  int updates{};

  download.process_until([&] { updates++; return download.is_done(); });
  download.assert_files_on_disk();

  // The padding costs no quota.
  CPPUNIT_ASSERT(updates > 100);
  CPPUNIT_ASSERT_EQUAL(uint64_t{download.content.size() - 46608}, download.throttle.rate_slow()->total());
}

// The second file isn't wanted, which keeps the download out of endgame.
void
test_web_seed_list::test_leaves_the_blocks_of_peers() {
  web_seed_download download({{"wanted", 16 * chunk_size}, {"unwanted", 16 * chunk_size}});
  torrent::PeerInfo peer(torrent::sa_make_unspec().get());

  auto* file_list = download.file_list();

  file_list->at(1)->set_priority(torrent::PRIORITY_OFF);
  download.update_priorities();

  auto* block_list = *download.transfer_list()->insert(torrent::Piece(10, 0, chunk_size), torrent::Delegator::block_size);
  auto* transfer   = (*block_list)[2].insert(&peer);

  download.protocol()->delegator()->slot_memory_short() = [] { return true; };

  download.set_urls({download.serve(&web_seed_download::answer)});
  download.start();
  download.process_until([&] { return file_list->completed_chunks() == 15 && block_list->finished() == 3; });

  // With little memory the web seed should finish the started piece first.
  auto requests = download.requests(0);
  CPPUNIT_ASSERT(!requests.empty());
  CPPUNIT_ASSERT_EQUAL(std::string("bytes=655360-688127"), requests.front().header("Range"));
  CPPUNIT_ASSERT(transfer->is_queued());
  CPPUNIT_ASSERT(!(*block_list)[2].is_finished());

  // The peer gives up.
  torrent::Block::release(transfer);

  download.add_time(torrent::download::WebSeedList::poll_interval);
  download.process_until([&] { return file_list->completed_chunks() == 16; });

  CPPUNIT_ASSERT_EQUAL(uint64_t{16 * chunk_size}, download.protocol()->info()->down_rate()->total());

  download.process();
  CPPUNIT_ASSERT(!download.seed(0).is_active);
}

// The first server changes one byte of the file.
void
test_web_seed_list::test_corrupt_data_disables() {
  web_seed_download download({{"file", 16 * chunk_size}});

  auto corrupt_answer = [](auto& download, auto& request) {
      auto content = download.content;
      content[5 * chunk_size + 1000] ^= 1;
      return LoopbackHttpServer::range_answer(request, content);
    };

  download.set_urls({download.serve(corrupt_answer)});
  download.start();
  download.process_until([&] { return download.seed(0).is_disabled; });

  CPPUNIT_ASSERT(!download.seed(0).is_active);
  CPPUNIT_ASSERT(!download.protocol()->bitfield()->get(5));

  auto request_count = download.requests(0).size();

  download.add_time(24h);
  download.process();
  download.add_time(24h);
  download.process();

  CPPUNIT_ASSERT_EQUAL(request_count, download.requests(0).size());
}

void
test_web_seed_list::test_missing_file_is_skipped() {
  web_seed_download download(many_files);

  auto incomplete_answer = [](auto& download, auto& request) {
      if (request.path.ends_with("/second"))
        return LoopbackHttpServer::status_answer("404 Not Found", "none");

      return download.answer(request);
    };

  // The file is in the second and third piece.
  download.set_urls({download.serve(incomplete_answer)});
  download.start();
  download.process_until([&] { return download.protocol()->completed_chunks() == download.protocol()->size_chunks() - 2; });

  CPPUNIT_ASSERT(!download.protocol()->bitfield()->get(1));
  CPPUNIT_ASSERT(!download.protocol()->bitfield()->get(2));
  CPPUNIT_ASSERT(!download.seed(0).is_disabled);
  CPPUNIT_ASSERT(!download.seed(0).is_active);
}

void
test_web_seed_list::test_failure_is_retried_later() {
  web_seed_download download({{"file", 16 * chunk_size}});

  std::atomic<bool> is_busy{true};

  auto busy_answer = [&](auto& download, auto& request) {
      if (is_busy)
        return LoopbackHttpServer::status_answer("503 Service Unavailable");

      return download.answer(request);
    };

  download.set_urls({download.serve(busy_answer)});
  download.start();
  download.process_until([&] { return download.seed(0).failures == 1; });

  CPPUNIT_ASSERT(!download.seed(0).is_active);
  CPPUNIT_ASSERT(!download.seed(0).is_disabled);
  CPPUNIT_ASSERT(download.transfer_list()->empty() || (*download.transfer_list()->begin())->begin()->is_stalled());

  // The first wait is 30 s and the second 60 s.
  download.add_time(20s);
  download.process();
  CPPUNIT_ASSERT(!download.seed(0).is_active);

  download.add_time(10s);
  download.process_until([&] { return download.seed(0).failures == 2; });

  is_busy = false;

  download.add_time(50s);
  download.process();
  CPPUNIT_ASSERT(!download.seed(0).is_active);

  download.add_time(10s);
  download.process_until([&] { return download.is_done(); });
  download.assert_files_on_disk();

  CPPUNIT_ASSERT_EQUAL(0u, download.seed(0).failures);
}

void
test_web_seed_list::test_stop_while_downloading() {
  web_seed_download download({{"file", 256 * chunk_size}});

  download.set_urls({download.serve(&web_seed_download::answer)});
  download.start();
  download.process_until([&] { return download.protocol()->completed_chunks() > 10; });

  CPPUNIT_ASSERT(download.seed(0).is_active);

  download.stop();

  CPPUNIT_ASSERT(!download.seed(0).is_active);
  CPPUNIT_ASSERT(!download.is_done());

  for (auto* block_list : *download.transfer_list()) {
    for (auto& block : *block_list)
      CPPUNIT_ASSERT(block.is_finished() || block.is_stalled());
  }

  download.start();
  download.process_until([&] { return download.is_done(); });
  download.assert_files_on_disk();
}

void
test_web_seed_list::test_storage_error_while_downloading() {
  web_seed_download download({{"file", 16 * chunk_size}});

  download.throttle.enable();
  download.set_urls({download.serve(&web_seed_download::answer)});
  download.start();
  download.process_until([&] { return download.seed(0).is_throttled; });

  download.protocol()->receive_storage_error("Test storage error");

  CPPUNIT_ASSERT(!download.seed(0).is_active);
  CPPUNIT_ASSERT(!download.protocol()->info()->is_open());
  CPPUNIT_ASSERT(download.transfer_list()->empty());
}
