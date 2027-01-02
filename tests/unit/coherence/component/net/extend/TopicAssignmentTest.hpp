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
