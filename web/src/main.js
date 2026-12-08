/**
 * KingSejong 플레이그라운드 메인 스크립트
 */

import * as monaco from 'monaco-editor';
import EditorWorker from 'monaco-editor/editor/editor.worker?worker';
import { registerKingSejongLanguages } from './kingsejong-language.js';
import { examples } from './examples.js';

// Monaco는 편집 작업을 웹 워커에서 돌린다. 워커를 알려 주지 않으면 메인 스레드로 대신 돌려 UI가 멈출 수 있다.
self.MonacoEnvironment = {
    getWorker() {
        return new EditorWorker();
    },
};

// ============================================================================
// 전역 상태
// ============================================================================

let interpreter = null;
let editor = null;
let currentMode = 'ksj';
let currentEngine = 'ast';
let currentExampleFilter = 'all';
let workflowSchemaJson = '';

const elements = {
    status: document.getElementById('status'),
    editor: document.getElementById('editor'),
    output: document.getElementById('output'),
    modeSelect: document.getElementById('modeSelect'),
    engineSelect: document.getElementById('engineSelect'),
    editorModeBadge: document.getElementById('editorModeBadge'),
    engineBadge: document.getElementById('engineBadge'),
    runBtn: document.getElementById('runBtn'),
    compilePreviewBtn: document.getElementById('compilePreviewBtn'),
    fixBtn: document.getElementById('fixBtn'),
    clearBtn: document.getElementById('clearBtn'),
    resetBtn: document.getElementById('resetBtn'),
    examplesBtn: document.getElementById('examplesBtn'),
    examplesModal: document.getElementById('examplesModal'),
    closeModal: document.getElementById('closeModal'),
    exampleFilters: document.getElementById('exampleFilters'),
    examplesList: document.getElementById('examplesList'),
};

// ============================================================================
// 초기화
// ============================================================================

/**
 * 애플리케이션 초기화
 */
async function initialize() {
    initializeEditor();
    syncModeUi(currentMode);
    syncEngineUi(currentEngine);
    enableExecutionControls(false);

    // WASM 로딩 전에 UI 이벤트와 예제 모달을 먼저 활성화한다
    renderExampleFilters();
    renderExamples();
    setupEventListeners();

    const schemaPromise = loadWorkflowSchema();
    const wasmLoaded = await loadWasmModule();
    await schemaPromise;

    if (wasmLoaded) {
        enableExecutionControls(true);
    }
}

/**
 * Monaco Editor 초기화
 */
function initializeEditor() {
    registerKingSejongLanguages(monaco);

    editor = monaco.editor.create(elements.editor, {
        value: examples[0].code,
        language: 'kingsejong',
        theme: 'vs-dark',
        automaticLayout: true,
        fontSize: 14,
        minimap: { enabled: false },
        scrollBeyondLastLine: false,
        lineNumbers: 'on',
        renderWhitespace: 'selection',
        tabSize: 4,
    });

    editor.addCommand(monaco.KeyMod.CtrlCmd | monaco.KeyCode.Enter, () => {
        if (!elements.runBtn.disabled) {
            runCode();
        }
    });
}

/**
 * 워크플로우 도메인 스키마(./schema.json) 비동기 로드
 */
async function loadWorkflowSchema() {
    try {
        const schemaUrl = new URL('schema.json', document.baseURI).href;
        const response = await fetch(schemaUrl);
        if (!response.ok) {
            console.warn(`schema.json을 불러오지 못해 내장 최소 스키마를 사용합니다 (${response.status})`);
            workflowSchemaJson = '';
            return;
        }
        const text = await response.text();
        JSON.parse(text);
        workflowSchemaJson = text;
    } catch (error) {
        console.warn('schema.json 로드 실패 — 내장 최소 스키마로 대체합니다:', error);
        workflowSchemaJson = '';
    }
}

/**
 * WebAssembly 모듈 로드
 * @returns {Promise<boolean>}
 */
