/*
 * Copyright (c) 2027 Oracle and/or its affiliates.
 * Licensed under the Universal Permissive License v 1.0 as shown at
 * https://oss.oracle.com/licenses/upl.
 */
#ifndef COH_TOPIC_ASSIGNMENT_HPP
#define COH_TOPIC_ASSIGNMENT_HPP

#include "private/coherence/component/net/extend/topic/Topic.hpp"
#include <algorithm>
#include <atomic>
#include <map>
#include <mutex>

COH_OPEN_NAMESPACE5(coherence,component,net,extend,topic)

// The service thread binds one entire reply before application decoding.
// A receipt identifies a poll across all owners. Each delivered position
// additionally has to remain outstanding on its original channel.
class Assignment
    {
    public:
        void retire()
            {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_closed = true;
            clear();
            }

        bool isRetired()
            {
            std::lock_guard<std::mutex> lock(m_mutex);
            return m_closed;
            }

        void check()
            {
            std::lock_guard<std::mutex> lock(m_mutex);
            COH_ENSURE(!m_closed);
            }

        void beginReceive(size32_t limit = 1)
            {
            std::lock_guard<std::mutex> lock(m_mutex);
            COH_ENSURE(limit > 0 && limit <= maxBatchSize);
            COH_ENSURE(!m_closed && m_pending.empty() && !m_limit);
            m_limit = limit;
            }

        void empty()
            {
            std::lock_guard<std::mutex> lock(m_mutex);
            COH_ENSURE(!m_closed && m_limit);
            m_limit = 0;
            }

        uint64_t deliver(Position position)
            {
            return deliverBatch({position});
            }

        uint64_t deliverBatch(const std::vector<Position>& positions)
            {
            std::lock_guard<std::mutex> lock(m_mutex);
            COH_ENSURE(!m_closed && !positions.empty() && positions.size() <= m_limit);
            // A cumulative commit is safe only for an ordered channel.
            std::map<int32_t, Position> last;
            for (const auto& pos : positions)
                {
                auto it = last.find(pos.channel);
                if (it != last.end())
                    COH_ENSURE(it->second.precedes(pos));
                last[pos.channel] = pos;
                }
            m_pending = positions;
            m_limit = 0;
            static std::atomic<uint64_t> next(0);
            return m_receipt = ++next;
            }

        template<class Contains>
        void event(int32_t ordinal, Contains contains)
            {
            std::lock_guard<std::mutex> lock(m_mutex);
            switch (ordinal)
                {
                case 1:
                    removeIf([&](const Position& p) { return !contains(p.channel); });
                    break;
                case 2:
                case 8: // connector disconnected, TCP may still be live
                    clear();
                    break;
                case 3:
                case 4:
                    break;
                default:
                    m_closed = true;
                    clear();
                }
            }

        void checkBatch(uint64_t receipt, size_t count)
            {
            std::lock_guard<std::mutex> lock(m_mutex);
            COH_ENSURE(!m_closed && receipt && receipt == m_receipt && m_pending.size() == count);
            }

        bool current(const Delivery& element, bool consume = false)
            {
            std::lock_guard<std::mutex> lock(m_mutex);
            const auto& pos = element.position;
            if (!m_receipt || element.receipt != m_receipt ||
                    std::find(m_pending.begin(), m_pending.end(), pos) == m_pending.end())
                return false;
            if (consume)
                removeIf([&](const Position& p)
                    {
                    return p.channel == pos.channel && !pos.precedes(p);
                    });
            return true;
            }

    private:
        template<class Predicate>
        void removeIf(Predicate predicate)
            {
            m_pending.erase(std::remove_if(m_pending.begin(), m_pending.end(), predicate), m_pending.end());
            if (m_pending.empty())
                m_receipt = 0;
            }

        void clear()
            {
            m_receipt = 0;
            m_pending.clear();
            m_limit = 0;
            }

        std::mutex m_mutex;
        bool m_closed = false;
        size32_t m_limit = 0;
        uint64_t m_receipt = 0;
        std::vector<Position> m_pending;
    };

COH_CLOSE_NAMESPACE5
#endif
