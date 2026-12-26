#ifndef LIBTORRENT_NET_THREAD_NET_H
#define LIBTORRENT_NET_THREAD_NET_H

#include "torrent/common.h"
#include "torrent/system/thread.h"
#include "torrent/system/thread_pool.h"

namespace torrent {

namespace net {

class DnsBuffer;
class DnsCache;
class HttpStack;
class UdnsResolver;

} // namespace net

class LIBTORRENT_EXPORT ThreadNet : public system::Thread {
public:
  ~ThreadNet() override;

  static void         create_thread();
  static void         destroy_thread();
  static ThreadNet*   thread_net();

  const char*         name() const override { return "rtorrent-net"; }

  void                init_thread() override;
  void                init_thread_post_local() override;
  void                cleanup_thread() override;

  // Sends to the peers. The pool belongs to the main thread.
  system::ThreadPool* peer_write_pool()       { return m_peer_write_pool.get(); }

protected:
  friend class ThreadNetInternal;
  friend class torrent::net::DnsCache;
  friend class torrent::net::DnsBuffer;
  friend class torrent::net::HttpStack;
  friend class torrent::net::Resolver;

  void                      call_events() override;
  std::chrono::microseconds next_timeout() override;

  net::HttpStack*           http_stack() const    { return m_http_stack.get(); }
  net::DnsBuffer*           dns_buffer() const    { return m_dns_buffer.get(); }
  net::DnsCache*            dns_cache() const     { return m_dns_cache.get(); }
  net::UdnsResolver*        dns_resolver() const  { return m_dns_resolver.get(); }

private:
  ThreadNet() = default;

  static void         set_max_connections();

  static ThreadNet*   m_thread_net;

  system::callback_id m_events_callback_id;

  std::unique_ptr<net::HttpStack>    m_http_stack;
  std::unique_ptr<net::DnsBuffer>    m_dns_buffer;
  std::unique_ptr<net::DnsCache>     m_dns_cache;
  std::unique_ptr<net::UdnsResolver> m_dns_resolver;

  std::unique_ptr<system::ThreadPool> m_peer_write_pool;
};

} // namespace torrent

#endif // LIBTORRENT_NET_THREAD_NET_H
