/*
 * Copyright (c) 2027 Oracle and/or its affiliates.
 * Licensed under the Universal Permissive License v 1.0 as shown at
 * https://oss.oracle.com/licenses/upl.
 */
#ifndef COH_TOPIC_EXECUTOR_HPP
#define COH_TOPIC_EXECUTOR_HPP

#include "coherence/net/topic/Operation.hpp"
#include "coherence/net/RequestTimeoutException.hpp"
#include "private/coherence/component/net/extend/topic/Topic.hpp"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <list>
#include <map>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

COH_OPEN_NAMESPACE5(coherence,component,net,extend,topic)

using coherence::net::topic::Completion;
using coherence::net::topic::Operation;

class Executor;
struct Job;

using Clock = std::chrono::steady_clock;
using Millis = std::chrono::milliseconds;

// Serialize each owner. A parked receive keeps its place ahead of all
// other receives but allows control requests to proceed between polls.
struct Lane
    {
    explicit Lane(std::function<void()> close) : stop(close) {}
    const std::function<void()> stop;
    std::function<void()> heartbeat;
    const Job* waiting = nullptr;
    bool busy = false;
    bool closed = false;
    };

class Pending : public class_spec<Pending, extends<Object>, implements<Operation> >
    {
    friend class factory<Pending>;
    friend class Executor;
    friend struct Job;

    public:
        explicit Pending(std::shared_ptr<Executor> executor)
            : m_executor(executor), m_value(self()), m_error(self()) {}

        State getState() const override;
        bool await(int64_t millis) const override;
        Object::View get(int64_t millis) const override;
        Exception::View getError() const override;
        bool isOutcomeUnknown() const override;
        bool cancel() override;

    private:
        const std::shared_ptr<Executor> m_executor;
        MemberView<Object> m_value;
        MemberView<Exception> m_error;
        State m_state = pending;
        bool m_unknown = false;
    };

using Work = std::function<Object::View(Dispatch&)>;

struct Job final : public Dispatch
    {
    Job(std::shared_ptr<Lane> owner, Pending::Handle operation,
            Completion::Handle completion, Work work, bool receive, Clock::time_point deadline)
        : lane(owner), result(System::common(), operation),
          callback(System::common(), completion), perform(work), polling(receive), expires(deadline) {}

    void begin(bool mutation) override;
    int64_t responseTimeout() const override
        {
        if (expires == Clock::time_point::max())
            return 15000;
        auto left = std::chrono::ceil<Millis>(expires - Clock::now()).count();
        // Zero means an infinite wait in Request::Status.
        return std::clamp<int64_t>(left, 1, 15000);
        }

    std::shared_ptr<Lane> lane;
    FinalHandle<Pending> result;
    FinalHandle<Completion> callback;
    Work perform;
    const bool polling;
    const Clock::time_point expires;
    Clock::time_point ready{};
    bool stopOnExit = false;
    bool dispatched = false;
    bool writing = false;
    };

