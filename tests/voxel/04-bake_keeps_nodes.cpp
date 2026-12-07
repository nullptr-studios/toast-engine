#include "asset_db_fixture.hpp"
#include "prefab_instancing/prefab_test_helpers.hpp"
#include "scripting/scripting_test_helpers.hpp"
#include "test_registry.hpp"
#include "toast/scripting/script_runtime.hpp"
#include "toast/voxel/nodes/procedural_voxel.hpp"

#include <any>
#include <cassert>
#include <filesystem>
#include <fstream>
#include <memory>
#include <sstream>
#include <string>
#include <toast/assets/assets.hpp>
#include <vector>

using namespace toast;
using namespace toast::tests;
using namespace toast::tests::scripting_tests;
using assets::Prefab;
using WorldTestAccess = toast::_detail::WorldTestAccess;

namespace {

void writeFile(const std::filesystem::path& path, std::string_view contents) {
	std::ofstream out(path, std::ios::binary | std::ios::trunc);
	assert(out.is_open());
	out.write(contents.data(), static_cast<std::streamsize>(contents.size()));
}

auto childNamed(const Box<Node>& node, std::string_view name) -> Box<Node> {
	for (const Box<Node>& child : WorldTestAccess::childrenOf(*node)) {
		if (child->name() == name) {
			return child;
		}
	}
	return {};
}

auto at(const Box<Node>& node, glm::vec3 wanted) -> bool {
	const auto* spatial = reflect_cast<Node3D>(&const_cast<Node&>(*node));
	return spatial != nullptr && glm::distance(spatial->position, wanted) < 1e-4f;
}

void enableTree(Node& node) {
	WorldTestAccess::markEnabled(node);
	for (const Box<Node>& child : WorldTestAccess::childrenOf(node)) {
		enableTree(const_cast<Node&>(*child));
	}
}

// A level that instances a floor which holds instances of a scripted light, the light next to a piece and under one
auto levelFile() -> assets::Handle<Prefab> {
	namespace fs = std::filesystem;
	const fs::path tmp = fs::temp_directory_path() / "toast_bake_keeps_nodes_test";
	const fs::path assets_dir = tmp / "assets";
	const fs::path cache_dir = tmp / "cache";
	std::error_code ec;
	fs::remove_all(tmp, ec);
	fs::create_directories(assets_dir);
	fs::create_directories(cache_dir);

	writeFile(assets_dir / "light.lua", "local M = {}\nM.tiles_x = 2\nM.gap = 1\nreturn M\n");
	writeFile(
	    assets_dir / "light.node",
	    "~format @int = 6\n\n[Light type=toast::VoxelNode]\nm_uid @uid = LightRoot00\nm_scripts @array_uid = LightScrp00\n"
	);
	writeFile(
	    assets_dir / "floor.node",
	    "~format @int = 6\n\n[Floor type=toast::ProceduralVoxel]\nm_uid @uid = FloorRoot00\n"
	    "\n[Ceiling type=toast::VoxelGroup]\nm_uid @uid = CeilGroup00\nm_parent @uid = FloorRoot00\nposition @vec3 = 10 0 0\n"
	    "\n[Cut type=toast::CarveVolume]\nm_uid @uid = CutPiece000\nm_parent @uid = CeilGroup00\nposition @vec3 = 4 0 0\n"
	    "\n[Panes type=toast::VoxelNode]\nm_uid @uid = PanesInst00\nm_parent @uid = CeilGroup00\nm_source_prefab @uid = LightPfab00\n"
	    "position @vec3 = 4 -26 3.1\n~lua 0:tiles_x = 8\n~lua 0:gap = 0\n"
	    "\n[Fill type=toast::FillVolume]\nm_uid @uid = FillPiece00\nm_parent @uid = CeilGroup00\nposition @vec3 = 1 2 3\n"
	    "rotation @quat = 0 0 0.70710677 0.70710677\n"
	    "\n[Under type=toast::VoxelNode]\nm_uid @uid = UnderInst00\nm_parent @uid = FillPiece00\nm_source_prefab @uid = LightPfab00\n"
	    "position @vec3 = 5 0 0\n~lua 0:tiles_x = 3\n"
	);
	writeFile(
	    assets_dir / "level.node",
	    "~format @int = 6\n\n[Level type=toast::Node3D]\nm_uid @uid = LevelRoot00\n"
	    "\n[Floor type=toast::ProceduralVoxel]\nm_uid @uid = FloorInst00\nm_parent @uid = LevelRoot00\n"
	    "m_source_prefab @uid = FloorPfab00\n"
	);
	test_support::writeAssetDb(
	    cache_dir / "assets.db",
	    {{"LevelNode00", "node", "assets", "level.node"},
	     {"FloorPfab00", "node", "assets", "floor.node"},
	     {"LightPfab00", "node", "assets", "light.node"},
	     {"LightScrp00", "script", "assets", "light.lua"}}
	);
	WorldTestAccess::initAssetManager(assets_dir.string(), cache_dir.string());

	const auto file = assets::load<Prefab>(UID(uidOf("LevelNode00")));
	assert(file.hasValue());
	return file;
}

void checkLight(Box<Node> light, int tiles_x, int gap) {
	assert(light.exists());
	assert(light->isInstanceRoot());
	assert(light->sourcePrefab().uid().data() == uidOf("LightPfab00"));
	assert(light->scriptRuntime() != nullptr);
	assert(std::any_cast<int>(light->scriptRuntime()->getVar("tiles_x")) == tiles_x);
	assert(std::any_cast<int>(light->scriptRuntime()->getVar("gap")) == gap);
}

}

