/**
 * @file procedural_voxel.hpp
 * @author Xein
 * @date 26 Sep 2026
 * @brief Voxel shapes built from an ordered list of volumes
 *
 * A ProceduralVoxel rebuilds its shape from its children, top to bottom
 * Groups are walked depth first and disabled children are skipped
 *
 * Every piece draws into its own grid with its first script's editShape
 * The grid is cached so moving, rotating or reordering pieces never runs a script again
 */

#pragma once
#include "voxel_bucket.hpp"
#include "voxel_group.hpp"
#include "voxel_node.hpp"
#include "voxel_piece.hpp"
#include "voxel_volume.hpp"

#include <cstdint>
#include <functional>
#include <future>
#include <memory>
#include <optional>
#include <span>
#include <toast/voxel/stamp.hpp>
#include <toast/voxel/voxel_edit.hpp>
#include <unordered_map>
#include <vector>

namespace event {
struct ProceduralVoxelLayout;
}

namespace toast::procedural {
struct Request;
}

namespace toast {

/**
 * A voxel shape built from its FillVolume, CarveVolume, PaintVolume, VoxelMesh and VoxelGroup children
 * It still renders, collides and breaks like any VoxelNode
 */
class [[ToastNode, Color("Magenta")]] TOAST_API ProceduralVoxel : public VoxelNode {
public:
	struct PieceLayout {
		Box<Node> node;
		PieceKind kind = PieceKind::fill;
		voxel::LatticePlacement placement;
		voxel::EditBounds bounds;    ///< Where the grid lands, in shape voxels
		glm::vec4 average_color {0.0f};
	};

	/** Every piece the last rebuild used in order */
	[[nodiscard]]
	auto layout() const noexcept -> const std::vector<PieceLayout>& {
		return m_layout;
	}

	/** Rebuilds the shape from its pieces now */
	[[Reflect, Button("Rebuild")]]
	void rebuild();

	/** Bakes the shape to a folder with a .tnode prefab and a .tvox model for every volume */
	[[Reflect, Button("Bake"), EditorAction("voxel_editor.bake")]]
	void bakeVoxel() { }

	/** Tells the VoxelEditor where every piece is, it is also sent after every editor rebuild */
	void sendLayout();

	/**
	 * The piece whose colour shows at a voxel of the shape
	 * @returns nothing when no piece draws there
	 * @note In game the pieces redraw their grid the first time this reads them
	 */
	[[nodiscard, Reflect]]
	auto getPieceAt(glm::vec3 pos) -> Box<Node>;

	/** @returns how many pieces the last rebuild used */
	[[nodiscard, Reflect]]
	auto getPieceCount() const noexcept -> int {
		return static_cast<int>(m_layout.size());
	}

	/**
	 * The piece a ray in shape voxels clicks on
	 * @returns null when it hits nothing
	 */
	[[nodiscard]]
	auto pickPiece(glm::vec3 origin, glm::vec3 direction) -> VoxelPiece*;

	/** The piece that draws the voxel at shape voxel, null when none does */
	[[nodiscard]]
	auto pieceAt(glm::ivec3 voxel) -> VoxelPiece*;

	/**
	 * Keeps the piece grids after a build even in game
	 * @note Off by default since in game the shape is built once and destruction owns it after that
	 */
	void keepGrids(bool keep) noexcept { m_keep_grids = keep; }

	struct Composed {
		voxel::Volume volume;
		glm::ivec3 origin {0};    ///< Shape voxel of the volume's first voxel
	};

	[[nodiscard]]
	static auto partKeyOf(const Node& node) noexcept -> uint64_t {
		const uint64_t uid = node.uid().data();
		return uid != 0 ? uid : (uint64_t {1} << 63) | node.rid();
	}

	struct BakedPart {
		uint64_t key = 0;
		uint64_t lead = 0;
		glm::ivec3 origin {0};
		std::unique_ptr<voxel::Volume> volume;
	};

	[[nodiscard]]
	auto bakeParts() -> std::vector<BakedPart>;

	[[nodiscard]]
	auto usesParts() const noexcept -> bool override {
		return true;
	}

	/**
	 * Builds only these pieces, in shape order, into a fresh volume
	 * @note Collapse bakes it into a model, the shape itself is untouched
	 */
	[[nodiscard]]
	auto composePieces(std::span<VoxelPiece* const> only) -> std::optional<Composed>;

	[[nodiscard]]
	auto composeAll() -> std::optional<Composed>;

protected:
	void buildShape() override;
	auto shapeKey() -> uint64_t override;
	auto buildsAsync() -> bool override;
	void tickAsyncBuild() override;

	/** Piece outlines and the Split and Slice preview for the VoxelEditor */
	void drawDebug() override;

	void end();
	void destroy();

private:
	struct Collected {
		VoxelPiece* piece = nullptr;
		glm::mat4 to_root {1.0f};
		uint64_t group_key = 0;
	};

	/** Everything needed to write one piece */
	struct Landing {
		VoxelPiece* piece = nullptr;    ///< Main thread only
		VoxelPiece::GridRef grid;
		voxel::LatticePlacement placement;
		voxel::PaletteRemapTable remap {};
		PieceKind kind = PieceKind::fill;
		voxel::WriteMode mode = voxel::WriteMode::replace;
		uint8_t match_id = 0;
		uint64_t key = 0;
	};

