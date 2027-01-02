/*
 * Copyright (c) 2027 Oracle and/or its affiliates.
 * Licensed under the Universal Permissive License v 1.0 as shown at
 * https://oss.oracle.com/licenses/upl.
 */
#ifndef COH_TOPIC_ASSIGNMENT_HPP
#define COH_TOPIC_ASSIGNMENT_HPP

#include "private/coherence/component/net/extend/topic/Topic.hpp"
#include <atomic>
#include <mutex>

COH_OPEN_NAMESPACE5(coherence,component,net,extend,topic)

// Called on the service thread in frame order and by the subscriber thread.
// Keep at most one pending delivery. A channel number is never a receipt.
class Assignment
    {
    public:
        void retire()
            {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_closed = true;
            m_receipt = 0;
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

        void beginReceive()
            {
            std::lock_guard<std::mutex> lock(m_mutex);
            COH_ENSURE(!m_closed && !m_receipt && !m_waiting);
            m_waiting = true;
            }

        void empty()
            {
            std::lock_guard<std::mutex> lock(m_mutex);
            COH_ENSURE(!m_closed && m_waiting);
            m_waiting = false;
            }

        uint64_t deliver(Position position)
            {
            std::lock_guard<std::mutex> lock(m_mutex);
            COH_ENSURE(!m_closed && m_waiting && !m_receipt);
            m_waiting = false;
            static std::atomic<uint64_t> next(0);
            m_position = position;
            return m_receipt = ++next;
            }

        template<class Contains>
        void event(int32_t ordinal, Contains contains)
            {
            std::lock_guard<std::mutex> lock(m_mutex);
            switch (ordinal)
                {
                case 1:
                    if (m_receipt && !contains(m_position.channel))
                        m_receipt = 0;
                    break;
                case 2:
                case 8: // connector disconnected, TCP may still be live
                    m_receipt = 0;
                    m_waiting = false;
                    break;
                case 3:
                case 4:
                    break;
                default:
                    m_closed = true;
                    m_receipt = 0;
                }
            }

        bool current(const Delivery& element, bool consume = false)
            {
            std::lock_guard<std::mutex> lock(m_mutex);
            if (!m_receipt || element.receipt != m_receipt || !(element.position == m_position))
                return false;
            if (consume)
                m_receipt = 0;
            return true;
            }

    private:
        std::mutex m_mutex;
        bool m_closed = false;
        bool m_waiting = false;
        uint64_t m_receipt = 0;
        Position m_position{};
    };

COH_CLOSE_NAMESPACE5
#endif
