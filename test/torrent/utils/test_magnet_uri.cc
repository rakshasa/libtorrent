#include "config.h"

#include "test_magnet_uri.h"

#include <string>
#include <torrent/exceptions.h>
#include <torrent/hash_string.h>
#include <torrent/utils/magnet_uri.h>
#include <torrent/utils/string_manip.h>

CPPUNIT_TEST_SUITE_NAMED_REGISTRATION(test_magnet_uri, "torrent/utils");

namespace {

const char* hex_hash = "0123456789abcdef0123456789abcdef01234567";

torrent::HashString
expected_hash() {
  torrent::HashString hash;

  torrent::utils::transform_from_hex(std::string(hex_hash), hash);

  return hash;
}

}

void
test_magnet_uri::test_hex_info_hash() {
  auto magnet = torrent::utils::parse_magnet_uri(
    "magnet:?xt=urn:btih:" + std::string(hex_hash) +
    "&dn=example"
    "&tr=https%3A%2F%2Ftracker.example%2Fannounce"
    "&tr=udp%3A%2F%2Ftracker.example%3A6969%2Fannounce");

  CPPUNIT_ASSERT(magnet.hash == expected_hash());
  CPPUNIT_ASSERT_EQUAL(size_t(2), magnet.trackers.size());
  CPPUNIT_ASSERT_EQUAL(std::string("https://tracker.example/announce"), magnet.trackers.at(0));
  CPPUNIT_ASSERT_EQUAL(std::string("udp://tracker.example:6969/announce"), magnet.trackers.at(1));
}

void
test_magnet_uri::test_base32_info_hash() {
  auto magnet = torrent::utils::parse_magnet_uri(
    "magnet:?xt=urn:btih:AERUKZ4JVPG66AJDIVTYTK6N54ASGRLH"
    "&tr=udp%3A%2F%2Ftracker.example%3A80");

  CPPUNIT_ASSERT(magnet.hash == expected_hash());
  CPPUNIT_ASSERT_EQUAL(size_t(1), magnet.trackers.size());
  CPPUNIT_ASSERT_EQUAL(std::string("udp://tracker.example:80"), magnet.trackers.at(0));
}

void
test_magnet_uri::test_url_encoded_info_hash() {
  auto magnet = torrent::utils::parse_magnet_uri(
    "magnet:?xt=urn:btih:%01%23%45%67%89%AB%CD%EF%01%23%45%67%89%AB%CD%EF%01%23%45%67");

  CPPUNIT_ASSERT(magnet.hash == expected_hash());
  CPPUNIT_ASSERT(magnet.trackers.empty());
}

void
test_magnet_uri::test_skips_other_exact_topics() {
  auto magnet = torrent::utils::parse_magnet_uri(
    "magnet:?xt=urn:btmh:1220caf1e1c30e81cb361b9ee167c4aa64228a7fa4fa9f6105232b28ad099f3a302e"
    "&xt=urn:btih:" + std::string(hex_hash));

  CPPUNIT_ASSERT(magnet.hash == expected_hash());
  CPPUNIT_ASSERT(magnet.trackers.empty());
}

void
test_magnet_uri::test_duplicate_trackers_are_kept() {
  auto magnet = torrent::utils::parse_magnet_uri(
    "magnet:?xt=urn:btih:" + std::string(hex_hash) +
    "&tr=udp%3A%2F%2Ftracker.example%3A80"
    "&tr=udp%3A%2F%2Ftracker.example%3A80");

  CPPUNIT_ASSERT_EQUAL(size_t(2), magnet.trackers.size());
  CPPUNIT_ASSERT_EQUAL(magnet.trackers.at(0), magnet.trackers.at(1));
}

void
test_magnet_uri::test_rejects_invalid_uris() {
  const char* invalid[] = {
    "http://example.com/",
    "magnet:?dn=no-hash",
    "magnet:?xt=urn:btih:0123456789abcdef",
    "magnet:?xt=urn:btih:%zz",
    "magnet:?xt",
  };

  for (const char* uri : invalid) {
    bool threw = false;

    try {
      torrent::utils::parse_magnet_uri(uri);

    } catch (const torrent::input_error&) {
      threw = true;
    }

    CPPUNIT_ASSERT_MESSAGE(uri, threw);
  }
}