async function loadWasmModule() {
    updateStatus('loading', 'WebAssembly 모듈 로딩 중...');

    try {
        const scriptUrl = new URL('kingsejong.js', document.baseURI).href;
        await new Promise((resolve, reject) => {
            const script = document.createElement('script');
            script.src = scriptUrl;
            script.onload = resolve;
            script.onerror = () => reject(new Error(`스크립트를 불러오지 못했습니다: ${scriptUrl}`));
            document.head.appendChild(script);
        });

        if (typeof window.createKingSejong !== 'function') {
            throw new Error('createKingSejong 이 정의되지 않았습니다');
        }

        const module = await window.createKingSejong();
        interpreter = new module.KingSejongInterpreter();

        const version = interpreter.version();
        updateStatus('ready', version);
        const footerVersion = document.getElementById('footer-version');
        if (footerVersion) {
            footerVersion.textContent = version;
        }
        return true;
    } catch (error) {
        updateStatus('error', `모듈 로드 실패: ${error.message}`);
        console.error('Failed to load WASM module:', error);

        appendOutput(
            `WebAssembly 모듈을 로드할 수 없습니다.\n\n` +
            `오류: ${error.message}\n\n` +
            `WASM 파일이 public 디렉토리에 있는지 확인하세요:\n` +
            `- public/kingsejong.js\n` +
            `- public/kingsejong.wasm`,
            'error'
        );
        return false;
    }
}

// ============================================================================
// UI 상태 동기화 및 출력 헬퍼 (Zero-XSS: 안전 DOM API만 사용)
// ============================================================================

/**
 * WASM 실행 컨트롤 활성화/비활성화
 * @param {boolean} enabled
 */
function enableExecutionControls(enabled) {
    elements.runBtn.disabled = !enabled;
    elements.resetBtn.disabled = !enabled;
    elements.compilePreviewBtn.disabled = !enabled;
    elements.fixBtn.disabled = !enabled;
}

/**
 * 모드 UI 동기화
 * @param {'ksj' | 'workflow'} mode
 */
function syncModeUi(mode) {
    currentMode = mode === 'workflow' ? 'workflow' : 'ksj';
    if (elements.modeSelect) {
        elements.modeSelect.value = currentMode;
    }

    const isWorkflow = currentMode === 'workflow';
    elements.compilePreviewBtn.classList.toggle('is-hidden', !isWorkflow);
    elements.fixBtn.classList.toggle('is-hidden', !isWorkflow);

    if (elements.editorModeBadge) {
        elements.editorModeBadge.textContent = isWorkflow ? '워크플로우 (.md)' : 'KSJ';
        elements.editorModeBadge.className = `mode-badge ${isWorkflow ? 'mode-workflow' : 'mode-ksj'}`;
    }

    if (editor) {
        const model = editor.getModel();
        if (model) {
            monaco.editor.setModelLanguage(model, isWorkflow ? 'kingsejong-workflow' : 'kingsejong');
        }
    }
}

/**
 * 엔진 UI 동기화
 * @param {'ast' | 'vm'} engine
 */
function syncEngineUi(engine) {
    currentEngine = engine === 'vm' ? 'vm' : 'ast';
    if (elements.engineSelect) {
        elements.engineSelect.value = currentEngine;
    }
    if (elements.engineBadge) {
        elements.engineBadge.textContent = currentEngine === 'vm' ? '바이트코드 VM' : 'AST 평가기';
    }
}

/**
 * 상태 표시 업데이트
 * @param {'loading' | 'ready' | 'error'} type
 * @param {string} text
 */
function updateStatus(type, text) {
    const statusText = elements.status.querySelector('.status-text');
    const statusIcon = elements.status.querySelector('.status-icon');

    if (statusText) statusText.textContent = text;
    if (statusIcon) statusIcon.textContent = type === 'loading' ? '⏳' : type === 'ready' ? '✅' : '❌';

    elements.status.className = `status ${type}`;
}

/**
 * 출력 플레이스홀더 제거
 */
function removePlaceholder() {
    const placeholder = elements.output.querySelector('.output-placeholder');
    if (placeholder) {
        placeholder.remove();
    }
}

/**
 * 출력 영역에 실행 구분선 추가
 */
function appendRunDivider() {
    if (elements.output.querySelector('.output-line, .workflow-card')) {
        appendOutput('─'.repeat(50), 'info');
    }
}

/**
 * 출력 영역에 텍스트 추가
 * @param {string} text
 * @param {'normal' | 'error' | 'success' | 'info' | 'warning'} type
 */
