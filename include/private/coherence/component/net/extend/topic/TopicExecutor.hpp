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
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

COH_OPEN_NAMESPACE5(coherence,component,net,extend,topic)

using coherence::net::topic::Completion;
using coherence::net::topic::Operation;

class Executor;
struct Job;

// One lane per publisher/subscriber. Work in different lanes can progress
// independently, but a second call never overtakes the first on one lane.
struct Lane
    {
    explicit Lane(std::function<void()> close) : stop(close) {}
    const std::function<void()> stop;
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
            Completion::Handle completion, Work work)
        : lane(owner), result(System::common(), operation),
          callback(System::common(), completion), perform(work) {}

    void begin(bool mutation) override;

    std::shared_ptr<Lane> lane;
    FinalHandle<Pending> result;
    FinalHandle<Completion> callback;
    Work perform;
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

    public:
        explicit Executor(size32_t capacity) : m_capacity(capacity)
            {
            COH_ENSURE(capacity > 0);
            }

        Operation::Handle submit(std::shared_ptr<Lane> lane, Completion::Handle callback, Work work)
            {
            auto result = Pending::create(shared_from_this());
            auto job = std::make_shared<Job>(lane, result, callback, work);
            std::lock_guard<std::mutex> guard(m_mutex);
            if (m_stopping || lane->closed)
                COH_THROW (IllegalStateException::create("Topic owner closed"));
            if (m_jobs.size() + m_callbacks.size() >= m_capacity)
                COH_THROW (IllegalStateException::create("Topic service capacity exhausted"));
            m_jobs.push_back(job);
            m_changed.notify_all();
            return result;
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
            // Fence every lane before beginning any blocking socket cleanup.
            while (!m_jobs.empty())
                finish(m_jobs.begin(), Operation::cancelled, NULL,
                        IllegalStateException::create("Topic service closed"), retired);
            m_changed.notify_all();
            }

        void run(bool callbacks)
            {
            // A serializer runs on a worker. Waiting for a later call on the
            // same owner from there would deadlock the lane.
            if (!callbacks)
                s_worker = this;
            for (;;)
                {
                std::shared_ptr<Job> job;
                {
                std::unique_lock<std::mutex> lock(m_mutex);
                m_changed.wait(lock, [&]()
                    {
                    if (callbacks)
                        {
                        if (!m_callbacks.empty())
                            {
                            job = m_callbacks.front();
                            m_callbacks.pop_front();
                            return true;
                            }
                        }
                    else
                        {
                        for (auto& candidate : m_jobs)
                            {
                            if (!candidate->lane->busy)
                                {
                                job = candidate;
                                job->lane->busy = true;
                                return true;
                                }
                            }
                        }
                    return m_stopping && m_jobs.empty();
                    });
                }
                if (!job)
                    {
                    s_worker = NULL;
                    return;
                    }
                if (callbacks)
                    {
                    try { job->callback->onCompletion(job->result); }
                    catch (...) { /* A callback cannot change the published result. */ }
                    }
                else
                    execute(job);
                }
            }

    private:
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
                finish(it, error == NULL ? Operation::succeeded : Operation::failed,
                        value, error, retired);
                // A failed in-flight write must not let a queued write pass
                // an unconfirmed result. Recovery always needs a fresh owner.
                if (error != NULL && job->writing)
                    {
                    retire(job->lane, retired);
                    stop = true;
                    }
                }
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

        void retire(const std::shared_ptr<Lane>& lane, Jobs& retired)
            {
            lane->closed = true;
            for (auto it = m_jobs.begin(); it != m_jobs.end(); )
                {
                auto current = it++;
                if ((*current)->lane == lane)
                    finish(current, Operation::cancelled, NULL,
                            IllegalStateException::create("Topic owner closed"), retired);
                }
            }

        void finish(Jobs::iterator it, Operation::State state, Object::View value,
                Exception::View error, Jobs& retired)
            {
            auto& job = **it;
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
        Jobs m_jobs;
        Jobs m_callbacks;
        bool m_stopping = false;
    };

inline void Job::begin(bool mutation)
    {
    std::lock_guard<std::mutex> guard(result->m_executor->m_mutex);
    if (result->m_state != Operation::pending)
        COH_THROW (IllegalStateException::create("Topic operation cancelled before dispatch"));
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
