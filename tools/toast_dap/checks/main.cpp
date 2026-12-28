#include "check.hpp"

auto main(int argc, char** argv) -> int {
	return checks::runChecks(argc > 1 ? argv[1] : "");
}
