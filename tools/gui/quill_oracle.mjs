// Runs the prototype's own Quill script (docs/design/gui/prototype.html: calcEval, qScore,
// qCommands and quillResults, with APPS, SET and FAMS) and writes what it answers to
// tests/unit/user/data/quill_oracle.txt, the oracle of T16 in tests/unit/user/desktop/quill_tests.cpp.
//
//   node tools/gui/quill_oracle.mjs           write the file
//   node tools/gui/quill_oracle.mjs --check   fail if the committed file is not what the script makes
//
// Only two things are changed in the prototype's code, both marked below: `qFiles` is empty (files
// wait for M44 B1) and quillResults hands out the three pools it builds from the window list.
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const here = path.dirname(fileURLToPath(import.meta.url));
const root = path.resolve(here, '..', '..');
const prototype = path.join(root, 'docs/design/gui/prototype.html');
const output = path.join(root, 'tests/unit/user/data/quill_oracle.txt');

const lines = fs.readFileSync(prototype, 'utf8').split('\n');

function take(start, end) {
  const first = lines.findIndex(l => l.startsWith(start));
  if (first < 0) throw new Error('prototype has no ' + start);
  if (end === undefined) return lines[first];
  let last = first;
  while (lines[last] !== end) last++;
  return lines.slice(first, last + 1).join('\n');
}

let quillResults = take('function quillResults(', '}');
const patched = quillResults.replace("if (mode === 'calc')", "__pools = { wins, apps, sets }; if (mode === 'calc')");
if (patched === quillResults) throw new Error('quillResults changed: the pool hook has no place');
quillResults = patched;

const apps = take('const APPS = {', '};');
const renderNames = [...apps.matchAll(/render:(render\w+)/g)].map(m => m[1]);

const source = `
${renderNames.map(n => `const ${n} = null;`).join('\n')}
const gameStub = null;
// Handlers qCommands names without calling them.
const showDesktop = null, openOverview = null, emptyTrash = null, shortcuts = null, about = null, sleep = null;
${apps}
${take('const SET = [', '];')}
${take('const SETF =')}
${take('const FAMS =')}
${take('const byApp =')}
const compact = () => false;
let S = {};
let fsTree = {};
let __pools = null;
// Files wait for M44 B1 (design 1.8): the file pool is empty.
const qFiles = () => [];
${take('function calcEval(', '}')}
${take('function qScore(', '}')}
${take('function qCommands(', '}')}
${quillResults}
return {
  APPS, FAMS, SETF, calcEval, qScore, qCommands, quillResults,
  setState(state, trash) { S = state; fsTree = { '/trash': new Array(trash).fill('x') }; },
  pools() { return __pools; },
};
`;
const P = new Function(source)();

const out = [];
const clean = s => {
  if (/[\t\n]/.test(s)) throw new Error('a tab or newline in ' + JSON.stringify(s));
  return s;
};
const emit = (...fields) => out.push(fields.map(f => clean(String(f))).join('\t'));

out.push('# Made by tools/gui/quill_oracle.mjs from docs/design/gui/prototype.html. Do not edit.');
out.push('# score: query, text, qScore(query, text). calc: expression, kind, value, hex, bin.');

// qScore: every query against every text of the scenarios below.
const texts = new Set(['', 'a', 'Files', 'files', 'FILES', 'Show Desktop', 'Go to Workspace 2', 'abc def', 'xaxbxc', 'a b c',
  'Calculator', 'Arithmetic and functions', 'ünï', 'tile half', 'color colour']);
const scoreQueries = ['', 'a', 'f', 'fi', 'files', 'file', 'FILES', 'desk', 'show', 'work', 'work 2', 'to w', 'abc', 'adc', 'acb',
  'bc', 'ace', 'xyz', 'calc', 'cal', 'clr', 'cc', 'tile', 'half', 'colour', 'col', 'thm', 'ws2', 'é', 'ünï', 'ni'];

