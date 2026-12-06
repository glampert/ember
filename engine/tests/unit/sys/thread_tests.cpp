// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: thread_tests.cpp
// Brief: sys threads and primitives: the thread id, Semaphore counts and timeouts, Thread with
//        typed user data, start/join cycles, ping-pong ordering, Mutex and ScopedLock, sleep_us,
//        and on the PS2 the priority contract and the stack headroom.
//
// Worker threads never log, allocate or check: they write results the main thread checks after
// join(). Their stacks are static, so the heap ledgers do not move.
// ================================================================================================

#include "ember/engine/sys/thread.hpp"

#include "ember/engine/test/test.hpp"
#include "ember/engine/time/time.hpp"

using namespace ember;

namespace
{

constexpr usize kStackBytes = 16 * 1024;
alignas(16) u8 s_stack_a[kStackBytes];
alignas(16) u8 s_stack_b[kStackBytes];

// A T2 step on the PS2 (256 bus clocks): a sleep measured with now() may read that much short.
constexpr u64 kClockSlackTicks = 512;

struct Job
{
    u32 input = 0;
    u32 output = 0;
    sys::ThreadId seen = 0;
};

void double_input(Job& job)
{
    job.output = job.input * 2;
    job.seen = sys::current_thread_id();
}

struct ReadOnlyInput
{
    u32 value;
    u32* result;
};

void add_one(const ReadOnlyInput& input)
{
    *input.result = input.value + 1;
}

void do_nothing(u32&) {}

} // namespace

EMBER_TEST(Thread, CurrentIdIsStable)
{
    const sys::ThreadId id = sys::current_thread_id();
    EMBER_CHECK(id != 0);
    EMBER_CHECK_EQ(sys::current_thread_id(), id);
}

EMBER_TEST(Semaphore, Counts)
{
    sys::Semaphore semaphore;
    EMBER_CHECK(!semaphore.valid());
    EMBER_REQUIRE(semaphore.init(2, 3, "counts"));
    EMBER_CHECK(semaphore.valid());

    EMBER_CHECK(semaphore.try_wait());
    EMBER_CHECK(semaphore.try_wait());
    EMBER_CHECK(!semaphore.try_wait());

    semaphore.signal();
    semaphore.signal();
    semaphore.signal(); // back to its maximum
    semaphore.wait();
    EMBER_CHECK(semaphore.try_wait());
    EMBER_CHECK(semaphore.try_wait());
    EMBER_CHECK(!semaphore.try_wait());

    semaphore.shutdown();
    EMBER_CHECK(!semaphore.valid());
}

