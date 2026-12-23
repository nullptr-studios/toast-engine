/**
 * @file tick_scheduler.cpp
 * @ingroup api_ticking
 */

#include "tick_scheduler.hpp"

#include "tree_lock.hpp"

#include <cstdlib>
#include <future>
#include <queue>
#include <sstream>
#include <stack>
#include <thread>
#include <toast/scripting/lua_state.hpp>
#include <toast/scripting/script_dispatch.hpp>
#include <toast/scripting/script_runtime.hpp>
#include <toast/scripting/scripting_params.hpp>
#include <toast/time_params.hpp>
#include <utility>

namespace toast {

using namespace _detail;

#pragma region NODE_CLUSTER

namespace _detail {
void NodeCluster::earlyTick() {
	for (auto& node : nodes) {
		node->callTick(node->info(), TickFunctionList::early_tick);
	}
}

void NodeCluster::tick() {
	for (auto& node : nodes) {
		node->callTick(node->info(), TickFunctionList::tick);
	}
}

void NodeCluster::fixedTick() {
	for (auto& node : nodes) {
		node->callTick(node->info(), TickFunctionList::fixed_tick);
	}
}

void NodeCluster::lateFixedTick() {
	for (auto& node : nodes) {
		node->callTick(node->info(), TickFunctionList::late_fixed_tick);
	}
}

void NodeCluster::lateTick() {
	for (auto& node : nodes) {
		node->callTick(node->info(), TickFunctionList::late_tick);
	}
}

auto NodeCluster::hasEarlyTick() -> bool {
	for (auto& node : nodes) {
		if (node->hasTickFunction(TickFunctionList::early_tick)) {
			return true;
		}
	}
	return false;
}

auto NodeCluster::hasTick() -> bool {
	for (auto& node : nodes) {
		if (node->hasTickFunction(TickFunctionList::tick)) {
			return true;
		}
	}
	return false;
}

auto NodeCluster::hasPhysicsTick() -> bool {
	for (auto& node : nodes) {
		if (node->hasTickFunction(TickFunctionList::fixed_tick)) {
			return true;
		}
	}
	return false;
}

auto NodeCluster::hasPostPhysics() -> bool {
	for (auto& node : nodes) {
		if (node->hasTickFunction(TickFunctionList::late_fixed_tick)) {
			return true;
		}
	}
	return false;
}

auto NodeCluster::hasLateTick() -> bool {
	for (auto& node : nodes) {
		if (node->hasTickFunction(TickFunctionList::late_tick)) {
			return true;
		}
	}
	return false;
}
}

#pragma endregion NODE_CLUSTER

namespace _detail {

/**
 * @brief Appends every Lua interpreter an item needs while it runs `func`
 *
 * For each node: the interpreter of its own scripts (or its luaAffinity()), plus the interpreter of every
 * interaction partner, since the node may call into the partner's scripts. May contain duplicates.
 *
 * @param item         A node or a cluster
 * @param func         The phase
 * @param interactions Interaction pairs, or null
 * @param out          Receives interpreter indices
 */
static void interpretersOf(
    const std::variant<Box<Node>, NodeCluster>& item, TickFunctionList func, const Interactions* interactions,
    std::vector<usize>& out
) {
	auto add = [&](const Node& node) {
		if (const auto interpreter = node.scriptVm(func)) {
			out.push_back(*interpreter);
		}
		if (interactions == nullptr || interactions->empty()) {
			return;
		}
		const auto partners = interactions->find(node.box());
		if (partners == interactions->end()) {
			return;
		}
		for (const Box<Node>& partner : partners->second) {
			if (!partner.exists()) {
				continue;
			}
			if (const auto interpreter = partner->scriptVmAny()) {
				out.push_back(*interpreter);
			}
		}
	};

	if (const auto* node = std::get_if<Box<Node>>(&item)) {
		add(**node);
		return;
	}
	for (const auto& node : std::get<NodeCluster>(item).nodes) {
		add(*node);
	}
}

/// Union-find over interpreter indices, so items that transitively share an interpreter land in one job
class InterpreterSets {
public:
	/**
	 * @brief Returns the representative of an interpreter's set, compressing the path on the way
	 * @param interpreter An interpreter index; unknown ones start as their own set
	 * @return The set's representative
	 */
	auto find(usize interpreter) -> usize {
		usize root = interpreter;
		while (true) {
			const auto [it, inserted] = m_parent.try_emplace(root, root);
			if (it->second == root) {
				break;
			}
			root = it->second;
		}
		while (interpreter != root) {
			const usize next = m_parent[interpreter];
			m_parent[interpreter] = root;
			interpreter = next;
		}
		return root;
	}

