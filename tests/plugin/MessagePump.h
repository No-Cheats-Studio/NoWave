// Runs the JUCE message loop of the test thread (the message thread of the plugin tests) until a
// condition holds, for tests that wait for asynchronous callbacks (viewport capture, P4-01).
// Pattern of tests/standalone/StandaloneHostTest.cpp: JUCE has no public "dispatch one message"
// call without modal loops, so the internal one of juce_events is declared here (Windows, Linux).
// On other systems NOWAVE_PLUGIN_TEST_CAN_PUMP is 0 and the tests that need it skip.
#pragma once

#include <juce_events/juce_events.h>

#include <chrono>
#include <functional>
#include <thread>

#if JUCE_WINDOWS || JUCE_LINUX || JUCE_BSD
namespace juce::detail
{
// juce_Messaging_windows.cpp / juce_Messaging_linux.cpp: dispatches one message of the queue of
// the calling (message) thread; false if none was pending and returnIfNoPendingMessages is set.
bool dispatchNextMessageOnSystemQueue(bool returnIfNoPendingMessages);
} // namespace juce::detail
 #define NOWAVE_PLUGIN_TEST_CAN_PUMP 1
#else
 #define NOWAVE_PLUGIN_TEST_CAN_PUMP 0
#endif

namespace nowave::plugintest
{
#if NOWAVE_PLUGIN_TEST_CAN_PUMP
/** Dispatches messages until `done` returns true (true) or the timeout passes (false). */
inline bool pumpMessagesUntil(const std::function<bool()>& done, std::chrono::milliseconds timeout)
{
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (!done())
    {
        if (std::chrono::steady_clock::now() > deadline)
            return false;
        if (!juce::detail::dispatchNextMessageOnSystemQueue(true))
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return true;
}
#endif
} // namespace nowave::plugintest
