/**
 * @file cook.hpp
 * @author Xein
 * @date 24 Nov 2026
 * @brief Turning a project's TOML config files into the BSON files that go into `configs.pak`
 * @ingroup api_settings
 */

#pragma once
#include <filesystem>
#include <toast/export.hpp>

namespace toast::params {

/**
 * @brief Converts every `.toml` file in @p config_dir, and the project's `.toast` file, to BS
 *
 * `<group>.toml` becomes `<group>.bson` and the `.toast` file becomes
 * `project.toast.bson`. Subfolders are ignored. The editor's build step
 * calls this through `toast_settings_cook`, adds the extension manifests,
 * and packs the folder into `configs.pak`. A shipped game reads its project
 * layer from that pack (see openProjectSource()) and its name and version
 * from `project.toast.bson` (ProjectSettings::fromPack()).
 *
 * The TOML isn't checked against any params: whatever parses is baked.
 * The first file that doesn't parse stops the bake with an error naming it.
 *
 * @param config_dir  The project's `config` folder, may be missing if @p toast_file exists
 * @param toast_file  The project file, may be missing if @p config_dir exists
 * @param stage_dir   Output folder, created if needed, existing files with other names are left alone
 * @return False if there was nothing to bake, a file didn't parse, or a write failed; each case logs an error
 */
TOAST_API auto cookConfigs(
    const std::filesystem::path& config_dir, const std::filesystem::path& toast_file, const std::filesystem::path& stage_dir
) -> bool;

}
