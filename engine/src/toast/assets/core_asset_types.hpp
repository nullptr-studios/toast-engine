/**
 * @file core_asset_types.hpp
 * @author Xein
 * @date 27 Nov 2026
 * @brief Registration of the asset types the engine itself provides
 * @ingroup api_assets
 */

#pragma once

namespace assets {

/**
 * @brief Registers `schema`, `script` and `data`, owned by the engine module
 *
 * Called from the Engine constructor, before any extension loads. `node` (prefabs) isn't here: the
 * AssetManager special-cases it.
 */
void registerCoreAssetTypes();

}
