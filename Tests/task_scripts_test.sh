#!/usr/bin/env bash
set -euo pipefail

tasks_dir="$1"
test_dir="$(mktemp -d)"
trap 'rm -rf "${test_dir}"' EXIT
mkdir -p "${test_dir}/inputs" "${test_dir}/wordcount" "${test_dir}/checksum"

# 단어 수는 인코딩, 글자 표에 없는 문자, 읽기 단위(65,536바이트)의 경계에 영향받지 않아야 합니다.
expect_words() {
    printf "$2" > "${test_dir}/inputs/words.txt"
    "${tasks_dir}/wordcount.sh" "${test_dir}/inputs" "${test_dir}/wordcount"
    local actual
    actual="$(cat "${test_dir}/wordcount/words.txt.wordcount.txt")"
    [ "${actual}" = "$1" ] || { echo "wordcount: expected $1, got ${actual}: ${2:0:80}" >&2; exit 1; }
}
expect_words 0 ' \n'
expect_words 5 '안녕하세요 세계 여러분\nпривет world\n'
expect_words 4 '좋아요 \xf0\x9f\xab\xa9 내일 봐요\n'
expect_words 3 '\xc8\xb8\xc0\xc7\xb7\xcf \xbf\xc0\xc8\xc4 3\xbd\xc3\n'
expect_words 5 'Le caf\xe9 \xe0 l'"'"'\xe9t\xe9 l\xe0'
expect_words 3 '\x93\x8c\x8b\x9e \x82\xcc \x93V\x8bC\n'
expect_words 6 'a\xc2\xa0b\xe1\x9a\x80c\xe2\x80\x80d\xe2\x80\xafe\xe3\x80\x80f\n'
expect_words 1 'a\xc2\xa9\xe2\x80\x8b\xe3\x81\x82b'
long_word="$(printf '%065533d' 0)"
for prefix in '' x xx xxx; do
    expect_words 2 "${long_word}${prefix}\xe3\x80\x80b"
    expect_words 1 "${long_word}${prefix}\xe3\x80"
done
expect_words 1 '\xe3\x80'
rm "${test_dir}/inputs/words.txt"

trailing_newline=$'plain.txt\n'
printf 'hello world\n' > "${test_dir}/inputs/.hidden.txt"
for mode in hidden mixed; do
    if [ "${mode}" = mixed ]; then
        printf 'one two three\n' > "${test_dir}/inputs/plain.txt"
        cp "${test_dir}/inputs/.hidden.txt" "${test_dir}/inputs/${trailing_newline}"
    fi
    "${tasks_dir}/wordcount.sh" "${test_dir}/inputs" "${test_dir}/wordcount"
    "${tasks_dir}/checksum.sh" "${test_dir}/inputs" "${test_dir}/checksum"
    test "$(cat "${test_dir}/wordcount/.hidden.txt.wordcount.txt")" = 2
    if command -v sha256sum >/dev/null 2>&1; then
        expected="$(sha256sum "${test_dir}/inputs/.hidden.txt" | awk '{print $1}')"
    else
        expected="$(shasum -a 256 "${test_dir}/inputs/.hidden.txt" | awk '{print $1}')"
    fi
    test "$(cat "${test_dir}/checksum/.hidden.txt.sha256.txt")" = "${expected}"
done
test "$(cat "${test_dir}/wordcount/plain.txt.wordcount.txt")" = 3
test "$(cat "${test_dir}/wordcount/${trailing_newline}.wordcount.txt")" = 2
test "$(cat "${test_dir}/checksum/${trailing_newline}.sha256.txt")" = "$expected"
test -s "${test_dir}/checksum/plain.txt.sha256.txt"
test "$(cat "${test_dir}/checksum/plain.txt.sha256.txt")" != "$expected"

mkdir "${test_dir}/empty"
for task in wordcount checksum; do
    if "${tasks_dir}/${task}.sh" "${test_dir}/empty" "${test_dir}/${task}"; then
        echo "${task} accepted empty input" >&2
        exit 1
    fi
done