function appendOutput(text, type = 'normal') {
    removePlaceholder();

    const line = document.createElement('div');
    line.className = 'output-line';

    if (type === 'error') {
        line.classList.add('output-error');
    } else if (type === 'success') {
        line.classList.add('output-success');
    } else if (type === 'info') {
        line.classList.add('output-info');
    } else if (type === 'warning') {
        line.classList.add('output-warning');
    }

    line.textContent = text;
    elements.output.appendChild(line);
    elements.output.scrollTop = elements.output.scrollHeight;
}

/**
 * 출력 영역 초기화
 * @param {string} message
 */
function clearOutput(message = '출력이 지워졌습니다.') {
    const placeholder = document.createElement('div');
    placeholder.className = 'output-placeholder';
    placeholder.textContent = message;
    elements.output.replaceChildren(placeholder);
}

// ============================================================================
// 코드 실행
// ============================================================================

/**
 * 코드 실행 (.ksj 또는 한국어 워크플로우 .md, AST 또는 VM)
 */
function runCode() {
    if (!interpreter) {
        appendOutput('인터프리터가 초기화되지 않았습니다.', 'error');
        return;
    }

    const code = editor.getValue();
    if (!code.trim()) {
        appendOutput('코드를 입력해주세요.', 'info');
        return;
    }

    try {
        appendRunDivider();

        // 실행 간 변수·함수 상태 누수 방지
        interpreter.reset();

        let result = '';
        if (currentMode === 'workflow') {
            if (currentEngine === 'vm') {
                if (typeof interpreter.evaluateWorkflowVm === 'function') {
                    result = interpreter.evaluateWorkflowVm(code, workflowSchemaJson);
                } else {
                    appendOutput(
                        '⚠️ 현재 WASM 모듈이 evaluateWorkflowVm을 지원하지 않아 AST 평가기로 실행합니다.',
                        'warning'
                    );
                    result = interpreter.evaluateWorkflow(code, workflowSchemaJson);
                }
            } else {
                result = interpreter.evaluateWorkflow(code, workflowSchemaJson);
            }
        } else {
            if (currentEngine === 'vm') {
                if (typeof interpreter.evaluateVm === 'function') {
                    result = interpreter.evaluateVm(code);
                } else {
                    appendOutput(
                        '⚠️ 현재 WASM 모듈이 evaluateVm을 지원하지 않아 AST 평가기로 실행합니다.',
                        'warning'
                    );
                    result = interpreter.evaluate(code);
                }
            } else {
                result = interpreter.evaluate(code);
            }
        }

        if (result.startsWith('ERROR: ')) {
            appendOutput(result, 'error');
            if (
                currentMode === 'workflow' &&
                typeof interpreter.compileWorkflow === 'function' &&
                (result.includes('[AMBIGUITY_ERROR]') || result.includes('[UNKNOWN_VERB_ERROR]'))
            ) {
                try {
                    const report = JSON.parse(interpreter.compileWorkflow(code, workflowSchemaJson));
                    renderWorkflowCompileReport(report);
                    if (result.includes('[UNKNOWN_VERB_ERROR]')) {
                        appendOutput('💡 팁: 상단의 "🔧 오타 교정" 버튼으로 안전한 동사 오타를 자동 수정할 수 있습니다.', 'info');
                    }
                } catch (compileErr) {
                    console.warn('Auto workflow diagnostics failed:', compileErr);
                }
            }
        } else if (result === '') {
            appendOutput('(실행 완료 - 반환값 없음)', 'info');
        } else {
            result.split('\n').forEach((line) => appendOutput(line, 'success'));
        }
    } catch (error) {
        appendOutput(`실행 오류: ${error.message}`, 'error');
        console.error('Runtime error:', error);
    }
}

/**
 * 인터프리터 환경 수동 초기화
 */
function resetInterpreter() {
    if (!interpreter) return;

    interpreter.reset();
    appendOutput('✨ 환경이 초기화되었습니다.', 'info');
}

// ============================================================================
// 워크플로우 변환 미리보기 & 오타 교정
// ============================================================================

/**
 * 워크플로우 컴파일 미리보기 및 Layer 2 중의성 진단 표시
 */
