#include "config.h"

#include "test_option_strings.h"

#include <torrent/download/download.h>
#include <torrent/utils/option_strings.h>
#include <torrent/utils/log.h>

CPPUNIT_TEST_SUITE_NAMED_REGISTRATION(test_option_strings, "torrent/utils");

#define TEST_ENTRY(group, name, value)                                  \
  { lt_log_print(torrent::LOG_MOCK_CALLS, "option_string: %s", name);   \
    std::string result(torrent::option_to_c_str_or_throw(torrent::group, value)); \
    CPPUNIT_ASSERT_MESSAGE("Not found '" + result + "'", result == name); \
    CPPUNIT_ASSERT(torrent::option_find_string(torrent::group, name) == value); \
  }

void
test_option_strings::test_entries() {
  TEST_ENTRY(OPTION_CONNECTION_TYPE, "leech", torrent::download::Download::CONNECTION_LEECH);
  TEST_ENTRY(OPTION_CONNECTION_TYPE, "seed", torrent::download::Download::CONNECTION_SEED);
  TEST_ENTRY(OPTION_CONNECTION_TYPE, "initial_seed", torrent::download::Download::CONNECTION_INITIAL_SEED);
  TEST_ENTRY(OPTION_CONNECTION_TYPE, "metadata", torrent::download::Download::CONNECTION_METADATA);

  TEST_ENTRY(OPTION_ENCRYPTION_STREAM, "stream_deny",    torrent::ENCRYPTION_MODE_DENY);
  TEST_ENTRY(OPTION_ENCRYPTION_STREAM, "stream_allow",   torrent::ENCRYPTION_MODE_ALLOW);
  TEST_ENTRY(OPTION_ENCRYPTION_STREAM, "stream_prefer",  torrent::ENCRYPTION_MODE_PREFER);
  TEST_ENTRY(OPTION_ENCRYPTION_STREAM, "stream_require", torrent::ENCRYPTION_MODE_REQUIRE);

  TEST_ENTRY(OPTION_LOG_GROUP, "errors", torrent::LOG_ERRORS);
  TEST_ENTRY(OPTION_LOG_GROUP, "events", torrent::LOG_EVENTS);
  TEST_ENTRY(OPTION_LOG_GROUP, "debug_trace", torrent::LOG_DEBUG_TRACE);
  TEST_ENTRY(OPTION_LOG_GROUP, "storage_debug", torrent::LOG_STORAGE_DEBUG);
  TEST_ENTRY(OPTION_LOG_GROUP, "storage_events", torrent::LOG_STORAGE_EVENTS);
  TEST_ENTRY(OPTION_LOG_GROUP, "storage_errors", torrent::LOG_STORAGE_ERRORS);
  TEST_ENTRY(OPTION_LOG_GROUP, "torrent_debug", torrent::LOG_TORRENT_DEBUG);
}
