#pragma once

#include <boost/json.hpp>

#include <string>
#include <string_view>

// boost::json은 문자열의 바이트를 검증하지 않고 출력합니다. 태스크 출력처럼 UTF-8이 아닐 수
// 있는 값을 저장할 때 사용해 API가 읽을 수 없는 JSON이 만들어지지 않게 합니다.
class JsonText
{
public:
	static auto is_utf8(std::string_view text) -> bool;

	// 유효하지 않은 바이트를 U+FFFD로 바꿔 직렬화합니다.
	static auto serialize(const boost::json::value& value) -> std::string;

	// 이전 버전이 정화하지 않고 저장한 문서도 읽습니다.
	static auto parse(std::string_view text, boost::system::error_code& error) -> boost::json::value;
};
