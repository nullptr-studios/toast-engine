/**
 * @file BarColumn.cs
 * @author Xein
 * @date 13 Nov 2026
 * @brief The generator's progress bar, drawn to match the pack tools' console::Progress
 * @ingroup tool_reflect
 */

using Spectre.Console;
using Spectre.Console.Rendering;

namespace ReflectionGenerator;

// [=====>----] 3/10 path
/**
 * @brief A Spectre.Console column that draws `[=====>----] 3/10 path` in one line
 *
 * Same layout as the C++ console::Progress: a bar of at most 40 columns, a
 * counter, then the task description cut from the left to fit.
 *
 * @ingroup tool_reflect
 */
internal sealed class BarColumn : ProgressColumn
{
	/**
	 * @brief Renders the bar for the current task state
	 * @param options    Console size and capabilities
	 * @param task       Task with the value, maximum and description (the current header)
	 * @param deltaTime  Unused
	 * @return The markup for the line
	 */
	public override IRenderable Render(RenderOptions options, ProgressTask task, TimeSpan deltaTime)
	{
		var done = (int)task.Value;
		var total = (int)task.MaxValue;
		var counter = $" {done}/{total} ";

		var cols = Math.Max(options.ConsoleSize.Width, 20) - 1;
		var barWidth = Math.Min(40, Math.Max(cols - 2 - counter.Length, 0));
		var filled = total == 0 ? 0 : barWidth * done / total;

		var bar = new string('=', filled).PadRight(barWidth, '-');
		if (filled > 0 && done < total) bar = bar.Remove(filled - 1, 1).Insert(filled - 1, ">");

		var room = Math.Max(cols - 2 - barWidth - counter.Length, 0);
		var message = task.Description;
		if (message.Length > room) message = message[^room..];

		return new Markup($"[[[cyan]{bar}[/]]]{counter}{Markup.Escape(message)}");
	}
}
