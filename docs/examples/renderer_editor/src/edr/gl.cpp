/**
 * @file gl.cpp
 * @brief Loads the GL function table.
 */

#include "edr/gl.hpp"

#include <SDL3/SDL_video.h>
#include <toast/log.hpp>

namespace edr {

GlFunctions gl;

//! [gl_load]
auto loadGl() -> bool {
	bool ok = true;
#define EDR_GL_LOAD(type, name)                                                 \
	gl.name = reinterpret_cast<type>(SDL_GL_GetProcAddress("gl" #name));          \
	if (gl.name == nullptr && ok) {                                               \
		TOAST_ERROR("OpenGL", "the driver has no gl" #name ": {}", SDL_GetError()); \
		ok = false;                                                                 \
	}
	EDR_GL_FUNCTIONS(EDR_GL_LOAD)
#undef EDR_GL_LOAD
	return ok;
}

//! [gl_load]

}
