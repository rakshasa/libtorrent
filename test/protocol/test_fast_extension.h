#include "test/helpers/test_main_thread.h"

class test_fast_extension : public TestFixtureWithMainThread {
  CPPUNIT_TEST_SUITE(test_fast_extension);

  CPPUNIT_TEST(test_peer_support);
  CPPUNIT_TEST(test_write_and_read_reject_request);

  CPPUNIT_TEST(test_handshake_reads_have_all);
  CPPUNIT_TEST(test_handshake_reads_have_none);
  CPPUNIT_TEST(test_handshake_refuses_wrong_length_and_second_bitfield);
  CPPUNIT_TEST(test_handshake_leaves_have_all_without_support);

  CPPUNIT_TEST(test_rejected_request_frees_block);
  CPPUNIT_TEST(test_suggest_and_allowed_fast_are_read);
  CPPUNIT_TEST(test_late_have_none);
  CPPUNIT_TEST(test_late_have_all_closes);
  CPPUNIT_TEST(test_message_without_support_closes);

  CPPUNIT_TEST(test_handshake_sets_reserved_bit);
  CPPUNIT_TEST(test_handshake_sends_have_all_or_none);
  CPPUNIT_TEST(test_handshake_sends_bitfield);

  CPPUNIT_TEST(test_choke_rejects_upload_queue);
  CPPUNIT_TEST(test_refused_requests_are_rejected);
  CPPUNIT_TEST(test_canceled_request_is_rejected);
  CPPUNIT_TEST(test_unchoke_waits_for_rejects);
  CPPUNIT_TEST(test_no_rejects_without_support);
  CPPUNIT_TEST(test_too_many_unread_rejects_close);

  CPPUNIT_TEST(test_allowed_fast_is_ordered);
  CPPUNIT_TEST(test_allowed_fast_is_requested_while_choked);
  CPPUNIT_TEST(test_allowed_fast_waits_for_interest_and_slot);
  CPPUNIT_TEST(test_allowed_fast_stays_requested_after_choke);
  CPPUNIT_TEST(test_rejected_allowed_fast_is_not_asked_again);

  CPPUNIT_TEST(test_canceled_requests_are_replaced);

  CPPUNIT_TEST_SUITE_END();

public:
  void test_peer_support();
  void test_write_and_read_reject_request();

  void test_handshake_reads_have_all();
  void test_handshake_reads_have_none();
  void test_handshake_refuses_wrong_length_and_second_bitfield();
  void test_handshake_leaves_have_all_without_support();

  void test_rejected_request_frees_block();
  void test_suggest_and_allowed_fast_are_read();
  void test_late_have_none();
  void test_late_have_all_closes();
  void test_message_without_support_closes();

  void test_handshake_sets_reserved_bit();
  void test_handshake_sends_have_all_or_none();
  void test_handshake_sends_bitfield();

  void test_choke_rejects_upload_queue();
  void test_refused_requests_are_rejected();
  void test_canceled_request_is_rejected();
  void test_unchoke_waits_for_rejects();
  void test_no_rejects_without_support();
  void test_too_many_unread_rejects_close();

  void test_allowed_fast_is_ordered();
  void test_allowed_fast_is_requested_while_choked();
  void test_allowed_fast_waits_for_interest_and_slot();
  void test_allowed_fast_stays_requested_after_choke();
  void test_rejected_allowed_fast_is_not_asked_again();

  void test_canceled_requests_are_replaced();
};
