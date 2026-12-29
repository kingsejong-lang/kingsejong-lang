#!/usr/bin/env node
// 배포물에 묶이는 npm 패키지의 라이선스를 설치된 폴더에서 모아 한 파일로 쓴다.
//
//   node scripts/third-party-licenses.mjs <패키지 폴더> <출력 파일> [--roots 이름,…] [--notices 파일] [--fallback 파일]
//
//   --roots     의존성을 따라가기 시작할 패키지. 기본값은 package-lock.json 의 dependencies.
//               '이름!' 은 그 패키지만 넣고 의존성은 따라가지 않는다
//   --notices   출력의 맨 앞에 넣을 파일
//   --fallback  라이선스 파일이 없는 패키지의 전문을 찾을 고지 파일(확인 이름이 npm:<이름> 인 절).
//               기본값은 이 저장소의 THIRD_PARTY_NOTICES.md
//
// 전문을 찾지 못한 패키지가 하나라도 있으면 출력 파일을 만들지 않고 종료 코드 1 로 끝난다.
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { parseArgs } from 'node:util';

const DEFAULT_FALLBACK = fileURLToPath(new URL('../THIRD_PARTY_NOTICES.md', import.meta.url));
const RULE = '='.repeat(78);

/** 잠금 파일에서 from 이 부르는 name 의 위치. 가장 가까운 node_modules 부터 찾는다(node 와 같은 규칙) */
function locate(packages, from, name) {
    for (let base = from; base; base = base.slice(0, Math.max(0, base.lastIndexOf('/node_modules/')))) {
        if (packages[`${base}/node_modules/${name}`]) return `${base}/node_modules/${name}`;
    }
    if (packages[`node_modules/${name}`]) return `node_modules/${name}`;
    throw new Error(`잠금 파일에 없는 패키지입니다: ${name}`);
}

/** roots 에서 dependencies 를 따라가 닿는 패키지의 위치를 이름순으로 돌려준다 */
function reachable(packages, roots) {
    const found = new Set();
    const queue = roots.map((root) => ({ from: '', name: root.replace(/!$/, ''), alone: root.endsWith('!') }));
    for (const { from, name, alone } of queue) {
        const key = locate(packages, from, name);
        if (found.has(key)) continue;
        found.add(key);
        if (!alone) queue.push(...Object.keys(packages[key].dependencies ?? {}).map((n) => ({ from: key, name: n })));
    }
    return [...found].sort();
}

/** 고지 파일에서 확인 이름이 id 인 절의 코드 블록 내용. 없으면 빈 문자열 */
function noticeText(markdown, id) {
    const text = [];
    let fence = '';
    let wanted = false;
    for (const line of markdown.split(/\r?\n/)) {
        const [, mark, info] = /^(~{3,}|`{3,})(.*)$/.exec(line) ?? [];
        if (fence) {
            if (mark?.startsWith(fence) && !info.trim()) fence = '';
            else if (wanted) text.push(line);
        } else if (mark) {
            fence = mark;
        } else if (line.startsWith('## ')) {
            wanted = false;
        } else if (line.startsWith('- 확인 이름:')) {
            wanted = line.includes(`\`${id}\``);
        }
    }
    return text.join('\n').trim();
}

/** 패키지 폴더의 라이선스와 고지 파일 내용. 라이선스 전문이 없으면 빈 문자열 */
function licenseText(folder, name, fallback) {
    const read = (pattern) => (fs.existsSync(folder) ? fs.readdirSync(folder, { withFileTypes: true }) : [])
        .filter((entry) => entry.isFile() && pattern.test(entry.name))
        .map((entry) => entry.name)
        .sort()
        .map((file) => fs.readFileSync(path.join(folder, file), 'utf8').trim())
        .filter(Boolean);
    const licenses = read(/^(licen[cs]e|copying)/i);
    if (!licenses.length) licenses.push(noticeText(fallback, `npm:${name}`));
    return licenses[0] && [...licenses, ...read(/^(notice|third-?party)/i)].join('\n\n');
}

function main() {
    const option = { type: 'string' };
    const { values, positionals } = parseArgs({
        allowPositionals: true,
        options: { roots: option, notices: option, fallback: option },
    });
    if (positionals.length !== 2) throw new Error('패키지 폴더와 출력 파일을 적으세요');
    const [dir, out] = positionals;

    const { packages } = JSON.parse(fs.readFileSync(path.join(dir, 'package-lock.json'), 'utf8'));
    const notices = values.notices ? fs.readFileSync(values.notices, 'utf8').trim() : '';
    const fallback = values.fallback || fs.existsSync(DEFAULT_FALLBACK)
        ? fs.readFileSync(values.fallback ?? DEFAULT_FALLBACK, 'utf8') : '';

    const keys = reachable(packages, values.roots?.split(',') ?? Object.keys(packages[''].dependencies ?? {}));
    if (!keys.length) throw new Error('모을 패키지가 없습니다. --roots 로 고르거나 dependencies 에 적으세요');

    const missing = [];
    const parts = keys.map((key) => {
        // 별칭으로 설치한 패키지는 잠금 파일의 name 이 진짜 이름이다
        const { name = key.slice(key.lastIndexOf('node_modules/') + 13), version, license } = packages[key];
        const text = licenseText(path.join(dir, key), name, fallback);
        if (!text) missing.push(`${name}@${version}`);
        return `${RULE}\n${name} ${version} (${license ?? '표기 없음'})\n${RULE}\n\n${text}`;
    });
    if (missing.length) throw new Error(`라이선스 파일이 없습니다: ${missing.join(', ')}`);

    fs.mkdirSync(path.dirname(out), { recursive: true });
    fs.writeFileSync(out, `${[notices, ...parts].filter(Boolean).join('\n\n')}\n`);
    console.log(`제3자 라이선스: 패키지 ${keys.length}개`);
}

try {
    main();
} catch (error) {
    console.error(`에러: ${error.message}`);
    process.exitCode = 1;
}
