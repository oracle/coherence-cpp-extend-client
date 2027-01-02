/*
 * Copyright (c) 2027 Oracle and/or its affiliates.
 * Licensed under the Universal Permissive License v 1.0 as shown at
 * https://oss.oracle.com/licenses/upl.
 */
#include <cxxtest/TestSuite.h>
#include "private/coherence/component/net/extend/topic/Assignment.hpp"

class TopicAssignmentTest : public CxxTest::TestSuite
    {
    public:
        void testDeliveryIdentity()
            {
            using namespace coherence::component::net::extend::topic;
            Assignment first;
            Assignment second;
            Delivery row{};
            row.position = {0, 9007199254740997LL, 0};
            first.beginReceive();
            row.receipt = first.deliver(row.position);
            second.beginReceive();
            second.deliver(row.position);
            TS_ASSERT(!second.current(row));
            ++row.position.offset;
            TS_ASSERT(!first.current(row));
            --row.position.offset;
            TS_ASSERT(first.current(row, true));
            TS_ASSERT(!first.current(row));
            }

        void testReassignmentIsNotRedelivery()
            {
            using namespace coherence::component::net::extend::topic;
            Assignment assignment;
            Delivery row{};
            row.position = {0, 9007199254740997LL, 0};
            auto same = [](int32_t channel) { return channel == 0; };
            for (int event : {1, 2, 8})
                {
                assignment.beginReceive();
                row.receipt = assignment.deliver(row.position);
                assignment.event(1, same);
                TS_ASSERT(assignment.current(row));
                assignment.event(event, [](int32_t) { return false; });
                assignment.event(1, same);
                TS_ASSERT(!assignment.current(row));
                }
            }

        void testCumulativeCommitIsScopedToTheChannel()
            {
            using namespace coherence::component::net::extend::topic;
            Assignment assignment;
            std::vector<Position> positions{{0, 5, 7}, {1, 5, 7}, {0, 6, 0}, {1, 5, 8}};
            assignment.beginReceive(4);
            auto receipt = assignment.deliverBatch(positions);
            assignment.checkBatch(receipt, 4);
            auto row = [&](size_t i) { return Delivery{NULL, positions[i], 0, receipt}; };
            TS_ASSERT(assignment.current(row(2), true));
            TS_ASSERT(!assignment.current(row(0)));
            TS_ASSERT(!assignment.current(row(2)));
            TS_ASSERT(assignment.current(row(1)));
            TS_ASSERT_THROWS_ANYTHING(assignment.beginReceive());
            TS_ASSERT(assignment.current(row(1), true));
            TS_ASSERT(assignment.current(row(3), true));
            assignment.beginReceive(4);
            auto replacement = assignment.deliverBatch(positions);
            TS_ASSERT(replacement != receipt && !assignment.current(row(3)));
            }

        void testRevokingOneChannelAndThenTheConnector()
            {
            using namespace coherence::component::net::extend::topic;
            Assignment assignment;
            Position a{0, 0, 0};
            Position b{1, 0, 0};
            assignment.beginReceive(2);
            auto receipt = assignment.deliverBatch({a, b});
            Delivery first{NULL, a, 0, receipt};
            Delivery second{NULL, b, 0, receipt};
            auto both = [](int32_t) { return true; };
            assignment.event(1, [](int32_t channel) { return channel == 1; });
            assignment.event(1, both);
            TS_ASSERT_THROWS_ANYTHING(assignment.checkBatch(receipt, 2));
            TS_ASSERT(!assignment.current(first));
            TS_ASSERT(assignment.current(second));
            assignment.event(8, both);
            assignment.event(1, both);
            TS_ASSERT(!assignment.current(second));
            assignment.beginReceive(2);
            assignment.empty();
            }

        void testBatchBoundsAndChannelOrder()
            {
            using namespace coherence::component::net::extend::topic;
            Assignment assignment;
            Position first{1, 1, 0};
            Position second{1, 1, 1};
            Position last{1, 2, 0};
            TS_ASSERT_THROWS_ANYTHING(assignment.beginReceive(0));
            TS_ASSERT_THROWS_ANYTHING(assignment.beginReceive(maxBatchSize + 1));
            assignment.beginReceive(2);
            TS_ASSERT_THROWS_ANYTHING(assignment.deliverBatch({first, second, last}));
            TS_ASSERT_THROWS_ANYTHING(assignment.deliverBatch({first, first}));
            TS_ASSERT_THROWS_ANYTHING(assignment.deliverBatch({last, second}));
            auto receipt = assignment.deliverBatch({first, second});
            assignment.checkBatch(receipt, 2);
            assignment.retire();
            TS_ASSERT_THROWS_ANYTHING(assignment.checkBatch(receipt, 2));
            }

        void testReplyAfterRevocation()
            {
            using namespace coherence::component::net::extend::topic;
            Assignment assignment;
            assignment.beginReceive();
            auto same = [](int32_t) { return true; };
            assignment.event(8, same);
            assignment.event(1, same);
            Position position{1, 0, 0};
            TS_ASSERT_THROWS_ANYTHING(assignment.deliver(position));
            assignment.beginReceive();
            assignment.empty();
            assignment.retire();
            TS_ASSERT_THROWS_ANYTHING(assignment.beginReceive());
            }
    };