function previewWorkflowCompilation() {
    if (!interpreter) {
        appendOutput('인터프리터가 초기화되지 않았습니다.', 'error');
        return;
    }
    if (typeof interpreter.compileWorkflow !== 'function') {
        appendOutput('현재 WASM 모듈이 compileWorkflow를 지원하지 않습니다.', 'error');
        return;
    }

    const markdown = editor.getValue();
    if (!markdown.trim()) {
        appendOutput('워크플로우 문서를 입력해주세요.', 'info');
        return;
    }

    try {
        appendRunDivider();
        const rawJson = interpreter.compileWorkflow(markdown, workflowSchemaJson);
        const parsed = JSON.parse(rawJson);
        renderWorkflowCompileReport(parsed);
    } catch (error) {
        appendOutput(`변환 미리보기 오류: ${error.message}`, 'error');
        console.error('Workflow compile preview error:', error);
    }
}

/**
 * compileWorkflow 결과 카드 렌더링
 * @param {Record<string, any>} report
 */
function renderWorkflowCompileReport(report) {
    removePlaceholder();

    const card = document.createElement('div');
    card.className = 'workflow-card';

    const header = document.createElement('div');
    header.className = 'workflow-card-header';

    const title = document.createElement('span');
    title.className = 'workflow-card-title';
    title.textContent = '🔍 한국어 워크플로우 변환 미리보기';

    const outcome = String(report.outcome || 'UNKNOWN');
    const badge = document.createElement('span');
    badge.className = 'outcome-badge';
    if (outcome === 'COMPILED') {
        badge.classList.add('outcome-compiled');
    } else if (outcome === 'IGNORED_PROSE' || outcome === 'QUALITATIVE_EFFECT') {
        badge.classList.add('outcome-warning');
    } else {
        badge.classList.add('outcome-error');
    }
    badge.textContent = outcome;

    header.append(title, badge);
    card.appendChild(header);

    // 구조화된 diagnostics 또는 errors 표시
    const diagnostics = Array.isArray(report.diagnostics) ? report.diagnostics : [];
    const errors = Array.isArray(report.errors) ? report.errors : [];
    if (diagnostics.length > 0 || errors.length > 0) {
        const list = document.createElement('ul');
        list.className = 'workflow-list';

        if (diagnostics.length > 0) {
            diagnostics.forEach((d) => {
                const item = document.createElement('li');
                item.className = 'workflow-list-item is-error';
                const lineNum = d.md_line ?? d.mdLine ?? '?';
                const code = d.code ? `[${d.code}] ` : '';
                item.textContent = `줄 ${lineNum}: ${code}${d.message || ''}`;
                list.appendChild(item);
            });
        } else {
            errors.forEach((err) => {
                const item = document.createElement('li');
                item.className = 'workflow-list-item is-error';
                item.textContent = String(err);
                list.appendChild(item);
            });
        }
        card.appendChild(list);
    }

    // 경고 표시
    const warnings = Array.isArray(report.warnings) ? report.warnings : [];
    if (warnings.length > 0) {
        const warnList = document.createElement('ul');
        warnList.className = 'workflow-list';
        warnings.forEach((w) => {
            const item = document.createElement('li');
            item.className = 'workflow-list-item is-warning';
            item.textContent = `⚠️ ${w}`;
            warnList.appendChild(item);
        });
        card.appendChild(warnList);
    }

    // 선언된 제약 문장 표시
    const constraints = Array.isArray(report.constraints) ? report.constraints : [];
    if (constraints.length > 0) {
        const cLabel = document.createElement('div');
        cLabel.className = 'candidate-label';
        cLabel.textContent = `감지된 제약 규칙 (${constraints.length}건)`;
        card.appendChild(cLabel);

        const cList = document.createElement('ul');
        cList.className = 'workflow-list';
        constraints.forEach((c) => {
            const item = document.createElement('li');
            item.className = 'workflow-list-item';
            const lineNum = c.md_line ?? c.mdLine ?? '?';
            const raw = c.raw_sentence ?? c.rawSentence ?? '';
            item.textContent = `🔒 [${c.kind || 'constraint'}] 줄 ${lineNum} (대상: ${c.target || '*'}) — ${raw}`;
            cList.appendChild(item);
        });
        card.appendChild(cList);
    }

    // 변환된 KSJ 코드 미리보기
    if (typeof report.ksj_code === 'string' && report.ksj_code.trim()) {
        const codeLabel = document.createElement('div');
        codeLabel.className = 'candidate-label';
        codeLabel.textContent = '변환된 KingSejong (.ksj) 코드';
        const pre = document.createElement('pre');
        pre.className = 'workflow-code-pre';
        pre.textContent = report.ksj_code;
        card.append(codeLabel, pre);
    } else if (outcome === 'IGNORED_PROSE') {
        const note = document.createElement('div');
        note.className = 'output-line output-warning';
        note.textContent = '절차 게이트(## 절차 등) 안의 실행 문장이 없어 변환된 코드가 없습니다.';
        card.appendChild(note);
    }

    // Layer 2 중의성 해소 후보 카드
    if (report.disambiguation && Array.isArray(report.disambiguation.candidates)) {
        renderDisambiguationSection(card, report.disambiguation);
    }

    elements.output.appendChild(card);
    elements.output.scrollTop = elements.output.scrollHeight;
}

