TESTS = \
	LibTorrent_Test_Protocol \
	LibTorrent_Test_Torrent_Net \
	LibTorrent_Test_Torrent_Runtime \
	LibTorrent_Test_Torrent_Utils \
	LibTorrent_Test_Torrent \
	LibTorrent_Test_Data \
	LibTorrent_Test_Net \
	LibTorrent_Test_Tracker \
	LibTorrent_Test

check_PROGRAMS = $(TESTS)

CPPUNIT_CFLAGS += -DLT_CPPUNIT_TESTING

# This can cause duplicate symbols, so export anything that causes issues.

# LibTorrent_Test_LDADD = ../src/libtorrent.la
LibTorrent_Test_LDADD = \
	../src/libtorrent.la \
	../src/libtorrent_other.la \
	../src/torrent/libtorrent_torrent.la

LibTorrent_Test_Torrent_Net_LDADD = $(LibTorrent_Test_LDADD)
LibTorrent_Test_Torrent_Runtime_LDADD = $(LibTorrent_Test_LDADD)
LibTorrent_Test_Torrent_Utils_LDADD = $(LibTorrent_Test_LDADD)
LibTorrent_Test_Torrent_LDADD = $(LibTorrent_Test_LDADD)
LibTorrent_Test_Data_LDADD = $(LibTorrent_Test_LDADD)
LibTorrent_Test_Net_LDADD = $(LibTorrent_Test_LDADD)
LibTorrent_Test_Tracker_LDADD = $(LibTorrent_Test_LDADD)

LibTorrent_Test_Common = \
	main.cc \
	helpers/expect_fd.h \
	helpers/expect_utils.h \
	helpers/loopback_http_server.cc \
	helpers/loopback_http_server.h \
	helpers/mock_compare.h \
	helpers/mock_function.cc \
	helpers/mock_function.h \
	helpers/network.cc \
	helpers/network.h \
	helpers/progress_listener.cc \
	helpers/progress_listener.h \
	helpers/protectors.cc \
	helpers/protectors.h \
	helpers/test_fixture.cc \
	helpers/test_fixture.h \
	helpers/test_main_thread.cc \
	helpers/test_main_thread.h \
	helpers/test_thread.cc \
	helpers/test_thread.h \
	helpers/test_utils.h \
	helpers/tracker_test.cc \
	helpers/tracker_test.h \
	helpers/utils.h

# The two src/ files are compiled into the test binary itself: this test
# constructs a full DownloadProtocol, and the convenience libraries have
# circular references (other <-> torrent) that a single link pass cannot
# close, so the leaf units the pass would miss are provided directly.
LibTorrent_Test_Protocol_SOURCES = $(LibTorrent_Test_Common) \
	protocol/test_buffered_messages.cc \
	protocol/test_buffered_messages.h \
	protocol/test_download_slot_rotation.cc \
	protocol/test_download_slot_rotation.h \
	protocol/test_peer_writer.cc \
	protocol/test_peer_writer.h \
	protocol/test_upload_reader.cc \
	protocol/test_upload_reader.h \
	protocol/test_upload_slot_rotation.cc \
	protocol/test_upload_slot_rotation.h \
	protocol/test_extensions.cc \
	protocol/test_extensions.h \
	protocol/test_handshake.cc \
	protocol/test_handshake.h \
	protocol/test_fast_extension.cc \
	protocol/test_fast_extension.h \
	protocol/test_pex_added6.cc \
	protocol/test_pex_added6.h \
	protocol/test_idle_peers.cc \
	protocol/test_idle_peers.h \
	protocol/test_pex_unroutable.cc \
	protocol/test_pex_unroutable.h \
	protocol/test_peer_redial.cc \
	protocol/test_peer_redial.h \
	../src/data/socket_file.cc \
	../src/utils/fd_close_queue.cc

LibTorrent_Test_Protocol_LDADD = \
	../src/libtorrent.la \
	../src/libtorrent_other.la \
	../src/torrent/libtorrent_torrent.la

