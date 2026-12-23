/**
 * @file tick_scheduler.hpp
 * @author Xein
 * @date 06 Jul 2026
 * @brief TickScheduler, which turns node dependencies into waves of nodes that can tick in parallel
 * @ingroup api_ticking
 */

#pragma once
#include "box.hpp"
#include "node.hpp"
#include "wave_executor.hpp"

#include <mutex>
#include <unordered_map>
#include <unordered_set>
#include <variant>
#include <vector>

namespace toast {

namespace _detail {
/**
 * @brief Nodes caught in a dependency cycle, ticked one after another as a single schedule item
 *
 * If A depends on B and B on A, there's no order that satisfies both, so the scheduler keeps them on one thread in
 * the order Tarjan's algorithm found them. That order is stable between recomputes but otherwise arbitrary.
 */
struct NodeCluster {
	/**
	 * @brief Takes the nodes of one strongly connected component
	 * @param nodes The component; moved from
	 */
	explicit NodeCluster(std::vector<Box<Node>>& nodes) : nodes(std::move(nodes)) { }

	std::vector<Box<Node>> nodes;    ///< Members, in tick order

	void earlyTick();                ///< Runs early_tick on every member in order
	void tick();                     ///< Runs tick on every member in order
	void fixedTick();                ///< Runs fixed_tick on every member in order
	void lateFixedTick();            ///< Runs late_fixed_tick on every member in order
	void lateTick();                 ///< Runs late_tick on every member in order

	/**
	 * @brief Returns true if any member has an early_tick
	 * @return Whether the cluster runs in that phase
	 */
	auto hasEarlyTick() -> bool;
	/**
	 * @brief Returns true if any member has a tick
	 * @return Whether the cluster runs in that phase
	 */
	auto hasTick() -> bool;
	/**
	 * @brief Returns true if any member has a fixed_tick
	 * @return Whether the cluster runs in that phase
	 */
	auto hasPhysicsTick() -> bool;
	/**
	 * @brief Returns true if any member has a late_fixed_tick
	 * @return Whether the cluster runs in that phase
	 */
	auto hasPostPhysics() -> bool;
	/**
	 * @brief Returns true if any member has a late_tick
	 * @return Whether the cluster runs in that phase
	 */
	auto hasLateTick() -> bool;
};

/**
 * @brief The computed schedule: for each phase, an ordered list of waves
 *
 * Waves run one after another. Items inside a wave don't depend on each other and may run on different threads.
 * Each phase only lists nodes that define that phase's function, so phase lists can have different wave counts.
 */
struct TickSchedule {
	/// One wave: single nodes and cycle clusters that can run concurrently
	using Wave = std::vector<std::variant<Box<Node>, NodeCluster>>;
	std::vector<Wave> early_tick;         ///< Waves for `earlyTick()`
	std::vector<Wave> tick;               ///< Waves for `tick()`
	std::vector<Wave> fixed_tick;         ///< Waves for `fixedTick()`
	std::vector<Wave> late_fixed_tick;    ///< Waves for `lateFixedTick()`
	std::vector<Wave> late_tick;          ///< Waves for `lateTick()`
};

/// Symmetric adjacency of Node::interactsWith() pairs
using Interactions = std::unordered_map<Box<Node>, std::vector<Box<Node>>>;

/**
 * @brief Splits a wave into jobs so that no Lua interpreter is used by two jobs
 *
 * Every item is mapped to the interpreters it needs (its own scripts for `func`, its luaAffinity(), and every
 * interaction partner's interpreter). Items that share an interpreter, directly or through a chain, are merged with
 * a union-find into one job, which the executor runs serially. Items with no Lua become one job each. Scripted jobs
 * come first, largest first, then the plain ones.
 *
 * @param wave         The wave
 * @param func         The phase being run
 * @param interactions Interaction pairs, or null
 * @return Jobs whose item indices cover the wave exactly once
 */
TOAST_API auto planWave(const TickSchedule::Wave& wave, TickFunctionList func, const Interactions* interactions = nullptr)
    -> std::vector<WaveJob>;
}

/**
 * @brief Builds the wave schedule from node dependencies and runs it on the thread pool
 *
 * Nodes declare ordering with Node::addDependsOn() (and implicitly through Node::parent() and Node3D's transform
 * parent). compute() turns the whole graph into waves:
 *
 * 1. Split the nodes into weakly connected components (independent groups).
 * 2. Drop nodes that have no tick function or aren't in the scene or global trees. Their edges are bridged: if C
 *    waits for B and B for A, C still waits for A when B is dropped (see bridgeDroppedNodes()).
 * 3. Run Tarjan's algorithm on each component; cycles become NodeCluster items.
 * 4. Give every item a level: one more than the highest level among its predecessors. Items with the same level
 *    across all components form a wave.
 * 5. Copy the waves per phase, keep only items that define that phase's function, drop empty waves.
 *
 * At run time each wave is split into jobs by planWave() (cached per wave and invalidated when scripts move between
 * interpreters) and handed to runJobs(). The calling thread joins in, and the call returns when the wave is done.
 *
 * @see @ref manual_ticking
 */
class TOAST_API TickScheduler {
public:
	/// Dependency edges in both directions, an edge from A to B means B ticks after A
	struct DependencyGraph {
		std::unordered_map<Box<Node>, std::vector<Box<Node>>> connections;            ///< Node to the nodes that wait for it
		std::unordered_map<Box<Node>, std::vector<Box<Node>>> inverse_connections;    ///< Node to the nodes it waits for
	};

