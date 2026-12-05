#!/usr/bin/env bash
# tests/fixtures/verify.sh
#
# Re-run every tests/fixtures/*.json through `xray run -c <file> -test` and
# assert on the file-name prefix:
#
#   <name>.json        positive fixture, expected exit == 0
#   invalid-*.json     negative fixture, expected exit != 0
#   specgap-*.json     gap probe, expected exit == 0; these document cases the
#                      core accepts but the application must reject itself.
#
# Exit codes: 0 = all fixtures match, 1 = mismatch, 2 = core not found.
#
# Usage:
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
      # Files starting with an underscore are auxiliary probes.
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
        # A failing gap probe means the core changed; re-check the matrix.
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
