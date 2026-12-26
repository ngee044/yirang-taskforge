#!/usr/bin/env bash
# usage: wordcount.sh <inputs_dir> <outputs_dir> [extra args...]
# 각 입력 파일의 단어 수를 세어 <파일명>.wordcount.txt로 출력합니다.
set -euo pipefail
shopt -s dotglob nullglob

inputs_dir="$1"
outputs_dir="$2"

# wc는 UTF-8이 아닌 파일의 글자와 글자 표에 없는 새 이모지를 단어로 세지 않으므로, ASCII가 아닌 바이트를 모두 x로 바꿔 넘깁니다.
# UTF-8 공백(U+00A0·1680·2000–200A·202F·205F·2060·3000)은 wc처럼 구분자로 남깁니다.
# 줄바꿈이 없는 큰 파일도 메모리를 적게 쓰도록 65,536바이트씩 읽고, 끝에서 잘린 글자는 다음 조각에 붙입니다.
to_ascii() {
    LC_ALL=C perl -pe '
        BEGIN { $/ = \65536 }
        $_ = $rest . $_;
        s/\xc2\xa0|\xe1\x9a\x80|\xe2\x80[\x80-\x8a\xaf]|\xe2\x81[\x9f\xa0]|\xe3\x80\x80/ /g;
        $rest = s/([\xc2\xe1-\xe3][\x80-\xbf]?)\z// ? $1 : "";
        tr/\x80-\xff/x/;
        END { print "x" if $rest ne "" }
    '
}

found=0
for input_file in "${inputs_dir}"/*; do
    [ -f "${input_file}" ] || continue
    found=1
    base_name="${input_file##*/}"
    word_count="$(to_ascii < "${input_file}" | wc -w | tr -d '[:space:]')"
    echo "${word_count}" > "${outputs_dir}/${base_name}.wordcount.txt"
    echo "wordcount: ${base_name} -> ${word_count} words"
done

if [ "${found}" -eq 0 ]; then
    echo "wordcount: no input files" >&2
    exit 1
fi