/**
 * Layer 2 중의성 후보 카드 섹션 렌더링
 * @param {HTMLElement} parentCard
 * @param {Record<string, any>} disambig
 */
function renderDisambiguationSection(parentCard, disambig) {
    const kind = disambig.ambiguity_kind ?? disambig.ambiguityKind ?? 'ambiguity';
    const originalSentence = disambig.original_sentence ?? disambig.originalSentence ?? '';

    const sectionTitle = document.createElement('div');
    sectionTitle.className = 'candidate-label';
    sectionTitle.textContent = `Layer 2 중의성 후보 (${kind}) — 원문: ${originalSentence}`;
    parentCard.appendChild(sectionTitle);

    disambig.candidates.forEach((candidate) => {
        const cCard = document.createElement('div');
        cCard.className = 'candidate-card';

        const cHeader = document.createElement('div');
        cHeader.className = 'candidate-header';

        const cTitle = document.createElement('span');
        cTitle.className = 'candidate-title';
        cTitle.textContent = `${candidate.id || '후보'}: ${candidate.interpretation || ''}`;

        const applyBtn = document.createElement('button');
        applyBtn.type = 'button';
        applyBtn.className = 'btn btn-accent btn-sm';
        applyBtn.textContent = '이 문장으로 적용';
        applyBtn.addEventListener('click', () => {
            applyDisambiguationCandidate(originalSentence, candidate);
        });

        cHeader.append(cTitle, applyBtn);
        cCard.appendChild(cHeader);

        const rewritten = candidate.rewritten_sentence ?? candidate.rewrittenSentence ?? '';
        if (rewritten) {
            const rwLabel = document.createElement('div');
            rwLabel.className = 'candidate-label';
            rwLabel.textContent = '명확화 문장';
            const rwPre = document.createElement('pre');
            rwPre.className = 'workflow-code-pre';
            rwPre.textContent = rewritten;
            cCard.append(rwLabel, rwPre);
        }

        const previewKsj = candidate.preview_ksj ?? candidate.previewKsj ?? '';
        if (previewKsj) {
            const ksjLabel = document.createElement('div');
            ksjLabel.className = 'candidate-label';
            ksjLabel.textContent = '예상 KSJ 코드';
            const ksjPre = document.createElement('pre');
            ksjPre.className = 'workflow-code-pre';
            ksjPre.textContent = previewKsj;
            cCard.append(ksjLabel, ksjPre);
        }

        parentCard.appendChild(cCard);
    });
}

/**
 * 선택한 중의성 해소 문장을 에디터에 반영
 * @param {string} originalSentence
 * @param {Record<string, any>} candidate
 */
function applyDisambiguationCandidate(originalSentence, candidate) {
    const rewritten = candidate.rewritten_sentence ?? candidate.rewrittenSentence ?? '';
    if (!rewritten || !originalSentence) {
        appendOutput('적용할 재작성 문장이 없습니다.', 'warning');
        return;
    }

    const source = editor.getValue();
    const lines = source.split('\n');
    const targetIdx = lines.findIndex((line) => line.includes(originalSentence));

    if (targetIdx === -1) {
        appendOutput('에디터에서 해당 원문 줄을 찾지 못했습니다. 문서가 이미 수정되었을 수 있습니다.', 'warning');
        return;
    }

    const line = lines[targetIdx];
    const hasListMarker = /^\s*(?:\d+\.|[-*])\s+/.test(rewritten);
    if (hasListMarker) {
        const leadingIndentMatch = line.match(/^(\s*)/);
        const leadingIndent = leadingIndentMatch ? leadingIndentMatch[1] : '';
        if (rewritten.includes('\n')) {
            lines[targetIdx] = rewritten
                .split('\n')
                .map((subLine) => (leadingIndent ? `${leadingIndent}${subLine}` : subLine))
                .join('\n');
        } else {
            lines[targetIdx] = `${leadingIndent}${rewritten}`;
        }
    } else {
        lines[targetIdx] = line.replace(originalSentence, rewritten);
    }

    editor.setValue(lines.join('\n'));
    appendOutput(
        `✅ 후보 ${candidate.id || ''} 적용 완료 — '▶️ 실행' 또는 '🔍 변환 미리보기'로 결과를 확인하세요.`,
        'success'
    );
}

