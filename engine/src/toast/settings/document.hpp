/**
 * @file document.hpp
 * @author Xein
 * @date 24 Nov 2026
 * @brief The in-memory form of a settings file
 * @ingroup api_settings
 */

#pragma once
#include <expected>
#include <nlohmann/json.hpp>
#include <string>
#include <string_view>
#include <toast/export.hpp>

namespace toast::params {

/**
 * @brief One settings file as a tree: tables are objects, dotted ids are nested objects
 *
 * We use nlohmann::json as the tree because it also reads and writes BSON,
 * which is what packaged builds ship. TOML is only the format on disk while
 * you develop.
 */
using Document = nlohmann::json;

/**
 * @brief Parses TOML text into a Document
 *
 * Tables, arrays, strings, integers, floats and booleans map one to one.
 * Dates and times become their TOML text, since no param type holds them.
 *
 * @param text  TOML source
 * @return The document, or the toml++ parse error text
 */
TOAST_API auto tomlToDocument(std::string_view text) -> std::expected<Document, std::string>;

/**
 * @brief Writes a Document back out as TOML
 *
 * Nulls are dropped, and anything that isn't an object at the top becomes
 * an empty file. Key order follows toml++, not the order params were
 * declared in, and comments in the original file are lost.
 *
 * @param document  The document
 * @return TOML text
 */
TOAST_API auto documentToToml(const Document& document) -> std::string;

}
