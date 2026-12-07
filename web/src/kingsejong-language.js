/**
 * Monaco Editor용 KingSejong (.ksj) 및 한국어 워크플로우 (.md) 구문 강조·편집 설정
 */

const KSJ_KEYWORDS = [
    '만약', '아니면', '반복', '번', '반복한다', '동안',
    '각각', '각각에', '대해', '에',
    '부터', '까지', '미만', '초과', '이하', '이상', '씩',
    '중단', '계속',
    '함수', '비동기', '대기', '반환', '반환한다', '가져오기',
    '클래스', '생성자', '자신', '상속', '상위', '공개', '비공개',
    '시도', '오류', '마지막', '던지다', '던지기',
    '그리고', '또는', '참', '거짓', '없음',
    '하고', '하라', 'when',
];

const KSJ_TYPE_KEYWORDS = [
    '정수', '실수', '문자', '문자열', '논리', '배열', '딕셔너리', '사전', '객체',
];

const KSJ_BUILTINS = [
    '출력', '오류_출력', '입력', '타입', '길이',
    '추가', '덧붙인다', '걸러낸다', '변환한다', '축약한다',
    '정렬한다', '뒤집는다', '역순으로_나열한다', '포함하는가', '찾다',
    '합계', '평균', '최댓값', '최솟값',
    '문자코드', '코드문자', '명령줄_인자',
    'assert_같음', 'assert_다름', 'assert_근사', '판단한다',
];

const KSJ_OPERATORS = [
    '->', '=', '==', '!=', '<=', '>=', '<', '>',
    '+', '-', '*', '/', '%',
    '&&', '||', '!', '&', '|', '^', '~', '<<', '>>',
];

const IDENTIFIER_RE = /[\uAC00-\uD7A3\u1100-\u11FF\u3130-\u318Fa-zA-Z_][\uAC00-\uD7A3\u1100-\u11FF\u3130-\u318Fa-zA-Z0-9_]*/;

