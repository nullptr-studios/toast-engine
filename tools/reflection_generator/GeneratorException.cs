/**
 * @file GeneratorException.cs
 * @author Xein
 * @date 08 Nov 2026
 * @brief The one exception type the generator reports to the user
 * @ingroup tool_reflect
 */

namespace ReflectionGenerator;

/**
 * @brief An expected failure: bad arguments, a header rule broken, a file that can't be written
 *
 * Program.Main() prints the message as `error: <message>` and exits with 1.
 * Write messages for the person reading the build log.
 *
 * @ingroup tool_reflect
 */
internal sealed class GeneratorException(string message) : Exception(message);
