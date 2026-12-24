--[[
 * @file xmake.lua
 * @brief Tutorial 9d: the CUDA renderer extension.
 *
 * Needs the CUDA toolkit (nvcc on PATH, or `xmake f --cuda=<path>`).
]]

set_project("renderer-cuda")
set_xmakever("3.0.0")
add_rules("mode.debug", "mode.releasedbg", "mode.release")

includes(path.join(os.getenv("TOAST_SDK"), "xmake"))

add_requires("libsdl3")

target("renderer_cuda", function()
	add_rules("toast.extension")
	add_files("src/**.cpp")
	-- .cu files go to nvcc; xmake links the CUDA runtime (cudart) for us
	add_files("src/**.cu")
	-- machine code for the GPU in this machine, plus PTX the driver can compile for newer ones
	add_cugencodes("native")
	add_cugencodes("compute_75")
	-- the target is C++23 for the toast headers; nvcc can't do that with MSVC as its host compiler, and
	-- the .cu file only needs C++17. nvcc warns that -std was given twice and uses this one, the last
	add_cuflags("-std=c++17", { force = true })
	add_packages("libsdl3")
end)
