set_project("docs-editor-tool")
set_xmakever("3.0.0")
add_rules("mode.debug", "mode.releasedbg", "mode.release")

includes(path.join(os.getenv("TOAST_SDK"), "xmake"))

--! [protobuf]
-- the same protobuf build the engine and the editor use, so the package is shared
add_requires("protobuf-cpp", { configs = { cxxflags = (is_plat("windows") and "/D" or "-D") .. "TOAST_PROTOBUF_CXX20" } })
add_requireconfs("protobuf-cpp.abseil", { configs = { cxx_standard = "20" } })

--! [editor_sdk]
-- the editor SDK headers (editor::IWorkspaceHost). toast_editor_include() finds them through
-- TOAST_EDITOR_SDK, which the editor sets when it starts. Without them the extension still
-- builds; it just can't see editor tabs.
local editor_include = toast_editor_include()
--! [editor_sdk]

target("census", function()
	add_rules("toast.extension", "protobuf.cpp")
	add_files("src/**.cpp")
	add_files("protos/census_events.proto")
	add_packages("protobuf-cpp")
	if editor_include then
		add_includedirs(editor_include)
	else
		add_defines("CENSUS_NO_EDITOR")
	end
end)
--! [protobuf]

--! [extension_check]
-- Builds editor/ the way Toast Editor does (EditorExtensionManager.BuildAndLoad), so `xmake` also
-- proves the C# half compiles. Only when the editor SDK is known; the editor itself never needs it.
target("editor-extension", function()
	set_kind("phony")
	set_default(editor_include ~= nil)
	on_build(function(target)
		import("core.project.config")
		-- the same folder toast_editor_include() found: --toast_editor_sdk, else TOAST_EDITOR_SDK
		local sdk = config.get("toast_editor_sdk")
		if not sdk or #sdk == 0 then
			sdk = os.getenv("TOAST_EDITOR_SDK")
		end
		local out = path.join(os.projectdir(), "build", "editor_extension")
		os.execv("dotnet", {
			"build", path.join(os.projectdir(), "editor", "census.editor.csproj"), "-c", "Release", "-o", out,
			"-p:ToastEditorLoad=true", "-p:BaseIntermediateOutputPath=" .. path.join(out, "obj") .. "/",
			"-p:ToastEditorDir=" .. path.absolute(sdk) .. "/", "-nologo", "-v:q",
		})
	end)
end)
--! [extension_check]
