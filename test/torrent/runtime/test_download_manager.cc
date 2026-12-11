#include "config.h"

#include "test_download_manager.h"

#include <cstdio>
#include <csignal>
#include <thread>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>

#include "runtime_manager.h"
#include "torrent/runtime/download_manager.h"

CPPUNIT_TEST_SUITE_NAMED_REGISTRATION(test_download_manager, "torrent/runtime");

void
test_download_manager::tearDown() {
  TestFixtureWithMainThread::tearDown();
  torrent::RuntimeManager::destroy();
}

void
test_download_manager::test_main_thread_access() {
  CPPUNIT_ASSERT(torrent::runtime::download_manager() != nullptr);

#ifndef NDEBUG
  auto child = fork();
  CPPUNIT_ASSERT(child >= 0);

  if (child == 0) {
    rlimit limit{0, 0};
    setrlimit(RLIMIT_CORE, &limit);
    std::freopen("/dev/null", "w", stderr);
    std::thread worker([] { torrent::runtime::download_manager(); });
    worker.join();
    _exit(0);
  }

  int status = 0;
  CPPUNIT_ASSERT(waitpid(child, &status, 0) == child);
  CPPUNIT_ASSERT(WIFSIGNALED(status));
  CPPUNIT_ASSERT_EQUAL(SIGABRT, WTERMSIG(status));
#endif
}