// All transitions, including the send boundary and the local terminal
// result, use one mutex. Network calls, codecs, callbacks and destruction
// of user values always take place outside it.
class Executor : public std::enable_shared_from_this<Executor>
    {
    friend class Pending;
    friend struct Job;
    using Jobs = std::list<std::shared_ptr<Job> >;
    using Owner = std::weak_ptr<Lane>;
    struct Renewal
        {
        Millis interval;
        Clock::time_point due;
        };

    public:
        explicit Executor(size32_t capacity) : m_capacity(capacity)
            {
            COH_ENSURE(capacity > 0);
            }

        Operation::Handle submit(std::shared_ptr<Lane> lane, Completion::Handle callback,
                Work work, bool receive = false, int64_t timeout = 0)
            {
            COH_ENSURE(!timeout || (receive && timeout > 0 && timeout <= INT32_MAX));
            auto expires = timeout ? Clock::now() + Millis(timeout) : Clock::time_point::max();
            auto result = Pending::create(shared_from_this());
            auto job = std::make_shared<Job>(lane, result, callback, work, receive, expires);
            std::lock_guard<std::mutex> guard(m_mutex);
            if (m_stopping || lane->closed)
                COH_THROW (IllegalStateException::create("Topic owner closed"));
            if (m_jobs.size() + m_callbacks.size() >= m_capacity)
                COH_THROW (IllegalStateException::create("Topic service capacity exhausted"));
            m_jobs.push_back(job);
            m_changed.notify_all();
            return result;
            }

        void schedule(const std::shared_ptr<Lane>& lane, int64_t millis)
            {
            COH_ENSURE(millis >= 0 && millis <= INT32_MAX && lane->heartbeat);
            std::lock_guard<std::mutex> guard(m_mutex);
            if (m_stopping || lane->closed)
                COH_THROW (IllegalStateException::create("Topic owner closed"));
            if (millis)
                m_renewals[lane] = {Millis(millis), Clock::now() + Millis(millis)};
            else
                m_renewals.erase(lane);
            m_changed.notify_all();
            }

        void checkOpen()
            {
            std::lock_guard<std::mutex> guard(m_mutex);
            if (m_stopping)
                COH_THROW (IllegalStateException::create("Topic service closed"));
            }

        bool closed(const std::shared_ptr<Lane>& lane)
            {
            std::lock_guard<std::mutex> guard(m_mutex);
            return m_stopping || lane->closed;
            }

        void close(const std::shared_ptr<Lane>& lane)
            {
            Jobs retired;
            {
            std::lock_guard<std::mutex> guard(m_mutex);
            if (lane->closed)
                return;
            retire(lane, retired);
            }
            lane->stop();
            }

        // The wire topic closes its child sessions. Fence all their
        // operations together before any of those socket closes can block.
        void retireChildren(const std::vector<std::shared_ptr<Lane> >& children)
            {
            Jobs retired;
            std::lock_guard<std::mutex> guard(m_mutex);
            for (const auto& lane : children)
                retire(lane, retired);
            }

        void shutdown()
            {
            Jobs retired;
            std::lock_guard<std::mutex> guard(m_mutex);
            m_stopping = true;
            m_renewals.clear();
            // Fence every lane before beginning any blocking socket cleanup.
            while (!m_jobs.empty())
                finish(m_jobs.begin(), Operation::cancelled, NULL,
                        IllegalStateException::create("Topic service closed"), retired);
            m_changed.notify_all();
            }

        // Both workers can be in a codec or a network call. Settle a
        // deadline independently, leaving any socket cleanup to its worker.
        void runDeadlines()
            {
            for (;;)
                {
                Jobs retired;
                std::unique_lock<std::mutex> lock(m_mutex);
                if (m_stopping)
                    return;
                auto next = Clock::time_point::max();
                auto earliest = m_jobs.end();
                for (auto it = m_jobs.begin(); it != m_jobs.end(); ++it)
                    if ((*it)->expires < next)
                        {
                        next = (*it)->expires;
                        earliest = it;
                        }
                if (earliest == m_jobs.end())
                    m_changed.wait(lock);
                else if (next > Clock::now())
                    m_changed.wait_until(lock, next);
                else
                    expire(earliest, retired);
                }
            }

        void run(bool callbacks)
            {
            // A serializer runs on a worker. Waiting for a later call on the
            // same owner from there would deadlock the lane.
            if (!callbacks)
                s_worker = this;
            bool lastWasRenewal = false;
            for (;;)
                {
                std::shared_ptr<Job> job;
                std::shared_ptr<Lane> renewal;
                {
                std::unique_lock<std::mutex> lock(m_mutex);
                for (;;)
                    {
                    if (callbacks && !m_callbacks.empty())
                        {
                        job = m_callbacks.front();
                        m_callbacks.pop_front();
                        break;
                        }
                    if (m_stopping)
                        {
                        s_worker = NULL;
                        return;
                        }
                    auto wake = Clock::time_point::max();
                    if (!callbacks)
                        {
                        auto now = Clock::now();
                        // Alternate when both classes of work are ready.
                        // Short heartbeat intervals cannot starve user calls.
                        if (!lastWasRenewal)
                            renewal = takeRenewal(now, wake);
                        if (renewal)
                            break;
                        for (auto& candidate : m_jobs)
                            {
                            auto& lane = *candidate->lane;
                            if (lane.busy || (candidate->polling && lane.waiting &&
                                    lane.waiting != candidate.get()) || candidate->expires <= now)
                                continue;
                            if (candidate->ready > now)
                                {
                                wake = std::min(wake, candidate->ready);
                                continue;
                                }
                            job = candidate;
                            lane.busy = true;
                            break;
                            }
                        if (!job && lastWasRenewal)
                            renewal = takeRenewal(now, wake);
                        if (job || renewal)
                            break;
                        }
                    if (wake == Clock::time_point::max())
                        m_changed.wait(lock);
                    else
                        m_changed.wait_until(lock, wake);
                    }
                }
                lastWasRenewal = renewal != nullptr;
                if (callbacks)
                    {
                    try { job->callback->onCompletion(job->result); }
                    catch (...) { /* A callback cannot change the published result. */ }
                    }
                else if (renewal)
                    renew(renewal);
                else
                    execute(job);
                }
            }

    private:
        // Keep just one weak schedule per opted-in subscriber. No queued
        // ticks accumulate while the lane is busy or the service is full.
        std::shared_ptr<Lane> takeRenewal(Clock::time_point now, Clock::time_point& wake)
            {
            auto it = m_renewals.upper_bound(m_lastRenewed);
            for (size_t left = m_renewals.size(); left; --left)
                {
                if (it == m_renewals.end())
                    it = m_renewals.begin();
                auto current = it++;
                if (current->first.expired())
                    m_renewals.erase(current);
                else if (current->second.due > now)
                    wake = std::min(wake, current->second.due);
                else if (auto lane = current->first.lock())
                    {
                    if (!lane->busy)
                        {
                        lane->busy = true;
                        m_lastRenewed = lane;
                        return lane;
                        }
                    }
                }
            return {};
            }

        void renew(const std::shared_ptr<Lane>& lane)
            {
            Exception::View error;
            try { lane->heartbeat(); }
            catch (Exception::View failure) { error = failure; }
            catch (...) { error = IllegalStateException::create("Subscriber heartbeat failed"); }
            Jobs retired;
            bool stop = false;
            {
            std::lock_guard<std::mutex> guard(m_mutex);
            lane->busy = false;
            if (error != NULL && !lane->closed && !m_stopping)
                {
                retire(lane, retired, error);
                stop = true;
                }
            else
                {
                auto it = m_renewals.find(lane);
                if (it != m_renewals.end())
                    it->second.due = Clock::now() + it->second.interval;
                }
            m_changed.notify_all();
            }
            if (stop)
                {
                try { lane->stop(); } catch (...) {}
                }
            }

        void expire(Jobs::iterator it, Jobs& retired)
            {
            auto job = *it;
            job->stopOnExit = job->dispatched;
            finish(it, Operation::failed, NULL,
                    coherence::net::RequestTimeoutException::create("Topic receive timed out"), retired);
            if (job->stopOnExit)
                retire(job->lane, retired);
            }

        void execute(const std::shared_ptr<Job>& job)
            {
            Object::View value;
            Exception::View error;
            try { value = job->perform(*job); }
            catch (Exception::View failure) { error = failure; }
            catch (...) { error = IllegalStateException::create("Topic operation failed"); }

            Jobs retired;
            bool stop = false;
            {
            std::lock_guard<std::mutex> guard(m_mutex);
            job->lane->busy = false;
            if (job->result->m_state == Operation::pending)
                {
                auto it = std::find(m_jobs.begin(), m_jobs.end(), job);
                auto now = Clock::now();
                // Only a confirmed empty poll yields NULL for a timed job.
                // Release the worker and the lane, retaining one admission.
                if (job->expires != Clock::time_point::max() && error == NULL && value == NULL)
                    {
                    job->dispatched = false;
                    job->lane->waiting = job.get();
                    job->ready = now + Millis(50);
                    }
                if (now >= job->expires)
                    expire(it, retired);
                else if (job->ready > now)
                    m_jobs.splice(m_jobs.end(), m_jobs, it);
                else
                    {
                    finish(it, error == NULL ? Operation::succeeded : Operation::failed,
                            value, error, retired);
                    // Never let a queued write pass an unconfirmed result.
                    if (error != NULL && job->writing)
                        {
                        retire(job->lane, retired);
                        stop = true;
                        }
                    }
                }
            stop = stop || job->stopOnExit;
            m_changed.notify_all();
            }
            if (stop)
                {
                try { job->lane->stop(); } catch (...) {}
                }
            }

        bool cancel(Pending* operation)
            {
            Jobs retired;
            std::shared_ptr<Lane> stop;
            {
            std::lock_guard<std::mutex> guard(m_mutex);
            for (auto it = m_jobs.begin(); it != m_jobs.end(); ++it)
                {
                auto& job = **it;
                if (get_pointer(Pending::Handle(job.result)) != operation)
                    continue;
                if (job.dispatched)
                    {
                    stop = job.lane;
                    retire(stop, retired);
                    }
                else
                    finish(it, Operation::cancelled, NULL,
                            IllegalStateException::create("Topic operation cancelled"), retired);
                if (!stop)
                    return true;
                break;
                }
            }
            if (!stop)
                return false;
            stop->stop();
            return true;
            }

        void retire(const std::shared_ptr<Lane>& lane, Jobs& retired, Exception::View failure = NULL)
            {
            lane->closed = true;
            m_renewals.erase(lane);
            m_changed.notify_all();
            for (auto it = m_jobs.begin(); it != m_jobs.end(); )
                {
                auto current = it++;
                if ((*current)->lane == lane)
                    {
                    if (failure != NULL)
                        finish(current, Operation::failed, NULL, failure, retired);
                    else
                        finish(current, Operation::cancelled, NULL,
                                IllegalStateException::create("Topic owner closed"), retired);
                    }
                }
            }

        void finish(Jobs::iterator it, Operation::State state, Object::View value,
                Exception::View error, Jobs& retired)
            {
            auto& job = **it;
            if (job.lane->waiting == &job)
                job.lane->waiting = nullptr;
            job.result->m_state = state;
            job.result->m_unknown = job.writing && state != Operation::succeeded;
            job.result->m_value = value;
            job.result->m_error = error;
            Jobs& destination = job.callback == NULL ? retired : m_callbacks;
            destination.splice(destination.end(), m_jobs, it);
            m_changed.notify_all();
            }

        inline static thread_local Executor* s_worker = NULL;
        const size32_t m_capacity;
        std::mutex m_mutex;
        std::condition_variable m_changed;
        Owner m_lastRenewed;
        std::map<Owner, Renewal, std::owner_less<Owner> > m_renewals;
        Jobs m_jobs;
        Jobs m_callbacks;
        bool m_stopping = false;
    };

