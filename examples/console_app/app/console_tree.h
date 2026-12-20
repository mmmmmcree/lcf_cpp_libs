#pragma once

#include "app/console_pty_pipeline.h"
#include "app/workspace_state.h"
#include "console/console_host.h"
#include "ui/ui_types.h"

#include <console/Console.h>
#include <pty/utils/AnyWakeableRef.h>

#include <atomic>
#include <cstddef>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <shared_mutex>
#include <string>
#include <string_view>
#include <vector>

namespace lcf::console_app {

class PtyPollerHost;

struct ConsoleNode
{
    ConsoleNodeId m_id = 0u;
    std::size_t m_child_index = 0u;
    std::string m_address {};
    WorkspaceState m_workspace {};
    ConsoleHost m_console_host {};
    ConsolePtyPipeline m_console_pty {};
    std::atomic<bool> m_progress_interrupted {false};
    ConsoleNode * m_parent_p = nullptr;
    std::vector<std::shared_ptr<ConsoleNode>> m_children {};
};

struct RouteParseResult
{
    bool m_matched = false;
    bool m_ok = true;
    std::string m_error {};
    std::vector<ConsoleNodeId> m_targets {};
    std::string_view m_command {};
};

struct SubmittedConsoleLine
{
    ConsoleNodeId m_node_id = 0u;
    std::string m_line {};
};

// Snapshot returned for rendering outside m_structure_mutex: m_pinned_nodes keeps every raw
// Console* inside m_root_view alive for the entire frame without holding any tree lock.
struct ConsoleRenderSnapshot
{
    std::optional<ConsoleNodeView> m_root_view {};
    std::vector<std::shared_ptr<ConsoleNode>> m_pinned_nodes {};
};

struct ConsoleTreeOptions
{
    lcf::console::EStandardStreamFlags m_root_redirect_streams = lcf::console::EStandardStreamFlags::All;
    lcf::console::EConsoleFlags m_root_flags = lcf::console::EConsoleFlags::None;
    bool m_root_start_io_thread = true;
    lcf::console::utils::AnyWakeableRef m_output_wake_target {};
    lcf::console::utils::AnyWakeableRef m_input_wake_target {};
    lcf::pty::utils::AnyWakeableRef m_pty_wake_target {};
};

// Layer 2 recursive console tree: owns root + fissioned child consoles, handles ancestor output
// mirroring (with thread-local anti-cascade guard), bracket-address routing, and safe teardown.
class ConsoleTree
{
public:
    using completion_fn_t = std::function<lcf::console::CompletionResult(
        ConsoleNodeId node_id, const lcf::console::Console & console, lcf::console::CompletionContext ctx)>;
    using interrupt_fn_t = std::function<void(ConsoleNodeId node_id)>;
public:
    ConsoleTree() = default;
    ~ConsoleTree() { this->shutdown(); }
    ConsoleTree(const ConsoleTree &) = delete;
    ConsoleTree & operator=(const ConsoleTree &) = delete;
public:
    bool init(PtyPollerHost & poller_host, const ConsoleTreeOptions & options);
    void setCallbacks(completion_fn_t completion_fn, interrupt_fn_t interrupt_fn);
    void shutdown();

    ConsoleNodeId getRootId() const noexcept { return m_root_id; }
    std::string getAddress(ConsoleNodeId id) const;
    std::shared_ptr<ConsoleNode> acquireNode(ConsoleNodeId id) const;
    std::shared_ptr<ConsoleNode> acquireRoot() const;
    std::vector<ConsoleNodeId> fissionNode(ConsoleNodeId parent_id, int count);
    bool closeNode(ConsoleNodeId id);

    RouteParseResult resolveRoute(ConsoleNodeId origin_id, std::string_view line) const;
    void completeRouteAddress(ConsoleNodeId origin_id, std::string_view prefix, lcf::console::CompletionResult & out) const;
    std::vector<SubmittedConsoleLine> collectSubmittedLines() const;
    std::string formatTreeSummary(ConsoleNodeId origin_id) const;
    void drainRootIo();

    // Captures a render view + shared_ptr pins under a brief shared lock, then unlocks before UI renders.
    ConsoleRenderSnapshot snapshotRenderView() const;
private:
    static ConsoleNode * find_node_unlocked(ConsoleNode * node_p, ConsoleNodeId id) noexcept;
    static void collect_subtree_unlocked(const std::shared_ptr<ConsoleNode> & node, std::vector<std::shared_ptr<ConsoleNode>> & out);
    static void recompute_addresses_unlocked(ConsoleNode * node_p, std::vector<std::size_t> & path);
    static ConsoleNodeView build_view_unlocked(const std::shared_ptr<ConsoleNode> & node, std::vector<std::shared_ptr<ConsoleNode>> & pins);
    static void collect_submitted_unlocked(const ConsoleNode & node, std::vector<SubmittedConsoleLine> & out);
    static void format_summary_unlocked(const ConsoleNode & node, ConsoleNodeId origin_id, std::size_t depth, std::string & out);
    static void detach_node_callbacks(ConsoleNode & node);
    static void shutdown_node_resources(ConsoleNode & node);

    std::shared_ptr<ConsoleNode> createChildNode(std::string_view inherited_cwd);
    void attachNodeCallbacks(ConsoleNode & node, bool mirror_to_ancestors);
    void forwardOutputToAncestors(ConsoleNodeId source_id, lcf::console::EStreamKind kind, std::string_view text, bool is_line);
    bool resolveSegmentsUnlocked(
        ConsoleNode * start_p,
        const std::vector<std::optional<std::size_t>> & segments,
        std::vector<ConsoleNodeId> & out_targets,
        std::string & out_error) const;
private:
    PtyPollerHost * m_poller_host_p = nullptr;
    ConsoleTreeOptions m_options {};
    completion_fn_t m_completion_fn {};
    interrupt_fn_t m_interrupt_fn {};
    mutable std::mutex m_lifecycle_mutex {};
    mutable std::shared_mutex m_structure_mutex {};
    std::shared_ptr<ConsoleNode> m_root {};
    ConsoleNodeId m_root_id = 0u;
    std::atomic<ConsoleNodeId> m_next_id {1u};
};

} // namespace lcf::console_app
