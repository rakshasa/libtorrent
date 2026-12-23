#ifndef LIBTORRENT_DHT_DHT_ROUTER_H
#define LIBTORRENT_DHT_DHT_ROUTER_H

#include "dht/dht_node.h"
#include "dht/dht_hash_map.h"
#include "dht/dht_server.h"
#include "torrent/hash_string.h"
#include "torrent/object.h"
#include "torrent/net/types.h"
#include "torrent/system/scheduler.h"
#include "torrent/tracker/dht_controller.h"

#include <chrono>
#include <optional>

namespace torrent {

class DhtBucket;
class DhtTracker;
class TrackerDht;

// Main DHT class, maintains the routing table of known nodes and talks to the
// DhtServer object that handles the actual communication.

class DhtRouter : public DhtNode {
public:
  // How many bytes to return and verify from the 20-byte SHA token.
  static constexpr unsigned int size_token = 8;

  // Retry initial bootstrapping every 10 seconds while the table holds fewer than num_bootstrap_complete nodes:
  // at a minute a fresh table held 2 nodes for 60 s and 84 after 100 s; each retry is a handful of packets.
  static constexpr unsigned int timeout_bootstrap_retry  =          10;
  static constexpr unsigned int timeout_update           =     15 * 60;  // Regular housekeeping updates every 15 minutes.
  static constexpr unsigned int timeout_bucket_bootstrap =     15 * 60;  // Bootstrap idle buckets after 15 minutes.
  static constexpr unsigned int timeout_remove_node      = 4 * 60 * 60;  // Remove unresponsive nodes after 4 hours.
  static constexpr unsigned int timeout_peer_announce    =     30 * 60;  // Remove peers which haven't reannounced for 30 minutes.
  static constexpr unsigned int timeout_tracker_evict    =     60 * 60;  // Evict stale trackers hourly while at max_trackers.

  // Maximum number of info hashes we keep peer lists for. Entries are removed
  // once they hold no peers, and while the table is full the least recently
  // announced 5% are evicted every timeout_tracker_evict.
  static constexpr size_t max_trackers      = 1024;
  static constexpr size_t num_tracker_evict = max_trackers / 20;

  // A node ID of all zero.
  static HashString zero_id;

  // One router per address family (BEP 32): AF_INET reads and writes "nodes" and "contacts" in the cache,
  // AF_INET6 "nodes6" and "contacts6"; both share "self_id".
  DhtRouter(tracker::DhtController* controller, const Object& cache, int family = AF_INET);
  ~DhtRouter();

  int                 family() const                     { return m_family; }
  const char*         log_name() const                   { return m_family == AF_INET6 ? "dht6_router" : "dht_router"; }

  void                start(int port);
  void                stop();

  bool                is_active()                        { return m_server.is_active(); }

  // Pass NULL to cancel_announce to cancel all announces for the tracker. Only the primary family's announce
  // reports progress and success or failure to the tracker; the other delivers peers.
  void                announce(const HashString& info_hash, std::weak_ptr<TrackerDht> tracker, bool primary = true);
  void                cancel_announce(const HashString& info_hash, std::weak_ptr<TrackerDht> tracker);

  // Returns NULL if not tracking the torrent unless create is true.
  DhtTracker*         get_tracker(const HashString& hash, bool create);

  // Evict the least recently announced trackers if the table is full and
  // timeout_tracker_evict has passed since the last eviction.
  void                evict_stale_trackers();

  // Check if we are interested in inserting a new node of the given ID
  // into our table (i.e. if we have space or bad nodes in the corresponding bucket).
  bool                want_node(const HashString& id);

  // Add the given host to the list of potential contacts if we haven't
  // completed the bootstrap process, or contact the given address directly.

  // TODO: Remoce add_contact.... And make it check that sa is inet.

  void                add_bootstrap_contact(const std::string& host, int port);
  void                contact(const sockaddr* sa, int port);

  // Retrieve node of given ID in constant time. Return NULL if not found, unless
  // it's our own ID in which case it returns the DhtRouter object.
  DhtNode*            get_node(const HashString& id);

  // Search for node with given address in O(n), disregarding the port.
  DhtNode*            find_node(const sockaddr* sa);

  // Whenever a node queries us, replies, or is confirmed inactive (no reply),
  // we need to update its status.
  DhtNode*            node_queried(const HashString& id, const sockaddr* sa);
  DhtNode*            node_replied(const HashString& id, const sockaddr* sa);
  DhtNode*            node_inactive(const HashString& id, const sockaddr* sa);

  // Store compact node information (26 bytes, 38 for IPv6) for nodes closest to the
  // given ID in the given buffer, return new buffer end.
  raw_string          get_closest_nodes(const HashString& id)  { return find_bucket(id)->second->full_bucket(); }

  // Store DHT cache in the given container.
  Object*             store_cache(Object* container) const;

  // Create and verify a token. Tokens are valid between 15-30 minutes from creation.
  raw_string          make_token(const sockaddr* sa, char* buffer) const;
  bool                token_valid(raw_string token, const sockaddr* sa) const;

  tracker::DhtController::protocol_statistics_type get_statistics() const;
  void                                    reset_statistics()  { m_server.reset_statistics(); }

private:
  // Hostname and port of potential bootstrap nodes.
  using contact_t = std::pair<std::string, int>;

  // Number of nodes we need to consider the bootstrap process complete.
  static constexpr unsigned int num_bootstrap_complete = 32;

  // Maximum number of potential contacts to keep until bootstrap complete.
  static constexpr unsigned int num_bootstrap_contacts = 64;

  bool                check_nodes_populated() const    { return m_nodes.size() >= num_bootstrap_complete; }

  using DhtBucketList = std::map<const HashString, DhtBucket*>;

  DhtBucketList::iterator find_bucket(const HashString& id);

  bool                add_node_to_bucket(DhtNode* node);
  void                delete_node(const DhtNodeList::accessor& itr);

  void                store_closest_nodes(const HashString& id, DhtBucket* bucket);

  DhtBucketList::iterator split_bucket(const DhtBucketList::iterator& itr, DhtNode* node);

  void                bootstrap();
  void                bootstrap_bucket(const DhtBucket* bucket);

  void                receive_timeout();
  void                receive_timeout_bootstrap();

  // buffer needs to hold an SHA1 hash (20 bytes), not just the token (8 bytes)
  static char*        generate_token(const sockaddr* sa, int token, char buffer[20]);

  tracker::DhtController* m_controller;
  int                 m_family;

  system::SchedulerEntry m_task_timeout;

  DhtServer           m_server{nullptr};
  DhtNodeList         m_nodes;
  DhtBucketList       m_routingTable;
  DhtTrackerList      m_trackers;
  HashString          m_contactId;

  std::optional<std::deque<contact_t>> m_contacts;

  int                 m_numRefresh{0};
  std::chrono::seconds m_lastTrackerEvict{0};

  bool                m_networkUp;

  // Secret keys used for generating announce tokens.
  int                 m_curToken;
  int                 m_prevToken;

  system::callback_id m_resolver_callback_id;
};

inline raw_string
DhtRouter::make_token(const sockaddr* sa, char* buffer) const {
  return raw_string(generate_token(sa, m_curToken, buffer), size_token);
}

} // namespace torrent

#endif
