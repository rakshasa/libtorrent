#include "config.h"

#include "test_socket_manager.h"

#include <array>

#include "runtime_manager.h"
#include "torrent/exceptions.h"
#include "torrent/runtime/socket_manager.h"
#include "torrent/system/event.h"

CPPUNIT_TEST_SUITE_NAMED_REGISTRATION(test_socket_manager, "torrent/runtime");

namespace {

using category_array = std::array<uint32_t, torrent::runtime::SocketManager::category_count>;

class DummyEvent : public torrent::system::Event {
public:
  const char* type_name() const override { return "dummy_event"; }

  void        event_read() override {}
  void        event_write() override {}
  void        event_error() override {}

  void        open_fd(int fd) { set_file_descriptor(fd); }
  void        close_fd()      { reset_file_descriptor(); }
};

category_array
current_max_sizes() {
  category_array result{};

  for (uint32_t i = 0; i < result.size(); i++)
    result[i] = torrent::runtime::socket_manager()->category_max_size(static_cast<torrent::runtime::socket_manager_category_t>(i));

  return result;
}

} // namespace

void
test_socket_manager::tearDown() {
  TestFixtureWithMainThread::tearDown();
  torrent::RuntimeManager::destroy();
}

void
test_socket_manager::test_basic() {
  auto socket_manager = torrent::runtime::socket_manager();

  socket_manager->set_max_size_and_adjust(1024);

  CPPUNIT_ASSERT_EQUAL(uint32_t{1024}, socket_manager->max_size());
  CPPUNIT_ASSERT_EQUAL(uint32_t{32},   socket_manager->category_max_size(torrent::runtime::category_internal));
  CPPUNIT_ASSERT_EQUAL(uint32_t{32},   socket_manager->category_max_size(torrent::runtime::category_http));
  CPPUNIT_ASSERT_EQUAL(uint32_t{32},   socket_manager->category_max_size(torrent::runtime::category_rpc));
  CPPUNIT_ASSERT_EQUAL(uint32_t{128},  socket_manager->category_max_size(torrent::runtime::category_files));
  CPPUNIT_ASSERT_EQUAL(uint32_t{672},  socket_manager->category_max_size(torrent::runtime::category_generic));

  CPPUNIT_ASSERT_THROW(socket_manager->set_max_size_and_adjust(511), torrent::input_error);
}

void
test_socket_manager::test_adjust_allocation_over_budget() {
  auto socket_manager = torrent::runtime::socket_manager();

  socket_manager->set_max_size_and_adjust(1024);

  auto expected_max_sizes = current_max_sizes();

  socket_manager->set_category_min_allocation(torrent::runtime::category_files, 1000000);

  CPPUNIT_ASSERT_THROW(socket_manager->adjust_allocation(), torrent::input_error);

  CPPUNIT_ASSERT(current_max_sizes() == expected_max_sizes);
  CPPUNIT_ASSERT_EQUAL(uint32_t{1024}, socket_manager->max_size());

  CPPUNIT_ASSERT_THROW(socket_manager->set_max_size_and_adjust(2048), torrent::input_error);

  CPPUNIT_ASSERT(current_max_sizes() == expected_max_sizes);
  CPPUNIT_ASSERT_EQUAL(uint32_t{1024}, socket_manager->max_size());
}

void
test_socket_manager::test_adjust_allocation_staged_min_alloc() {
  auto socket_manager = torrent::runtime::socket_manager();

  socket_manager->set_max_size_and_adjust(8096);

  CPPUNIT_ASSERT_EQUAL(uint32_t{64},   socket_manager->category_max_size(torrent::runtime::category_http));
  CPPUNIT_ASSERT_EQUAL(uint32_t{48},   socket_manager->category_max_size(torrent::runtime::category_rpc));
  CPPUNIT_ASSERT_EQUAL(uint32_t{6672}, socket_manager->category_max_size(torrent::runtime::category_generic));

  socket_manager->set_category_min_allocation(torrent::runtime::category_http, 400);
  socket_manager->set_category_min_allocation(torrent::runtime::category_rpc, 64);
  socket_manager->adjust_allocation();

  CPPUNIT_ASSERT_EQUAL(uint32_t{400},  socket_manager->category_max_size(torrent::runtime::category_http));
  CPPUNIT_ASSERT_EQUAL(uint32_t{64},   socket_manager->category_max_size(torrent::runtime::category_rpc));
  CPPUNIT_ASSERT_EQUAL(uint32_t{6320}, socket_manager->category_max_size(torrent::runtime::category_generic));

  socket_manager->set_category_min_allocation(torrent::runtime::category_rpc, 400);

  CPPUNIT_ASSERT_THROW(socket_manager->adjust_allocation(), torrent::input_error);

  CPPUNIT_ASSERT_EQUAL(uint32_t{400},  socket_manager->category_max_size(torrent::runtime::category_http));
  CPPUNIT_ASSERT_EQUAL(uint32_t{64},   socket_manager->category_max_size(torrent::runtime::category_rpc));
  CPPUNIT_ASSERT_EQUAL(uint32_t{6320}, socket_manager->category_max_size(torrent::runtime::category_generic));

  socket_manager->set_category_min_allocation(torrent::runtime::category_http, 64);
  socket_manager->adjust_allocation();

  CPPUNIT_ASSERT_EQUAL(uint32_t{64},   socket_manager->category_max_size(torrent::runtime::category_http));
  CPPUNIT_ASSERT_EQUAL(uint32_t{400},  socket_manager->category_max_size(torrent::runtime::category_rpc));
  CPPUNIT_ASSERT_EQUAL(uint32_t{6320}, socket_manager->category_max_size(torrent::runtime::category_generic));
}

void
test_socket_manager::test_open_event_or_cleanup_empty_cleanup() {
  auto socket_manager = torrent::runtime::socket_manager();

  socket_manager->set_max_size_and_adjust(1024);
  socket_manager->set_category_max_allocation(torrent::runtime::category_http, 1);
  socket_manager->adjust_allocation();

  CPPUNIT_ASSERT_EQUAL(uint32_t{1}, socket_manager->category_max_size(torrent::runtime::category_http));

  // Failed open with empty cleanup callback must not throw std::bad_function_call.
  DummyEvent failed_event;
  CPPUNIT_ASSERT(!socket_manager->open_event_or_cleanup(&failed_event, torrent::runtime::category_http, []() {}, {}));

  // Reaching category limit with empty cleanup callback must not throw std::bad_function_call.
  DummyEvent first_event;
  CPPUNIT_ASSERT(socket_manager->open_event_or_cleanup(&first_event, torrent::runtime::category_http, [&]() { first_event.open_fd(1000); }, {}));

  DummyEvent second_event;
  CPPUNIT_ASSERT(!socket_manager->open_event_or_cleanup(&second_event, torrent::runtime::category_http, [&]() { second_event.open_fd(1001); }, {}));

  socket_manager->close_event_or_throw(&first_event, [&]() { first_event.close_fd(); });
}