// Baking a shape has to carry the scripted nodes inside it into the baked prefab, with their script values and their place
TOAST_TEST_NAMED("voxel", "voxel/04-bake_keeps_nodes", test_voxel_04_bake_keeps_nodes) {
	luaState();
	const auto file = levelFile();
	std::unique_ptr<Prefab> saved;    // outlives the nodes the world makes out of it
	auto world = WorldTestAccess::createWorld();
	INodeOwner::InstantiateContext ctx;
	ctx.resolver = [](UID id) { return assets::load<Prefab>(id); };
	Box<Node> level = WorldTestAccess::instantiate(*world, file, ctx);
	assert(level.exists());
	enableTree(*level);

	Box<Node> floor = childNamed(level, "Floor");
	assert(floor.exists());

	const auto make = [&](std::string_view name, const char* uid) {
		Box<Node> node = WorldTestAccess::createTypedNode(*world, "toast::Node3D", name);
		const bool named = WorldTestAccess::changeField(*node, "m_uid", std::any {UID(uidOf(uid))});
		assert(named);
		return node;
	};
	Box<Node> baked = make("Floor", "BakedRoot00");

	int models = 0;
	mirrorBaked(
	    *floor,
	    baked,
	    {
	      .add_group =
	          [&](Box<Node> into, std::string_view name) {
		          Box<Node> made = make(name, "BakedGrp000");
		          WorldTestAccess::attachChild(*into, *made);
		          return made;
	          },
	      .add_model = [&](Box<Node>, const glm::mat4&, std::string_view, uint64_t) { ++models; },
	      .move =
	          [](Box<Node> node, Box<Node> into) {
		          // moveToChild() only takes nodes that already began
		          std::erase(const_cast<std::vector<Box<Node>>&>(WorldTestAccess::childrenOf(*node->parent())), node);
		          WorldTestAccess::attachChild(*into, *node);
		          return node;
	          },
	    }
	);
	assert(models == 1);    // only Fill, a carve bakes to nothing

	// What the bake writes to disk, read back
	std::stringstream text(Prefab(*baked).toFile());
	saved = std::make_unique<Prefab>(text);
	INodeOwner::InstantiateContext saved_ctx;
	saved_ctx.resolver = ctx.resolver;
	Box<Node> root = WorldTestAccess::instantiate(*world, assets::Handle<Prefab>(saved.get(), UID(uidOf("BakedPfab00")), ""), saved_ctx);
	assert(root.exists());
	Box<Node> ceiling = childNamed(root, "Ceiling");
	assert(ceiling.exists());
	assert(at(ceiling, {10.0f, 0.0f, 0.0f}));

	Box<Node> panes = childNamed(ceiling, "Panes");
	checkLight(panes, 8, 0);
	assert(at(panes, {4.0f, -26.0f, 3.1f}));

	// Fill is gone so its offset and its quarter turn are in the light now
	Box<Node> under = childNamed(ceiling, "Under");
	checkLight(under, 3, 1);
	assert(at(under, {1.0f, 7.0f, 3.0f}));
}
