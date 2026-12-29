#!/usr/bin/env bash
# 사용법: tests/cli/command_matrix.sh <실행 파일> <결과 폴더>
# 실행 파일마다 한 번씩 돌리고 두 결과 폴더를 `diff -r` 로 비교한다. 작업 폴더의 절대 경로가 같아야 하므로 동시에 돌리지 않는다.
set -u
REPO=$(cd "$(dirname "$0")/../.." && pwd); mkdir -p "$2"; OUT=$(cd "$2" && pwd); BIN=$(cd "$(dirname "$1")" && pwd)/$(basename "$1")
H=${TMPDIR:-/tmp}/ksj-matrix; rm -rf "$H"; mkdir -p "$H/bin" "$H/share/kingsejong" "$H/w"
trap 'rm -rf "$H"' EXIT
cp "$BIN" "$H/bin/kingsejong"; cp -R "$REPO/stdlib" "$H/share/kingsejong/"; cd "$H/w" || exit 2; K=$H/bin/kingsejong
cp "$REPO"/tests/korean_ir/fixtures/*.md "$REPO/examples/fibonacci.ksj" .
printf '출력("안녕")\n출력(명령줄_인자())\n' > ok.ksj; printf '출력(1)\n출력((\n' > syn.ksj; printf '출력(1)\n없는함수(1)\n' > sem.ksj; printf '함수 f(a) {\n    반환 a / 0\n}\n출력(1)\nf(3)\n' > rt.ksj; printf '가져오기 "stdlib/math"\n출력(절댓값(-3))\n' > imp.ksj
printf '함수 f(a){\n반환 a+1\n}\n출력(f(1)) // 끝\n' > ugly.ksj; printf '출력(파일_읽기("/etc/hosts"))\n' > rd.ksj; printf '{"rules":{"no-magic-number":"off"}}' > lint.json; printf '{bad' > bad.json
printf '{"indentSize":2}' > fmt.json; mkdir d; printf '그냥 글이다.\n' > prose.md; printf '## 절차\n1. 파일을 삭제하지 않는다.\n2. "가"를 "out.txt"에 저장한다.\n' > 23_policy.md
n=0
r() { n=$((n+1)); local o; o="$OUT/$(printf '%03d' $n)"; echo "${*#"$H"/}" > "$o.cmd"
      perl -e 'alarm 60; exec @ARGV' "$@" > "$o.out" 2> "$o.err" < "${IN:-/dev/null}"; echo $? > "$o.rc"
      grep -v '^Build: ' "$o.out" > "$o.tmp"; mv "$o.tmp" "$o.out"; }
for o in --help -h --version -v --nope; do r $K $o; done
for e in "" --vm; do for f in ok syn sem rt imp fibonacci; do r $K $e $f.ksj a b; done; r $K $e ok.ksj -- -n --vm; done
r $K none.ksj; r $K d; r $K --allow-path; r $K --max-time 0 ok.ksj; r $K --max-time 5 ok.ksj; r $K --max-time; r $K --sandbox rd.ksj; r $K --untrusted rd.ksj; r $K --sandbox --allow-path /etc rd.ksj
r $K fmt; r $K fmt --nope; r $K fmt none.ksj syn.ksj; r $K fmt --check ugly.ksj ok.ksj; r $K fmt --config fmt.json ugly.ksj; r cat ugly.ksj
r $K fmt --config bad.json ugly.ksj; r $K fmt --schema; r $K fmt --fix --check 22_phase4_fmt_fix.md; r $K fmt --fix 22_phase4_fmt_fix.md; r cat 22_phase4_fmt_fix.md
r $K lint; r $K lint --nope; r $K lint ok.ksj ugly.ksj syn.ksj none.ksj; r $K lint --config lint.json rt.ksj; r $K lint --config bad.json rt.ksj
r $K workflow; r $K workflow --help; r $K workflow --nope; r $K workflow none.md; r $K workflow prose.md; r $K workflow --schema none.json prose.md
for f in [0-2]*.md; do
  r $K workflow --emit-ksj "$f"; r $K workflow "$f"; r $K workflow --vm "$f"; r $K workflow --lock "$f.lock" "$f"; r cat "$f.lock"; r $K workflow --verify-lock "$f.lock" "$f"; r $K workflow --emit-sourcemap "$f.map" --emit-ksj "$f"; r cat "$f.map"; r $K workflow --disambiguate "$f"; r $K workflow --allow-qualitative --mock-qualitative "$f"
done
printf '1+1\nf(\n1)\n.vars\n.help\n.quit\n' > repl.in; IN=repl.in r $K; printf 'break rt.ksj:2\nrun\nprint a\nbt\nlist 2\ncontinue\n' > dbg.in; IN=dbg.in r $K --debug rt.ksj; IN=dbg.in r $K --debug syn.ksj; r $K --debug; r $K --debug none.ksj
m() { printf 'Content-Length: %d\r\n\r\n%s' "$(printf '%s' "$1" | wc -c)" "$1"; }
U='{"uri":"file:///w/ok.ksj"}'
{ m '{"jsonrpc":"2.0","id":1,"method":"initialize","params":{"capabilities":{}}}'
  m '{"jsonrpc":"2.0","method":"textDocument/didOpen","params":{"textDocument":{"uri":"file:///w/ok.ksj","languageId":"kingsejong","version":1,"text":"정수 x = 1\n출력(x)\n"}}}'
  i=1; for q in hover definition references completion rename; do i=$((i+1))
    m '{"jsonrpc":"2.0","id":'$i',"method":"textDocument/'$q'","params":{"textDocument":'"$U"',"position":{"line":0,"character":3},"context":{"includeDeclaration":true},"newName":"y"}}'; done
  m '{"jsonrpc":"2.0","id":9,"method":"shutdown"}'; m '{"jsonrpc":"2.0","method":"exit"}'; } > lsp.in
IN=lsp.in r $K --lsp
echo "명령 $n 개"
