#pragma once

#include <cstdio>
#include <exception>
#include <functional>
#include <print>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace checks {

struct Check {
	const char* name;
	std::function<void()> run;
};

inline auto registry() -> std::vector<Check>& {
	static std::vector<Check> list;
	return list;
}

struct Register {
	Register(const char* name, std::function<void()> run) { registry().push_back({name, std::move(run)}); }
};

inline void check(bool condition, const std::string& message) {
	if (!condition) {
		throw std::runtime_error(message);
	}
}

inline auto runChecks(std::string_view filter = {}) -> int {
	int ran = 0;
	int failed = 0;
	for (const auto& entry : registry()) {
		if (!std::string_view(entry.name).contains(filter)) {
			continue;
		}
		++ran;
		try {
			entry.run();
			std::println("ok   {}", entry.name);
		} catch (const std::exception& e) {
			std::println("FAIL {}: {}", entry.name, e.what());
			++failed;
		}
		std::fflush(stdout);
	}
	std::println("{} checks, {} failed", ran, failed);
	return failed == 0 ? 0 : 1;
}

}

#define CHECK(name)                                                     \
	static void check_##name();                                           \
	static const checks::Register register_##name {#name, &check_##name}; \
	static void check_##name()
