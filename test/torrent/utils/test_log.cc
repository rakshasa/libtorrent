#include "config.h"

#include "test_log.h"

#include <algorithm>
#include <cstring>
#include <cstdio>
#include <fstream>
#include <functional>
#include <iostream>
#include <string>

#include "torrent/exceptions.h"
#include "torrent/types/sha1_hash.h"
#include "torrent/utils/log.h"

CPPUNIT_TEST_SUITE_NAMED_REGISTRATION(test_log, "torrent/utils");

namespace {
const char* expected_output = nullptr;
unsigned int output_mask;

void
test_output(const char* output, unsigned int length, unsigned int mask) {
  CPPUNIT_ASSERT_MESSAGE("'" + std::string(output) + "' != '" + std::string(expected_output) + "'",
                         std::strcmp(output, expected_output) == 0);
  CPPUNIT_ASSERT_MESSAGE("'" + std::string(output) + "'", std::strlen(output) == length);
  output_mask |= mask;
}

unsigned int output_length;

void
test_output_length(const char* output, unsigned int length, unsigned int mask) {
  CPPUNIT_ASSERT_MESSAGE("reported length does not match the string written",
                         std::strlen(output) == length);
  output_length = length;
  output_mask |= mask;
}

} // namespace

namespace torrent {
typedef std::vector<std::pair<std::string, log_slot> > log_output_list;
extern log_output_list log_outputs;
}

#define LTUNIT_ASSERT_OUTPUT(group, mask, expected, ...) \
  output_mask = 0; expected_output = expected;           \
  lt_log_print(group, __VA_ARGS__);                      \
  CPPUNIT_ASSERT(output_mask == (mask));

void
test_log::setUp() {
  TestFixtureWithMainThread::setUp();

  // Don't initialize since this creates the group->child connections.
  torrent::log_cleanup();
}

void
test_log::test_basic() {
  CPPUNIT_ASSERT(!torrent::log_groups.empty());
  CPPUNIT_ASSERT(torrent::log_groups.size() == torrent::LOG_GROUP_MAX_SIZE);

  CPPUNIT_ASSERT(std::find_if(torrent::log_groups.begin(), torrent::log_groups.end(),
                              std::bind(&torrent::log_group::valid, std::placeholders::_1)) == torrent::log_groups.end());
}

inline void
open_output(const char* name, int mask = 0) {
  torrent::log_open_output(name, std::bind(&::test_output, std::placeholders::_1, std::placeholders::_2, mask));
}

void
test_log::test_output_open() {
  CPPUNIT_ASSERT(torrent::log_groups[0].size_outputs() == 0);

  // Add test for unknown output names.

  open_output("test_output_1", 0x0);
  torrent::log_add_group_output(0, "test_output_1");

  CPPUNIT_ASSERT(torrent::log_outputs.size() == 1);
  CPPUNIT_ASSERT(torrent::log_outputs[0].first == "test_output_1");
  CPPUNIT_ASSERT(torrent::log_groups[0].outputs() == 0x1);
  CPPUNIT_ASSERT(torrent::log_groups[0].size_outputs() == 1);

  // Test inserting duplicate names, should catch.
  // CPPUNIT_ASSERT_THROW(torrent::log_open_output("test_output_1", torrent::log_slot());, torrent::input_error);

  // try {
  //   torrent::log_open_output("test_output_1", torrent::log_slot());
  // } catch (const torrent::input_error&) {
  //   return;
  // }

  // CPPUNIT_ASSERT(false);

  // Test more than 64 entries.
}

// Test to make sure we don't call functions when using lt_log_print
// on unused log items.

void
test_log::test_print() {
  open_output("test_print_1", 0x1);
  open_output("test_print_2", 0x2);
  torrent::log_add_group_output(0, "test_print_1");

  LTUNIT_ASSERT_OUTPUT(0, 0x1, "foo_bar", "foo_bar");
  LTUNIT_ASSERT_OUTPUT(0, 0x1, "foo 123 bar", "foo %i %s", 123, "bar");

  torrent::log_add_group_output(0, "test_print_2");

  LTUNIT_ASSERT_OUTPUT(0, 0x1|0x2, "test_multiple", "test_multiple");
}

void
test_log::test_dump() {
  std::vector<std::pair<int, std::string>> records;
  torrent::log_open_output("test_dump", [&records](const char* data, size_t size, int group) {
    records.emplace_back(group, std::string(data, size));
  });
  torrent::log_add_group_output(0, "test_dump");

  const char dump_data[] = { 'a', '\0', 'b' };
  lt_log_print_dump(0, dump_data, sizeof(dump_data), "dump %s", "record");

  CPPUNIT_ASSERT(records.size() == 2);
  CPPUNIT_ASSERT(records[0].first == 0);
  CPPUNIT_ASSERT(records[0].second == "dump record");
  CPPUNIT_ASSERT(records[1].first == -1);
  CPPUNIT_ASSERT(records[1].second == std::string(dump_data, sizeof(dump_data)));
}