/**
 * 워크플로우 안전 오타 자동 교정 (fmt --fix)
 */
function fixWorkflowDocument() {
    if (!interpreter) {
        appendOutput('인터프리터가 초기화되지 않았습니다.', 'error');
        return;
    }
    if (typeof interpreter.fixWorkflow !== 'function') {
        appendOutput('현재 WASM 모듈이 오타 자동 교정(fixWorkflow)을 지원하지 않습니다.', 'warning');
        return;
    }

    const markdown = editor.getValue();
    if (!markdown.trim()) {
        appendOutput('교정할 워크플로우 문서를 입력해주세요.', 'info');
        return;
    }

    try {
        appendRunDivider();
        const rawJson = interpreter.fixWorkflow(markdown, workflowSchemaJson);
        const res = JSON.parse(rawJson);

        if (res.error) {
            appendOutput(`오타 교정 오류: ${res.error}`, 'error');
            return;
        }

        const appliedFixes = Number(res.applied_fixes ?? res.appliedFixes ?? 0);
        const fixedDocument = res.fixed_document ?? res.fixedDocument ?? '';
        const notices = Array.isArray(res.notices) ? res.notices : [];
        const warnings = Array.isArray(res.warnings) ? res.warnings : [];

        if (appliedFixes > 0 && fixedDocument) {
            editor.setValue(fixedDocument);
            appendOutput(`🔧 안전한 오타 ${appliedFixes}건을 자동 교정했습니다.`, 'success');
        } else {
            appendOutput('🔧 자동 교정할 안전한 오타가 없습니다.', 'info');
        }

        notices.forEach((n) => appendOutput(`• ${n}`, 'info'));
        warnings.forEach((w) => appendOutput(`⚠️ [차단/경고] ${w}`, 'warning'));
    } catch (error) {
        appendOutput(`오타 교정 실패: ${error.message}`, 'error');
        console.error('fixWorkflow error:', error);
    }
}

// ============================================================================
// 예제 관리 (Zero-XSS)
// ============================================================================

const FILTER_OPTIONS = [
    { id: 'all', label: '전체' },
    { id: 'ksj', label: 'KingSejong (.ksj)' },
    { id: 'workflow', label: '워크플로우 (.md)' },
];

/**
 * 예제 필터 탭 렌더링
 */
function renderExampleFilters() {
    if (!elements.exampleFilters) return;

    const buttons = FILTER_OPTIONS.map((opt) => {
        const btn = document.createElement('button');
        btn.type = 'button';
        btn.className = `filter-tab${currentExampleFilter === opt.id ? ' active' : ''}`;
        btn.textContent = opt.label;
        btn.addEventListener('click', () => {
            currentExampleFilter = opt.id;
            renderExampleFilters();
            renderExamples();
        });
        return btn;
    });

    elements.exampleFilters.replaceChildren(...buttons);
}

/**
 * 예제 목록 렌더링
 */
