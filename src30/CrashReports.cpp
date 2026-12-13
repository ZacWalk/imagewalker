// ImageWalker by Zac Walker
// What ImageWalker 3.0 tells a crash report of its run, where its reports go, and the compressor its zip is made with.

#include "CrashReports.h"

#include <format>

#define ZLIB_CONST 1
#include <zlib.h>

namespace iw::crash_reports
{
	::platform::crash_report_destination destination()
	{
		return {.host = "diffractor.com", .product = "ImageWalker", .deflate = deflate_raw};
	}

	std::string text(const bool reports)
	{
		// NDEBUG says the configuration on every platform: _DEBUG is the Microsoft compiler's alone.
		constexpr std::string_view config =
#ifdef NDEBUG
			"release";
#else
			"debug";
#endif

		return ::platform::crash_run_text(IW30_VERSION, {}, reports) +
		       std::format("\nSystem: {} {}-bit {}\nId: {}", ::platform::OS(), sizeof(void*) * 8, config,
		                   ::core::to_hex(::core::crc32c(::platform::user_name()), false));
	}

	std::optional<std::vector<uint8_t>> deflate_raw(const std::span<const uint8_t> data)
	{
		if (data.size() > UINT32_MAX) return std::nullopt;

		z_stream stream{};
		// A negative window is raw deflate: the zlib header and Adler-32 a zip's file carries none of.
		if (deflateInit2(&stream, Z_DEFAULT_COMPRESSION, Z_DEFLATED, -MAX_WBITS, 8, Z_DEFAULT_STRATEGY) != Z_OK)
			return std::nullopt;

		std::vector<uint8_t> result(deflateBound(&stream, static_cast<uLong>(data.size())));
		stream.next_in = data.data();
		stream.avail_in = static_cast<uInt>(data.size());
		stream.next_out = result.data();
		stream.avail_out = static_cast<uInt>(result.size());

		const auto finished = deflate(&stream, Z_FINISH) == Z_STREAM_END;
		result.resize(stream.total_out);
		deflateEnd(&stream);
		if (!finished) return std::nullopt;
		return result;
	}
}
