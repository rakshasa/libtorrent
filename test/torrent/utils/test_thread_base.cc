#include "config.h"

#include "test_thread_base.h"

#include <functional>
#include <future>
#include <thread>
#include <unistd.h>

#include "runtime_manager.h"
#include "helpers/test_thread.h"
#include "helpers/test_utils.h"
#include "torrent/exceptions.h"
#include "torrent/utils/log.h"
#include "torrent/system/callbacks.h"
#include "torrent/system/thread.h"

CPPUNIT_TEST_SUITE_NAMED_REGISTRATION(test_thread_base, "torrent/utils");

void
test_thread_base::test_ensure_callback() {
  auto thread = test_thread::create();
  torrent::RuntimeManager::initialize();
  thread->init_thread();

  auto id            = torrent::system::make_callback_id();
  auto concurrent_id = torrent::system::make_callback_id();
  auto shared_id     = torrent::system::make_callback_id();
  std::string       order;
  std::string       shared_order;
  std::atomic<bool> done{};
  std::atomic<bool> shared_done{};
  std::atomic<int>  concurrent_count{};

  thread->ensure_callback(id, [&] { order += 'a'; });
  thread->cancel_callback(id);
  thread->ensure_callback(id, [&] { order += 'x'; });
  thread->cancel_callback_and_wait(id);
  thread->ensure_callback(id, [&] {
      order += 'b';
      thread->ensure_callback(id, [&] { order += 'e'; });
      thread->callback([&] { done = true; });
    });
  thread->callback([&] { order += 'c'; });
  thread->ensure_callback(id, [&] { order += 'x'; });
  thread->callback(id, [&] { order += 'd'; });
  std::vector<std::thread> producers;

  for (int i = 0; i < 8; ++i)
    producers.emplace_back([&] { thread->ensure_callback(concurrent_id, [&] { ++concurrent_count; }); });

  for (auto& producer : producers)
    producer.join();

  thread->callback(shared_id, [&] {
      shared_order += 'a';
      thread->ensure_callback(shared_id, [&] {
          shared_order += 'c';
          shared_done = true;
        });
    });
  thread->ensure_callback(shared_id, [&] { shared_order += 'b'; });

  thread->start_thread();

  bool completed = wait_for_true([&] { return done.load() && shared_done.load(); });
  thread->stop_thread_wait();
  torrent::RuntimeManager::destroy();

  CPPUNIT_ASSERT(completed);
  CPPUNIT_ASSERT_EQUAL(std::string("bcde"), order);
  CPPUNIT_ASSERT_EQUAL(std::string("abc"), shared_order);
  CPPUNIT_ASSERT_EQUAL(1, concurrent_count.load());
}

void
test_thread_base::test_replace_and_cancel_callbacks() {
  auto thread = test_thread::create();
  torrent::RuntimeManager::initialize();
  thread->init_thread();

  auto first  = torrent::system::make_callback_id();
  auto second = torrent::system::make_callback_id();
  auto third  = torrent::system::make_callback_id();
  auto fourth = torrent::system::make_callback_id();
  std::atomic<int> result{};
  std::atomic<bool> done{};

  thread->callback(first, [&] { result += 100; });
  thread->replace_callback(first, [&] { result += 1; });
  thread->callback_interrupt(second, [&] { result += 100; });
  thread->replace_callback_interrupt(second, [&] { result += 2; });
  thread->callback(third, [&] { result += 100; });
  thread->callback(fourth, [&] { result += 100; });
  thread->cancel_callbacks({third, fourth});
  thread->callback([&] { done = true; });
  thread->start_thread();

  bool completed = wait_for_true([&] { return done.load(); });
  thread->stop_thread_wait();
  torrent::RuntimeManager::destroy();

  CPPUNIT_ASSERT(completed);
  CPPUNIT_ASSERT_EQUAL(3, result.load());
}

void
test_thread_base::test_basic() {
  auto thread = test_thread::create();

  CPPUNIT_ASSERT(thread->flags() == 0);

  CPPUNIT_ASSERT(!thread->is_active());
  CPPUNIT_ASSERT(thread->internal_poll() != nullptr);

  // Check active...
}

