/**
 * @file Origin.cs
 * @date 25 Dec 2026
 * @brief Where a declaration is in its header and what its Doxygen comment says
 * @ingroup tool_reflect
 */

namespace ReflectionGenerator.Model;

/**
 * @brief Documentation and position of one declaration, only the Lua stubs use it
 *
 * Nothing here may end up in the generated C++ or in reflect.json: moving a
 * comment has to refresh the stubs without making the module recompile.
 *
 * @param Doc     Doxygen text without the comment markers, empty when there's none
 * @param Line    Line of the declared name, from 1; 0 when unknown
 * @param Column  Column of the declared name, from 0
 * @return An immutable record compared by value
 * @ingroup tool_reflect
 */
internal sealed record Origin(string Doc, int Line, int Column)
{
	public static readonly Origin None = new("", 0, 0);
}
