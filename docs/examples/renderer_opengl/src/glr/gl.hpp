/**
 * @file gl.hpp
 * @brief The OpenGL functions the renderer calls, loaded at runtime.
 *
 * There's no loader library here (glad, glew). The Khronos header declares every
 * GL type, constant and function pointer type, and toast::window::glProcAddress()
 * finds the functions in the driver. The list below has every OpenGL function the
 * renderer uses.
 */

#pragma once

// on Windows this includes windows.h, whose min and max macros break the standard library
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <GL/glcorearb.h>

namespace glr {

// X(type, name): the function `gl<name>` stored as `gl.<name>`.
//! [gl_list]
#define GLR_GL_FUNCTIONS(X)                                    \
	X(PFNGLCLEARPROC, Clear)                                     \
	X(PFNGLCLEARCOLORPROC, ClearColor)                           \
	X(PFNGLVIEWPORTPROC, Viewport)                               \
	X(PFNGLENABLEPROC, Enable)                                   \
	X(PFNGLDISABLEPROC, Disable)                                 \
	X(PFNGLDEPTHFUNCPROC, DepthFunc)                             \
	X(PFNGLDRAWARRAYSPROC, DrawArrays)                           \
	X(PFNGLGETSTRINGPROC, GetString)                             \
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
 * @brief Looks up every function in GLR_GL_FUNCTIONS in the driver.
 *
 * A context has to be current on the calling thread. Logs the first missing
 * function and returns false if any is missing.
 *
 * @return True when every pointer was found.
 */
auto loadGl() -> bool;

}
