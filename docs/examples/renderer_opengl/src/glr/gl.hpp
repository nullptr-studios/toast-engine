/**
 * @file gl.hpp
 * @brief The OpenGL functions the renderer calls, loaded at runtime through SDL.
 *
 * There's no loader library here (glad, glew). SDL's header already declares
 * every GL type, constant and function pointer type, and SDL_GL_GetProcAddress
 * finds the functions in the driver. The list below is the whole API surface
 * the renderer uses, so it's also a good index of what a minimal GL renderer
 * needs.
 */

#pragma once

#include <SDL3/SDL_opengl.h>

namespace glr {

// X(type, name): the function `gl<name>` stored as `gl.<name>`.
// OpenGL 1.1 functions are exported by the system library and SDL's header
// declares them, so we take their type with decltype. Everything newer only
// exists as a PFNGL...PROC pointer type.
//! [gl_list]
#define GLR_GL_FUNCTIONS(X)                                    \
	X(decltype(&::glClear), Clear)                               \
	X(decltype(&::glClearColor), ClearColor)                     \
	X(decltype(&::glViewport), Viewport)                         \
	X(decltype(&::glEnable), Enable)                             \
	X(decltype(&::glDisable), Disable)                           \
	X(decltype(&::glDepthFunc), DepthFunc)                       \
	X(decltype(&::glDrawArrays), DrawArrays)                     \
	X(decltype(&::glGetString), GetString)                       \
	X(PFNGLCREATESHADERPROC, CreateShader)                       \
	X(PFNGLSHADERSOURCEPROC, ShaderSource)                       \
	X(PFNGLCOMPILESHADERPROC, CompileShader)                     \
	X(PFNGLGETSHADERIVPROC, GetShaderiv)                         \
	X(PFNGLGETSHADERINFOLOGPROC, GetShaderInfoLog)               \
	X(PFNGLDELETESHADERPROC, DeleteShader)                       \
	X(PFNGLCREATEPROGRAMPROC, CreateProgram)                     \
	X(PFNGLATTACHSHADERPROC, AttachShader)                       \
	X(PFNGLLINKPROGRAMPROC, LinkProgram)                         \
	X(PFNGLGETPROGRAMIVPROC, GetProgramiv)                       \
	X(PFNGLGETPROGRAMINFOLOGPROC, GetProgramInfoLog)             \
	X(PFNGLDELETEPROGRAMPROC, DeleteProgram)                     \
	X(PFNGLUSEPROGRAMPROC, UseProgram)                           \
	X(PFNGLGETUNIFORMLOCATIONPROC, GetUniformLocation)           \
	X(PFNGLUNIFORMMATRIX4FVPROC, UniformMatrix4fv)               \
	X(PFNGLGENVERTEXARRAYSPROC, GenVertexArrays)                 \
	X(PFNGLBINDVERTEXARRAYPROC, BindVertexArray)                 \
	X(PFNGLDELETEVERTEXARRAYSPROC, DeleteVertexArrays)           \
	X(PFNGLGENBUFFERSPROC, GenBuffers)                           \
	X(PFNGLBINDBUFFERPROC, BindBuffer)                           \
	X(PFNGLBUFFERDATAPROC, BufferData)                           \
	X(PFNGLDELETEBUFFERSPROC, DeleteBuffers)                     \
	X(PFNGLVERTEXATTRIBPOINTERPROC, VertexAttribPointer)         \
	X(PFNGLENABLEVERTEXATTRIBARRAYPROC, EnableVertexAttribArray) \
	X(PFNGLVERTEXATTRIBDIVISORPROC, VertexAttribDivisor)         \
	X(PFNGLDRAWELEMENTSINSTANCEDPROC, DrawElementsInstanced)
//! [gl_list]

/// One pointer per function in GLR_GL_FUNCTIONS, all null until loadGl() succeeds.
struct GlFunctions {
#define GLR_GL_MEMBER(type, name) type name = nullptr;
	GLR_GL_FUNCTIONS(GLR_GL_MEMBER)
#undef GLR_GL_MEMBER
};

/// The loaded functions. Only valid on the thread whose context was current when loadGl() ran.
extern GlFunctions gl;

/**
 * @brief Looks up every function in GLR_GL_FUNCTIONS with SDL_GL_GetProcAddress.
 *
 * A context has to be current on the calling thread. Logs the first missing
 * function and returns false if any is missing.
 *
 * @return True when every pointer was found.
 */
auto loadGl() -> bool;

}
