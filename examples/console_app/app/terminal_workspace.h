#pragma once

#include "app/terminal_pipeline.h"
#include "app/workspace_state.h"
#include "ui/ui_types.h"

#include <pty/utils/AnyWakeableRef.h>
#include <vterm/utils/AnyWakeableRef.h>

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace lcf::console_app {

class PtyPollerHost;

using WindowKey = std::uint64_t;

struct CreatedTabResult
{
    TerminalTabId m_tab_id = 0u;
    TerminalPaneId m_pane_id = 0u;
};

struct TerminalTabState
{
    TerminalTabId m_id = 0u;
    std::string m_title {};
    TerminalPaneId m_active_pane_id = 0u;
    std::unique_ptr<SplitLayoutNode> m_root {};
};

struct WindowTerminalList
{
    std::vector<TerminalTabId> m_tab_ids {};
    TerminalTabId m_active_tab_id = 0u;
};

// Layer 2 terminal workspace: owns all TerminalPipeline panes, binary split-pane trees, tabs,
// and per-window tab ownership. Multiplexes every pane onto one shared PtyPollerHost.
class TerminalWorkspace
{
public:
    TerminalWorkspace() = default;
    ~TerminalWorkspace() { this->shutdown(); }
    TerminalWorkspace(const TerminalWorkspace &) = delete;
    TerminalWorkspace & operator=(const TerminalWorkspace &) = delete;
public:
    void init(
        PtyPollerHost & poller_host,
        WorkspaceState & default_workspace,
        lcf::vterm::utils::AnyWakeableRef screen_wake_target,
        lcf::pty::utils::AnyWakeableRef pty_wake_target);
    void shutdown();

    CreatedTabResult createTab(WindowKey window_key, std::string_view cwd_override = {}, bool auto_start_shell = false);
    CreatedTabResult duplicateTab(WindowKey window_key, TerminalTabId src_tab_id);
    bool closeTab(WindowKey window_key, TerminalTabId tab_id);
    void closeWindow(WindowKey window_key);
    void selectTab(WindowKey window_key, TerminalTabId tab_id);
    TerminalTabId getActiveTab(WindowKey window_key) const noexcept;
    TerminalPaneId getActivePane(WindowKey window_key) const noexcept;

    TerminalPaneId splitPane(TerminalTabId tab_id, TerminalPaneId pane_id, ESplitAxis axis);
    bool closePane(WindowKey window_key, TerminalTabId tab_id, TerminalPaneId pane_id);
    void setSplitRatio(TerminalTabId tab_id, SplitNodeId split_id, float ratio);
    void setActivePane(TerminalTabId tab_id, TerminalPaneId pane_id);

    TerminalPipeline * findPane(TerminalPaneId pane_id) noexcept;
    const TerminalPipeline * findPane(TerminalPaneId pane_id) const noexcept;
    std::string resolveActiveWorkingDirectory(WindowKey window_key) const;
    void applyPaneActions(TerminalPaneId pane_id, const TerminalInputActions & actions);
    void populateRenderView(WindowKey window_key, WorkspaceRenderView & view) const;
private:
    std::pair<TerminalPaneId, std::unique_ptr<TerminalPipeline>> createPanePipeline();
    static std::size_t count_leaves(const SplitLayoutNode * node_p) noexcept;
    static void collect_pane_ids(const SplitLayoutNode * node_p, std::vector<TerminalPaneId> & out);
    static bool contains_pane(const SplitLayoutNode * node_p, TerminalPaneId pane_id) noexcept;
    static SplitLayoutNode * find_split_node(SplitLayoutNode * node_p, SplitNodeId split_id) noexcept;
    static bool split_leaf(
        std::unique_ptr<SplitLayoutNode> & slot,
        TerminalPaneId target_pane_id,
        TerminalPaneId new_pane_id,
        SplitNodeId new_split_id,
        ESplitAxis axis);
    static bool remove_leaf(std::unique_ptr<SplitLayoutNode> & slot, TerminalPaneId target_pane_id);
private:
    PtyPollerHost * m_poller_host_p = nullptr;
    WorkspaceState * m_default_workspace_p = nullptr;
    lcf::vterm::utils::AnyWakeableRef m_screen_wake_target {};
    lcf::pty::utils::AnyWakeableRef m_pty_wake_target {};
    std::unordered_map<TerminalPaneId, std::unique_ptr<TerminalPipeline>> m_panes {};
    std::unordered_map<TerminalTabId, TerminalTabState> m_tabs {};
    std::unordered_map<WindowKey, WindowTerminalList> m_windows {};
    TerminalTabId m_next_tab_id = 1u;
    TerminalPaneId m_next_pane_id = 1u;
    SplitNodeId m_next_split_id = 1u;
};

} // namespace lcf::console_app
