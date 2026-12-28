/**
 * @file gl.cpp
 * @brief Loads the GL function table.
 */

#include "glr/gl.hpp"

#include <toast/log.hpp>
#include <toast/window/window.hpp>

namespace glr {

GlFunctions gl;

//! [gl_load]
auto loadGl() -> bool {
	bool ok = true;
#define GLR_GL_LOAD(type, name)                                               \
	gl.name = reinterpret_cast<type>(toast::window::glProcAddress("gl" #name)); \
	if (gl.name == nullptr && ok) {                                             \
		TOAST_ERROR("OpenGL", "the driver has no gl" #name);                      \
		ok = false;                                                               \
	}
	GLR_GL_FUNCTIONS(GLR_GL_LOAD)
#undef GLR_GL_LOAD
	return ok;
}

//! [gl_load]

}
