#!/usr/bin/env bash
# usage: wordcount.sh <inputs_dir> <outputs_dir> [extra args...]
# 각 입력 파일의 단어 수를 세어 <파일명>.wordcount.txt로 출력합니다.
set -euo pipefail
shopt -s dotglob nullglob

inputs_dir="$1"
outputs_dir="$2"

found=0
for input_file in "${inputs_dir}"/*; do
    [ -f "${input_file}" ] || continue
    found=1
    base_name="${input_file##*/}"
    # 기본 C 로캘의 wc는 ASCII가 아닌 문자를 단어로 세지 않습니다.
    word_count="$(LC_ALL=C.UTF-8 wc -w < "${input_file}" | tr -d '[:space:]')"
    echo "${word_count}" > "${outputs_dir}/${base_name}.wordcount.txt"
    echo "wordcount: ${base_name} -> ${word_count} words"
done

if [ "${found}" -eq 0 ]; then
    echo "wordcount: no input files" >&2
    exit 1
fi
