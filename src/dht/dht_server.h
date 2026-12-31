#ifndef LIBTORRENT_DHT_SERVER_H
#define LIBTORRENT_DHT_SERVER_H

#include <array>
#include <deque>
#include <map>
#include <set>

#include "dht/dht_transaction.h"
#include "dht/udp_router.h"
#include "torrent/types/sha1_hash.h"
#include "torrent/object_raw_bencode.h"
#include "torrent/system/scheduler.h"

// TODO: Remove.
#include "net/address_list.h"

namespace torrent {

class DhtBucket;
class DhtNode;
class DhtRouter;

class DownloadInfo;
class DhtMessage;
class TrackerDht;

// UDP server that handles the DHT node communications.

class DhtServer {
public:
  DhtServer(DhtRouter* self);
  ~DhtServer();

  bool                is_active() const                  { return m_udp_router.is_open(); }

  void                start(int port);
  void                stop();

  unsigned int        queries_received() const           { return m_queries_received; }
  unsigned int        queries_sent() const               { return m_queries_sent; }
  unsigned int        queries_retried() const            { return m_queries_retried; }
  unsigned int        replies_sent() const               { return m_replies_sent; }
  unsigned int        replies_received() const           { return m_replies_received; }
  unsigned int        errors_received() const            { return m_errors_received; }
  unsigned int        errors_caught() const              { return m_errors_caught; }
  void                reset_statistics();

  // Contact a node to see if it replies. Set id=0 if unknown.
  void                ping(const sha1_hash& id, const sockaddr* sa);

  // Do a find_node search with the given contacts as starting point for the
  // search.
  void                find_node(const DhtBucket& contacts, const sha1_hash& target);

  // Do DHT announce, starting with the given contacts. A primary announce reports its progress and outcome to
  // the tracker, a secondary one (the other address family) only its peers.
  void                announce(const DhtBucket& contacts, const sha1_hash& infoHash, std::weak_ptr<TrackerDht> tracker, bool primary = true);

  // Cancel given announce for given tracker, or all matching announces if info/tracker NULL.
  void                cancel_announce(const sha1_hash& info_hash, std::weak_ptr<TrackerDht> tracker);

  // Called every 15 minutes.
  void                update();

  void                check_search_completed(std::shared_ptr<dht::DhtSearch> search);
  void                check_search_trimming(std::shared_ptr<dht::DhtSearch> search);

private:
  // DHT error codes.
  static constexpr int dht_error_generic    = 201;
  // static constexpr int dht_error_server     = 202;
  static constexpr int dht_error_protocol   = 203;
  static constexpr int dht_error_bad_method = 204;

  static constexpr size_t       max_transactions   = 1024;

  struct [[gnu::packed]] compact_node_info {
    char                 _id[20];
    SocketAddressCompact _addr;

    sha1_hash&           id()            { return *sha1_hash::cast_from_data_no_check(_id); }
  };

  using node_info_list = std::list<compact_node_info>;
  using search_set     = std::set<std::shared_ptr<dht::DhtSearch>>;

  // Pending transactions.
  using transaction_map = std::map<DhtTransaction::key_type, std::shared_ptr<DhtTransaction>>;
  using transaction_itr = transaction_map::iterator;

  // DHT transaction names for given transaction type.
  static constexpr std::array queries{
    "ping",
    "find_node",
    "get_peers",
    "announce_peer",
  };

  static constexpr unsigned int packet_prio_high  = dht::UdpRouterInfo::priority_high;
  static constexpr unsigned int packet_prio_low   = dht::UdpRouterInfo::priority_low;
  static constexpr unsigned int packet_prio_reply = dht::UdpRouterInfo::priority_reply;

  void                process_query(const sha1_hash& id, const sockaddr* sa, const DhtMessage& req);

  bool                process_known_incoming(DhtTransaction::key_type key, dht::UdpRouter::buffer_type& buffer);
  void                process_unknown_incoming(DhtTransaction::key_type key, const sockaddr* sa, dht::UdpRouter::buffer_type& buffer);

  bool                process_response(transaction_itr itr, const sha1_hash& id, const DhtMessage& req);
  bool                process_error(transaction_itr itr);
  void                record_search_error(transaction_itr itr, const char* error);

  void                parse_find_node_reply(DhtTransactionSearch* t, const DhtMessage& res);
  void                add_search_contacts(DhtTransactionSearch* t, const DhtMessage& res);
  void                parse_get_peers_reply(DhtTransactionGetPeers* t, const DhtMessage& res);

  void                find_node_next(DhtTransactionSearch* t);

  std::shared_ptr<DhtMessage> create_query(transaction_itr itr, int tx_id);

  void                create_response(const DhtMessage& req, const sockaddr* sa, DhtMessage& reply);
  void                create_error(const DhtMessage& req, const sockaddr* sa, int num, const char* msg);
  void                create_error(const DhtMessage& req, const sockaddr* sa, int num, const std::string& msg);

  void                send_reply(const sockaddr* sa, DhtMessage& reply, unsigned int priority);

  void                create_find_node_response(const DhtMessage& arg, DhtMessage& reply);
  void                create_get_peers_response(const DhtMessage& arg, const sockaddr* sa, DhtMessage& reply);
  void                create_announce_peer_response(const DhtMessage& arg, const sockaddr* sa, DhtMessage& reply);

  int                 add_transaction(std::shared_ptr<DhtTransaction> transaction, unsigned int priority);

  // This returns the iterator after the given one or end()
  transaction_itr     failed_transaction(transaction_itr itr, bool quick, bool router_disconnected = false);
  transaction_itr     erase_transaction(transaction_itr itr);
  transaction_itr     erase_transaction_skip_disconnect(transaction_itr itr);

  void                clear_transactions();

  DhtRouter*          m_router{};
  dht::UdpRouter      m_udp_router;

  search_set          m_searches;

  transaction_map     m_transactions;
  uint32_t            m_next_reply_id{};

  unsigned int        m_queries_received{};
  unsigned int        m_queries_sent{};
  unsigned int        m_queries_retried{};
  unsigned int        m_replies_sent{};
  unsigned int        m_replies_received{};
  unsigned int        m_errors_received{};
  unsigned int        m_errors_caught{};

  bool                m_network_up{false};
};

inline void
DhtServer::create_error(const DhtMessage& req, const sockaddr* sa, int num, const std::string& msg) {
  create_error(req, sa, num, msg.c_str());
}

namespace dht {

class dht_error : public network_error {
public:
  dht_error(int code, const char* message) : m_message(message), m_code(code) {}

  int                 code() const noexcept          { return m_code; }
  const char*         what() const noexcept override { return m_message; }

private:
  const char*         m_message;
  int                 m_code;
};

} // namespace dht

} // namespace torrent

#endif
