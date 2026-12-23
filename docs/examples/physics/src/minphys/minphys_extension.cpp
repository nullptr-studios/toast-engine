/**
 * @file minphys_extension.cpp
 * @brief The extension: steps the simulation from fixedTick() and presents it from tick().
 */

#include "minphys/settings.hpp"
#include "minphys/simulation.hpp"

#include <toast/accumulator.hpp>
#include <toast/extensions/extension.hpp>
#include <toast/log.hpp>
#include <toast/scripting/lua.hpp>

namespace minphys {

auto settings() -> Settings& {
	static Settings s;
	return s;
}

//! [extension]
class PhysicsExtension final : public toast::Extension {
public:
	void init(toast::ExtensionContext& ctx) override {
		(void)settings();

		auto lua = ctx.lua();
		lua.function("body_count", [] { return static_cast<i64>(Simulation::get().bodyCount()); });
		lua.function("pair_count", [] { return static_cast<i64>(Simulation::get().lastPairCount()); });
	}

	// once per fixed step, after the nodes' own fixedTick()
	void fixedTick(toast::ExtensionContext& /*ctx*/) override {
		Simulation::get().step(static_cast<f32>(toast::Accumulator::fixedDelta()));
	}

	// once per frame, after every node ticked: draw where the boxes are between the last two steps
	void tick(toast::ExtensionContext& /*ctx*/) override {
		Simulation::get().present(static_cast<f32>(toast::Accumulator::alpha()));
	}

	void destroy(toast::ExtensionContext& /*ctx*/) override { Simulation::get().clear(); }
};

//! [extension]

}

TOAST_EXTENSION(minphys::PhysicsExtension)