const scenarios = [];
const window = (id, ws, min, snap) => ({ id, app: P.APPS[id], ws, min, snap });
const files = window('files', 1, false, 'left');
scenarios.push({
  name: 'bare', trash: 0, ctx: { family: 'dusk', mode: 'dark', ws: 1, wsCount: 4, motion: true, wbtn: 'left', tier: 'cpu', wins: [], foc: null, recent: ['terminal', 'settings', 'wickdeep'] },
});
scenarios.push({
  name: 'busy', trash: 3,
  ctx: { family: 'paper', mode: 'light', ws: 2, wsCount: 3, motion: false, wbtn: 'right', tier: 'cpu', foc: files,
    wins: [files, window('terminal', 2, true, null), window('notes', 1, false, null), window('calc', 3, false, 'max')], recent: ['calc', 'terminal', 'files', 'settings', 'wickdeep'] },
});
scenarios.push({
  name: 'maxed', trash: 2,
  ctx: { family: 'hc', mode: 'dark', ws: 1, wsCount: 1, motion: true, wbtn: 'left', tier: 'cpu', foc: null,
    wins: [window('settings', 1, false, 'right')], recent: [] },
});
scenarios[2].ctx.foc = scenarios[2].ctx.wins[0];

// No query whose answer needs a function, pi or a fractional power: Quill's calculator has none
// (design 1.14), and quill_tests.cpp checks that they give no answer.
const queries = [
  '', '   ', 'fi', 'files', 'FILES', 'term', 'ter', 'cal', 'calc', 'set', 'settings', 'sno', 'snap', 'maxi', 'work', 'workspace 2',
  'go to', 'dark', 'ligth', 'thm', 'theme', 'colour', 'wall', 'sleep', 'lock', 'quit', 'tile', 'switch', 'drk', 'es', 'ws', 'ThEmE',
  'move', 'trash', 'empty', 'buttons', 'anim', 'custom', 'about', 'shut', 'restart', 'log', 'app', 'game', 'dock', 'notif',
  '2+2', '(1+2)*3', '2^10', '2 ^ -2', '-2^2', '2^3^2', '0x1F + 1', '0XFF', '0b101', '0B11 * 2', '10 % 3', '-7 % 3', '7 % -3', '5.5 % 2',
  '1/3', '7/2', '12', '1+', 'a*b', '3*4 files', '4 apples', '(2', '2)', '0x', '0b2', '1/0', '5 % 0',
  '>snap', '> ', '>', '>  dark', '=2+2', '= 0xff', '=1/0', '=', '=12', '=7/2', '$ls -la', '$', '@term', '@', '@files', '@zzz',
  '  >theme  ', '>zzzz', 'nothing at all', 'xx',
];

function gather() {
  for (const s of scenarios) {
    P.setState(s.ctx, s.trash);
    P.quillResults('a');
    const pools = P.pools();
    for (const it of [...pools.wins, ...pools.apps, ...pools.sets, ...P.qCommands()]) {
      texts.add(it.name); texts.add(it.desc || ''); texts.add(it.keys || '');
    }
  }
}
gather();
for (const q of scoreQueries) for (const t of texts) emit('score', q, t, P.qScore(q.toLowerCase(), t));

