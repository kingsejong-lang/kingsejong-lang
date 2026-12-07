#!/usr/bin/env node
/**
 * Emscripten WASM 플레이그라운드 E2E 스모크 테스트
 *
 * web/public/{kingsejong.js,kingsejong.wasm,schema.json}을 실제 브라우저와 동일한
 * Web VM 컨텍스트(-s ENVIRONMENT=web)에서 로드하여:
 * 1) web/src/examples.js 의 전체 18개 예제(AST·VM 동치, Layer 2 중의성, fixWorkflow)
 * 2) C++ 예외 처리(반환·시도/오류·런타임 오류 후 복구)
 * 3) 브라우저 SANDBOX 파일·네트워크 차단 및 Layer 3 판단한다 거부
 * 를 배포 전에 자동 검증합니다.
 */

import assert from 'node:assert/strict';
import crypto from 'node:crypto';
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import vm from 'node:vm';

const __dirname = path.dirname(fileURLToPath(import.meta.url));
const repoRoot = path.resolve(__dirname, '..');
const publicDir = path.join(repoRoot, 'web', 'public');

const jsPath = path.join(publicDir, 'kingsejong.js');
const wasmPath = path.join(publicDir, 'kingsejong.wasm');
const schemaPath = path.join(publicDir, 'schema.json');

for (const required of [jsPath, wasmPath, schemaPath]) {
    if (!fs.existsSync(required)) {
        throw new Error(`필수 빌드 산출물이 없습니다: ${required}`);
    }
}

const { examples } = await import(path.join(repoRoot, 'web', 'src', 'examples.js'));
const glueCode = fs.readFileSync(jsPath, 'utf8');
const wasmBuf = fs.readFileSync(wasmPath);
const schemaJson = fs.readFileSync(schemaPath, 'utf8');

const webCtx = {
    console,
    WebAssembly,
    URL,
    TextDecoder,
    TextEncoder,
    Uint8Array,
    Int8Array,
    Uint16Array,
    Int16Array,
    Uint32Array,
    Int32Array,
    Float32Array,
    Float64Array,
    BigInt64Array,
    BigUint64Array,
    ArrayBuffer,
    DataView,
    Promise,
    setTimeout,
    clearTimeout,
    performance,
    crypto: { getRandomValues: (arr) => crypto.webcrypto.getRandomValues(arr) },
    document: { currentScript: { src: 'https://kingsejong-lang.github.io/kingsejong-lang/kingsejong.js' } },
    location: { href: 'https://kingsejong-lang.github.io/kingsejong-lang/' },
    fetch: async () => ({
        ok: true,
        status: 200,
        headers: { get: () => 'application/wasm' },
        arrayBuffer: async () => wasmBuf.buffer.slice(wasmBuf.byteOffset, wasmBuf.byteOffset + wasmBuf.byteLength),
    }),
};
webCtx.window = webCtx;
webCtx.self = webCtx;
webCtx.globalThis = webCtx;

vm.createContext(webCtx);
vm.runInContext(glueCode, webCtx);
const mod = await webCtx.createKingSejong();
const interp = new mod.KingSejongInterpreter();

console.log(`Loaded WASM interpreter: ${interp.version()}`);
assert.match(interp.version(), /^KingSejong v\d+\.\d+\.\d+ \(WebAssembly\)$/);

// 1. 런타임 예외 포착 및 예외 발생 이후 인터프리터 정상 복구 확인 (-fexceptions 검증)
const divZeroAst = interp.evaluate('출력(1 / 0)');
assert.ok(divZeroAst.startsWith('ERROR: '), `Expected AST runtime error, got: ${divZeroAst}`);
const divZeroVm = interp.evaluateVm('출력(1 / 0)');
assert.ok(divZeroVm.startsWith('ERROR: '), `Expected VM runtime error, got: ${divZeroVm}`);

// 예외 직후 정상 실행이 유지되어야 함 (WASM abort 불가)
interp.reset();
assert.equal(interp.evaluate('1 + 2 * 3'), '7');
assert.equal(interp.evaluateVm('1 + 2 * 3'), '7');