LibTorrent_Test_Torrent_Net_SOURCES = $(LibTorrent_Test_Common) \
	torrent/net/test_address_info.cc \
	torrent/net/test_address_info.h \
	torrent/net/test_fd.cc \
	torrent/net/test_fd.h \
	torrent/net/test_socket_address.cc \
	torrent/net/test_socket_address.h \
	torrent/net/test_socket_address_key.cc \
	torrent/net/test_socket_address_key.h

LibTorrent_Test_Torrent_Runtime_SOURCES = $(LibTorrent_Test_Common) \
	torrent/runtime/test_download_manager.cc \
	torrent/runtime/test_download_manager.h \
	torrent/runtime/test_network_config.cc \
	torrent/runtime/test_network_config.h \
	torrent/runtime/test_network_manager.cc \
	torrent/runtime/test_network_manager.h \
	torrent/runtime/test_socket_manager.cc \
	torrent/runtime/test_socket_manager.h

LibTorrent_Test_Torrent_Utils_SOURCES = $(LibTorrent_Test_Common) \
	torrent/utils/test_extents.cc \
	torrent/utils/test_extents.h \
	torrent/utils/test_linked_unordered_set.cc \
	torrent/utils/test_linked_unordered_set.h \
	torrent/utils/test_limited_vector.cc \
	torrent/utils/test_limited_vector.h \
	torrent/utils/test_log.cc \
	torrent/utils/test_log.h \
	torrent/utils/test_log_buffer.cc \
	torrent/utils/test_log_buffer.h \
	torrent/utils/directory_events_test.cc \
	torrent/utils/directory_events_test.h \
	torrent/utils/test_option_strings.cc \
	torrent/utils/test_option_strings.h \
	torrent/utils/test_rate.cc \
	torrent/utils/test_rate.h \
	torrent/utils/test_queue_buckets.cc \
	torrent/utils/test_queue_buckets.h \
	torrent/utils/test_thread_base.cc \
	torrent/utils/test_thread_base.h \
	torrent/utils/test_thread_pool.cc \
	torrent/utils/test_thread_pool.h \
	torrent/utils/test_uri_parser.cc \
	torrent/utils/test_uri_parser.h

LibTorrent_Test_Torrent_SOURCES = $(LibTorrent_Test_Common) \
	torrent/test_dht_controller.cc \
	torrent/test_dht_controller.h \
	torrent/test_connection_list.cc \
	torrent/test_connection_list.h \
	torrent/test_dht_router.cc \
	torrent/test_dht_router.h \
	torrent/object_test.cc \
	torrent/object_test.h \
	torrent/object_test_utils.cc \
	torrent/object_test_utils.h \
	torrent/test_string_utf8.cc \
	torrent/test_string_utf8.h \
	torrent/object_static_map_test.cc \
	torrent/object_static_map_test.h \
	torrent/object_stream_test.cc \
	torrent/object_stream_test.h \
	torrent/test_torrent.cc \
	torrent/test_torrent.h \
	torrent/test_tracker_controller.cc \
	torrent/test_tracker_controller.h \
	torrent/test_tracker_controller_features.cc \
	torrent/test_tracker_controller_features.h \
	torrent/test_tracker_controller_requesting.cc \
	torrent/test_tracker_controller_requesting.h \
	torrent/test_tracker_list.cc \
	torrent/test_tracker_list.h \
	torrent/test_tracker_list_features.cc \
	torrent/test_tracker_list_features.h \
	torrent/test_tracker_timeout.cc \
	torrent/test_tracker_timeout.h \
	../src/data/socket_file.cc \
	../src/utils/fd_close_queue.cc

LibTorrent_Test_Data_SOURCES = $(LibTorrent_Test_Common) \
	data/test_block.cc \
	data/test_block.h \
	data/test_chunk.cc \
	data/test_chunk.h \
	data/test_chunk_list.cc \
	data/test_chunk_list.h \
	data/test_chunk_read_task.cc \
	data/test_chunk_read_task.h \
	data/test_file_list.cc \
	data/test_file_list.h \
	data/test_file_manager.cc \
	data/test_file_manager.h \
	data/test_hash_check_queue.cc \
	data/test_hash_check_queue.h \
	data/test_hash_queue.cc \
	data/test_hash_queue.h