void
test_thread_base::test_lifecycle() {
  auto thread = test_thread::create();

  try {
    torrent::RuntimeManager::initialize();

    CPPUNIT_ASSERT(thread->state() == torrent::system::Thread::STATE_UNKNOWN);
    CPPUNIT_ASSERT(thread->test_state() == test_thread::TEST_NONE);

    thread->init_thread();
    CPPUNIT_ASSERT(thread->state() == torrent::system::Thread::STATE_INITIALIZED);
    CPPUNIT_ASSERT(thread->is_initialized());
    CPPUNIT_ASSERT(thread->test_state() == test_thread::TEST_PRE_START);

    thread->set_pre_stop();
    CPPUNIT_ASSERT(wait_for_not_true(std::bind(&test_thread::is_test_state, thread.get(), test_thread::TEST_PRE_STOP)));

    thread->start_thread();
    CPPUNIT_ASSERT(wait_for_true(std::bind(&test_thread::is_state, thread.get(), test_thread::STATE_ACTIVE)));
    CPPUNIT_ASSERT(thread->is_active());
    CPPUNIT_ASSERT(wait_for_true(std::bind(&test_thread::is_test_state, thread.get(), test_thread::TEST_PRE_STOP)));

    thread->stop_thread_wait();
    CPPUNIT_ASSERT(wait_for_true(std::bind(&test_thread::is_state, thread.get(), test_thread::STATE_INACTIVE)));
    CPPUNIT_ASSERT(thread->is_inactive());

    // torrent::RuntimeManager::cleanup();
    torrent::RuntimeManager::destroy();

  } catch (const torrent::internal_error& e) {
    if (thread && thread->is_active())
      thread->stop_thread_wait();

    CPPUNIT_FAIL(std::string("Caught internal error: ") + e.what());
  }
}

void
test_thread_base::test_interrupt() {
  auto thread = test_thread::create();

  try {
    torrent::RuntimeManager::initialize();

    thread->set_test_flag(test_thread::test_flag_long_timeout);

    thread->init_thread();
    thread->start_thread();

    // Vary the various timeouts.

    for (int i = 0; i < 20; i++) {
      std::this_thread::sleep_for(100ms);
      thread->interrupt();
      std::this_thread::sleep_for(100ms);
      // usleep(0);

      thread->set_test_flag(test_thread::test_flag_do_work);
      thread->interrupt();

      // Wait for flag to clear.
      CPPUNIT_ASSERT(wait_for_true(std::bind(&test_thread::is_not_test_flags, thread.get(), test_thread::test_flag_do_work)));
    }

    thread->stop_thread_wait();
    CPPUNIT_ASSERT(wait_for_true(std::bind(&test_thread::is_state, thread.get(), test_thread::STATE_INACTIVE)));

    // torrent::RuntimeManager::cleanup();
    torrent::RuntimeManager::destroy();

  } catch (const torrent::internal_error& e) {
    if (thread && thread->is_active())
      thread->stop_thread_wait();

    CPPUNIT_FAIL(std::string("Caught internal error: ") + e.what());
  }
}

void
test_thread_base::test_interrupt_while_not_polling() {
  auto thread = test_thread::create();

  try {
    torrent::RuntimeManager::initialize();

    thread->set_test_flag(test_thread::test_flag_long_timeout);

    thread->init_thread();
    thread->start_thread();

    std::atomic<bool> in_callback{};
    std::atomic<bool> is_interrupted{};

    thread->callback([&]() {
        in_callback = true;
        wait_for_true([&]() { return is_interrupted.load(); });
      });

    CPPUNIT_ASSERT(wait_for_true([&]() { return in_callback.load(); }));

    int old_loop_count = thread->loop_count();

    thread->interrupt();
    is_interrupted = true;

    CPPUNIT_ASSERT(wait_for_true([&]() { return thread->loop_count() != old_loop_count; }));

    thread->stop_thread_wait();
    torrent::RuntimeManager::destroy();

  } catch (const torrent::internal_error& e) {
    if (thread && thread->is_active())
      thread->stop_thread_wait();

    CPPUNIT_FAIL(std::string("Caught internal error: ") + e.what());
  }
}

void
test_thread_base::test_stop() {
  std::unique_ptr<test_thread> thread;

  try {
    for (int i = 0; i < 20; i++) {
      thread = test_thread::create();

      torrent::RuntimeManager::initialize();

      thread->set_test_flag(test_thread::test_flag_do_work);

      thread->init_thread();
      thread->start_thread();

      thread->stop_thread_wait();
      CPPUNIT_ASSERT(thread->is_inactive());

      // torrent::RuntimeManager::cleanup();
      torrent::RuntimeManager::destroy();
    }

  } catch (const torrent::internal_error& e) {
    if (thread && thread->is_active())
      thread->stop_thread_wait();

    CPPUNIT_FAIL(std::string("Caught internal error: ") + e.what());
  }
}

