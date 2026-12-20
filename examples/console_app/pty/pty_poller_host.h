#pragma once

#include <pty/PtyPoller.h>

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <mutex>
#include <system_error>
#include <thread>
#include <vector>

namespace lcf::console_app {

class PtyProcess;

// Layer 1 (lcf::pty only): single background I/O owner multiplexing all active PtyProcess instances
// through one lcf::pty::PtyPoller (zero per-pane/per-session I/O threads).
class PtyPollerHost
{
public:
    PtyPollerHost() = default;
    ~PtyPollerHost() { this->shutdown(); }
    PtyPollerHost(const PtyPollerHost &) = delete;
    PtyPollerHost & operator=(const PtyPollerHost &) = delete;
public:
    std::expected<void, std::error_code> init(std::size_t initial_capacity = 64u);
    void shutdown();
    void wake() noexcept;

    std::error_code registerEndpoint(PtyProcess & endpoint);
    void unregisterEndpoint(PtyProcess & endpoint);
private:
    struct ControlOp
    {
        enum class Kind : std::uint8_t { eRegister, eUnregister };

        Kind m_kind = Kind::eRegister;
        PtyProcess * m_endpoint_p = nullptr;
        bool * m_done_p = nullptr;
        std::error_code * m_result_p = nullptr;
    };

    void ioThreadMain();
    void processControlOps(bool shutting_down);
private:
    lcf::pty::PtyPoller m_poller {};
    std::thread m_io_thread {};
    std::mutex m_control_mutex {};
    std::condition_variable m_op_cv {};
    std::vector<ControlOp> m_pending_ops {};
    std::vector<PtyProcess *> m_endpoints {};
    std::uint64_t m_next_tag = 1u;
    bool m_accepting_ops = false;
    std::atomic<bool> m_stopping {false};
};

} // namespace lcf::console_app