	struct ComposeInput;
	struct ComposeOutput;

	void collect(Node& node, const glm::mat4& to_root, std::vector<Collected>& out, uint64_t group_key = 0);

	struct BucketFill {
		VoxelBucket* bucket = nullptr;
		glm::ivec3 seed {0};
	};

	/** Every enabled bucket in hierarchy order, groups included */
	void collectBuckets(Node& node, const glm::mat4& to_root, std::vector<BucketFill>& out);

	/**
	 * Works out where every piece lands
	 * @param wait draws and waits for grids that are ood
	 */
	[[nodiscard]]
	auto land(const std::vector<Collected>& pieces, bool wait) -> std::vector<Landing>;

	/** Writes one piece into target whose first voxel is the shape voxel origin */
	static auto apply(voxel::Volume& target, const Landing& landing, glm::ivec3 origin) -> voxel::EditResult;

	[[nodiscard]]
	auto keyOf(const std::vector<Collected>& pieces) -> uint64_t;

	/** editor layoput */
	[[nodiscard]]
	auto layoutOf(const std::vector<Landing>& landings) -> std::vector<PieceLayout>;

	/** Start building the piece async */
	void launchCompose(const std::vector<Collected>& pieces);

	void refreshOutlineGhosts();

	uint32_t m_ghost_generation = 0;

	/** Copies the volumes of a finished compose into the parts */
	void applyComposed(ComposeOutput& output);

	[[nodiscard]]
	auto makeComposeInput(const std::vector<Collected>& pieces, bool wait) -> std::shared_ptr<ComposeInput>;

	static void finishComposeInput(ComposeInput& input);

	[[nodiscard]]
	auto averageColor(const Landing& landing) -> glm::vec3;

	[[nodiscard]]
	auto remapFor(const VoxelPiece& piece) -> voxel::PaletteRemapTable;

	[[nodiscard]]
	auto toolPiece() -> VoxelPiece*;

	std::vector<PieceLayout> m_layout;
	std::vector<PieceLayout> m_pending_layout;
	bool m_keep_grids = false;

	std::future<std::shared_ptr<ComposeOutput>> m_compose_job;
	std::shared_ptr<ComposeOutput> m_last_compose;
	bool m_compose_wanted = false;
	bool m_pending_projections = false;

	std::shared_ptr<const procedural::Request> m_composed;
	uint32_t m_composed_parts_revision = 0;
	bool m_compose_full = false;

	struct CachedRemap {
		voxel::PaletteRemapTable table {};
		uint64_t target_uid = 0;
		uint32_t source_revision = 0;
		uint32_t target_revision = 0;
	};

	std::unordered_map<uint64_t, CachedRemap> m_remaps;
};

/** @returns true when node sits in a ProceduralVoxel, through any groups */
[[nodiscard]]
TOAST_API auto insideProceduralVoxel(Node& node) -> bool;

/** The ProceduralVoxel node is built into, through any groups, null when there is none */
[[nodiscard]]
TOAST_API auto owningProceduralVoxel(Node& node) -> ProceduralVoxel*;

// Placing pieces, everything in shape voxels

/** The transform from node's parent to its ProceduralVoxel, in metres */
[[nodiscard]]
TOAST_API auto parentToShape(Node& node) -> glm::mat4;

/** Where the piece grid lands on the shape, snapped to the lattice */
[[nodiscard]]
TOAST_API auto piecePlacement(VoxelPiece& piece) -> voxel::LatticePlacement;

/** The box the piece covers on the shape, its size and not the brick rounded grid */
[[nodiscard]]
TOAST_API auto pieceBounds(VoxelPiece& piece) -> voxel::EditBounds;

/**
 * Moves and resizes piece so it covers min..max with orientation
 * @note A VoxelMesh cannot resize so it keeps its size with its corner at min
 */
TOAST_API void placePiece(VoxelPiece& piece, const voxel::LatticeOrientation& orientation, glm::ivec3 min, glm::ivec3 max);

// Baking

struct BakeTarget {
	std::function<Box<Node>(Box<Node> into, std::string_view name)> add_group;
	std::function<void(Box<Node> into, const glm::mat4& into_to_shape, std::string_view name, uint64_t key)> add_model;
	/// Puts node under into, or a copy of it, and returns the one that is there now
	std::function<Box<Node>(Box<Node> node, Box<Node> into)> move;
};

/**
 * Rebuilds the tree of a shape out of what it bakes to, groups stay groups and every fill piece becomes a model
 * @note Nodes that are not voxel pieces are moved over as they are and keep their place
 */
TOAST_API void mirrorBaked(
    Node& source, const Box<Node>& into, const BakeTarget& target, const glm::mat4& source_to_shape = glm::mat4(1.0f),
    const glm::mat4& into_to_shape = glm::mat4(1.0f), bool merged = false
);

/** A clip plane from piece voxels to shape voxels */
[[nodiscard]]
TOAST_API auto planeToShape(glm::vec4 plane, const voxel::LatticePlacement& placement) noexcept -> glm::vec4;

/** A clip plane from shape voxels to piece voxels */
[[nodiscard]]
TOAST_API auto planeToPiece(glm::vec4 plane, const voxel::LatticePlacement& placement) noexcept -> glm::vec4;

}
