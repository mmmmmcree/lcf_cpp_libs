#include "pty/pty_poller_host.h"

#include "pty/pty_process.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <optional>
#include <utility>

namespace lcf::console_app {

namespace pty = lcf::pty;

std::expected<void, std::error_code> PtyPollerHost::init(std::size_t initial_capacity)
{
    this->shutdown();

    auto expected_poller = pty::make_pty_poller(pty::PtyPollerOptions {}.setInitialCapacity(initial_capacity));
    if (not expected_poller) { return std::unexpected(expected_poller.error()); }
    m_poller = std::move(*expected_poller);
    m_next_tag = 1u;
    m_endpoints.clear();
    m_pending_ops.clear();
    {
        std::scoped_lock lock {m_control_mutex};
        m_accepting_ops = true;
    }
    m_stopping.store(false, std::memory_order_release);
    m_io_thread = std::thread([this] { this->ioThreadMain(); });
    return {};
}

void PtyPollerHost::shutdown()
{
    std::thread thread_to_join {};
    {
        std::scoped_lock lock {m_control_mutex};
        m_accepting_ops = false;
        m_stopping.store(true, std::memory_order_release);
        thread_to_join = std::move(m_io_thread);
    }
    if (thread_to_join.joinable()) {
        if (m_poller) { m_poller.requestStop(); }
        thread_to_join.join();
    }
    if (m_poller) {
        m_poller.clear();
        m_poller = {};
    }
    m_endpoints.clear();
    m_pending_ops.clear();
}

void PtyPollerHost::wake() noexcept
{
    if (m_poller) { m_poller.wake(); }
}

std::error_code PtyPollerHost::registerEndpoint(PtyProcess & endpoint)
{
    bool done = false;
    std::error_code result {};
    std::unique_lock lock {m_control_mutex};
    if (not m_accepting_ops) {
        return std::make_error_code(std::errc::operation_canceled);
    }
    m_pending_ops.push_back(ControlOp {
        .m_kind = ControlOp::EKind::Register,
        .m_endpoint_p = &endpoint,
        .m_done_p = &done,
        .m_result_p = &result,
    });
    m_poller.wake();
    m_op_cv.wait(lock, [&done] { return done; });
    return result;
}

void PtyPollerHost::unregisterEndpoint(PtyProcess & endpoint)
{
    bool done = false;
    std::error_code result {};
    std::unique_lock lock {m_control_mutex};
    if (not m_accepting_ops) {
        lock.unlock();
        endpoint.closeOnOwnerFallback();
        return;
    }
    m_pending_ops.push_back(ControlOp {
        .m_kind = ControlOp::EKind::Unregister,
        .m_endpoint_p = &endpoint,
        .m_done_p = &done,
        .m_result_p = &result,
    });
    m_poller.wake();
    m_op_cv.wait(lock, [&done] { return done; });
}

void PtyPollerHost::ioThreadMain()
{
    std::array<pty::PtyPollEvent, 32> ready_events {};
    while (not m_stopping.load(std::memory_order_acquire)) {
        this->processControlOps(false);

        for (PtyProcess * ep_p : m_endpoints) {
            ep_p->processPendingRequest();
            ep_p->processPendingResize();
        }
        const auto now = pty::PtyPoller::clock_t::now();
        std::optional<pty::PtyPoller::clock_t::time_point> nearest_deadline {};
        for (PtyProcess * ep_p : m_endpoints) {
            ep_p->drainOutputOnIoThread();
            ep_p->checkTimersOnIoThread(now);
            if (const auto deadline = ep_p->getNextDeadlineOnIoThread()) {
                if (not nearest_deadline.has_value() or *deadline < *nearest_deadline) {
                    nearest_deadline = *deadline;
                }
            }
        }
        if (m_stopping.load(std::memory_order_acquire) or m_poller.isStopRequested()) { break; }
        {
            std::scoped_lock lock {m_control_mutex};
            if (not m_pending_ops.empty()) { continue; }
        }
        if (nearest_deadline.has_value()) {
            (void)m_poller.waitUntil(*nearest_deadline, ready_events);
        } else {
            (void)m_poller.wait(ready_events);
        }
    }

    // Drain any queued unregister/register ops before thread exits so callers waiting on m_op_cv never hang.
    this->processControlOps(true);
    for (PtyProcess * ep_p : m_endpoints) {
        (void)m_poller.remove(ep_p->getNativePty());
        ep_p->closeOnOwnerFallback();
    }
    m_endpoints.clear();
}

void PtyPollerHost::processControlOps(bool shutting_down)
{
    std::vector<ControlOp> ops;
    {
        std::scoped_lock lock {m_control_mutex};
        if (m_pending_ops.empty()) { return; }
        ops.swap(m_pending_ops);
    }
    for (const auto & [kind, endpoint_p, done_p, result_p] : ops) {
        std::error_code ec {};
        switch (kind) {
            case ControlOp::EKind::Register: {
                if (shutting_down) {
                    ec = std::make_error_code(std::errc::operation_canceled);
                    break;
                }
                const std::uint64_t tag = m_next_tag++;
                ec = m_poller.add(endpoint_p->getNativePty(), tag);
                if (not ec) {
                    endpoint_p->setPollerTagOnIoThread(tag);
                    m_endpoints.push_back(endpoint_p);
                }
            } break;
            case ControlOp::EKind::Unregister: {
                (void)m_poller.remove(endpoint_p->getNativePty());
                endpoint_p->closeOnOwnerFallback();
                std::erase(m_endpoints, endpoint_p);
            } break;
        }
        {
            std::scoped_lock lock {m_control_mutex};
            if (result_p != nullptr) { *result_p = ec; }
            if (done_p != nullptr) { *done_p = true; }
        }
        m_op_cv.notify_all();
    }
}

} // namespace lcf::console_app
