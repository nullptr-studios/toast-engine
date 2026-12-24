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

namespace edr {

// X(type, name): the function `gl<name>` stored as `gl.<name>`.
// OpenGL 1.1 functions are exported by the system library and SDL's header
// declares them, so we take their type with decltype. Everything newer only
// exists as a PFNGL...PROC pointer type.
//! [gl_list]
#define EDR_GL_FUNCTIONS(X)                                    \
	X(decltype(&::glClear), Clear)                               \
	X(decltype(&::glClearColor), ClearColor)                     \
	X(decltype(&::glViewport), Viewport)                         \
	X(decltype(&::glEnable), Enable)                             \
	X(decltype(&::glDisable), Disable)                           \
	X(decltype(&::glDepthFunc), DepthFunc)                       \
	X(decltype(&::glDepthMask), DepthMask)                       \
	X(decltype(&::glBlendFunc), BlendFunc)                       \
	X(decltype(&::glDrawArrays), DrawArrays)                     \
	X(decltype(&::glGetString), GetString)                       \
	X(decltype(&::glReadPixels), ReadPixels)                     \
	X(decltype(&::glPixelStorei), PixelStorei)                   \
	X(decltype(&::glPolygonMode), PolygonMode)                   \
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
	X(PFNGLUNIFORM1IPROC, Uniform1i)                             \
	X(PFNGLUNIFORM1FPROC, Uniform1f)                             \
	X(PFNGLUNIFORM4FPROC, Uniform4f)                             \
	X(PFNGLUNIFORM2FPROC, Uniform2f)                             \
	X(PFNGLGENFRAMEBUFFERSPROC, GenFramebuffers)                 \
	X(PFNGLBINDFRAMEBUFFERPROC, BindFramebuffer)                 \
	X(PFNGLDELETEFRAMEBUFFERSPROC, DeleteFramebuffers)           \
	X(PFNGLCHECKFRAMEBUFFERSTATUSPROC, CheckFramebufferStatus)   \
	X(PFNGLGENRENDERBUFFERSPROC, GenRenderbuffers)               \
	X(PFNGLBINDRENDERBUFFERPROC, BindRenderbuffer)               \
	X(PFNGLDELETERENDERBUFFERSPROC, DeleteRenderbuffers)         \
	X(PFNGLRENDERBUFFERSTORAGEPROC, RenderbufferStorage)         \
	X(PFNGLFRAMEBUFFERRENDERBUFFERPROC, FramebufferRenderbuffer) \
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

/// One pointer per function in EDR_GL_FUNCTIONS, all null until loadGl() succeeds.
struct GlFunctions {
#define EDR_GL_MEMBER(type, name) type name = nullptr;
	EDR_GL_FUNCTIONS(EDR_GL_MEMBER)
#undef EDR_GL_MEMBER
};

/// The loaded functions. Only valid on the thread whose context was current when loadGl() ran.
extern GlFunctions gl;

/**
 * @brief Looks up every function in EDR_GL_FUNCTIONS with SDL_GL_GetProcAddress.
 *
 * A context has to be current on the calling thread. Logs the first missing
 * function and returns false if any is missing.
 *
 * @return True when every pointer was found.
 */
auto loadGl() -> bool;

/**
 * @brief Compiles and links a vertex and a fragment shader. Logs the driver's message on failure.
 * @param vertex_source    GLSL source of the vertex stage.
 * @param fragment_source  GLSL source of the fragment stage.
 * @return The program, or 0 if either stage didn't compile or the link failed.
 */
auto linkProgram(const char* vertex_source, const char* fragment_source) -> GLuint;

}
