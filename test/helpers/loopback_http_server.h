#ifndef TEST_HELPERS_LOOPBACK_HTTP_SERVER_H
#define TEST_HELPERS_LOOPBACK_HTTP_SERVER_H

#include <atomic>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

// Answers one request per connection, one connection at a time.
class LoopbackHttpServer {
public:
  struct Request {
    std::string header(const std::string& name) const;

    std::string path;
    std::string headers;
  };

  // Returns all of the answer, including the status line and the headers.
  using handler_type = std::function<std::string(const Request&)>;

  LoopbackHttpServer(handler_type handler);
  ~LoopbackHttpServer();

  // Ends with a slash.
  std::string          url() const { return m_url; }

  std::vector<Request> requests() const;

  static std::string   status_answer(const std::string& status, const std::string& body = "");

  // Answers with the range the request asks for.
  static std::string   range_answer(const Request& request, const std::string& content);

private:
  LoopbackHttpServer(const LoopbackHttpServer&) = delete;
  LoopbackHttpServer& operator=(const LoopbackHttpServer&) = delete;

  void                 run();
  void                 answer(int fd);

  handler_type         m_handler;
  int                  m_listen_fd{-1};
  std::string          m_url;

  mutable std::mutex   m_mutex;
  std::vector<Request> m_requests;

  std::atomic<bool>    m_stopping{};
  std::thread          m_thread;
};

#endif // TEST_HELPERS_LOOPBACK_HTTP_SERVER_H