// The prefix written before the message leaves less than the full
// buffer for vsnprintf, so the returned count must be clamped against
// what is left rather than against the buffer size.
void
test_log::test_print_long_line() {
  torrent::log_open_output("test_long_line",
                           std::bind(&::test_output_length, std::placeholders::_1, std::placeholders::_2, 0x1));
  torrent::log_add_group_output(0, "test_long_line");

  torrent::sha1_hash hash;
  hash.clear();

  std::string message(5000, 'x');

  output_mask = 0;
  output_length = 0;

  lt_log_print_hash(0, hash, "subsystem : %s", message.c_str());

  CPPUNIT_ASSERT(output_mask == 0x1);
  CPPUNIT_ASSERT(output_length < 4096);
}

enum {
  GROUP_PARENT_1,
  GROUP_PARENT_2,
  GROUP_CHILD_1,
  GROUP_CHILD_1_1
};

void
test_log::test_children() {
  open_output("test_children_1", 0x1);
  open_output("test_children_2", 0x2);
  torrent::log_add_group_output(GROUP_PARENT_1, "test_children_1");
  torrent::log_add_group_output(GROUP_PARENT_2, "test_children_2");

  torrent::log_add_child(GROUP_PARENT_1, GROUP_CHILD_1);
  torrent::log_add_child(GROUP_CHILD_1,  GROUP_CHILD_1_1);

  // std::cout << "cached_output(" << torrent::log_groups[GROUP_PARENT_1].cached_outputs() << ')';

  LTUNIT_ASSERT_OUTPUT(GROUP_PARENT_1,  0x1, "parent_1", "parent_1");
  LTUNIT_ASSERT_OUTPUT(GROUP_CHILD_1,   0x1, "child_1", "child_1");
  LTUNIT_ASSERT_OUTPUT(GROUP_CHILD_1_1, 0x1, "child_1", "child_1");

  torrent::log_add_child(GROUP_PARENT_2, GROUP_CHILD_1);

  LTUNIT_ASSERT_OUTPUT(GROUP_PARENT_2,  0x2, "parent_2", "parent_2");
  LTUNIT_ASSERT_OUTPUT(GROUP_CHILD_1,   0x3, "child_1", "child_1");
  LTUNIT_ASSERT_OUTPUT(GROUP_CHILD_1_1, 0x3, "child_1", "child_1");
}

void
test_log::test_file_output() {
  std::string filename = "test_log.XXXXXX";

  mktemp(&*filename.begin());

  torrent::log_open_file_output("test_file", filename.c_str());
  torrent::log_add_group_output(GROUP_PARENT_1, "test_file");

  lt_log_print(GROUP_PARENT_1, "test_file");

  torrent::log_cleanup(); // To ensure we flush the buffers.

  std::ifstream temp_file(filename.c_str());

  CPPUNIT_ASSERT(temp_file.good());

  char buffer[256];
  temp_file.getline(buffer, 256);

  CPPUNIT_ASSERT_MESSAGE(buffer, std::string(buffer).find("test_file") != std::string::npos);
  std::remove(filename.c_str());
}

void
test_log::test_file_output_append() {
  std::string filename = "test_log.XXXXXX";

  mktemp(&*filename.begin());

  torrent::log_open_file_output("test_file", filename.c_str(), false);
  torrent::log_add_group_output(GROUP_PARENT_1, "test_file");

  lt_log_print(GROUP_PARENT_1, "test_line_1");

  torrent::log_cleanup(); // To ensure we flush the buffers.

  // re-open and write 2nd line
  torrent::log_open_file_output("test_file", filename.c_str(), true);
  torrent::log_add_group_output(GROUP_PARENT_1, "test_file");

  lt_log_print(GROUP_PARENT_1, "test_line_2");

  torrent::log_cleanup(); // To ensure we flush the buffers.

  std::ifstream temp_file(filename.c_str());

  CPPUNIT_ASSERT(temp_file.good());

  char buffer_line1[256];
  temp_file.getline(buffer_line1, 256);

  char buffer_line2[256];
  temp_file.getline(buffer_line2, 256);

  CPPUNIT_ASSERT_MESSAGE(buffer_line1, std::string(buffer_line1).find("test_line_1") != std::string::npos);
  CPPUNIT_ASSERT_MESSAGE(buffer_line2, std::string(buffer_line2).find("test_line_2") != std::string::npos);
  std::remove(filename.c_str());
}
