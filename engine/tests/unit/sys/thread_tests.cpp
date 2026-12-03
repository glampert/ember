// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: thread_tests.cpp
// Brief: sys::current_thread_id(): nonzero and stable on the main thread.
// ================================================================================================

#include "ember/engine/sys/thread.hpp"
#include "ember/engine/test/test.hpp"

using namespace ember;

EMBER_TEST(Thread, CurrentIdIsStable)
{
    const sys::ThreadId id = sys::current_thread_id();
    EMBER_CHECK(id != 0);
    EMBER_CHECK_EQ(sys::current_thread_id(), id);
}