inline void Job::begin(bool mutation)
    {
    std::lock_guard<std::mutex> guard(result->m_executor->m_mutex);
    if (result->m_state != Operation::pending)
        COH_THROW (IllegalStateException::create("Topic operation cancelled before dispatch"));
    if (Clock::now() >= expires)
        COH_THROW (coherence::net::RequestTimeoutException::create("Topic receive timed out"));
    dispatched = true;
    writing = mutation;
    }

inline Operation::State Pending::getState() const
    {
    std::lock_guard<std::mutex> guard(m_executor->m_mutex);
    return m_state;
    }

inline bool Pending::await(int64_t millis) const
    {
    COH_ENSURE(millis >= 0);
    std::unique_lock<std::mutex> lock(m_executor->m_mutex);
    auto done = [&]() { return m_state != pending; };
    if (!done() && Executor::s_worker == m_executor.get())
        COH_THROW (IllegalStateException::create("Cannot wait on a topic operation worker"));
    if (millis)
        return m_executor->m_changed.wait_for(lock, std::chrono::milliseconds(millis), done);
    m_executor->m_changed.wait(lock, done);
    return true;
    }

inline Object::View Pending::get(int64_t millis) const
    {
    if (!await(millis))
        COH_THROW (coherence::net::RequestTimeoutException::create("Topic wait timed out"));
    Exception::View error = m_error;
    if (error != NULL)
        COH_THROW (error);
    return m_value;
    }

inline bool Pending::isOutcomeUnknown() const
    {
    std::lock_guard<std::mutex> guard(m_executor->m_mutex);
    return m_unknown;
    }

inline Exception::View Pending::getError() const
    {
    std::lock_guard<std::mutex> guard(m_executor->m_mutex);
    return m_error;
    }

inline bool Pending::cancel() { return m_executor->cancel(this); }

COH_CLOSE_NAMESPACE5
#endif
