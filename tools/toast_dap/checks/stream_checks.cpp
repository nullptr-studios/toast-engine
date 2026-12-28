#include "check.hpp"
#include "dap_stream.hpp"

using checks::check;
using toast_dap::DapDecoder;
using toast_dap::encode;

namespace _detail {

static auto throwsOn(std::string_view bytes) -> bool {
	DapDecoder decoder;
	decoder.feed(bytes);
	try {
		(void)decoder.next();
	} catch (const std::runtime_error&) { return true; }
	return false;
}

}

using namespace _detail;

CHECK(split_message) {
	DapDecoder decoder;
	const std::string bytes = encode({
	  {"seq", 1}
	});
	decoder.feed(std::string_view(bytes).substr(0, 7));
	check(!decoder.next(), "half a header is not a message");
	decoder.feed(std::string_view(bytes).substr(7, bytes.size() - 8));
	check(!decoder.next(), "a body missing its last byte is not a message");
	decoder.feed(std::string_view(bytes).substr(bytes.size() - 1));
	const auto message = decoder.next();
	check(message && message->at("seq") == 1, "the whole message decodes");
	check(!decoder.next(), "nothing is left");
}

CHECK(two_in_one_read) {
	DapDecoder decoder;
	decoder.feed(
	    encode({
	      {"seq", 1}
	}) +
	    encode({{"seq", 2}})
	);
	check(decoder.next()->at("seq") == 1, "first");
	check(decoder.next()->at("seq") == 2, "second");
}

CHECK(utf8_length_is_bytes) {
	const std::string bytes = encode({
	  {"a", "\xc3\xb1"}
	});
	check(bytes.starts_with("Content-Length: 10\r\n\r\n"), "length counts bytes: " + bytes);
	DapDecoder decoder;
	decoder.feed(bytes);
	check(decoder.next()->at("a") == "\xc3\xb1", "round trip");
}

CHECK(other_headers_are_ignored) {
	DapDecoder decoder;
	decoder.feed("Content-Type: application/json\r\ncontent-length: 2\r\n\r\n{}");
	check(decoder.next()->is_object(), "header names are case-insensitive and extra ones skipped");
}

CHECK(bad_header_throws) {
	check(throwsOn("Nope\r\n\r\n"), "no Content-Length");
	check(throwsOn("Content-Length: abc\r\n\r\n"), "length is not a number");
	check(throwsOn("Content-Length: 67108865\r\n\r\n"), "body over 64 MiB");
}

CHECK(bad_json_throws) {
	check(throwsOn("Content-Length: 3\r\n\r\n{a}"), "invalid JSON is a runtime_error");
}

CHECK(invalid_utf8_is_replaced) {
	const std::string bytes = encode({
	  {"a", "\xff"}
	});
	check(bytes.contains("\xef\xbf\xbd"), "a Lua string with raw bytes must not make encode throw");
}