void
test_thread_base::test_stop_during_callback() {
  auto thread = test_thread::create();

  try {
    torrent::RuntimeManager::initialize();

    thread->set_test_flag(test_thread::test_flag_long_timeout);

    thread->init_thread();
    thread->start_thread();

    std::atomic<bool> in_callback{};

    thread->callback([&]() {
        in_callback = true;
        wait_for_true(std::bind(&test_thread::has_do_shutdown, thread.get()));
      });

    CPPUNIT_ASSERT(wait_for_true([&]() { return in_callback.load(); }));

    auto stop_started = std::chrono::steady_clock::now();
    thread->stop_thread_wait();
    CPPUNIT_ASSERT(std::chrono::steady_clock::now() - stop_started < 1s);

    torrent::RuntimeManager::destroy();

  } catch (const torrent::internal_error& e) {
    if (thread && thread->is_active())
      thread->stop_thread_wait();

    CPPUNIT_FAIL(std::string("Caught internal error: ") + e.what());
  }
}

void
test_thread_base::test_stop_while_polling() {
  auto thread = test_thread::create();

  try {
    torrent::RuntimeManager::initialize();

    thread->set_test_flag(test_thread::test_flag_long_timeout);

    thread->init_thread();
    thread->start_thread();

    std::this_thread::sleep_for(100ms);

    auto stop_started = std::chrono::steady_clock::now();
    thread->stop_thread_wait();
    CPPUNIT_ASSERT(std::chrono::steady_clock::now() - stop_started < 1s);

    torrent::RuntimeManager::destroy();

  } catch (const torrent::internal_error& e) {
    if (thread && thread->is_active())
      thread->stop_thread_wait();

    CPPUNIT_FAIL(std::string("Caught internal error: ") + e.what());
  }
}

void
test_thread_base::test_process_interrupt_callbacks() {
  auto thread = test_thread::create();

  try {
    torrent::RuntimeManager::initialize();

    thread->set_test_flag(test_thread::test_flag_long_timeout);

    thread->init_thread();
    thread->start_thread();

    std::atomic<bool> in_callback{};
    std::atomic<bool> interrupt_queued{};
    std::atomic<bool> interrupt_ran{};
    std::atomic<bool> callback_ran{};
    std::atomic<bool> interrupt_ran_first{};
    std::atomic<bool> callback_ran_first{};

    thread->callback([&]() {
        in_callback = true;
        wait_for_true([&]() { return interrupt_queued.load(); });

        thread->process_interrupt_callbacks();

        interrupt_ran_first = interrupt_ran.load();
        callback_ran_first  = callback_ran.load();
      });

    CPPUNIT_ASSERT(wait_for_true([&]() { return in_callback.load(); }));

    thread->callback([&]() { callback_ran = true; });
    thread->callback_interrupt([&]() { interrupt_ran = true; });
    interrupt_queued = true;

    CPPUNIT_ASSERT(wait_for_true([&]() { return callback_ran.load(); }));

    CPPUNIT_ASSERT(interrupt_ran_first);
    CPPUNIT_ASSERT(!callback_ran_first);

    thread->stop_thread_wait();
    torrent::RuntimeManager::destroy();

  } catch (const torrent::internal_error& e) {
    if (thread && thread->is_active())
      thread->stop_thread_wait();

    CPPUNIT_FAIL(std::string("Caught internal error: ") + e.what());
  }
}

void
test_thread_base::test_process_interrupt_callbacks_outside_thread() {
  auto thread = test_thread::create();

  CPPUNIT_ASSERT_THROW(thread->process_interrupt_callbacks(), torrent::internal_error);
}

void
test_thread_base::test_process_interrupt_callbacks_in_callback() {
  auto thread = test_thread::create();

  try {
    torrent::RuntimeManager::initialize();

    thread->set_test_flag(test_thread::test_flag_long_timeout);

    thread->init_thread();
    thread->start_thread();

    auto id = torrent::system::make_callback_id();

    std::atomic<bool> refused{};
    std::atomic<bool> done{};

    thread->callback(id, [&]() {
        try {
          thread->process_interrupt_callbacks();
        } catch (const torrent::internal_error&) {
          refused = true;
        }

        done = true;
      });

    CPPUNIT_ASSERT(wait_for_true([&]() { return done.load(); }));
    CPPUNIT_ASSERT(refused);

    thread->stop_thread_wait();
    torrent::RuntimeManager::destroy();

  } catch (const torrent::internal_error& e) {
    if (thread && thread->is_active())
      thread->stop_thread_wait();

    CPPUNIT_FAIL(std::string("Caught internal error: ") + e.what());
  }
}
