#include "app/terminal_workspace.h"

#include <algorithm>
#include <format>

namespace lcf::console_app {

void TerminalWorkspace::init(
    PtyPollerHost & poller_host,
    WorkspaceState & default_workspace,
    lcf::vterm::utils::AnyWakeableRef screen_wake_target,
    lcf::pty::utils::AnyWakeableRef pty_wake_target)
{
    this->shutdown();
    m_poller_host_p = &poller_host;
    m_default_workspace_p = &default_workspace;
    m_screen_wake_target = screen_wake_target;
    m_pty_wake_target = pty_wake_target;
}

void TerminalWorkspace::shutdown()
{
    for (auto & [pane_id, pipeline] : m_panes) {
        if (pipeline) { pipeline->shutdown(); }
    }
    m_panes.clear();
    m_tabs.clear();
    m_windows.clear();
    m_poller_host_p = nullptr;
    m_default_workspace_p = nullptr;
}

CreatedTabResult TerminalWorkspace::createTab(WindowKey window_key, std::string_view cwd_override, bool auto_start_shell)
{
    if (m_poller_host_p == nullptr or m_default_workspace_p == nullptr) { return {}; }
    auto [pane_id, pipeline] = this->createPanePipeline();
    if (pane_id == 0u or not pipeline) { return {}; }
    if (not cwd_override.empty()) { pipeline->setInitialWorkingDirectory(cwd_override); }
    if (auto_start_shell) { pipeline->startDefaultShell(cwd_override); }

    const TerminalTabId tab_id = m_next_tab_id++;
    TerminalTabState tab {
        .m_id = tab_id,
        .m_title = std::format("Terminal {}", tab_id),
        .m_active_pane_id = pane_id,
        .m_root = std::make_unique<SplitLayoutNode>(SplitLayoutNode {.m_id = 0u, .m_pane_id = pane_id}),
    };

    m_panes.emplace(pane_id, std::move(pipeline));
    m_tabs.emplace(tab_id, std::move(tab));
    WindowTerminalList & list = m_windows[window_key];
    list.m_tab_ids.push_back(tab_id);
    list.m_active_tab_id = tab_id;
    return CreatedTabResult {.m_tab_id = tab_id, .m_pane_id = pane_id};
}

CreatedTabResult TerminalWorkspace::duplicateTab(WindowKey window_key, TerminalTabId src_tab_id)
{
    std::string cwd {};
    if (const auto it = m_tabs.find(src_tab_id); it != m_tabs.end()) {
        if (const TerminalPipeline * pane_p = this->findPane(it->second.m_active_pane_id)) {
            cwd = pane_p->resolveWorkingDirectory();
        }
    }
    return this->createTab(window_key, cwd, false);
}

bool TerminalWorkspace::closeTab(WindowKey window_key, TerminalTabId tab_id)
{
    const auto win_it = m_windows.find(window_key);
    if (win_it == m_windows.end()) { return false; }
    auto & tab_ids = win_it->second.m_tab_ids;
    const auto pos = std::find(tab_ids.begin(), tab_ids.end(), tab_id);
    if (pos == tab_ids.end()) { return false; }
    tab_ids.erase(pos);

    if (const auto tab_it = m_tabs.find(tab_id); tab_it != m_tabs.end()) {
        std::vector<TerminalPaneId> pane_ids;
        collect_pane_ids(tab_it->second.m_root.get(), pane_ids);
        for (const TerminalPaneId pane_id : pane_ids) {
            if (const auto pane_it = m_panes.find(pane_id); pane_it != m_panes.end()) {
                pane_it->second->shutdown();
                m_panes.erase(pane_it);
            }
        }
        m_tabs.erase(tab_it);
    }

    if (win_it->second.m_active_tab_id == tab_id) {
        if (tab_ids.empty()) { win_it->second.m_active_tab_id = 0u; }
        else { win_it->second.m_active_tab_id = tab_ids.back(); }
    }
    return true;
}

void TerminalWorkspace::closeWindow(WindowKey window_key)
{
    const auto win_it = m_windows.find(window_key);
    if (win_it == m_windows.end()) { return; }
    const std::vector<TerminalTabId> ids = win_it->second.m_tab_ids;
    for (const TerminalTabId tab_id : ids) { (void)this->closeTab(window_key, tab_id); }
    m_windows.erase(window_key);
}

void TerminalWorkspace::selectTab(WindowKey window_key, TerminalTabId tab_id)
{
    const auto win_it = m_windows.find(window_key);
    if (win_it == m_windows.end()) { return; }
    if (std::find(win_it->second.m_tab_ids.begin(), win_it->second.m_tab_ids.end(), tab_id) != win_it->second.m_tab_ids.end()) {
        win_it->second.m_active_tab_id = tab_id;
    }
}

TerminalTabId TerminalWorkspace::getActiveTab(WindowKey window_key) const noexcept
{
    const auto it = m_windows.find(window_key);
    if (it == m_windows.end()) { return 0u; }
    return it->second.m_active_tab_id;
}

TerminalPaneId TerminalWorkspace::getActivePane(WindowKey window_key) const noexcept
{
    const TerminalTabId tab_id = this->getActiveTab(window_key);
    const auto it = m_tabs.find(tab_id);
    if (it == m_tabs.end()) { return 0u; }
    return it->second.m_active_pane_id;
}

TerminalPaneId TerminalWorkspace::splitPane(TerminalTabId tab_id, TerminalPaneId pane_id, ESplitAxis axis)
{
    const auto tab_it = m_tabs.find(tab_id);
    if (tab_it == m_tabs.end()) { return 0u; }
    if (pane_id == 0u) { pane_id = tab_it->second.m_active_pane_id; }
    if (not contains_pane(tab_it->second.m_root.get(), pane_id)) { return 0u; }

    std::string cwd {};
    if (const TerminalPipeline * src_p = this->findPane(pane_id)) {
        cwd = src_p->resolveWorkingDirectory();
    }

    auto [new_pane_id, pipeline] = this->createPanePipeline();
    if (new_pane_id == 0u or not pipeline) { return 0u; }
    if (not cwd.empty()) { pipeline->setInitialWorkingDirectory(cwd); }

    if (not split_leaf(tab_it->second.m_root, pane_id, new_pane_id, m_next_split_id++, axis)) {
        pipeline->shutdown();
        return 0u;
    }
    m_panes.emplace(new_pane_id, std::move(pipeline));
    tab_it->second.m_active_pane_id = new_pane_id;
    return new_pane_id;
}

bool TerminalWorkspace::closePane(WindowKey window_key, TerminalTabId tab_id, TerminalPaneId pane_id)
{
    const auto tab_it = m_tabs.find(tab_id);
    if (tab_it == m_tabs.end()) { return false; }
    if (count_leaves(tab_it->second.m_root.get()) <= 1u) {
        return this->closeTab(window_key, tab_id);
    }
    if (not remove_leaf(tab_it->second.m_root, pane_id)) { return false; }
    if (const auto pane_it = m_panes.find(pane_id); pane_it != m_panes.end()) {
        pane_it->second->shutdown();
        m_panes.erase(pane_it);
    }
    if (tab_it->second.m_active_pane_id == pane_id) {
        std::vector<TerminalPaneId> remaining;
        collect_pane_ids(tab_it->second.m_root.get(), remaining);
        if (not remaining.empty()) { tab_it->second.m_active_pane_id = remaining.front(); }
        else { tab_it->second.m_active_pane_id = 0u; }
    }
    return true;
}

void TerminalWorkspace::setSplitRatio(TerminalTabId tab_id, SplitNodeId split_id, float ratio)
{
    const auto tab_it = m_tabs.find(tab_id);
    if (tab_it == m_tabs.end()) { return; }
    if (SplitLayoutNode * node_p = find_split_node(tab_it->second.m_root.get(), split_id)) {
        node_p->m_ratio = std::clamp(ratio, 0.15f, 0.85f);
    }
}

void TerminalWorkspace::setActivePane(TerminalTabId tab_id, TerminalPaneId pane_id)
{
    const auto tab_it = m_tabs.find(tab_id);
    if (tab_it == m_tabs.end()) { return; }
    if (contains_pane(tab_it->second.m_root.get(), pane_id)) {
        tab_it->second.m_active_pane_id = pane_id;
    }
}

TerminalPipeline * TerminalWorkspace::findPane(TerminalPaneId pane_id) noexcept
{
    const auto it = m_panes.find(pane_id);
    if (it == m_panes.end()) { return nullptr; }
    return it->second.get();
}

const TerminalPipeline * TerminalWorkspace::findPane(TerminalPaneId pane_id) const noexcept
{
    const auto it = m_panes.find(pane_id);
    if (it == m_panes.end()) { return nullptr; }
    return it->second.get();
}

std::string TerminalWorkspace::resolveActiveWorkingDirectory(WindowKey window_key) const
{
    if (const TerminalPipeline * pane_p = this->findPane(this->getActivePane(window_key))) {
        return pane_p->resolveWorkingDirectory();
    }
    if (m_default_workspace_p != nullptr) { return m_default_workspace_p->getWorkingDirectory(); }
    return ".";
}

void TerminalWorkspace::applyPaneActions(TerminalPaneId pane_id, const TerminalInputActions & actions)
{
    if (TerminalPipeline * pane_p = this->findPane(pane_id)) { pane_p->applyInputActions(actions); }
}

void TerminalWorkspace::populateRenderView(WindowKey window_key, WorkspaceRenderView & view) const
{
    view.m_terminal_tabs.clear();
    view.m_terminal_panes.clear();
    view.m_active_terminal_tab_id = 0u;

    const auto win_it = m_windows.find(window_key);
    if (win_it == m_windows.end()) { return; }
    view.m_active_terminal_tab_id = win_it->second.m_active_tab_id;
    view.m_terminal_tabs.reserve(win_it->second.m_tab_ids.size());

    for (const TerminalTabId tab_id : win_it->second.m_tab_ids) {
        const auto tab_it = m_tabs.find(tab_id);
        if (tab_it == m_tabs.end()) { continue; }
        std::vector<TerminalPaneId> pane_ids;
        collect_pane_ids(tab_it->second.m_root.get(), pane_ids);
        view.m_terminal_tabs.push_back(TerminalTabView {
            .m_id = tab_it->second.m_id,
            .m_title = tab_it->second.m_title,
            .m_active_pane_id = tab_it->second.m_active_pane_id,
            .m_pane_count = pane_ids.size(),
            .m_layout_p = tab_it->second.m_root.get(),
        });
        for (const TerminalPaneId pane_id : pane_ids) {
            if (const TerminalPipeline * pane_p = this->findPane(pane_id)) {
                view.m_terminal_panes.push_back(TerminalPaneView {
                    .m_id = pane_id,
                    .m_emulator_p = &pane_p->getEmulator(),
                    .m_status = pane_p->getViewStatus(),
                });
            }
        }
    }
}

std::pair<TerminalPaneId, std::unique_ptr<TerminalPipeline>> TerminalWorkspace::createPanePipeline()
{
    auto pipeline = std::make_unique<TerminalPipeline>();
    if (not pipeline->init(*m_poller_host_p, *m_default_workspace_p, m_screen_wake_target, m_pty_wake_target)) {
        return {0u, {}};
    }
    const TerminalPaneId id = m_next_pane_id++;
    return {id, std::move(pipeline)};
}

std::size_t TerminalWorkspace::count_leaves(const SplitLayoutNode * node_p) noexcept
{
    if (node_p == nullptr) { return 0u; }
    if (node_p->isLeaf()) { return 1u; }
    return count_leaves(node_p->m_first.get()) + count_leaves(node_p->m_second.get());
}

void TerminalWorkspace::collect_pane_ids(const SplitLayoutNode * node_p, std::vector<TerminalPaneId> & out)
{
    if (node_p == nullptr) { return; }
    if (node_p->isLeaf()) {
        out.push_back(node_p->m_pane_id);
        return;
    }
    collect_pane_ids(node_p->m_first.get(), out);
    collect_pane_ids(node_p->m_second.get(), out);
}

bool TerminalWorkspace::contains_pane(const SplitLayoutNode * node_p, TerminalPaneId pane_id) noexcept
{
    if (node_p == nullptr) { return false; }
    if (node_p->isLeaf()) { return node_p->m_pane_id == pane_id; }
    return contains_pane(node_p->m_first.get(), pane_id) or contains_pane(node_p->m_second.get(), pane_id);
}

SplitLayoutNode * TerminalWorkspace::find_split_node(SplitLayoutNode * node_p, SplitNodeId split_id) noexcept
{
    if (node_p == nullptr or node_p->isLeaf()) { return nullptr; }
    if (node_p->m_id == split_id) { return node_p; }
    if (SplitLayoutNode * found_p = find_split_node(node_p->m_first.get(), split_id)) { return found_p; }
    return find_split_node(node_p->m_second.get(), split_id);
}

bool TerminalWorkspace::split_leaf(
    std::unique_ptr<SplitLayoutNode> & slot,
    TerminalPaneId target_pane_id,
    TerminalPaneId new_pane_id,
    SplitNodeId new_split_id,
    ESplitAxis axis)
{
    if (not slot) { return false; }
    if (slot->isLeaf()) {
        if (slot->m_pane_id != target_pane_id) { return false; }
        auto first = std::move(slot);
        auto second = std::make_unique<SplitLayoutNode>(SplitLayoutNode {.m_id = 0u, .m_pane_id = new_pane_id});
        slot = std::make_unique<SplitLayoutNode>(SplitLayoutNode {
            .m_id = new_split_id,
            .m_axis = axis,
            .m_ratio = 0.5f,
            .m_first = std::move(first),
            .m_second = std::move(second),
        });
        return true;
    }
    if (split_leaf(slot->m_first, target_pane_id, new_pane_id, new_split_id, axis)) { return true; }
    return split_leaf(slot->m_second, target_pane_id, new_pane_id, new_split_id, axis);
}

bool TerminalWorkspace::remove_leaf(std::unique_ptr<SplitLayoutNode> & slot, TerminalPaneId target_pane_id)
{
    if (not slot or slot->isLeaf()) { return false; }
    if (slot->m_first->isLeaf() and slot->m_first->m_pane_id == target_pane_id) {
        slot = std::move(slot->m_second);
        return true;
    }
    if (slot->m_second->isLeaf() and slot->m_second->m_pane_id == target_pane_id) {
        slot = std::move(slot->m_first);
        return true;
    }
    if (remove_leaf(slot->m_first, target_pane_id)) { return true; }
    return remove_leaf(slot->m_second, target_pane_id);
}

} // namespace lcf::console_app