	/**
	 * @brief Merges the sets of two interpreters
	 * @param first  One interpreter
	 * @param second The other
	 */
	void unite(usize first, usize second) { m_parent[find(first)] = find(second); }

private:
	std::unordered_map<usize, usize> m_parent;    ///< Parent link per interpreter; roots point at themselves
};

/**
 * @brief Checks whether an old plan still keeps every item with all the interpreters it needs
 *
 * Script placement changes often bump the generation without affecting a given wave. Checking is cheaper than
 * replanning, and keeping the plan avoids reshuffling which thread ticks what.
 *
 * @param wave         The wave
 * @param func         The phase
 * @param interactions Interaction pairs
 * @param jobs         The old plan
 * @return True when every item is covered once and each job lists every interpreter its items need
 */
static auto planMatches(
    const TickSchedule::Wave& wave, TickFunctionList func, const Interactions* interactions, const std::vector<WaveJob>& jobs
) -> bool {
	usize items = 0;
	std::vector<usize> found;
	for (const WaveJob& job : jobs) {
		for (const usize item : job.items) {
			if (item >= wave.size()) {
				return false;
			}
			found.clear();
			interpretersOf(wave[item], func, interactions, found);
			if (found.empty() != job.interpreters.empty()) {
				return false;
			}
			for (const usize interpreter : found) {
				if (std::ranges::find(job.interpreters, interpreter) == job.interpreters.end()) {
					return false;
				}
			}
		}
		items += job.items.size();
	}
	return items == wave.size();
}

auto planWave(const TickSchedule::Wave& wave, TickFunctionList func, const Interactions* interactions) -> std::vector<WaveJob> {
	// step 1
	// collect each item's interpreters and union them, so an item that needs interpreters 1 and 3 ties every
	// other user of 1 or 3 into the same set
	std::vector<std::vector<usize>> interpreters(wave.size());
	InterpreterSets sets;
	for (usize i = 0; i < wave.size(); ++i) {
		interpretersOf(wave[i], func, interactions, interpreters[i]);
		for (usize k = 1; k < interpreters[i].size(); ++k) {
			sets.unite(interpreters[i][0], interpreters[i][k]);
		}
	}

	// step 2
	// one job per set (its items run serially, so the set's interpreters are never shared across threads)
	// one job per Lua-free item
	std::vector<WaveJob> scripted;
	std::vector<WaveJob> plain;
	std::unordered_map<usize, usize> job_of_set;
	for (usize i = 0; i < wave.size(); ++i) {
		if (interpreters[i].empty()) {
			plain.push_back(WaveJob {.items = {i}, .interpreters = {}});
			continue;
		}
		const auto [it, inserted] = job_of_set.try_emplace(sets.find(interpreters[i][0]), scripted.size());
		if (inserted) {
			scripted.emplace_back();
		}
		WaveJob& job = scripted[it->second];
		job.items.push_back(i);
		for (const usize interpreter : interpreters[i]) {
			if (std::ranges::find(job.interpreters, interpreter) == job.interpreters.end()) {
				job.interpreters.push_back(interpreter);
			}
		}
	}

	// step 3
	// longest scripted jobs first (they bound the wave's length), plain jobs after
	// runJobs() relies on the scripted ones forming a prefix
	std::ranges::stable_sort(scripted, [](const WaveJob& lhs, const WaveJob& rhs) { return lhs.items.size() > rhs.items.size(); });

	std::vector<WaveJob> jobs = std::move(scripted);
	jobs.insert(jobs.end(), std::make_move_iterator(plain.begin()), std::make_move_iterator(plain.end()));
	return jobs;
}
}

auto TickScheduler::registerDependency(Node& from, Node& to) -> bool {
	if (&from == &to) {
		TOAST_WARN("World", "{} ({}) tried to register a dependency to itself", from.name(), from.uid());
		return false;
	}

	std::scoped_lock lock(graph_mutex);

	// don't store duplicates
	try {
		auto& edges = graph.connections[from];
		if (std::ranges::contains(edges, Box<Node>(to))) {
			return false;
		}

		edges.emplace_back(to);
		graph.inverse_connections[to].emplace_back(from);
		TOAST_TRACE("World", "Added dependency from {} to {}", from.name(), to.name());
		return true;
	} catch (...) {
		// only allocation can throw here
		TOAST_ERROR("World", "Out of memory while adding a dependency from {} to {}", from.name(), to.name());
		return false;
	}
}

auto TickScheduler::registerInteraction(Node& first, Node& second) -> bool {
	if (&first == &second) {
		return false;
	}

	std::scoped_lock lock(graph_mutex);
	const Box<Node> first_box(first);
	const Box<Node> second_box(second);
	auto& partners = interactions[first_box];
	if (std::ranges::contains(partners, second_box)) {
		return false;
	}
	partners.emplace_back(second_box);
	interactions[second_box].emplace_back(first_box);
	scripting::ScriptRuntime::bumpPlacementGeneration();
	TOAST_TRACE("World", "{} ({}) and {} ({}) interact", first.name(), first.uid(), second.name(), second.uid());
	return true;
}

auto TickScheduler::unregisterDependency(Node& from, Node& to) -> bool {
	std::scoped_lock lock(graph_mutex);
	const Box<Node> from_box(from);
	const Box<Node> to_box(to);
	const auto connections = graph.connections.find(from_box);
	if (connections == graph.connections.end() || std::erase(connections->second, to_box) == 0) {
		return false;
	}

	if (const auto inverse_connections = graph.inverse_connections.find(to_box);
	    inverse_connections != graph.inverse_connections.end()) {
		std::erase(inverse_connections->second, from_box);
	}
	return true;
}

auto TickScheduler::latestMutex() -> std::mutex& {
	static std::mutex mutex;
	return mutex;
}

auto TickScheduler::latestScheduler() -> const TickScheduler*& {
	static const TickScheduler* latest = nullptr;
	return latest;
}

TickScheduler::~TickScheduler() {
	const std::lock_guard lock(latestMutex());
	if (latestScheduler() == this) {
		latestScheduler() = nullptr;
	}
}

void TickScheduler::compute(const std::vector<Box<Node>>& all_nodes) {
	ZoneScoped;
	{
		const std::lock_guard lock(latestMutex());
		latestScheduler() = this;
	}
	TOAST_TRACE("World", "Computing dependency graph");
	std::scoped_lock lock(graph_mutex);

	// make sure every node has (possibly empty) adjacency entries so lookups below never miss
	for (const auto& node : all_nodes) {
		graph.connections[node];
		graph.inverse_connections[node];
	}

	auto subgraphs = subgraphSeparation(all_nodes);

	// We are gonna remove nodes that will not be able to get ticked because
	//		1) they don't have any tick functions
	//		2) they are not in an active state
	for (auto& g : subgraphs) {
		std::erase_if(g, [](const auto& n) { return not n->hasTickFunction(TickFunctionList::tick_mask); });

		std::erase_if(g, [](const auto& n) { return n->m_state != NodeState::root && n->m_state != NodeState::global; });
	}

	std::erase_if(subgraphs, [](const auto& g) { return g.empty(); });

	// the dropped nodes still carry ordering
	// if C waits for B and B for A, C waits for A even when B doesn't tick
	// So the rest of the pipeline works on edges between the kept nodes, with every path through dropped nodes
	// turned into a direct edge. The registered graph itself stays as it is
	std::unordered_set<Box<Node>> kept;
	for (const auto& g : subgraphs) {
		kept.insert(g.begin(), g.end());
	}
	const DependencyGraph edges = bridgeDroppedNodes(kept);

	// SCCs per component, then levels across all components, then the per-phase copies
	auto result = tarjanAlgorithm(subgraphs, edges);

	auto waves = assignWaves(result, edges);
	auto ts = optimizeWaves(waves);
	schedule = std::move(ts);
	m_plans.clear();
	TOAST_TRACE(
	    "World",
	    "Dependency graph: early={} tick={} physics={} late_fixed_tick={} late={} waves",
	    schedule.early_tick.size(),
	    schedule.tick.size(),
	    schedule.fixed_tick.size(),
	    schedule.late_fixed_tick.size(),
	    schedule.late_tick.size()
	);
}

void TickScheduler::tickItem(const TickSchedule::Wave::value_type& item, TickFunctionList func) {
	if (const auto* held = std::get_if<Box<Node>>(&item)) {
		Box<Node>& node = const_cast<Box<Node>&>(*held);    // NOLINT(cppcoreguidelines-pro-type-const-cast)
		node->callTick(node->info(), func);
		return;
	}

	for (const Box<Node>& held : std::get<NodeCluster>(item).nodes) {
		Box<Node>& node = const_cast<Box<Node>&>(held);    // NOLINT(cppcoreguidelines-pro-type-const-cast)
		node->callTick(node->info(), func);
	}
}

auto TickScheduler::planFor(const TickSchedule::Wave& wave, TickFunctionList func) const -> const std::vector<WaveJob>& {
	std::scoped_lock lock(graph_mutex);
	CachedPlan& plan = m_plans[&wave];
	// fast path
	// nothing moved between interpreters since the plan was last checked
	const uint64_t generation = scripting::ScriptRuntime::placementGeneration();
	if (plan.func == func && plan.generation == generation) {
		return plan.jobs;
	}
	// something moved somewhere
	// replan only if this wave's plan no longer fits
	if (plan.func != func || !planMatches(wave, func, &interactions, plan.jobs)) {
		plan.jobs = planWave(wave, func, &interactions);
		plan.func = func;
	}
	plan.generation = generation;
	return plan.jobs;
}

void TickScheduler::runWave(const TickSchedule::Wave& wave, const std::vector<WaveJob>& jobs, TickFunctionList func, int number) {
	ZoneScopedN("Wave");    // NOLINT
	ZoneNameF("Wave #%i: %zu items in %zu jobs", number, wave.size(), jobs.size());

	auto tick_item = [&wave, func](usize item) { tickItem(wave[item], func); };
	runJobs(jobs, wave.size(), tick_item);
}

void TickScheduler::runPhase(const std::vector<TickSchedule::Wave>& phase, TickFunctionList func, std::string_view name) const {
	ZoneScoped;    // NOLINT
	ZoneNameF("%s", name.data());

	int number = 0;
	for (const auto& wave : phase) {
		runWave(wave, planFor(wave, func), func, ++number);

		scripting::ScriptDispatch::deliver();
	}
}

namespace _detail {

/**
 * @brief Returns true when the `TOAST_SERIAL_LIFECYCLE` environment variable is set to something other than `0`
 *
 * A debugging switch: it forces runLifecycle() onto its one-node-at-a-time path. Read once and cached
 *
 * @return Whether serial lifecycles were requested
 */
static auto serialLifecycleRequested() -> bool {
	static const bool requested = [] {
#ifdef _WIN32
		char* value = nullptr;
		usize size = 0;
		const bool found = _dupenv_s(&value, &size, "TOAST_SERIAL_LIFECYCLE") == 0 && value != nullptr;
		const bool on = found && value[0] != '\0' && value[0] != '0';
		std::free(value);    // NOLINT(cppcoreguidelines-no-malloc,cppcoreguidelines-owning-memory)
		return on;
#else
		const char* value = std::getenv("TOAST_SERIAL_LIFECYCLE");
		return value != nullptr && value[0] != '\0' && value[0] != '0';
#endif
	}();
	return requested;
}
}

using namespace _detail;

void TickScheduler::runLifecycle(Node& root, TickFunctionList stage) const {
	ZoneScoped;
	ZoneNameF("lifecycle(%s) %s", tickFunctionName(stage).data(), root.name().data());

	const bool enabling = stage == TickFunctionList::on_enable;
	auto one_node_at_a_time = [&] {
		if (enabling) {
			root.propagateEnable();
		} else {
			root.propagateCallTick(root.info(), stage);
		}
	};

	// a worker thread cannot wait for the pool
	if (!scripting::LuaState::exists() || ThreadPool::workerCount() == 0 || ThreadPool::onWorkerThread() ||
	    scripting::LuaState::ownsAnyState() || serialLifecycleRequested()) {
		one_node_at_a_time();
		return;
	}

	// count scripted nodes and distinct interpreters
	// parallelism only pays off with enough scripts spread over at least two interpreters
	usize scripted = 0;
	std::vector<usize> interpreters;
	{
		const TreeReadLock lock(root);
		auto count = [&](this auto&& self, const Node& node) -> void {
			if (node.m_script_runtime && node.m_script_runtime->hasTick(stage)) {
				++scripted;
				if (const usize interpreter = node.m_script_runtime->stateIndex();
				    std::ranges::find(interpreters, interpreter) == interpreters.end()) {
					interpreters.push_back(interpreter);
				}
			}
			for (const Box<Node>& child : node.m_children) {
				if (child.exists()) {
					self(*child);
				}
			}
		};
		count(root);
	}
	if (std::cmp_less(scripted, scripting::scriptingParams().parallel_lifecycle) || interpreters.size() < 2) {
		one_node_at_a_time();
		return;
	}

	// one depth level
	// C++ functions serially (they may touch anything), then the level's scripts as one wave split by interpreter
	// parents finish both before any child starts, which keeps the parent-first guarantee
	auto run_level = [&](std::vector<Box<Node>>& level) {
		{
			ZoneNamedN(native_zone, "C++ functions", true);    // NOLINT
			for (Box<Node>& node : level) {
				if (node.exists()) {
					node->callTickNative(node->info(), stage);
				}
			}
		}

		TickSchedule::Wave wave;
		for (Box<Node>& node : level) {
			if (node.exists() && node->m_script_runtime && node->m_script_runtime->hasTick(stage)) {
				wave.emplace_back(node);
			}
		}
		if (wave.empty()) {
			return;
		}

		std::vector<WaveJob> jobs;
		{
			std::scoped_lock lock(graph_mutex);
			jobs = planWave(wave, stage, &interactions);
		}
		auto run_scripts = [&wave, stage](usize item) {
			Box<Node> node = std::get<Box<Node>>(wave[item]);
			if (!node.exists()) {      // an earlier script of the level destroyed it
				return;
			}
			ZoneScopedN("Scripts");    // NOLINT
			ZoneNameF("%s callScripts(%s)", node->name().data(), tickFunctionName(stage).data());
			node->callTickScripts(stage);
		};
		if (jobs.size() > 1) {
			runJobs(jobs, wave.size(), run_scripts, {.non_blocking = false, .label = "Lifecycle worker"});
		} else {
			for (usize item = 0; item < wave.size(); ++item) {
				run_scripts(item);
			}
		}

		scripting::ScriptDispatch::deliver();
	};

	// breadth-first over the tree
	// Children are snapshotted before the level runs, so children created by this level's init/begin aren't run twice
	// (they ran their own lifecycle on creation)
	// For on_enable, set the inherited flag on the way down and skip subtrees whose own flag is off, like propagateEnable() does
	std::vector<Box<Node>> level;
	if (!enabling || root.enabled()) {
		level.push_back(root.box());
	}
	for (int depth = 0; !level.empty(); ++depth) {
		ZoneScopedN("Level");    // NOLINT
		ZoneNameF("Level %i: %zu nodes", depth, level.size());

		std::vector<std::vector<Box<Node>>> below;
		below.reserve(level.size());
		for (Box<Node>& node : level) {
			below.push_back(node.exists() ? node->childrenSnapshot() : std::vector<Box<Node>> {});
		}

		run_level(level);

		std::vector<Box<Node>> next;
		for (auto& children : below) {
			for (Box<Node>& child : children) {
				if (!child.exists()) {
					continue;
				}
				if (enabling) {
					child->m_inherited_enabled = true;
					if (!child->enabled()) {
						continue;
					}
				}
				next.push_back(std::move(child));
			}
		}
		level = std::move(next);
	}
}

void TickScheduler::runPhaseSerial(
    const std::vector<TickSchedule::Wave>& phase, TickFunctionList func, std::string_view name
) const {
	ZoneScoped;    // NOLINT
	ZoneNameF("%s", name.data());

	for (const auto& wave : phase) {
		for (const auto& item : wave) {
			if (std::holds_alternative<Box<Node>>(item)) {
				auto node = std::get<Box<Node>>(item);
				node->callTick(node->info(), func);
				continue;
			}
			for (auto node : std::get<NodeCluster>(item).nodes) {
				node->callTick(node->info(), func);
			}
		}
	}
}

void TickScheduler::runFixedTick() const {
	if (timeParams().fixed_parallel) {
		runPhase(schedule.fixed_tick, TickFunctionList::fixed_tick, "fixed_tick");
	} else {
		runPhaseSerial(schedule.fixed_tick, TickFunctionList::fixed_tick, "fixed_tick");
	}
}

auto TickScheduler::subgraphSeparation(const std::vector<Box<Node>>& all_nodes) -> std::vector<std::vector<Box<Node>>> {
	ZoneScoped;

	using NodeGraph = std::vector<Box<Node>>;
	std::unordered_set<Box<Node>> visited;
	std::vector<NodeGraph> subgraphs;

	// plain BFS that follows edges both ways, so each component is a set of nodes connected by any dependency chain
	// Components never constrain each other, which lets assignWaves() level them independently
	for (const auto& start_node : all_nodes) {
		if (visited.contains(start_node)) {
			continue;
		}

		ZoneScoped;

		NodeGraph component;
		std::queue<Box<Node>> queue;

		queue.push(start_node);
		visited.insert(start_node);

		while (!queue.empty()) {
			ZoneScoped;

			auto current = queue.front();
			queue.pop();
			component.push_back(current);

			if (auto it = graph.connections.find(current); it != graph.connections.end()) {
				for (const auto& neighbor : it->second) {
					if (visited.contains(neighbor)) {
						continue;
					}
					visited.insert(neighbor);
					queue.push(neighbor);
				}
			}

			if (auto it = graph.inverse_connections.find(current); it != graph.inverse_connections.end()) {
				for (const auto& neighbor : it->second) {
					if (visited.contains(neighbor)) {
						continue;
					}
					visited.insert(neighbor);
					queue.push(neighbor);
				}
			}
		}

		NodeGraph subgraph;
		subgraph.reserve(component.size());
		subgraph.assign(std::make_move_iterator(component.begin()), std::make_move_iterator(component.end()));
		subgraphs.push_back(std::move(subgraph));
	}

	return subgraphs;
}

auto TickScheduler::bridgeDroppedNodes(const std::unordered_set<Box<Node>>& kept) const -> DependencyGraph {
	ZoneScoped;
	DependencyGraph out;
	std::vector<Box<Node>> pending;
	std::unordered_set<Box<Node>> seen;

	// for each kept node, walk forward along the registered edges
	// A kept node ends the walk and becomes a direct successor; a dropped node is walked through
	// `seen` is per start node, so a diamond of dropped nodes is crossed once and a cycle through dropped nodes ends
	// Each walk only enters dropped nodes, so in a scene where most nodes tick it stops after one step
	for (const Box<Node>& from : kept) {
		std::vector<Box<Node>>& successors = out.connections[from];
		out.inverse_connections[from];
		seen.clear();
		pending.clear();

		const auto push_successors = [&](const Box<Node>& node) {
			if (auto it = graph.connections.find(node); it != graph.connections.end()) {
				for (const Box<Node>& next : it->second) {
					if (seen.insert(next).second) {
						pending.push_back(next);
					}
				}
			}
		};

		push_successors(from);
		while (!pending.empty()) {
			Box<Node> node = std::move(pending.back());
			pending.pop_back();
			if (kept.contains(node)) {
				successors.push_back(std::move(node));
			} else {
				push_successors(node);
			}
		}
	}

	// unordered_map references survive rehashing, so `successors` above stayed valid
	// now mirror the edges
	for (const auto& [from, successors] : out.connections) {
		for (const Box<Node>& to : successors) {
			out.inverse_connections[to].push_back(from);
		}
	}
	return out;
}

auto TickScheduler::tarjanAlgorithm(const std::vector<std::vector<Box<Node>>>& input_subgraphs, const DependencyGraph& edges)
    -> std::vector<TickSchedule::Wave> {
	ZoneScoped;

	/// DFS state for one run of Tarjan's algorithm
	struct SearchContext {
		std::unordered_map<Box<Node>, int> index;        ///< Discovery order of each visited node
		std::unordered_map<Box<Node>, int> low_link;     ///< Smallest index reachable from the node's DFS subtree
		std::unordered_map<Box<Node>, bool> on_stack;    ///< Whether the node is on the SCC stack
		std::stack<Box<Node>> stack;                     ///< Nodes of SCCs not yet closed
		int counter = 0;                                 ///< Next discovery index
		std::vector<std::vector<Box<Node>>> sccs;        ///< Finished SCCs, in reverse topological order
	};

	// clang-format off
	std::vector<TickSchedule::Wave> processed_subgraphs;
	processed_subgraphs.reserve(input_subgraphs.size());
	for (const auto& subgraph_nodes : input_subgraphs) {
		TickSchedule::Wave wave;
		wave.reserve(subgraph_nodes.size());
		for (const auto& node : subgraph_nodes) {
			wave.emplace_back(node);
		}
		processed_subgraphs.emplace_back(std::move(wave));
	}
	// clang-format on

	std::vector<TickSchedule::Wave> result;

	for (const auto& current_subgraph : processed_subgraphs) {
		ZoneScoped;

		std::unordered_set<Box<Node>> nodes_in_subgraph;
		for (const auto& variant : current_subgraph) {
			nodes_in_subgraph.insert(std::get<Box<Node>>(variant));
		}

		SearchContext search_context;

		// strong_connect is a recursive DFS function that finds SCCs
		// Tarjan:
		// a node is the root of an SCC when no back edge from its DFS subtree reaches above it (low_link == index)
		// everything above it on the stack is that SCC
		// `edges` only joins kept nodes, and edges to other components are skipped
		// recursion depth is the longest dependency chain, which is fine for scene graphs but would overflow on a chain of tens of
		// thousands of nodes
		std::function<void(const Box<Node>&)> strong_connect = [&](const Box<Node>& current_node) {
			ZoneScopedN("strong_connect");    // NOLINT

			search_context.index[current_node] = search_context.low_link[current_node] = search_context.counter++;
			search_context.stack.push(current_node);
			search_context.on_stack[current_node] = true;

			if (auto it = edges.connections.find(current_node); it != edges.connections.end()) {
				for (const auto& neighbor_node : it->second) {
					if (!nodes_in_subgraph.contains(neighbor_node)) {
						continue;
					}

					if (!search_context.index.contains(neighbor_node)) {
						strong_connect(neighbor_node);
						search_context.low_link[current_node] =
						    std::min(search_context.low_link[current_node], search_context.low_link[neighbor_node]);
					} else if (search_context.on_stack[neighbor_node]) {
						search_context.low_link[current_node] =
						    std::min(search_context.low_link[current_node], search_context.index[neighbor_node]);
					}
				}
			}

			if (search_context.low_link[current_node] == search_context.index[current_node]) {
				std::vector<Box<Node>> scc;
				while (true) {
					auto popped_node = search_context.stack.top();
					search_context.stack.pop();
					search_context.on_stack[popped_node] = false;
					scc.push_back(popped_node);
					if (popped_node == current_node) {
						break;
					}
				}
				search_context.sccs.emplace_back(std::move(scc));
			}
		};

		for (const auto& variant : current_subgraph) {
			const auto& node = std::get<Box<Node>>(variant);
			if (!search_context.index.contains(node)) {
				strong_connect(node);
			}
		}

		TickSchedule::Wave sorted_wave;
		sorted_wave.reserve(search_context.sccs.size());

		for (auto& scc : search_context.sccs) {
			if (scc.size() == 1) {
				sorted_wave.emplace_back(scc[0]);
			} else {
				// cluster ticks as one unit to avoid races
				TOAST_TRACE("World", "Dependency cycle detected ({} nodes) -> grouping into NodeCluster", scc.size());
				sorted_wave.emplace_back(NodeCluster(scc));
			}
		}
		result.emplace_back(std::move(sorted_wave));
	}

	return result;
}

auto TickScheduler::assignWaves(const std::vector<TickSchedule::Wave>& subgraphs, const DependencyGraph& edges)
    -> std::vector<TickSchedule::Wave> {
	/// Where a node's schedule item sits in the Tarjan output
	struct ItemLocation {
		int subgraph_idx;    ///< Component index
		int item_idx;        ///< Item index inside the component
	};

	ZoneScoped;

	// map each node to its item, so a cluster member's edges count for the whole cluster
	std::unordered_map<Box<Node>, ItemLocation> node_to_location;

	for (int subgraph_idx = 0; std::cmp_less(subgraph_idx, subgraphs.size()); ++subgraph_idx) {
		for (int item_idx = 0; std::cmp_less(item_idx, subgraphs[subgraph_idx].size()); ++item_idx) {
			std::visit(
			    [&](const auto& item) {
				    using T = std::decay_t<decltype(item)>;
				    if constexpr (std::is_same_v<T, Box<Node>>) {
					    node_to_location[item] = {subgraph_idx, item_idx};
				    } else {
					    // NodeCluster
					    for (const auto& node : item.nodes) {
						    node_to_location[node] = {subgraph_idx, item_idx};
					    }
				    }
			    },
			    subgraphs[subgraph_idx][item_idx]
			);
		}
	}

	std::vector<std::vector<int>> item_wave_levels(subgraphs.size());
	for (int subgraph_idx = 0; std::cmp_less(subgraph_idx, subgraphs.size()); ++subgraph_idx) {
		item_wave_levels[subgraph_idx].assign(subgraphs[subgraph_idx].size(), 0);
	}

	for (int subgraph_idx = 0; std::cmp_less(subgraph_idx, subgraphs.size()); ++subgraph_idx) {
		ZoneScopedN("Calculate wave level");

		// tarjan sccs come out in reverse topological order
		// so walking backwards visits every predecessor before its successors, and one pass gives the longest-path
		// level: level = 1 + max(level of predecessors), sources at 0
		// edges inside a cluster are ignored
		for (int item_idx = (int)subgraphs[subgraph_idx].size() - 1; item_idx >= 0; --item_idx) {
			std::vector<Box<Node>> item_nodes;
			std::visit(
			    [&](const auto& item) {
				    using T = std::decay_t<decltype(item)>;
				    if constexpr (std::is_same_v<T, Box<Node>>) {
					    item_nodes.push_back(item);
				    } else {
					    item_nodes.insert(item_nodes.end(), item.nodes.begin(), item.nodes.end());
				    }
			    },
			    subgraphs[subgraph_idx][item_idx]
			);

			int max_predecessor_wave = -1;
			for (const auto& node : item_nodes) {
				auto it = edges.inverse_connections.find(node);
				if (it == edges.inverse_connections.end()) {
					continue;
				}

				for (const auto& predecessor : it->second) {
					auto loc_it = node_to_location.find(predecessor);
					if (loc_it == node_to_location.end()) {
						continue;
					}

					auto [pred_subgraph_idx, pred_item_idx] = loc_it->second;
					if (pred_subgraph_idx == subgraph_idx && pred_item_idx != item_idx) {
						max_predecessor_wave = std::max(max_predecessor_wave, item_wave_levels[pred_subgraph_idx][pred_item_idx]);
					}
				}
			}
			item_wave_levels[subgraph_idx][item_idx] = max_predecessor_wave + 1;
		}
	}

	// bucket by level across all components
	// wave N holds every item at level N, whatever component it came from
	int global_max_wave = 0;
	for (const auto& levels : item_wave_levels) {
		for (int level : levels) {
			global_max_wave = std::max(global_max_wave, level);
		}
	}

	std::vector<TickSchedule::Wave> buckets(global_max_wave + 1);

	for (int subgraph_idx = 0; std::cmp_less(subgraph_idx, subgraphs.size()); ++subgraph_idx) {
		for (int item_idx = 0; std::cmp_less(item_idx, subgraphs[subgraph_idx].size()); ++item_idx) {
			buckets[item_wave_levels[subgraph_idx][item_idx]].emplace_back(subgraphs[subgraph_idx][item_idx]);
		}
	}

	return buckets;
}

auto TickScheduler::optimizeWaves(const std::vector<TickSchedule::Wave>& waves) -> TickSchedule {
	TickSchedule result = {
	  .early_tick = waves,
	  .tick = waves,
	  .fixed_tick = waves,
	  .late_fixed_tick = waves,
	  .late_tick = waves,
	};

	ZoneScoped;

	// per phase
	// - drop items that don't run in it (a cluster stays if any member does)
	// - drop waves that end up empty so the phase has no idle barriers
	// - stamp each node's m_wave slot
	//
	// Dropping an empty wave is safe because the relative order of the remaining waves is kept
	auto filter_and_assign_wave =
	    [](std::vector<TickSchedule::Wave>& phase_waves, int wave_meta_index, auto&& has_function_checker) {
		    for (auto& wave : phase_waves) {
			    std::erase_if(wave, [&](std::variant<Box<Node>, NodeCluster>& item) {
				    if (std::holds_alternative<Box<Node>>(item)) {
					    auto node = std::get<Box<Node>>(item);
					    return !has_function_checker(node);
				    }

				    const auto& cluster = std::get<NodeCluster>(item);
				    return !std::ranges::any_of(cluster.nodes, [&](const auto& node) { return has_function_checker(node); });
			    });
		    }

		    std::erase_if(phase_waves, [](const auto& wave) { return wave.empty(); });

		    for (int wave_idx = 0; std::cmp_less(wave_idx, phase_waves.size()); ++wave_idx) {
			    for (auto& item : phase_waves[wave_idx]) {
				    std::visit(
				        [&](auto& value) {
					        using T = std::decay_t<decltype(value)>;
					        if constexpr (std::is_same_v<T, Box<Node>>) {
						        value->m_wave[wave_meta_index] = static_cast<u8>(wave_idx);
					        } else {
						        for (auto node : value.nodes) {
							        node->m_wave[wave_meta_index] = static_cast<u8>(wave_idx);
						        }
					        }
				        },
				        item
				    );
			    }
		    }
	    };

	filter_and_assign_wave(result.early_tick, 0, [](auto n) { return n->hasTickFunction(TickFunctionList::early_tick); });
	filter_and_assign_wave(result.tick, 1, [](auto n) { return n->hasTickFunction(TickFunctionList::tick); });
	filter_and_assign_wave(result.late_fixed_tick, 2, [](auto n) { return n->hasTickFunction(TickFunctionList::late_fixed_tick); });
	filter_and_assign_wave(result.late_tick, 3, [](auto n) { return n->hasTickFunction(TickFunctionList::late_tick); });
	filter_and_assign_wave(result.fixed_tick, 4, [](auto n) { return n->hasTickFunction(TickFunctionList::fixed_tick); });

	return result;
}

auto TickScheduler::graphviz() const -> std::string {
	const std::lock_guard lock(graph_mutex);
	auto escape = [](std::string_view value) {
		std::string result;
		result.reserve(value.size());
		for (char c : value) {
			if (c == '\\' || c == '"') {
				result.push_back('\\');
			}
			result.push_back(c);
		}
		return result;
	};

	auto stage_name = [](std::string_view value) {
		std::string result;
		result.reserve(value.size());
		for (char c : value) {
			result.push_back(c == ' ' ? '_' : c);
		}
		return result;
	};

	std::ostringstream out;
	out << "digraph DependencyGraph {\n";
	out << "  rankdir=LR;\n";
	out << "  node [shape=box];\n";

	// one cluster per phase, one sub-cluster per wave, gold sub-clusters for dependency cycles
	// Edges: for each scheduled node, BFS through the graph and draw an edge to the first scheduled node on every path, so nodes
	// that don't run in this phase are skipped over instead of breaking the chain
	auto emit_stage = [&](std::string_view stage_label, const auto& stage_schedule) {
		std::unordered_map<usize, std::string> node_ids;
		std::unordered_map<usize, std::string> node_labels;
		std::unordered_map<usize, Box<Node>> scheduled_nodes;

		auto register_node = [&](const Box<Node>& node) {
			auto key = node.rid();
			auto [id_it, inserted] = node_ids.try_emplace(key, stage_name(stage_label) + "_n" + std::to_string(node_ids.size()));
			if (inserted) {
				node_labels.emplace(key, std::string(node->name()));
				scheduled_nodes.emplace(key, node);
			}
			return id_it->second;
		};

		for (const auto& wave : stage_schedule) {
			for (const auto& item : wave) {
				std::visit(
				    [&](const auto& value) {
					    using T = std::decay_t<decltype(value)>;
					    if constexpr (std::is_same_v<T, Box<Node>>) {
						    register_node(value);
					    } else {
						    for (const auto& node : value.nodes) {
							    register_node(node);
						    }
					    }
				    },
				    item
				);
			}
		}

		out << "  subgraph cluster_" << stage_name(stage_label) << " {\n";
		out << "    label=\"" << escape(stage_label) << "\";\n";
		out << "    color=\"lightgrey\";\n";

		for (const auto& [rid, label] : node_labels) {
			out << "    " << node_ids.at(rid) << " [label=\"" << escape(label) << "\"];\n";
		}

		for (usize wave_index = 0; wave_index < stage_schedule.size(); ++wave_index) {
			const auto& wave = stage_schedule[wave_index];
			out << "    subgraph cluster_" << stage_name(stage_label) << "_wave_" << wave_index << " {\n";
			out << "      label=\"wave " << wave_index << "\";\n";
			out << "      rank=same;\n";

			usize scc_index = 0;
			for (const auto& item : wave) {
				std::visit(
				    [&](const auto& value) {
					    using T = std::decay_t<decltype(value)>;
					    if constexpr (std::is_same_v<T, Box<Node>>) {
						    out << "      " << node_ids.at(value.rid()) << ";\n";
					    } else {
						    auto current_scc_index = scc_index++;
						    out << "      subgraph cluster_" << stage_name(stage_label) << "_wave_" << wave_index << "_scc_"
						        << current_scc_index << " {\n";
						    out << "        label=\"SCC " << current_scc_index << "\";\n";
						    out << "        color=\"gold\";\n";
						    for (const auto& node : value.nodes) {
							    out << "        " << node_ids.at(node.rid()) << ";\n";
						    }
						    out << "      }\n";
					    }
				    },
				    item
				);
			}
			out << "    }\n";
		}

		for (const auto& [rid, node] : scheduled_nodes) {
			std::queue<Box<Node>> q;
			std::unordered_set<usize> visited;
			std::unordered_set<usize> connected;

			if (auto it = graph.connections.find(node); it != graph.connections.end()) {
				for (const auto& succ : it->second) {
					q.push(succ);
					visited.insert(succ.rid());
				}
			}

			while (!q.empty()) {
				Box<Node> curr = q.front();
				q.pop();

				auto curr_rid = curr.rid();
				if (scheduled_nodes.contains(curr_rid)) {
					if (connected.insert(curr_rid).second) {
						out << "    " << node_ids.at(rid) << " -> " << node_ids.at(curr_rid) << ";\n";
					}
				} else {
					if (auto it = graph.connections.find(curr); it != graph.connections.end()) {
						for (const auto& succ : it->second) {
							if (visited.insert(succ.rid()).second) {
								q.push(succ);
							}
						}
					}
				}
			}
		}

		out << "  }\n";
	};

	emit_stage("early_tick", schedule.early_tick);
	emit_stage("tick", schedule.tick);
	emit_stage("fixed_tick", schedule.fixed_tick);
	emit_stage("late_fixed_tick", schedule.late_fixed_tick);
	emit_stage("late_tick", schedule.late_tick);

	out << "}\n";
	return out.str();
}

auto TickScheduler::latestGraphviz() -> std::string {
	const std::lock_guard lock(latestMutex());
	return latestScheduler() ? latestScheduler()->graphviz() : std::string {};
}

}    // namespace toast