EMBER_TEST(Semaphore, WaitForTimesOut)
{
    sys::Semaphore semaphore;
    EMBER_REQUIRE(semaphore.init(0, 1, "timeout"));

    const u64 start = time::now();
    EMBER_CHECK(!semaphore.wait_for(20'000));
    EMBER_CHECK(time::now() - start + kClockSlackTicks >= time::ms_to_ticks(20));

    semaphore.signal();
    EMBER_CHECK(semaphore.wait_for(20'000));
    EMBER_CHECK(!semaphore.try_wait());
}

EMBER_TEST(Thread, RunsEntryWithTypedUserData)
{
    Job job;
    job.input = 21;

    sys::Thread thread;
    EMBER_CHECK(!thread.joinable());
    EMBER_REQUIRE(
        thread.start(sys::ThreadDesc<Job>{ "job", &double_input, job, s_stack_a, sys::ThreadPriority::Loader }));
    EMBER_CHECK(thread.joinable());

    const sys::ThreadId id = thread.id();
    thread.join();
    EMBER_CHECK(!thread.joinable());

    EMBER_CHECK_EQ(job.output, 42u);
    EMBER_CHECK(id != 0);
    EMBER_CHECK(id != sys::current_thread_id());
    EMBER_CHECK_EQ(job.seen, id);

    // A const T: the thread reads its input and writes through a pointer it was given.
    u32 result = 0;
    const ReadOnlyInput input{ 9, &result };
    EMBER_REQUIRE(thread.start(
        sys::ThreadDesc<const ReadOnlyInput>{ "input", &add_one, input, s_stack_a, sys::ThreadPriority::Loader }));
    thread.join();
    EMBER_CHECK_EQ(result, 10u);
}

// More cycles than the kernel has thread slots (256): a join that leaks its thread runs out.
EMBER_TEST(Thread, ManyStartJoinCycles)
{
    u32 unused = 0;
    u32 started = 0;

    for (u32 i = 0; i < 300; ++i)
    {
        sys::Thread thread;
        if (!thread.start(sys::ThreadDesc<u32>{ "cycle", &do_nothing, unused, s_stack_a, sys::ThreadPriority::Loader }))
        {
            break;
        }
        ++started;
    } // the destructor joins

    EMBER_CHECK_EQ(started, 300u);
}

namespace
{

struct PingPong
{
    static constexpr u32 kRounds = 50;

    sys::Semaphore turn[2];
    char order[2 * kRounds + 1] = {};
    u32 count = 0;
};

template<u32 Side>
void play(PingPong& game)
{
    for (u32 round = 0; round < PingPong::kRounds; ++round)
    {
        game.turn[Side].wait();
        game.order[game.count++] = Side == 0 ? 'A' : 'B';
        game.turn[1 - Side].signal();
    }
}

} // namespace

EMBER_TEST(Thread, PingPong)
{
    PingPong game;
    EMBER_REQUIRE(game.turn[0].init(0, 1, "ping"));
    EMBER_REQUIRE(game.turn[1].init(0, 1, "pong"));

    sys::Thread a;
    sys::Thread b;
    EMBER_REQUIRE(a.start(sys::ThreadDesc<PingPong>{ "ping", &play<0>, game, s_stack_a, sys::ThreadPriority::Loader }));
    EMBER_REQUIRE(b.start(sys::ThreadDesc<PingPong>{ "pong", &play<1>, game, s_stack_b, sys::ThreadPriority::Loader }));

    game.turn[0].signal();
    a.join();
    b.join();

    EMBER_CHECK_EQ(game.count, 2 * PingPong::kRounds);
    bool alternates = true;
    for (u32 i = 0; i < game.count; ++i)
    {
        alternates = alternates && game.order[i] == (i % 2 == 0 ? 'A' : 'B');
    }
    EMBER_CHECK(alternates);
}

namespace
{

struct Counter
{
    static constexpr u32 kIncrements = 200;

    sys::Mutex mutex;
    u32 value = 0;
    bool locked = true;
};

// A read-modify-write with a sleep in the middle: the other thread runs inside it, so without
// the lock increments are lost.
void increment(Counter& counter)
{
    for (u32 i = 0; i < Counter::kIncrements; ++i)
    {
        if (counter.locked)
        {
            const sys::ScopedLock lock{ counter.mutex };
            const u32 value = counter.value;
            sys::sleep_us(50);
            counter.value = value + 1;
        }
        else
        {
            const u32 value = counter.value;
            sys::sleep_us(50);
            counter.value = value + 1;
        }
    }
}

u32 run_increments(Counter& counter)
{
    counter.value = 0;
    sys::Thread a;
    sys::Thread b;
    if (!a.start(sys::ThreadDesc<Counter>{ "count-a", &increment, counter, s_stack_a, sys::ThreadPriority::Loader }) ||
        !b.start(sys::ThreadDesc<Counter>{ "count-b", &increment, counter, s_stack_b, sys::ThreadPriority::Loader }))
    {
        return 0;
    }
    a.join();
    b.join();
    return counter.value;
}

struct TryLock
{
    sys::Mutex* mutex;
    bool acquired;
};

void try_lock(TryLock& attempt)
{
    attempt.acquired = attempt.mutex->try_lock();
    if (attempt.acquired)
    {
        attempt.mutex->unlock();
    }
}

} // namespace

EMBER_TEST(Mutex, SerializesReadModifyWrite)
{
    Counter counter;
    EMBER_REQUIRE(counter.mutex.init("counter"));
    EMBER_CHECK_EQ(run_increments(counter), 2 * Counter::kIncrements);

#if EMBER_PLATFORM_PS2
    // The control: without the lock the threads interleave inside the sleep and lose updates.
    // Deterministic on the PS2 (no time slicing); likely but not certain on PC.
    counter.locked = false;
    EMBER_CHECK(run_increments(counter) < 2 * Counter::kIncrements);
#endif // EMBER_PLATFORM_PS2
}

EMBER_TEST(Mutex, TryLockFailsWhileHeld)
{
    sys::Mutex mutex;
    EMBER_REQUIRE(mutex.init("try"));

    TryLock attempt{ &mutex, true };
    sys::Thread thread;
    {
        const sys::ScopedLock lock{ mutex };
        EMBER_REQUIRE(thread.start(
            sys::ThreadDesc<TryLock>{ "try", &try_lock, attempt, s_stack_a, sys::ThreadPriority::Loader }));
        thread.join();
    }
    EMBER_CHECK(!attempt.acquired);

    EMBER_REQUIRE(
        thread.start(sys::ThreadDesc<TryLock>{ "try", &try_lock, attempt, s_stack_a, sys::ThreadPriority::Loader }));
    thread.join();
    EMBER_CHECK(attempt.acquired);

    EMBER_CHECK(mutex.try_lock()); // released by the thread
    mutex.unlock();
}

EMBER_TEST(Thread, SleepUs)
{
    const u64 start = time::now();
    sys::sleep_us(5'000);
    EMBER_CHECK(time::now() - start + kClockSlackTicks >= time::ms_to_ticks(5));

    sys::sleep_us(0); // returns
}

#if EMBER_PLATFORM_PS2

namespace
{

struct Flag
{
    volatile u32 ran = 0;
};

void mark_ran(Flag& flag)
{
    flag.ran = 1;
}

} // namespace

// No time slicing: a thread runs only while every thread of higher priority is blocked.
EMBER_TEST(Thread, PriorityContract)
{
    // Below main: it waits for main to sleep.
    Flag flag;
    sys::Thread loader;
    EMBER_REQUIRE(
        loader.start(sys::ThreadDesc<Flag>{ "loader", &mark_ran, flag, s_stack_a, sys::ThreadPriority::Loader }));
    const u32 before_sleep = flag.ran;
    sys::sleep_us(1'000);
    const u32 after_sleep = flag.ran;
    loader.join();
    EMBER_CHECK_EQ(before_sleep, 0u);
    EMBER_CHECK_EQ(after_sleep, 1u);

    // Above main: it runs inside start().
    flag.ran = 0;
    sys::Thread hires;
    EMBER_REQUIRE(
        hires.start(sys::ThreadDesc<Flag>{ "hires", &mark_ran, flag, s_stack_a, sys::ThreadPriority::HiresPass }));
    const u32 after_start = flag.ran;
    hires.join();
    EMBER_CHECK_EQ(after_start, 1u);
}

    #if EMBER_ENABLE_MEM_TRACKING
EMBER_TEST(Thread, StackHeadroom)
{
    u32 unused = 0;
    sys::Thread thread;
    EMBER_REQUIRE(
        thread.start(sys::ThreadDesc<u32>{ "stack", &do_nothing, unused, s_stack_a, sys::ThreadPriority::Loader }));
    EMBER_CHECK_EQ(thread.stack_headroom(), usize{ 0 }); // measured at join
    thread.join();

    // The kernel's context and the trampoline use a little of the top; the rest stays painted.
    EMBER_CHECK(thread.stack_headroom() >= kStackBytes / 2);
    EMBER_CHECK(thread.stack_headroom() < kStackBytes);
}
    #endif // EMBER_ENABLE_MEM_TRACKING

#endif // EMBER_PLATFORM_PS2
