/*
 * Copyright (c) 2027 Oracle and/or its affiliates.
 * Licensed under the Universal Permissive License v 1.0 as shown at
 * https://oss.oracle.com/licenses/upl.
 */
#include <cxxtest/TestSuite.h>
#include "private/coherence/component/net/extend/topic/TopicExecutor.hpp"

#include <atomic>
#include <future>

class TopicExecutorTest : public CxxTest::TestSuite
    {
    using Executor = coherence::component::net::extend::topic::Executor;
    using Lane = coherence::component::net::extend::topic::Lane;
    using Dispatch = coherence::component::net::extend::topic::Dispatch;
    using Operation = coherence::net::topic::Operation;
    using Object = coherence::lang::Object;

    public:
        void testCancelQueuedCallAndBoundAdmission()
            {
            auto pool = std::make_shared<Executor>(1);
            auto lane = std::make_shared<Lane>([]() {});
            int sends = 0;
            auto send = [&](Dispatch& dispatch) -> Object::View
                {
                dispatch.begin(true);
                ++sends;
                return NULL;
                };
            auto first = pool->submit(lane, NULL, send);
            TS_ASSERT(!first->await(1));
            TS_ASSERT_THROWS_ANYTHING(pool->submit(lane, NULL, send));
            TS_ASSERT(first->cancel());
            TS_ASSERT(!first->cancel());
            TS_ASSERT_EQUALS(first->getState(), Operation::cancelled);
            TS_ASSERT(!first->isOutcomeUnknown());
            TS_ASSERT(!pool->closed(lane));
            auto next = pool->submit(lane, NULL, send);
            std::thread worker([&]() { pool->run(false); });
            bool finished = next->await(10000);
            pool->shutdown();
            worker.join();
            TS_ASSERT(finished);
            TS_ASSERT_EQUALS(sends, 1);
            TS_ASSERT_EQUALS(next->getState(), Operation::succeeded);
            TS_ASSERT(!next->cancel());
            }

        void testCancellationDuringEncodingPreventsSendAndPreservesFifo()
            {
            auto pool = std::make_shared<Executor>(2);
            auto lane = std::make_shared<Lane>([]() {});
            std::promise<void> encoding;
            std::promise<void> resume;
            auto proceed = resume.get_future();
            int writes = 0;
            bool waitRefused = false;
            Operation::Handle later;
            auto first = pool->submit(lane, NULL, [&](Dispatch& dispatch) -> Object::View
                {
                // A user codec must not be able to block the worker waiting
                // for the next submission on its own lane.
                try { later->await(100); }
                catch (coherence::lang::IllegalStateException::View) { waitRefused = true; }
                encoding.set_value();
                proceed.wait();
                dispatch.begin(true);
                ++writes;
                return NULL;
                });
            later = pool->submit(lane, NULL, [&](Dispatch& dispatch) -> Object::View
                {
                dispatch.begin(true);
                ++writes;
                return NULL;
                });
            std::thread worker([&]() { pool->run(false); });
            auto ready = encoding.get_future().wait_for(std::chrono::seconds(10));
            bool cancelled = first->cancel();
            resume.set_value();
            bool completed = later->await(10000);
            pool->shutdown();
            worker.join();
            TS_ASSERT(ready == std::future_status::ready && waitRefused);
            TS_ASSERT(cancelled && !first->isOutcomeUnknown());
            TS_ASSERT(completed && later->getState() == Operation::succeeded);
            TS_ASSERT_EQUALS(writes, 1);
            }

        void testTopicReleaseFencesEveryChildBeforeClosingSockets()
            {
            auto pool = std::make_shared<Executor>(3);
            auto a = std::make_shared<Lane>([]() {});
            auto b = std::make_shared<Lane>([]() {});
            auto other = std::make_shared<Lane>([]() {});
            auto work = [](Dispatch&) -> Object::View { return NULL; };
            auto first = pool->submit(a, NULL, work);
            auto second = pool->submit(b, NULL, work);
            auto independent = pool->submit(other, NULL, work);
            pool->retireChildren({a, b});
            TS_ASSERT(first->getState() == Operation::cancelled);
            TS_ASSERT(second->getState() == Operation::cancelled);
            TS_ASSERT_THROWS_ANYTHING(pool->submit(b, NULL, work));
            TS_ASSERT(independent->getState() == Operation::pending);
            pool->shutdown();
            TS_ASSERT(independent->getState() == Operation::cancelled);
            }

        void testCancellationBetweenOwnershipAndCommit()
            {
            auto pool = std::make_shared<Executor>(2);
            std::promise<void> started;
            std::promise<void> reply;
            auto response = reply.get_future();
            std::atomic<int> closes{0};
            auto lane = std::make_shared<Lane>([&]() { ++closes; });
            int mutations = 0;
            auto operation = pool->submit(lane, NULL, [&](Dispatch& dispatch) -> Object::View
                {
                dispatch.begin(false);
                started.set_value();
                response.wait();
                dispatch.begin(true);
                ++mutations;
                return NULL;
                });
            std::thread worker([&]() { pool->run(false); });
            auto ready = started.get_future().wait_for(std::chrono::seconds(10));
            bool cancelled = operation->cancel();
            reply.set_value();
            pool->shutdown();
            worker.join();
            TS_ASSERT(ready == std::future_status::ready);
            TS_ASSERT(cancelled);
            TS_ASSERT(!operation->isOutcomeUnknown());
            TS_ASSERT_EQUALS(operation->getState(), Operation::cancelled);
            TS_ASSERT_EQUALS(mutations, 0);
            TS_ASSERT_EQUALS(closes.load(), 1);
            }

        void testConcurrentCloseFencesLateReplyAndOtherQueuedWrites()
            {
            auto pool = std::make_shared<Executor>(3);
            std::atomic<int> closes{0};
            auto lane = std::make_shared<Lane>([&]() { ++closes; });
            auto separate = std::make_shared<Lane>([]() {});
            std::promise<void> started;
            std::promise<void> reply;
            auto response = reply.get_future();
            int writes = 0;
            auto first = pool->submit(lane, NULL, [&](Dispatch& dispatch) -> Object::View
                {
                dispatch.begin(true);
                ++writes;
                started.set_value();
                response.wait();
                return NULL;
                });
            auto second = pool->submit(lane, NULL, [&](Dispatch& dispatch) -> Object::View
                {
                dispatch.begin(true);
                ++writes;
                return NULL;
                });
            auto independent = pool->submit(separate, NULL, [](Dispatch&) -> Object::View { return NULL; });
            std::thread worker1([&]() { pool->run(false); });
            std::thread worker2([&]() { pool->run(false); });
            auto ready = started.get_future().wait_for(std::chrono::seconds(10));
            bool completed = independent->await(10000);
            std::thread owner([&]() { pool->close(lane); });
            pool->close(lane);
            owner.join();
            reply.set_value();
            pool->shutdown();
            worker1.join();
            worker2.join();
            TS_ASSERT(ready == std::future_status::ready);
            TS_ASSERT(completed && independent->getState() == Operation::succeeded);
            TS_ASSERT_EQUALS(closes.load(), 1);
            TS_ASSERT_EQUALS(writes, 1);
            TS_ASSERT_EQUALS(first->getState(), Operation::cancelled);
            TS_ASSERT(first->isOutcomeUnknown());
            TS_ASSERT_EQUALS(second->getState(), Operation::cancelled);
            TS_ASSERT(!second->isOutcomeUnknown());
            }
    };