	// clang-format off
	/**
	 * @brief Adds an edge so `to` ticks after `from`, duplicates and self-edges are ignored
	 * @param from Runs first
	 * @param to   Runs after
	 * @return True when a new edge was added
	 * @threadsafe
	 */
	auto registerDependency(Node& from, Node& to) -> bool;
	/**
	 * @brief Removes an edge added by registerDependency()
	 * @param from Ran first
	 * @param to   Ran after
	 * @return True when the edge existed
	 * @threadsafe
	 */
	auto unregisterDependency(Node& from, Node& to) -> bool;
	// clang-format on

	/**
	 * @brief Records that two nodes touch each other's Lua, both ways
	 *
	 * Bumps the script placement generation, so cached wave plans are rechecked on the next frame
	 *
	 * @param first  One node
	 * @param second The other
	 * @return True when the pair is new
	 * @threadsafe
	 */
	auto registerInteraction(Node& first, Node& second) -> bool;

	/**
	 * @brief Rebuilds the schedule from scratch, see the class description for the steps
	 *
	 * Cost is linear in nodes plus edges, with hash map overhead per node; the World calls it on every structural
	 * change (root swap, attach, cache, destroy), not per frame.
	 *
	 * @param all_nodes Every node the owner has; nodes that don't qualify are filtered out here
	 */
	void compute(const std::vector<Box<Node>>& all_nodes);

	/**
	 * @brief Runs a lifecycle stage (`init`, `begin`, `onEnable`, ...) over a subtree, parents before children
	 *
	 * Small trees and calls from worker or interpreter-owning threads go node by node. When at least
	 * `scripting.parallel.min_lifecycle_scripts` (default 16) nodes have scripts for the stage and they span two or
	 * more interpreters, it goes level by level instead: the C++ functions of a level run serially on this thread,
	 * then the level's scripts run in parallel, grouped by interpreter. Set the `TOAST_SERIAL_LIFECYCLE` environment
	 * variable to force the serial path while debugging.
	 *
	 * @param root  The subtree root
	 * @param stage The stage; `on_enable` skips disabled subtrees
	 */
	void runLifecycle(Node& root, TickFunctionList stage) const;

	/**
	 * @brief Runs one fixed step's `fixed_tick` phase
	 *
	 * In waves like every other phase, or serially on this thread when the `time.fixed.parallel` setting is off.
	 */
	void runFixedTick() const;

	/**
	 * @brief Runs a phase on this thread, wave by wave, item by item; used for fixed_tick when `time.fixed.parallel` is off
	 * @param phase The waves
	 * @param func  The stage to call
	 * @param name  Profiler zone name
	 */
	void runPhaseSerial(const std::vector<_detail::TickSchedule::Wave>& phase, TickFunctionList func, std::string_view name) const;

	/**
	 * @brief Runs a phase wave by wave on the thread pool, delivering queued script dispatches after each wave
	 * @param phase The waves
	 * @param func  The stage to call
	 * @param name  Profiler zone name
	 * @mainthread
	 */
	void runPhase(const std::vector<_detail::TickSchedule::Wave>& phase, TickFunctionList func, std::string_view name) const;

	/**
	 * @brief Returns the schedule as a Graphviz `dot` graph, one cluster per phase and wave
	 *
	 * Edges are drawn between scheduled nodes, following paths through nodes that aren't scheduled in that phase.
	 *
	 * @return The dot source
	 * @threadsafe
	 */
	[[nodiscard]]
	auto graphviz() const -> std::string;

	/**
	 * @brief graphviz() of the scheduler that ran compute() most recently and still exists
	 *
	 * World::graphviz() falls back to this when there's no World, which is the case in editor Play.
	 *
	 * @return The dot source, or an empty string when no scheduler has computed a schedule
	 * @threadsafe
	 */
	[[nodiscard]]
	static auto latestGraphviz() -> std::string;

