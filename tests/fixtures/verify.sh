#!/usr/bin/env bash
# tests/fixtures/verify.sh
#
# 把 tests/fixtures/*.json 全部重跑一遍 `xray run -c <f> -test`，按文件名前缀断言：
#
#   <普通名>.json        正向 fixture    期望 exit == 0
#   invalid-*.json       反向 fixture    期望 exit != 0   （内核明确拒绝）
#   specgap-*.json       投机/缺口探针  期望 exit == 0 且「行为可疑」——
#                                        这类文件记录的是"内核不拦但应用层必须自己拦"的坑，
#                                        所以它必须通过，通过本身即是证据。
#
# 退出码：0 = 全部符合预期；1 = 有 fixture 不符预期；2 = 内核不存在
#
# 用法：
#   bash tests/fixtures/verify.sh
#   XRAY=/path/to/xray bash tests/fixtures/verify.sh
set -u

XRAY="${XRAY:-/usr/bin/xray}"
DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

if [ ! -x "$XRAY" ]; then
  echo "错误：找不到可执行内核 $XRAY" >&2
  exit 2
fi

echo "内核：$("$XRAY" version 2>&1 | head -1)"
echo "目录：$DIR"
echo

pass=0; fail=0
failed_list=()
n_pos=0; n_neg=0; n_gap=0

for f in "$DIR"/*.json; do
  name="$(basename "$f" .json)"

  case "$name" in
    _*)
      # 下划线开头 = 探针辅助文件，仍跑但不计入三类统计之外
      out="$("$XRAY" run -c "$f" -test 2>&1)"; code=$?
      if [ "$code" -eq 0 ]; then
        pass=$((pass+1)); printf '  PASS  %-42s exit=%-3s (探针)\n' "$name" "$code"
      else
        fail=$((fail+1)); failed_list+=("$name")
        printf '  FAIL  %-42s exit=%-3s (探针应通过)\n' "$name" "$code"
        printf '        %s\n' "$(echo "$out" | grep -E 'Failed to|\[Error\]' | tail -1)"
      fi
      continue
      ;;
    invalid-*)
      out="$("$XRAY" run -c "$f" -test 2>&1)"; code=$?
      n_neg=$((n_neg+1))
      if [ "$code" -ne 0 ]; then
        pass=$((pass+1)); printf '  PASS  %-42s exit=%-3s (预期失败)\n' "$name" "$code"
      else
        fail=$((fail+1)); failed_list+=("$name")
        printf '  FAIL  %-42s exit=%-3s (预期失败但通过了!)\n' "$name" "$code"
      fi
      ;;
    specgap-*)
      out="$("$XRAY" run -c "$f" -test 2>&1)"; code=$?
      n_gap=$((n_gap+1))
      if [ "$code" -eq 0 ]; then
        pass=$((pass+1)); printf '  PASS  %-42s exit=%-3s (spec-gap：内核不拦，应用层必须拦)\n' "$name" "$code"
      else
        # spec-gap 文件若开始失败，说明内核修了，需要复核 MATRIX.md
        fail=$((fail+1)); failed_list+=("$name")
        printf '  FAIL  %-42s exit=%-3s (内核开始拦截了，请复核 MATRIX.md)\n' "$name" "$code"
        printf '        %s\n' "$(echo "$out" | grep -E 'Failed to|\[Error\]' | tail -1)"
      fi
      ;;
    *)
      out="$("$XRAY" run -c "$f" -test 2>&1)"; code=$?
      n_pos=$((n_pos+1))
      if [ "$code" -eq 0 ]; then
        pass=$((pass+1)); printf '  PASS  %-42s exit=%-3s\n' "$name" "$code"
      else
        fail=$((fail+1)); failed_list+=("$name")
        printf '  FAIL  %-42s exit=%-3s\n' "$name" "$code"
        printf '        %s\n' "$(echo "$out" | grep -E 'Failed to|\[Error\]' | tail -1)"
      fi
      ;;
  esac
done

echo
echo "总计 $((pass+fail)) 个 fixture：PASS=$pass FAIL=$fail"
echo "  正向 $n_pos  |  反向(invalid-) $n_neg  |  spec-gap $n_gap"
if [ "$fail" -ne 0 ]; then
  echo "不符预期：${failed_list[*]}"
  exit 1
fi
echo "全部符合预期。"
exit 0