# Listen pulls in the same convenience-library cycle as the protocol tests above.
LibTorrent_Test_Net_SOURCES = $(LibTorrent_Test_Common) \
	../src/data/socket_file.cc \
	../src/utils/fd_close_queue.cc \
	net/test_listen.cc \
	net/test_listen.h \
	net/test_event_fd.cc \
	net/test_event_fd.h \
	net/test_throttle_list.cc \
	net/test_throttle_list.h \
	net/test_udns_stdrr.cc \
	net/test_udns_stdrr.h \
	net/test_curl_get.cc \
	net/test_curl_get.h \
	net/test_throttle.cc \
	net/test_throttle.h \
	net/test_udns_parse.cc \
	net/test_udns_parse.h \
	net/test_udns_resolver.cc \
	net/test_udns_resolver.h

LibTorrent_Test_Tracker_SOURCES = $(LibTorrent_Test_Common) \
	tracker/test_udp_router.cc \
	tracker/test_udp_router.h \
	tracker/test_tracker_http.cc \
	tracker/test_tracker_http.h

LibTorrent_Test_SOURCES = $(LibTorrent_Test_Common) \
	\
	dht/test_dht_announce_walk.cc \
	dht/test_dht_announce_walk.h \
	dht/test_dht_bucket.cc \
	dht/test_dht_bucket.h \
	dht/test_dht_ipv6.cc \
	dht/test_dht_ipv6.h \
	\
	rak/ranges_test.cc \
	rak/ranges_test.h \
	\
	protocol/test_pex_added6.cc \
	protocol/test_pex_added6.h \
	protocol/test_peer_chunks.cc \
	protocol/test_peer_chunks.h \
	protocol/test_protocol_buffer.cc \
	protocol/test_protocol_buffer.h \
	protocol/test_request_list.cc \
	protocol/test_request_list.h \
	../src/data/socket_file.cc \
	../src/utils/fd_close_queue.cc

LibTorrent_Test_Protocol_CXXFLAGS = $(CPPUNIT_CFLAGS)
LibTorrent_Test_Protocol_LDFLAGS = $(CPPUNIT_LIBS)
LibTorrent_Test_Torrent_Net_CXXFLAGS = $(CPPUNIT_CFLAGS)
LibTorrent_Test_Torrent_Net_LDFLAGS = $(CPPUNIT_LIBS)
LibTorrent_Test_Torrent_Runtime_CXXFLAGS = $(CPPUNIT_CFLAGS)
LibTorrent_Test_Torrent_Runtime_LDFLAGS = $(CPPUNIT_LIBS)
LibTorrent_Test_Torrent_Utils_CXXFLAGS = $(CPPUNIT_CFLAGS)
LibTorrent_Test_Torrent_Utils_LDFLAGS = $(CPPUNIT_LIBS)
LibTorrent_Test_Torrent_CXXFLAGS = $(CPPUNIT_CFLAGS)
LibTorrent_Test_Torrent_LDFLAGS = $(CPPUNIT_LIBS)
LibTorrent_Test_Data_CXXFLAGS = $(CPPUNIT_CFLAGS)
LibTorrent_Test_Data_LDFLAGS = $(CPPUNIT_LIBS)
LibTorrent_Test_Net_CXXFLAGS = $(CPPUNIT_CFLAGS)
LibTorrent_Test_Net_LDFLAGS = $(CPPUNIT_LIBS)
LibTorrent_Test_Tracker_CXXFLAGS = $(CPPUNIT_CFLAGS)
LibTorrent_Test_Tracker_LDFLAGS = $(CPPUNIT_LIBS)
LibTorrent_Test_CXXFLAGS = $(CPPUNIT_CFLAGS)
LibTorrent_Test_LDFLAGS = $(CPPUNIT_LIBS)

AM_CPPFLAGS = -I$(srcdir) -I$(top_srcdir) -I$(top_srcdir)/src/tracker -I$(top_srcdir)/src