	TickScheduler() = default;
	/// Stops latestGraphviz() from pointing at this scheduler
	~TickScheduler();
	TickScheduler(const TickScheduler&) = delete;
	auto operator=(const TickScheduler&) -> TickScheduler& = delete;

	/// Guards graph, interactions and the plan cache, also taken by the World when it scrubs destroyed nodes
	mutable std::mutex graph_mutex;
	/// Every dependency edge ever registered and not yet removed or scrubbed
	DependencyGraph graph;
	/// The current schedule, rebuilt by compute()
	_detail::TickSchedule schedule;
	/// Interaction pairs, used by planWave()
	_detail::Interactions interactions;

private:
	/**
	 * @brief Guards latestScheduler()
	 * @return The process-wide mutex
	 */
	static auto latestMutex() -> std::mutex&;

	/**
	 * @brief The scheduler that ran compute() last, cleared by its destructor
	 * @return Reference to the stored pointer, null when none
	 */
	static auto latestScheduler() -> const TickScheduler*&;

	/**
	 * @brief Runs one stage on one schedule item: a node, or each node of a cluster in order
	 * @param item The item
	 * @param func The stage
	 */
	static void tickItem(const _detail::TickSchedule::Wave::value_type& item, TickFunctionList func);

	/**
	 * @brief Runs one wave through runJobs() and waits for it
	 * @param wave   The wave
	 * @param jobs   Its plan
	 * @param func   The stage
	 * @param number 1-based wave number, for the profiler
	 */
	static void runWave(
	    const _detail::TickSchedule::Wave& wave, const std::vector<_detail::WaveJob>& jobs, TickFunctionList func, int number
	);

	/// A wave plan and what it was computed fo
	struct CachedPlan {
		TickFunctionList func = TickFunctionList::none;    ///< Phase the plan is for
		std::vector<_detail::WaveJob> jobs;                ///< The plan
		uint64_t generation = 0;                           ///< Script placement generation when it was last checked
	};

	/**
	 * @brief Returns the plan for a wave, replanning only when script placement changed in a way that breaks it
	 * @param wave The wave, identified by address
	 * @param func The phase
	 * @return The cached plan, valid until the next compute()
	 */
	auto planFor(const _detail::TickSchedule::Wave& wave, TickFunctionList func) const -> const std::vector<_detail::WaveJob>&;

	/// Plans keyed by wave address, cleared by compute(), since the waves are rebuilt
	mutable std::unordered_map<const _detail::TickSchedule::Wave*, CachedPlan> m_plans;

	/**
	 * @brief Splits the nodes into weakly connected components with a BFS over both edge directions
	 * @param all_nodes The nodes
	 * @return One node list per component
	 */
	auto subgraphSeparation(const std::vector<Box<Node>>& all_nodes) -> std::vector<std::vector<Box<Node>>>;

	/**
	 * @brief Builds the edges between the nodes that stay in the schedule
	 *
	 * Every path in `graph` from one kept node to another that only passes through dropped nodes becomes a direct
	 * edge, so a node with no tick function still carries the ordering of the nodes around it.
	 *
	 * @param kept The nodes left after compute() dropped non-ticking and inactive ones
	 * @return Edges between kept nodes only, in both directions; call with graph_mutex held
	 */
	[[nodiscard]]
	auto bridgeDroppedNodes(const std::unordered_set<Box<Node>>& kept) const -> DependencyGraph;

	/**
	 * @brief Finds strongly connected components in each subgraph
	 * @param input_subgraphs The components from subgraphSeparation(), already filtered
	 * @param edges The edges from bridgeDroppedNodes()
	 * @return Per subgraph, its SCCs in reverse topological order; multi-node SCCs become NodeCluster items
	 */
	auto tarjanAlgorithm(const std::vector<std::vector<Box<Node>>>& input_subgraphs, const DependencyGraph& edges)
	    -> std::vector<_detail::TickSchedule::Wave>;

	/**
	 * @brief Levels every item by its longest chain of predecessors and buckets items by level
	 * @param subgraphs Output of tarjanAlgorithm()
	 * @param edges The edges from bridgeDroppedNodes()
	 * @return The waves, shared by all phases
	 */
	auto assignWaves(const std::vector<_detail::TickSchedule::Wave>& subgraphs, const DependencyGraph& edges)
	    -> std::vector<_detail::TickSchedule::Wave>;

	/**
	 * @brief Copies the waves into each phase, keeping only items that run in it, and records each node's wave index
	 * @param waves Output of assignWaves()
	 * @return The schedule
	 */
	auto optimizeWaves(const std::vector<_detail::TickSchedule::Wave>& waves) -> _detail::TickSchedule;
};

}