// calcEval. kind: exact (the answer is whole, or has at most six decimals, and below 1e12, so the
// prototype's 12 digits and our exact fractions agree), error (the prototype has no answer),
// unsupported (it answers and Quill's calculator does not: design 1.14).
const calcCases = [
  ['exact', ['1+2', '4 + 66 - (3 / 4)', ' 7 ', '2 * (3 + 4)', '-3 * -(2 + 1)', '+5', '10 - 2 - 3', '8 / 2 / 2', '0.1 + 0.2', '.5 + .5', '1. + 2', '1.5 * 2', '-1 / 8',
    '10 % 3', '-7 % 3', '7 % -3', '-7 % -3', '5.5 % 2', '0.5 % 0.2', '8 % 8', '0 % 5', '7 % 3 * 2', '2 + 7 % 4', '100 % 7 % 3',
    '2^10', '2 ^ 3', '2^-1', '2 ^ -3', '10^0', '0^0', '0^5', '(-2)^3', '(-2)^2', '-2^2', '-2^3', '2^3^2', '2^-1^2', '2^+3', '3^2*2', '2*3^2', '(1/2)^3', '0.5^2', '10^6', '1.5^2', '(1+1)^(2+1)', '2^(1+2)^2',
    '0x1F', '0XFF', '0x10 + 1', '0xdeadbeef', '0b101', '0B11', '0b1111 * 2', '0b0', '0x0', '0xA + 0b1', '(0x10)', '-0x10', '0x10 % 7', '2^0x3', '0b11^2', '1000000000000 - 1',
    '123456789 * 1000', '0.000001', '0.999999', '1234.5678', '-0.5', '12.0',
  ]],
  ['error', ['', '   ', '1+', '+', '*2', '(1', '1)', '()', '1/0', '0/0', '5 % 0', '5 % (2 - 2)', '0^-1', '2^', '^2', '2^^3', '1 2', 'x', '1 + x', '0x', '0b', '0b2', '0xg', '1.2.3', '1..2', '1 + * 2', '.', '1,5', '--', '2 3 4', 'abc']],
  ['unsupported', ['1e3', '2e-2', '2^0.5', '4^0.5', '2^64', '2^100', '2^-100', '2^1000', '9^64', '4294967296 * 4294967296', 'pi', 'pi * 2', 'e', 'sqrt(16)', 'abs(-3)', 'sin(0)', 'ln(1)', 'log(100)', 'floor(2.5)', 'ceil(2.5)', 'round(2.5)', 'cos(0)', 'tan(0)', '9223372036854775808']],
];
const safe = v => Number.isSafeInteger(v) && v >= 0;
for (const [kind, list] of calcCases) {
  for (const expr of list) {
    const v = P.calcEval(expr);
    if (kind === 'error') {
      if (v !== null) throw new Error(`${expr}: the prototype answers ${v}`);
      emit('calc', expr, 'error', '', '', '');
      continue;
    }
    if (v === null) throw new Error(`${expr}: the prototype has no answer`);
    const s = String(+v.toPrecision(12));
    const exact = !/e/.test(s) && Math.abs(v) < 1e12 && (s.split('.')[1] || '').length <= 6;
    if (kind === 'exact' && !exact) throw new Error(`${expr}: ${s} is not exact`);
    emit('calc', expr, kind, s, safe(v) ? 'hex 0x' + v.toString(16) : '', safe(v) ? 'bin 0b' + v.toString(2) : '');
  }
}

// quillResults per scenario.
for (const s of scenarios) {
  const c = s.ctx;
  P.setState(c, s.trash);
  P.quillResults('a');
  const pools = P.pools();
  emit('scenario', s.name);
  const family = P.FAMS.findIndex(f => f[0] === c.family);
  emit('state', family, c.mode, c.ws, c.wsCount, c.motion ? 1 : 0, c.wbtn, s.trash, c.foc ? 1 : 0, c.foc ? c.foc.app.name : '', c.foc ? (c.foc.snap || 'none') : 'none', c.foc ? c.foc.ws : 0);
  const commands = P.qCommands();
  for (const it of commands) emit('command', it.name, it.desc, it.keys);
  for (const w of pools.wins) emit('window', w.name, w.desc, w.keys, w.app === undefined ? '' : Object.keys(P.APPS).find(k => P.APPS[k] === w.app));
  for (const a of pools.apps) emit('app', Object.keys(P.APPS).find(k => P.APPS[k] === a.app), a.name, a.desc, a.keys);
  for (const t of pools.sets) emit('setting', t.name, t.desc, t.keys);
  emit('recent', c.recent.join(' '));
  for (const q of queries) {
    P.setState(c, s.trash);
    const groups = P.quillResults(q);
    const p = P.pools();
    emit('query', q);
    for (const g of groups) {
      emit('group', g.h);
      for (const it of g.items) {
        const index = { win: p.wins, app: p.apps, set: p.sets }[it.k];
        const source = it.k === 'cmd' ? commands.findIndex(x => x.name === it.name) : index ? index.indexOf(it) : -1;
        emit('item', it.k, source, it.name, it.desc || '', it.verb || '', it.alt ? it.alt.t : '', (it.meta || []).join('|'));
      }
    }
  }
  emit('end');
}

const text = out.join('\n') + '\n';
if (process.argv.includes('--check')) {
  if (!fs.existsSync(output) || fs.readFileSync(output, 'utf8') !== text) {
    console.error('tests/unit/user/data/quill_oracle.txt is not what quill_oracle.mjs makes');
    process.exit(1);
  }
} else {
  fs.writeFileSync(output, text);
}
