/**
 * @file rigid_box.cpp
 * @brief RigidBox joins and leaves the simulation as its tree goes live and comes down.
 */

#include "minphys/rigid_box.hpp"

#include "minphys/simulation.hpp"

namespace minphys {

//! [lifecycle]
void RigidBox::begin() {
	Simulation::get().add(box().as<RigidBox>());
}

void RigidBox::end() {
	Simulation::get().remove(this);
}

//! [lifecycle]

}
