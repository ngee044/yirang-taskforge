#include "JsonText.h"

#include <locale>

namespace
{
	// 앞에서부터 유효한 UTF-8이 이어지는 길이를 반환합니다.
	auto valid_length(std::string_view text) -> size_t
	{
		using Utf8 = std::codecvt<char32_t, char8_t, std::mbstate_t>;
		std::mbstate_t state{};
		const auto* begin = reinterpret_cast<const char8_t*>(text.data());
		return std::use_facet<Utf8>(std::locale::classic()).length(state, begin, begin + text.size(), text.size());
	}
}

auto JsonText::is_utf8(std::string_view text) -> bool { return valid_length(text) == text.size(); }

auto JsonText::serialize(const boost::json::value& value) -> std::string
{
	const auto raw = boost::json::serialize(value);
	std::string text;
	for (std::string_view rest = raw; !rest.empty();)
	{
		const auto length = valid_length(rest);
		text += rest.substr(0, length);
		rest.remove_prefix(length);
		if (!rest.empty())
		{
			text += "\xEF\xBF\xBD";
			rest.remove_prefix(1);
		}
	}
	return text;
}

auto JsonText::parse(std::string_view text, boost::system::error_code& error) -> boost::json::value
{
	boost::json::parse_options options;
	options.allow_invalid_utf8 = true;
	return boost::json::parse(text, error, {}, options);
}