const KSJ_SHARED_TOKENIZER = {
    keywords: KSJ_KEYWORDS,
    typeKeywords: KSJ_TYPE_KEYWORDS,
    builtins: KSJ_BUILTINS,
    operators: KSJ_OPERATORS,
    symbols: /[=><!~?:&|+\-*/^%]+/,
    escapes: /\\(?:[abfnrtv\\"']|x[0-9A-Fa-f]{1,4}|u[0-9A-Fa-f]{4}|U[0-9A-Fa-f]{8})/,

    tokenizer: {
        root: [
            { include: '@whitespace' },

            // 패턴 매칭 화살표
            [/->/, 'operator'],

            // 구분자 및 괄호
            [/[{}()\[\]]/, '@brackets'],
            [/[;,.]/, 'delimiter'],

            // 숫자 리터럴 (16진수, 2진수, 실수/지수, 정수)
            [/0[xX][0-9a-fA-F]+/, 'number.hex'],
            [/0[bB][01]+/, 'number.binary'],
            [/\d+\.\d+([eE][+-]?\d+)?/, 'number.float'],
            [/\d+[eE][+-]?\d+/, 'number.float'],
            [/\d+/, 'number'],

            // 문자열 리터럴 (보간 지원)
            [/"/, { token: 'string.quote', bracket: '@open', next: '@stringDouble' }],
            [/'/, { token: 'string.quote', bracket: '@open', next: '@stringSingle' }],

            // 연산자
            [/@symbols/, {
                cases: {
                    '@operators': 'operator',
                    '@default': '',
                },
            }],

            // 식별자·키워드·타입·내장 함수
            [IDENTIFIER_RE, {
                cases: {
                    '@keywords': 'keyword',
                    '@typeKeywords': 'type',
                    '@builtins': 'predefined',
                    '@default': 'identifier',
                },
            }],
        ],

        whitespace: [
            [/[ \t\r\n]+/, 'white'],
            [/#.*$/, 'comment'],
            [/\/\*/, 'comment', '@comment'],
        ],

        comment: [
            [/[^/*]+/, 'comment'],
            [/\/\*/, 'comment', '@push'],
            [/\*\//, 'comment', '@pop'],
            [/[/*]/, 'comment'],
        ],

        stringDouble: [
            [/\$\{/, { token: 'delimiter.bracket', next: '@interpolation' }],
            [/[^\\"$]+/, 'string'],
            [/\$[^{"\\]*/, 'string'],
            [/@escapes/, 'string.escape'],
            [/\\./, 'string.escape.invalid'],
            [/"/, { token: 'string.quote', bracket: '@close', next: '@pop' }],
        ],

        stringSingle: [
            [/\$\{/, { token: 'delimiter.bracket', next: '@interpolation' }],
            [/[^\\'$]+/, 'string'],
            [/\$[^{'\\]*/, 'string'],
            [/@escapes/, 'string.escape'],
            [/\\./, 'string.escape.invalid'],
            [/'/, { token: 'string.quote', bracket: '@close', next: '@pop' }],
        ],

        interpolation: [
            [/\}/, { token: 'delimiter.bracket', next: '@pop' }],
            { include: '@root' },
        ],
    },
};

const WORKFLOW_LANGUAGE_DEF = {
    defaultToken: '',
    keywords: [
        '만약', '아니면', '마다', '동안', '때까지',
        '이다', '아니다', '판단한다', '적용한다', '걸러낸다',
        '반환한다', '돌려준다', '출력한다',
    ],
    escapes: /\\(?:[\\"']|n|t|r)/,

    tokenizer: {
        root: [
            // 절차 게이트 헤딩 (## 절차, ## ~하기, ## ~할 때:)
            [/^#{1,6}\s+.*(?:절차|하기|때:).*$/, 'keyword'],

            // 일반 마크다운 헤딩
            [/^#{1,6}\s+.*$/, 'type'],

            // 코드 펜스 시작 (```ksj 또는 ```)
            [/^```+\s*(?:ksj|kingsejong)?\s*$/, { token: 'tag', next: '@codeblock' }],
            [/^```+.*$/, { token: 'tag', next: '@plainCodeblock' }],

            // 마크다운 표 구분선 및 파이프
            [/^\|(?:\s*:?-+:?\s*\|)+\s*$/, 'delimiter'],
            [/\|/, 'delimiter'],

            // 목록 기호 (-, *, 1.)
            [/^\s*(?:[-*]|\d+\.)\s+/, 'operator'],

            // 복합 워크플로우 키워드/어구
            [/그렇지 않으면/, 'keyword'],
            [/해서는 안 된다/, 'keyword'],
            [/하지 않는다/, 'keyword'],
            [/안 된다/, 'keyword'],
            [/할 때:/, 'keyword'],
            [/하려면:/, 'keyword'],

            // 주석
            [/#.*$/, 'comment'],

            // 문자열
            [/"/, { token: 'string.quote', next: '@wfStringDouble' }],
            [/'/, { token: 'string.quote', next: '@wfStringSingle' }],

            // 숫자
            [/0[xX][0-9a-fA-F]+/, 'number.hex'],
            [/0[bB][01]+/, 'number.binary'],
            [/\d+(?:\.\d+)?/, 'number'],

            // 단어 및 키워드
            [IDENTIFIER_RE, {
                cases: {
                    '@keywords': 'keyword',
                    '@default': 'identifier',
                },
            }],
        ],

        codeblock: [
            [/^```+\s*$/, { token: 'tag', next: '@pop' }],
            { include: '@ksjInFence' },
        ],

        ksjInFence: [
            [/#.*$/, 'comment'],
            [/\/\*/, 'comment', '@fenceComment'],
            [/->/, 'operator'],
            [/[{}()\[\]]/, '@brackets'],
            [/0[xX][0-9a-fA-F]+/, 'number.hex'],
            [/0[bB][01]+/, 'number.binary'],
            [/\d+(?:\.\d+)?/, 'number'],
            [/"/, { token: 'string.quote', next: '@wfStringDouble' }],
            [/'/, { token: 'string.quote', next: '@wfStringSingle' }],
            [IDENTIFIER_RE, {
                cases: {
                    '@ksjKeywords': 'keyword',
                    '@ksjTypes': 'type',
                    '@ksjBuiltins': 'predefined',
                    '@default': 'identifier',
                },
            }],
        ],

        fenceComment: [
            [/[^/*]+/, 'comment'],
            [/\*\//, 'comment', '@pop'],
            [/[/*]/, 'comment'],
        ],

        plainCodeblock: [
            [/^```+\s*$/, { token: 'tag', next: '@pop' }],
            [/.*$/, 'string'],
        ],

        wfStringDouble: [
            [/[^\\"]+/, 'string'],
            [/@escapes/, 'string.escape'],
            [/"/, { token: 'string.quote', next: '@pop' }],
        ],

        wfStringSingle: [
            [/[^\\']+/, 'string'],
            [/@escapes/, 'string.escape'],
            [/'/, { token: 'string.quote', next: '@pop' }],
        ],
    },

    ksjKeywords: KSJ_KEYWORDS,
    ksjTypes: KSJ_TYPE_KEYWORDS,
    ksjBuiltins: KSJ_BUILTINS,
};

/**
 * Monaco Editor에 `kingsejong` 및 `kingsejong-workflow` 언어를 등록합니다.
 * 이미 등록된 언어는 중복 등록하지 않습니다.
 *
 * @param {typeof import('monaco-editor')} monaco
 */
export function registerKingSejongLanguages(monaco) {
    const registered = new Set(monaco.languages.getLanguages().map((lang) => lang.id));

    if (!registered.has('kingsejong')) {
        monaco.languages.register({
            id: 'kingsejong',
            extensions: ['.ksj'],
            aliases: ['KingSejong', 'ksj'],
        });

        monaco.languages.setLanguageConfiguration('kingsejong', {
            comments: {
                lineComment: '#',
                blockComment: ['/*', '*/'],
            },
            brackets: [
                ['{', '}'],
                ['[', ']'],
                ['(', ')'],
            ],
            autoClosingPairs: [
                { open: '{', close: '}' },
                { open: '[', close: ']' },
                { open: '(', close: ')' },
                { open: '"', close: '"', notIn: ['string'] },
                { open: "'", close: "'", notIn: ['string'] },
                { open: '/*', close: ' */', notIn: ['string'] },
            ],
            surroundingPairs: [
                { open: '{', close: '}' },
                { open: '[', close: ']' },
                { open: '(', close: ')' },
                { open: '"', close: '"' },
                { open: "'", close: "'" },
            ],
            indentationRules: {
                increaseIndentPattern: /^.*\{[^}"']*$/,
                decreaseIndentPattern: /^\s*\}/,
            },
        });

        monaco.languages.setMonarchTokensProvider('kingsejong', KSJ_SHARED_TOKENIZER);
    }

    if (!registered.has('kingsejong-workflow')) {
        monaco.languages.register({
            id: 'kingsejong-workflow',
            extensions: ['.md'],
            aliases: ['KingSejong Workflow', 'kingsejong-workflow'],
        });

        monaco.languages.setLanguageConfiguration('kingsejong-workflow', {
            comments: {
                lineComment: '#',
            },
            brackets: [
                ['{', '}'],
                ['[', ']'],
                ['(', ')'],
            ],
            autoClosingPairs: [
                { open: '{', close: '}' },
                { open: '[', close: ']' },
                { open: '(', close: ')' },
                { open: '"', close: '"', notIn: ['string'] },
                { open: "'", close: "'", notIn: ['string'] },
                { open: '`', close: '`', notIn: ['string'] },
            ],
            surroundingPairs: [
                { open: '{', close: '}' },
                { open: '[', close: ']' },
                { open: '(', close: ')' },
                { open: '"', close: '"' },
                { open: "'", close: "'" },
                { open: '`', close: '`' },
            ],
        });

        monaco.languages.setMonarchTokensProvider('kingsejong-workflow', WORKFLOW_LANGUAGE_DEF);
    }
}