function renderExamples() {
    const filtered = examples.filter((ex) => {
        if (currentExampleFilter === 'all') return true;
        return ex.mode === currentExampleFilter;
    });

    const items = filtered.map((example, index) => {
        const item = document.createElement('div');
        item.className = 'example-item';

        const headerRow = document.createElement('div');
        headerRow.className = 'example-header-row';

        const titleEl = document.createElement('div');
        titleEl.className = 'example-title';
        titleEl.textContent = `${index + 1}. ${example.title}`;

        const badgesEl = document.createElement('div');
        badgesEl.className = 'example-badges';

        const modeBadge = document.createElement('span');
        const isWorkflow = example.mode === 'workflow';
        modeBadge.className = `example-badge ${isWorkflow ? 'example-badge-workflow' : 'example-badge-ksj'}`;
        modeBadge.textContent = isWorkflow ? '워크플로우 .md' : 'KSJ';
        badgesEl.appendChild(modeBadge);

        if (example.category) {
            const catBadge = document.createElement('span');
            catBadge.className = 'example-badge example-badge-category';
            catBadge.textContent = example.category;
            badgesEl.appendChild(catBadge);
        }

        headerRow.append(titleEl, badgesEl);

        const descEl = document.createElement('div');
        descEl.className = 'example-description';
        descEl.textContent = example.description;

        const previewEl = document.createElement('pre');
        previewEl.className = 'example-preview';
        const previewText = example.code.length > 140
            ? `${example.code.substring(0, 140)}...`
            : example.code;
        previewEl.textContent = previewText;

        item.append(headerRow, descEl, previewEl);
        item.addEventListener('click', () => {
            loadExample(example);
        });

        return item;
    });

    elements.examplesList.replaceChildren(...items);
}

/**
 * 예제 로드
 * @param {{ title: string, mode?: string, code: string }} example
 */
function loadExample(example) {
    if (interpreter) {
        interpreter.reset();
    }

    syncModeUi(example.mode === 'workflow' ? 'workflow' : 'ksj');
    editor.setValue(example.code);
    const loadMessage = example.hint
        ? `예제 '${example.title}' 이(가) 로드되었습니다.\n${example.hint}`
        : `예제 '${example.title}' 이(가) 로드되었습니다. 실행(Ctrl+Enter)을 눌러보세요.`;
    clearOutput(loadMessage);
    closeExamplesModal();
}

/**
 * 예제 모달 열기
 */
function openExamplesModal() {
    elements.examplesModal.classList.add('active');
}

/**
 * 예제 모달 닫기
 */
function closeExamplesModal() {
    elements.examplesModal.classList.remove('active');
}

// ============================================================================
// 이벤트 리스너
// ============================================================================

/**
 * 이벤트 리스너 설정
 */
function setupEventListeners() {
    elements.runBtn.addEventListener('click', runCode);
    elements.compilePreviewBtn.addEventListener('click', previewWorkflowCompilation);
    elements.fixBtn.addEventListener('click', fixWorkflowDocument);
    elements.clearBtn.addEventListener('click', () => clearOutput());
    elements.resetBtn.addEventListener('click', resetInterpreter);
    elements.examplesBtn.addEventListener('click', openExamplesModal);
    elements.closeModal.addEventListener('click', closeExamplesModal);

    elements.modeSelect.addEventListener('change', (e) => {
        const nextMode = e.target.value === 'workflow' ? 'workflow' : 'ksj';
        const defaultKsj = examples.find((ex) => ex.mode === 'ksj');
        const defaultWorkflow = examples.find((ex) => ex.mode === 'workflow');
        const currentValue = editor ? editor.getValue() : '';

        syncModeUi(nextMode);

        // 기본 스타터 코드가 그대로 남아 있는 상태에서 모드를 전환하면 해당 모드의 기본 예제로 자연스럽게 전환한다
        if (nextMode === 'workflow' && defaultKsj && defaultWorkflow && currentValue === defaultKsj.code) {
            editor.setValue(defaultWorkflow.code);
            clearOutput(`한국어 워크플로우(.md) 모드로 전환하고 기본 예제 '${defaultWorkflow.title}'을(를) 불러왔습니다.`);
        } else if (nextMode === 'ksj' && defaultKsj && defaultWorkflow && currentValue === defaultWorkflow.code) {
            editor.setValue(defaultKsj.code);
            clearOutput(`KingSejong(.ksj) 모드로 전환하고 기본 예제 '${defaultKsj.title}'을(를) 불러왔습니다.`);
        }
    });

    elements.engineSelect.addEventListener('change', (e) => {
        syncEngineUi(e.target.value);
    });

    elements.examplesModal.addEventListener('click', (e) => {
        if (e.target === elements.examplesModal) {
            closeExamplesModal();
        }
    });

    document.addEventListener('keydown', (e) => {
        if (e.key === 'Escape') {
            closeExamplesModal();
        }
    });
}

// ============================================================================
// 앱 시작
// ============================================================================

initialize().catch((error) => {
    console.error('Initialization failed:', error);
});