// 2. 상태 격리 & 브라우저 SANDBOX 차단
assert.equal(interp.evaluate('임시값 = 42'), '42');
interp.reset();
assert.ok(interp.evaluate('임시값').startsWith('ERROR: '), 'reset() must clear previous variables');
assert.ok(interp.evaluate('파일_읽기("/etc/passwd")').startsWith('ERROR: '), 'SANDBOX must block file read');
assert.ok(interp.evaluateVm('파일_읽기("/etc/passwd")').startsWith('ERROR: '), 'SANDBOX must block file read in VM');
assert.ok(interp.evaluate('HTTP_요청("GET", "https://example.com")').startsWith('ERROR: '), 'SANDBOX must block HTTP');

// 3. Layer 3 비결정적 판단 거부
const qualDoc = '## 절차\n- 요약은 "내용"을 "핵심 추출" 기준으로 판단한다.\n';
assert.ok(interp.evaluateWorkflow(qualDoc, schemaJson).startsWith('ERROR: '));
assert.ok(interp.evaluateWorkflowVm(qualDoc, schemaJson).startsWith('ERROR: '));

// 4. 전체 18개 플레이그라운드 예제 검증 (AST == VM)
let ksjPassed = 0;
let workflowPassed = 0;
let demoPassed = 0;

for (const ex of examples) {
    if (ex.mode === 'ksj') {
        interp.reset();
        const astOut = interp.evaluate(ex.code);
        const vmOut = interp.evaluateVm(ex.code);
        assert.ok(!astOut.startsWith('ERROR: '), `KSJ AST failed [${ex.title}]: ${astOut}`);
        assert.ok(!vmOut.startsWith('ERROR: '), `KSJ VM failed [${ex.title}]: ${vmOut}`);
        assert.equal(astOut, vmOut, `KSJ AST != VM [${ex.title}]`);
        ksjPassed += 1;
    } else if (ex.mode === 'workflow') {
        const compiled = JSON.parse(interp.compileWorkflow(ex.code, schemaJson));
        if (compiled.outcome === 'COMPILED') {
            const astOut = interp.evaluateWorkflow(ex.code, schemaJson);
            const vmOut = interp.evaluateWorkflowVm(ex.code, schemaJson);
            assert.ok(!astOut.startsWith('ERROR: '), `Workflow AST failed [${ex.title}]: ${astOut}`);
            assert.ok(!vmOut.startsWith('ERROR: '), `Workflow VM failed [${ex.title}]: ${vmOut}`);
            assert.equal(astOut, vmOut, `Workflow AST != VM [${ex.title}]`);
            workflowPassed += 1;
        } else {
            // Layer 2 중의성 + fmt --fix 대화형 데모 전체 시나리오 검증
            assert.equal(compiled.outcome, 'AMBIGUITY_ERROR', `Unexpected outcome [${ex.title}]: ${compiled.outcome}`);
            assert.ok(compiled.disambiguation && compiled.disambiguation.candidates.length >= 2);

            const fixRes = JSON.parse(interp.fixWorkflow(ex.code, schemaJson));
            assert.ok(fixRes.applied_fixes >= 1, `Expected safe typo fix in [${ex.title}]`);
            assert.ok(fixRes.warnings.length >= 1, `Expected definition-site safety warning in [${ex.title}]`);

            const originalLine = compiled.disambiguation.original_sentence;
            const candidate = compiled.disambiguation.candidates[0];
            const lines = fixRes.fixed_document.split('\n');
            const idx = lines.findIndex((line) => line.includes(originalLine));
            assert.ok(idx !== -1, 'Could not locate ambiguous sentence line');
            lines.splice(idx, 1, candidate.rewritten_sentence);
            const resolvedDoc = lines.join('\n');

            const astOut = interp.evaluateWorkflow(resolvedDoc, schemaJson);
            const vmOut = interp.evaluateWorkflowVm(resolvedDoc, schemaJson);
            assert.ok(!astOut.startsWith('ERROR: '), `Resolved demo AST failed: ${astOut}`);
            assert.ok(!vmOut.startsWith('ERROR: '), `Resolved demo VM failed: ${vmOut}`);
            assert.equal(astOut, vmOut, 'Resolved demo AST != VM');
            demoPassed += 1;
        }
    }
}

console.log(
    `WASM E2E PASSED: ${ksjPassed} .ksj (AST==VM), ${workflowPassed} runnable .md workflows (AST==VM), ${demoPassed} interactive Layer 2 + fixWorkflow demo.`
);
