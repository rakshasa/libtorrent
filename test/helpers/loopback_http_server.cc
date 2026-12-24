#include "config.h"

#include "test/helpers/loopback_http_server.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <stdexcept>
#include <fcntl.h>
#include <poll.h>
#include <unistd.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>

#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif

namespace {

constexpr int poll_timeout_ms = 20;

bool
wait_for(int fd, short events) {
  pollfd p{fd, events, 0};
  return ::poll(&p, 1, poll_timeout_ms) == 1;
}

} // namespace

std::string
LoopbackHttpServer::Request::header(const std::string& name) const {
  auto same_char = [](char a, char b) { return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b)); };
  auto key       = "\r\n" + name + ": ";
  auto itr       = std::search(headers.begin(), headers.end(), key.begin(), key.end(), same_char);

  if (itr == headers.end())
    return "";

  auto first = std::distance(headers.begin(), itr) + key.size();

  return headers.substr(first, headers.find("\r\n", first) - first);
}

LoopbackHttpServer::LoopbackHttpServer(handler_type handler)
  : m_handler(std::move(handler)) {

  sockaddr_in sa{};
  socklen_t   length = sizeof(sa);

  sa.sin_family      = AF_INET;
  sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

  m_listen_fd = ::socket(AF_INET, SOCK_STREAM, 0);

  if (m_listen_fd == -1 ||
      ::bind(m_listen_fd, reinterpret_cast<sockaddr*>(&sa), sizeof(sa)) == -1 ||
      ::listen(m_listen_fd, 16) == -1 ||
      ::getsockname(m_listen_fd, reinterpret_cast<sockaddr*>(&sa), &length) == -1)
    throw std::runtime_error("LoopbackHttpServer could not listen.");

  m_url    = "http://127.0.0.1:" + std::to_string(ntohs(sa.sin_port)) + "/";
  m_thread = std::thread([this] { run(); });
}

LoopbackHttpServer::~LoopbackHttpServer() {
  m_stopping = true;
  m_thread.join();

  ::close(m_listen_fd);
}

std::vector<LoopbackHttpServer::Request>
LoopbackHttpServer::requests() const {
  auto guard = std::scoped_lock(m_mutex);
  return m_requests;
}

std::string
LoopbackHttpServer::status_answer(const std::string& status, const std::string& body) {
  return "HTTP/1.1 " + status + "\r\nContent-Length: " + std::to_string(body.size()) + "\r\nConnection: close\r\n\r\n" + body;
}

std::string
LoopbackHttpServer::range_answer(const Request& request, const std::string& content) {
  unsigned long long first{};
  unsigned long long last{};

  if (std::sscanf(request.header("Range").c_str(), "bytes=%llu-%llu", &first, &last) != 2)
    return status_answer("200 OK", content);

  if (first > last || last >= content.size())
    return status_answer("416 Range Not Satisfiable");

  return status_answer("206 Partial Content\r\nContent-Range: bytes " + std::to_string(first) + "-" + std::to_string(last) +
                       "/" + std::to_string(content.size()),
                       content.substr(first, last - first + 1));
}

void
LoopbackHttpServer::run() {
  while (!m_stopping) {
    if (!wait_for(m_listen_fd, POLLIN))
      continue;

    int fd = ::accept(m_listen_fd, nullptr, nullptr);

    if (fd == -1)
      continue;

    ::fcntl(fd, F_SETFL, O_NONBLOCK);

    answer(fd);
    ::close(fd);
  }
}

void
LoopbackHttpServer::answer(int fd) {
  std::string received;

  while (received.find("\r\n\r\n") == std::string::npos) {
    if (m_stopping)
      return;

    if (!wait_for(fd, POLLIN))
      continue;

    char    buffer[4096];
    ssize_t size = ::recv(fd, buffer, sizeof(buffer), 0);

    if (size <= 0)
      return;

    received.append(buffer, size);
  }

  auto path_first = received.find(' ') + 1;

  Request request;
  request.path    = received.substr(path_first, received.find(' ', path_first) - path_first);
  request.headers = received.substr(received.find("\r\n"));

  {
    auto guard = std::scoped_lock(m_mutex);
    m_requests.push_back(request);
  }

  std::string to_send  = m_handler(request);
  size_t      position = 0;

  while (position < to_send.size()) {
    if (m_stopping)
      return;

    if (!wait_for(fd, POLLOUT))
      continue;

    ssize_t size = ::send(fd, to_send.data() + position, to_send.size() - position, MSG_NOSIGNAL);

    if (size <= 0)
      return;

    position += size;
  }
}
