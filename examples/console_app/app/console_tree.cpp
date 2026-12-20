#include "app/console_tree.h"

#include "app/route_address.h"

#include <log/log.h>

#include <format>
#include <utility>

namespace lcf::console_app {

namespace con = lcf::console;
namespace log = lcf::log;

namespace {

thread_local bool g_in_mirror_forward = false;

struct ScopedMirrorGuard
{
    bool m_active = false;

    ScopedMirrorGuard() noexcept
    {
        if (not g_in_mirror_forward) {
            g_in_mirror_forward = true;
            m_active = true;
        }
    }
    ~ScopedMirrorGuard() noexcept
    {
        if (m_active) { g_in_mirror_forward = false; }
    }
};

std::vector<std::string_view> split_lines_non_empty(std::string_view text)
{
    std::vector<std::string_view> lines;
    std::size_t pos = 0u;
    while (pos < text.size()) {
        const std::size_t nl = text.find('\n', pos);
        std::size_t end = text.size();
        if (nl != std::string_view::npos) { end = nl; }
        std::string_view part = text.substr(pos, end - pos);
        if (not part.empty() and part.back() == '\r') { part.remove_suffix(1u); }
        if (not part.empty()) { lines.push_back(part); }
        if (nl == std::string_view::npos) { break; }
        pos = nl + 1u;
    }
    return lines;
}

std::string build_relative_address(const ConsoleNode * ancestor_p, const ConsoleNode * descendant_p)
{
    std::vector<std::size_t> rev;
    for (const ConsoleNode * cur_p = descendant_p; cur_p != nullptr and cur_p != ancestor_p; cur_p = cur_p->m_parent_p) {
        rev.push_back(cur_p->m_child_index);
    }
    std::vector<std::size_t> forward(rev.rbegin(), rev.rend());
    return format_console_address(forward);
}

void append_address_candidate(
    std::string_view prefix,
    std::string_view seg_prefix,
    std::string_view token,
    std::string_view description,
    con::CompletionResult & out)
{
    std::string full_addr = "[";
    if (not seg_prefix.empty()) {
        full_addr.append(seg_prefix);
        full_addr.append(", ");
    }
    full_addr.append(token);
    full_addr.push_back(']');
    out.m_candidates.push_back(con::CompletionCandidate {
        .m_replace_begin = 0u,
        .m_replace_end = prefix.size(),
        .m_insert_text = full_addr,
        .m_label = full_addr,
        .m_description = std::string {description},
    });
}

std::vector<ConsoleNode *> advance_frontier(
    const std::vector<ConsoleNode *> & frontier,
    const std::optional<std::size_t> & segment,
    std::string & out_error)
{
    std::vector<ConsoleNode *> next;
    if (not segment.has_value()) {
        for (ConsoleNode * cur_p : frontier) {
            for (const auto & child : cur_p->m_children) { next.push_back(child.get()); }
        }
        if (next.empty()) { out_error = "No child consoles available for wildcard route '[*]'."; }
        return next;
    }
    for (ConsoleNode * cur_p : frontier) {
        if (*segment >= cur_p->m_children.size()) {
            out_error = std::format("Child console [{}] does not exist under [{}].", *segment, cur_p->m_address);
            next.clear();
            return next;
        }
        next.push_back(cur_p->m_children[*segment].get());
    }
    return next;
}

} // namespace

bool ConsoleTree::init(PtyPollerHost & poller_host, const ConsoleTreeOptions & options)
{
    this->shutdown();
    m_poller_host_p = &poller_host;
    m_options = options;

    auto root = std::make_shared<ConsoleNode>();
    root->m_id = m_next_id.fetch_add(1u, std::memory_order_relaxed);
    root->m_address = "root";

    ConsoleHostOptions console_options {
        .m_redirect_streams = m_options.m_root_redirect_streams,
        .m_flags = m_options.m_root_flags,
        .m_output_wake_target = m_options.m_output_wake_target,
        .m_input_wake_target = m_options.m_input_wake_target,
        .m_compact = false,
        .m_start_io_thread = m_options.m_root_start_io_thread,
    };
    const auto console_res = root->m_console_host.init(console_options);
    if (not console_res) {
        log::error("make_console (root) failed: {}", console_res.error().message());
        return false;
    }
    if (not root->m_console_pty.init(poller_host, root->m_console_host.getConsole(), root->m_workspace, m_options.m_pty_wake_target)) {
        root->m_console_host.shutdown();
        return false;
    }

    this->attachNodeCallbacks(*root, false);
    std::unique_lock lock {m_structure_mutex};
    m_root_id = root->m_id;
    m_root = std::move(root);
    return true;
}

void ConsoleTree::setCallbacks(completion_fn_t completion_fn, interrupt_fn_t interrupt_fn)
{
    std::scoped_lock life_lock {m_lifecycle_mutex};
    m_completion_fn = std::move(completion_fn);
    m_interrupt_fn = std::move(interrupt_fn);
    std::vector<std::shared_ptr<ConsoleNode>> all_nodes;
    {
        std::shared_lock lock {m_structure_mutex};
        if (m_root) { collect_subtree_unlocked(m_root, all_nodes); }
    }
    for (const auto & node : all_nodes) {
        this->attachNodeCallbacks(*node, node->m_id != m_root_id);
    }
}

void ConsoleTree::shutdown()
{
    std::scoped_lock life_lock {m_lifecycle_mutex};
    std::vector<std::shared_ptr<ConsoleNode>> all_nodes;
    std::shared_ptr<ConsoleNode> detached_root;
    {
        std::unique_lock lock {m_structure_mutex};
        if (m_root) { collect_subtree_unlocked(m_root, all_nodes); }
        detached_root = std::move(m_root);
        m_root_id = 0u;
    }
    for (auto it = all_nodes.rbegin(); it != all_nodes.rend(); ++it) {
        shutdown_node_resources(**it);
    }
    all_nodes.clear();
    detached_root.reset();
    m_poller_host_p = nullptr;
}

std::string ConsoleTree::getAddress(ConsoleNodeId id) const
{
    std::shared_lock lock {m_structure_mutex};
    const ConsoleNode * node_p = find_node_unlocked(m_root.get(), id);
    if (node_p == nullptr) { return {}; }
    return node_p->m_address;
}

std::shared_ptr<ConsoleNode> ConsoleTree::acquireNode(ConsoleNodeId id) const
{
    std::shared_lock lock {m_structure_mutex};
    ConsoleNode * node_p = find_node_unlocked(m_root.get(), id);
    if (node_p == nullptr) { return {}; }
    if (node_p == m_root.get()) { return m_root; }
    ConsoleNode * parent_p = node_p->m_parent_p;
    if (parent_p == nullptr) { return {}; }
    for (const auto & child : parent_p->m_children) {
        if (child->m_id == id) { return child; }
    }
    return {};
}

std::shared_ptr<ConsoleNode> ConsoleTree::acquireRoot() const
{
    std::shared_lock lock {m_structure_mutex};
    return m_root;
}

std::vector<ConsoleNodeId> ConsoleTree::fissionNode(ConsoleNodeId parent_id, int count)
{
    if (count <= 0 or m_poller_host_p == nullptr) { return {}; }
    if (count > 8) { count = 8; }

    std::scoped_lock life_lock {m_lifecycle_mutex};
    std::string inherited_cwd;
    {
        std::shared_lock lock {m_structure_mutex};
        const ConsoleNode * parent_p = find_node_unlocked(m_root.get(), parent_id);
        if (parent_p == nullptr) { return {}; }
        inherited_cwd = parent_p->m_workspace.getWorkingDirectory();
    }

    std::vector<std::shared_ptr<ConsoleNode>> created;
    created.reserve(static_cast<std::size_t>(count));
    for (int i = 0; i < count; ++i) {
        auto child = this->createChildNode(inherited_cwd);
        if (not child) { break; }
        created.push_back(std::move(child));
    }
    if (created.empty()) { return {}; }

    std::vector<ConsoleNodeId> new_ids;
    new_ids.reserve(created.size());
    bool attached = false;
    {
        std::unique_lock lock {m_structure_mutex};
        ConsoleNode * parent_p = find_node_unlocked(m_root.get(), parent_id);
        if (parent_p != nullptr) {
            attached = true;
            for (auto & child : created) {
                child->m_parent_p = parent_p;
                child->m_child_index = parent_p->m_children.size();
                new_ids.push_back(child->m_id);
                parent_p->m_children.push_back(std::move(child));
            }
            std::vector<std::size_t> root_path;
            recompute_addresses_unlocked(m_root.get(), root_path);
        }
    }
    if (not attached) {
        for (auto & child : created) { shutdown_node_resources(*child); }
        return {};
    }
    return new_ids;
}

bool ConsoleTree::closeNode(ConsoleNodeId id)
{
    std::scoped_lock life_lock {m_lifecycle_mutex};
    if (id == 0u or id == m_root_id) { return false; }

    // Step 1: detach subtree under unique_lock first so no new acquires or mirror writes can see it.
    std::vector<std::shared_ptr<ConsoleNode>> subtree;
    std::shared_ptr<ConsoleNode> detached;
    {
        std::unique_lock lock {m_structure_mutex};
        ConsoleNode * target_p = find_node_unlocked(m_root.get(), id);
        if (target_p == nullptr or target_p->m_parent_p == nullptr) { return false; }
        ConsoleNode * parent_p = target_p->m_parent_p;
        for (auto it = parent_p->m_children.begin(); it != parent_p->m_children.end(); ++it) {
            if ((*it)->m_id != id) { continue; }
            detached = std::move(*it);
            parent_p->m_children.erase(it);
            break;
        }
        if (not detached) { return false; }
        detached->m_parent_p = nullptr;
        collect_subtree_unlocked(detached, subtree);
        std::vector<std::size_t> root_path;
        recompute_addresses_unlocked(m_root.get(), root_path);
    }

    // Step 2: clear callbacks and stop child PTYs outside the lock without resetting UniqueHandles.
    // Final handle teardown runs deterministically in ~ConsoleNode() once the last shared_ptr drops.
    for (auto it = subtree.rbegin(); it != subtree.rend(); ++it) {
        detach_node_callbacks(**it);
        (*it)->m_console_pty.detach();
    }
    subtree.clear();
    detached.reset();
    return true;
}

RouteParseResult ConsoleTree::resolveRoute(ConsoleNodeId origin_id, std::string_view line) const
{
    if (line.empty() or line.front() != '[') { return {}; }
    RouteParseResult result {.m_matched = true};

    const ParsedBracketRoute parsed = parse_bracket_route(line);
    if (not parsed.m_ok) {
        result.m_ok = false;
        result.m_error = parsed.m_error;
        return result;
    }

    std::shared_lock lock {m_structure_mutex};
    ConsoleNode * start_p = find_node_unlocked(m_root.get(), origin_id);
    if (start_p == nullptr) {
        result.m_ok = false;
        result.m_error = "Origin console node no longer exists.";
        return result;
    }
    if (not this->resolveSegmentsUnlocked(start_p, parsed.m_segments, result.m_targets, result.m_error)) {
        result.m_ok = false;
        return result;
    }
    result.m_command = parsed.m_command;
    return result;
}

void ConsoleTree::completeRouteAddress(ConsoleNodeId origin_id, std::string_view prefix, con::CompletionResult & out) const
{
    const PartialBracketAddress parsed = parse_partial_bracket_address(prefix);
    if (not parsed.m_valid) { return; }

    std::shared_lock lock {m_structure_mutex};
    ConsoleNode * cur_p = find_node_unlocked(m_root.get(), origin_id);
    if (cur_p == nullptr) { return; }

    for (const std::size_t idx : parsed.m_completed_indices) {
        if (idx >= cur_p->m_children.size()) { return; }
        cur_p = cur_p->m_children[idx].get();
    }
    if (cur_p->m_children.empty()) { return; }

    std::string seg_prefix;
    if (not parsed.m_completed_indices.empty()) {
        seg_prefix = format_console_address(parsed.m_completed_indices);
    }
    for (std::size_t i = 0u; i < cur_p->m_children.size(); ++i) {
        const std::string token = std::to_string(i);
        if (not parsed.m_partial_segment.empty() and not token.starts_with(parsed.m_partial_segment)) { continue; }
        const ConsoleNode & child = *cur_p->m_children[i];
        std::string desc = std::format("cwd: {}", child.m_workspace.getWorkingDirectory());
        if (child.m_console_pty.isRunning()) {
            desc = std::format("running: {} | {}", child.m_console_pty.getViewStatus().m_label, desc);
        }
        append_address_candidate(prefix, seg_prefix, token, desc, out);
    }
    const std::string_view wildcard = "*";
    if (parsed.m_partial_segment.empty() or wildcard.starts_with(parsed.m_partial_segment)) {
        append_address_candidate(
            prefix, seg_prefix, wildcard,
            std::format("Broadcast to all {} child consoles", cur_p->m_children.size()), out);
    }
}

std::vector<SubmittedConsoleLine> ConsoleTree::collectSubmittedLines() const
{
    std::vector<SubmittedConsoleLine> out;
    std::shared_lock lock {m_structure_mutex};
    if (m_root) { collect_submitted_unlocked(*m_root, out); }
    return out;
}

std::string ConsoleTree::formatTreeSummary(ConsoleNodeId origin_id) const
{
    std::string out = "Console tree:\n";
    std::shared_lock lock {m_structure_mutex};
    if (m_root) { format_summary_unlocked(*m_root, origin_id, 0u, out); }
    if (not out.empty() and out.back() == '\n') { out.pop_back(); }
    return out;
}

void ConsoleTree::drainRootIo()
{
    const auto root = this->acquireRoot();
    if (root) { root->m_console_host.drainReadyIo(); }
}

ConsoleRenderSnapshot ConsoleTree::snapshotRenderView() const
{
    ConsoleRenderSnapshot snapshot {};
    std::shared_lock lock {m_structure_mutex};
    if (not m_root) { return snapshot; }
    snapshot.m_root_view = build_view_unlocked(m_root, snapshot.m_pinned_nodes);
    return snapshot;
}

ConsoleNode * ConsoleTree::find_node_unlocked(ConsoleNode * node_p, ConsoleNodeId id) noexcept
{
    if (node_p == nullptr) { return nullptr; }
    if (node_p->m_id == id) { return node_p; }
    for (const auto & child : node_p->m_children) {
        if (ConsoleNode * found_p = find_node_unlocked(child.get(), id)) { return found_p; }
    }
    return nullptr;
}

void ConsoleTree::collect_subtree_unlocked(const std::shared_ptr<ConsoleNode> & node, std::vector<std::shared_ptr<ConsoleNode>> & out)
{
    if (not node) { return; }
    out.push_back(node);
    for (const auto & child : node->m_children) {
        collect_subtree_unlocked(child, out);
    }
}

void ConsoleTree::recompute_addresses_unlocked(ConsoleNode * node_p, std::vector<std::size_t> & path)
{
    if (node_p == nullptr) { return; }
    node_p->m_address = format_console_address(path);
    path.push_back(0u);
    for (std::size_t i = 0u; i < node_p->m_children.size(); ++i) {
        node_p->m_children[i]->m_child_index = i;
        path.back() = i;
        recompute_addresses_unlocked(node_p->m_children[i].get(), path);
    }
    path.pop_back();
}

ConsoleNodeView ConsoleTree::build_view_unlocked(const std::shared_ptr<ConsoleNode> & node, std::vector<std::shared_ptr<ConsoleNode>> & pins)
{
    pins.push_back(node);
    ConsoleNodeView view {
        .m_id = node->m_id,
        .m_address = node->m_address,
        .m_console_p = &node->m_console_host.getConsole(),
        .m_process_status = node->m_console_pty.getViewStatus(),
    };
    view.m_children.reserve(node->m_children.size());
    for (const auto & child : node->m_children) {
        view.m_children.push_back(build_view_unlocked(child, pins));
    }
    return view;
}

void ConsoleTree::collect_submitted_unlocked(const ConsoleNode & node, std::vector<SubmittedConsoleLine> & out)
{
    con::Console & console = const_cast<con::Console &>(node.m_console_host.getConsole());
    while (auto line = console.tryPopSubmittedLine()) {
        out.push_back(SubmittedConsoleLine {.m_node_id = node.m_id, .m_line = std::move(*line)});
    }
    for (const auto & child : node.m_children) {
        collect_submitted_unlocked(*child, out);
    }
}

void ConsoleTree::format_summary_unlocked(const ConsoleNode & node, ConsoleNodeId origin_id, std::size_t depth, std::string & out)
{
    out.append(depth * 2u, ' ');
    std::string marker;
    if (node.m_id == origin_id) { marker = " (current)"; }
    std::string state = "idle";
    if (node.m_console_pty.isRunning()) {
        state = std::format("running: {}", node.m_console_pty.getViewStatus().m_label);
    }
    out.append(std::format("[{}] {} | cwd={} | {}{}\n",
        node.m_address, node.m_id, node.m_workspace.getWorkingDirectory(), state, marker));
    for (const auto & child : node.m_children) {
        format_summary_unlocked(*child, origin_id, depth + 1u, out);
    }
}

void ConsoleTree::detach_node_callbacks(ConsoleNode & node)
{
    node.m_progress_interrupted.store(true, std::memory_order_release);
    if (con::Console & console = node.m_console_host.getConsole()) {
        console.setOutputCallback({});
        console.setCompletionProvider({});
        console.setInterruptCallback({});
    }
}

void ConsoleTree::shutdown_node_resources(ConsoleNode & node)
{
    detach_node_callbacks(node);
    node.m_console_pty.shutdown();
    node.m_console_host.shutdown();
}

std::shared_ptr<ConsoleNode> ConsoleTree::createChildNode(std::string_view inherited_cwd)
{
    auto node = std::make_shared<ConsoleNode>();
    node->m_id = m_next_id.fetch_add(1u, std::memory_order_relaxed);
    if (not inherited_cwd.empty()) { (void)node->m_workspace.changeWorkingDirectory(inherited_cwd); }

    ConsoleHostOptions child_options {
        .m_redirect_streams = con::EStandardStreamFlags::None,
        .m_flags = con::EConsoleFlags::NoHostOutput | con::EConsoleFlags::NoHostInput,
        .m_output_wake_target = m_options.m_output_wake_target,
        .m_input_wake_target = m_options.m_input_wake_target,
        .m_compact = true,
        .m_start_io_thread = false,
    };
    const auto console_res = node->m_console_host.init(child_options);
    if (not console_res) {
        log::error("make_console (child) failed: {}", console_res.error().message());
        return {};
    }
    if (not node->m_console_pty.init(*m_poller_host_p, node->m_console_host.getConsole(), node->m_workspace, m_options.m_pty_wake_target)) {
        node->m_console_host.shutdown();
        return {};
    }
    this->attachNodeCallbacks(*node, true);
    return node;
}

void ConsoleTree::attachNodeCallbacks(ConsoleNode & node, bool mirror_to_ancestors)
{
    con::Console & console = node.m_console_host.getConsole();
    if (not console) { return; }
    const ConsoleNodeId node_id = node.m_id;

    if (m_completion_fn) {
        console.setCompletionProvider([this, node_id](con::CompletionContext ctx) {
            const auto target = this->acquireNode(node_id);
            if (not target) { return con::CompletionResult {}; }
            return m_completion_fn(node_id, target->m_console_host.getConsole(), ctx);
        });
    } else {
        console.setCompletionProvider({});
    }

    if (m_interrupt_fn) {
        console.setInterruptCallback([this, node_id] { m_interrupt_fn(node_id); });
    } else {
        console.setInterruptCallback({});
    }

    if (mirror_to_ancestors) {
        console.setOutputCallback([this, node_id](con::EStreamKind kind, std::string_view text, bool is_line) {
            this->forwardOutputToAncestors(node_id, kind, text, is_line);
        });
    } else {
        console.setOutputCallback({});
    }
}

void ConsoleTree::forwardOutputToAncestors(ConsoleNodeId source_id, con::EStreamKind kind, std::string_view text, bool is_line)
{
    ScopedMirrorGuard guard;
    if (not guard.m_active or text.empty()) { return; }
    if (not is_line and text.find('\n') == std::string_view::npos) { return; }

    const std::vector<std::string_view> lines = split_lines_non_empty(text);
    if (lines.empty()) { return; }

    std::shared_lock lock {m_structure_mutex};
    ConsoleNode * source_p = find_node_unlocked(m_root.get(), source_id);
    if (source_p == nullptr) { return; }
    for (ConsoleNode * ancestor_p = source_p->m_parent_p; ancestor_p != nullptr; ancestor_p = ancestor_p->m_parent_p) {
        const std::string rel_addr = build_relative_address(ancestor_p, source_p);
        con::Console & ancestor_console = ancestor_p->m_console_host.getConsole();
        for (const std::string_view line : lines) {
            ancestor_console.writeLine(kind, std::format("[{}] {}", rel_addr, line));
        }
    }
}

bool ConsoleTree::resolveSegmentsUnlocked(
    ConsoleNode * start_p,
    const std::vector<std::optional<std::size_t>> & segments,
    std::vector<ConsoleNodeId> & out_targets,
    std::string & out_error) const
{
    std::vector<ConsoleNode *> frontier {start_p};
    for (const std::optional<std::size_t> & seg : segments) {
        frontier = advance_frontier(frontier, seg, out_error);
        if (frontier.empty()) { return false; }
    }
    out_targets.reserve(frontier.size());
    for (ConsoleNode * target_p : frontier) { out_targets.push_back(target_p->m_id); }
    return not out_targets.empty();
}

} // namespace lcf::console_app
