/**
 * @file breakpoints.cpp
 * @ingroup api_scripting
 */

#include "breakpoints.hpp"

#include <algorithm>
#include <charconv>
#include <format>

namespace scripting::debug {

BreakpointTable::BreakpointTable(SourceReader reader) : m_reader(std::move(reader)) { }

auto BreakpointTable::script(std::string_view source) -> const Script& {
	if (const auto found = m_scripts.find(source); found != m_scripts.end()) {
		return found->second;
	}
	Script loaded;
	if (const auto text = m_reader ? m_reader(source) : std::nullopt) {
		loaded.functions = functionLines(*text, &loaded.error);
	} else {
		loaded.error = std::format("{} can't be read", source);
	}
	return m_scripts.emplace(std::string(source), std::move(loaded)).first->second;
}

auto BreakpointTable::bind(const std::string& source, const Breakpoint& point) -> Bound {
	const Script& target = script(source);
	if (target.functions.empty()) {
		return {.id = point.id, .line = point.line, .verified = false, .message = target.error};
	}
	const int line = bindLine(target.functions, point.line);
	if (line == 0) {
		return {.id = point.id, .line = point.line, .verified = false, .message = "There's no code at or after this line"};
	}
	return {.id = point.id, .line = line, .verified = true, .message = {}};
}

auto BreakpointTable::bind(const FunctionBreakpoint& point, std::string& source) -> Bound {
	const usize split = point.name.rfind("::");
	if (split == std::string::npos) {
		return {.id = point.id, .line = 0, .verified = false, .message = "Use <script uri>::<function>"};
	}
	source = point.name.substr(0, split);
	const std::string name = point.name.substr(split + 2);
	const Script& target = script(source);
	for (const FunctionLines& function : target.functions) {
		if (function.name == name && !function.lines.empty()) {
			return {.id = point.id, .line = function.lines.front(), .verified = true, .message = {}};
		}
	}
	return {
	  .id = point.id,
	  .line = 0,
	  .verified = false,
	  .message = target.functions.empty() ? target.error : std::format("{} has no function {}", source, name)
	};
}

void BreakpointTable::publish() {
	auto next = std::make_shared<Snapshot>();
	std::map<int, std::shared_ptr<std::atomic<int>>> hits;
	const auto add = [&](const std::string& source, const Bound& bound, const Breakpoint& request) {
		if (!bound.verified) {
			return;
		}
		// keep the count of a breakpoint that was only moved or rebound
		auto& count = hits[bound.id];
		const auto old = m_hits.find(bound.id);
		count = old != m_hits.end() ? old->second : std::make_shared<std::atomic<int>>(0);
		if (next->lines.size() <= static_cast<usize>(bound.line)) {
			next->lines.resize(static_cast<usize>(bound.line) + 1);
		}
		next->lines[static_cast<usize>(bound.line)] = true;
		next->sources[source].emplace(bound.line, Active {.request = request, .hits = count});
	};

	for (const auto& [source, points] : m_lines) {
		for (const Breakpoint& point : points) {
			add(source, bind(source, point), point);
		}
	}
	for (const FunctionBreakpoint& point : m_functions) {
		std::string source;
		const Bound bound = bind(point, source);
		add(source, bound, Breakpoint {.id = point.id, .line = bound.line});
	}
	m_hits = std::move(hits);
	m_snapshot.store(std::move(next), std::memory_order_release);
}

auto BreakpointTable::setLines(std::string source, std::vector<Breakpoint> points) -> std::vector<Bound> {
	const std::scoped_lock lock(m_mutex);
	std::vector<Bound> bound;
	for (const Breakpoint& point : points) {
		bound.push_back(bind(source, point));
		m_hits.erase(point.id);
	}
	if (points.empty()) {
		m_lines.erase(source);
	} else {
		m_lines[std::move(source)] = std::move(points);
	}
	publish();
	return bound;
}

auto BreakpointTable::setFunctions(std::vector<FunctionBreakpoint> points) -> std::vector<Bound> {
	const std::scoped_lock lock(m_mutex);
	std::vector<Bound> bound;
	for (const FunctionBreakpoint& point : points) {
		std::string source;
		bound.push_back(bind(point, source));
	}
	m_functions = std::move(points);
	publish();
	return bound;
}

auto BreakpointTable::rebind(std::string_view source) -> std::vector<Bound> {
	const std::scoped_lock lock(m_mutex);
	if (const auto cached = m_scripts.find(source); cached != m_scripts.end()) {
		m_scripts.erase(cached);
	}
	std::vector<Bound> bound;
	if (const auto found = m_lines.find(source); found != m_lines.end()) {
		for (const Breakpoint& point : found->second) {
			bound.push_back(bind(found->first, point));
		}
	}
	for (const FunctionBreakpoint& point : m_functions) {
		std::string target;
		const Bound result = bind(point, target);
		if (target == source) {
			bound.push_back(result);
		}
	}
	publish();
	return bound;
}

void BreakpointTable::clear() {
	const std::scoped_lock lock(m_mutex);
	m_lines.clear();
	m_functions.clear();
	m_scripts.clear();
	publish();
}

auto BreakpointTable::functionName(std::string_view source, int line) -> std::string {
	const std::scoped_lock lock(m_mutex);
	for (const FunctionLines& function : script(source).functions) {
		if (function.first == line) {
			return function.name;
		}
	}
	return {};
}

auto hitConditionMet(std::string_view condition, int hits) -> bool {
	const usize digits = condition.find_first_of("0123456789");
	if (condition.empty() || digits == std::string_view::npos) {
		return true;
	}
	int count = 0;
	std::from_chars(condition.data() + digits, condition.data() + condition.size(), count);
	std::string_view op = condition.substr(0, digits);
	while (!op.empty() && op.back() == ' ') {
		op.remove_suffix(1);
	}
	if (op == ">=") {
		return hits >= count;
	}
	if (op == ">") {
		return hits > count;
	}
	if (op == "%") {
		return count > 0 && hits % count == 0;
	}
	return hits == count;
}

}
